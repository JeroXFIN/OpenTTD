/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file commuters_gui.cpp The commuters window and map overlay.
 *
 * Everything here only reads the game, so it is safe in network games: each player sees their own overlay.
 */

#include "stdafx.h"
#include "commuters_gui.h"
#include "commuters.h"
#include "gfx_func.h"
#include "gui.h"
#include "landscape.h"
#include "linkgraph/linkgraph_gui.h"
#include "palette_func.h"
#include "settings_type.h"
#include "strings_func.h"
#include "timer/timer.h"
#include "timer/timer_window.h"
#include "town.h"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"

#include "table/strings.h"

#include "safeguards.h"

/** Widgets of the town commuters window. */
enum TownCommutersWidgets : WidgetID {
	WID_TC_CAPTION, ///< Caption with the town name.
	WID_TC_SUMMARY, ///< Transit share and station coverage.
	WID_TC_LIST, ///< Destinations.
	WID_TC_LEGEND, ///< What the map overlay shows.
	WID_TC_SHOW_MAP, ///< Toggle the map overlay.
};

static constexpr size_t COMMUTER_DESTINATIONS_SHOWN = 8; ///< Destinations listed and drawn.
static constexpr uint COMMUTER_GOOD_SCORE = 300; ///< Score drawn fully green: where houses send twice the passengers.

static TownID _commuter_overlay_town = TownID::Invalid(); ///< Town whose commuters the map shows, if any.
static CommuterTownView _commuter_overlay_view; ///< What the map shows.

/**
 * Colour for a quality in permille, along the player's link graph colour scheme: green is good, red is poor.
 * @param quality Score or share in permille.
 * @return The colour.
 */
static PixelColour CommuterColour(uint quality)
{
	const auto &scheme = LinkGraphOverlay::LINK_COLOURS[_settings_client.gui.linkgraph_colours];
	uint steps = static_cast<uint>(std::size(scheme));
	uint step = std::min<uint>(steps - 1, quality * steps / COMMUTER_GOOD_SCORE);
	return scheme[steps - 1 - step];
}

/** Recompute what the map overlay shows, and redraw the map when it changed. */
static void RefreshCommuterOverlay()
{
	if (_commuter_overlay_town == TownID::Invalid()) return;
	const Town *t = Town::GetIfValid(_commuter_overlay_town);
	if (t == nullptr) {
		_commuter_overlay_town = TownID::Invalid();
		_commuter_overlay_view = {};
		MarkWholeScreenDirty();
		return;
	}
	CommuterTownView view = GetCommuterTownView(t, COMMUTER_DESTINATIONS_SHOWN);
	if (view.destinations == _commuter_overlay_view.destinations && view.houses == _commuter_overlay_view.houses) return;
	_commuter_overlay_view = std::move(view);
	MarkWholeScreenDirty();
}

/**
 * Show a town's commuters on the map, or hide them.
 * @param town The town, or TownID::Invalid() to hide the overlay.
 */
void SetCommuterOverlayTown(TownID town)
{
	_commuter_overlay_town = town;
	_commuter_overlay_view = {};
	RefreshCommuterOverlay();
	MarkWholeScreenDirty();
	InvalidateWindowClassesData(WindowClass::TownCommuters);
}

/** Follow the network as it changes while the overlay is shown. */
static const IntervalTimer<TimerWindow> _commuter_overlay_refresh({std::chrono::milliseconds(2500), [](auto) {
	RefreshCommuterOverlay();
}});

/**
 * Where a tile's centre is in a viewport, in the coordinates the overlay draws in.
 * @param vp The viewport.
 * @param tile The tile.
 * @return The point.
 */
static Point GetViewportTileMiddle(const Viewport &vp, TileIndex tile)
{
	int x = TileX(tile) * TILE_SIZE + TILE_SIZE / 2;
	int y = TileY(tile) * TILE_SIZE + TILE_SIZE / 2;
	int z = GetSlopePixelZ(std::min<int>(x, Map::SizeX() * TILE_SIZE - 1), std::min<int>(y, Map::SizeY() * TILE_SIZE - 1));
	Point p = RemapCoords(x, y, z);
	p.x = UnScaleByZoom(p.x - vp.virtual_left, vp.zoom) + vp.left;
	p.y = UnScaleByZoom(p.y - vp.virtual_top, vp.zoom) + vp.top;
	return p;
}

/**
 * Whether a point, grown by some padding, is inside the area being drawn.
 * @param pt The point.
 * @param dpi The area being drawn.
 * @param padding Extra pixels around the point.
 * @return True when it may be visible.
 */
static bool IsVisible(Point pt, const DrawPixelInfo *dpi, int padding)
{
	return pt.x + padding >= dpi->left && pt.x - padding <= dpi->left + dpi->width &&
		pt.y + padding >= dpi->top && pt.y - padding <= dpi->top + dpi->height;
}

/**
 * Draw a dot with a border, like the link graph overlay's station dots.
 * @param pt Centre of the dot.
 * @param size Half the width of the dot.
 * @param colour Fill colour.
 * @param border Border colour.
 */
static void DrawDot(Point pt, int size, PixelColour colour, PixelColour border)
{
	GfxFillRect(pt.x - size - 1, pt.y - size - 1, pt.x + size + 1, pt.y + size + 1, border);
	GfxFillRect(pt.x - size, pt.y - size, pt.x + size, pt.y + size, colour);
}

/**
 * Draw the commuter overlay into a viewport: houses coloured by how well they are served,
 * and lines to the towns people travel to.
 * @param vp The viewport.
 * @param dpi The area being drawn, in the same coordinates as the link graph overlay.
 */
void DrawCommuterOverlay(const Viewport &vp, const DrawPixelInfo *dpi)
{
	if (_commuter_overlay_town == TownID::Invalid()) return;
	const Town *t = Town::GetIfValid(_commuter_overlay_town);
	if (t == nullptr) return;

	/* Houses: red without a station, grey near a station without service yet, then orange to green. */
	int half = std::max(1, UnScaleByZoom(12, vp.zoom));
	PixelColour border = GetColourGradient(Colours::Grey, Shade::Darkest);
	PixelColour waiting = GetColourGradient(Colours::Grey, Shade::Lighter);
	for (const CommuterHouse &house : _commuter_overlay_view.houses) {
		Point pt = GetViewportTileMiddle(vp, house.tile);
		if (!IsVisible(pt, dpi, half + 1)) continue;
		PixelColour colour = !house.near_station ? CommuterColour(0) : (house.score == COMMUTER_SCORE_UNKNOWN ? waiting : CommuterColour(house.score));
		DrawDot(pt, half, colour, border);
	}

	/* Lines to the destinations: thicker for more trips, green when public transport carries them. */
	uint32_t most = 1;
	for (const CommuterDestination &dest : _commuter_overlay_view.destinations) {
		if (dest.town != t->index) most = std::max(most, dest.trip_share);
	}
	Point from = GetViewportTileMiddle(vp, t->xy);
	for (const CommuterDestination &dest : _commuter_overlay_view.destinations) {
		const Town *to_town = Town::GetIfValid(dest.town);
		if (to_town == nullptr || to_town == t) continue;
		Point to = GetViewportTileMiddle(vp, to_town->xy);
		int width = ScaleGUITrad(2 + 6 * dest.trip_share / most);
		int pad = width + 2;
		if (std::max(from.x, to.x) + pad < dpi->left || std::min(from.x, to.x) - pad > dpi->left + dpi->width) continue;
		if (std::max(from.y, to.y) + pad < dpi->top || std::min(from.y, to.y) - pad > dpi->top + dpi->height) continue;
		GfxDrawLine(from.x, from.y, to.x, to.y, border, width + 2);
		GfxDrawLine(from.x, from.y, to.x, to.y, CommuterColour(dest.transit_share), width);
		DrawDot(to, width / 2 + 2, CommuterColour(dest.transit_share), border);
	}
	DrawDot(from, ScaleGUITrad(4), GetColourGradient(Colours::White, Shade::Lightest), border);
}

static constexpr std::initializer_list<NWidgetPart> _nested_town_commuters_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Brown),
		NWidget(WWT_CAPTION, Colours::Brown, WID_TC_CAPTION), SetToolTip(STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, Colours::Brown),
		NWidget(WWT_DEFSIZEBOX, Colours::Brown),
		NWidget(WWT_STICKYBOX, Colours::Brown),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Brown, WID_TC_SUMMARY), SetMinimalSize(320, 0), SetFill(1, 0), SetResize(1, 0), EndContainer(),
	NWidget(WWT_PANEL, Colours::Brown, WID_TC_LIST), SetMinimalSize(320, 0), SetFill(1, 0), SetResize(1, 0), SetToolTip(STR_TOWN_COMMUTERS_LIST_TOOLTIP), EndContainer(),
	NWidget(WWT_PANEL, Colours::Brown, WID_TC_LEGEND), SetMinimalSize(320, 0), SetFill(1, 0), SetResize(1, 0), EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_TEXTBTN, Colours::Brown, WID_TC_SHOW_MAP), SetFill(1, 1), SetResize(1, 0), SetStringTip(STR_TOWN_COMMUTERS_SHOW_MAP, STR_TOWN_COMMUTERS_SHOW_MAP_TOOLTIP),
		NWidget(WWT_RESIZEBOX, Colours::Brown),
	EndContainer(),
};

/** Where a town's people travel, and how well public transport serves them. */
struct TownCommutersWindow : Window {
	CommuterTownView view{}; ///< What the window shows.

	TownCommutersWindow(WindowDesc &desc, WindowNumber window_number) : Window(desc)
	{
		this->InitNested(window_number);
		this->Refresh();
		this->SetWidgetLoweredState(WID_TC_SHOW_MAP, _commuter_overlay_town == this->window_number);
	}

	/** Recompute the view of the town. */
	void Refresh()
	{
		const Town *t = Town::GetIfValid(this->window_number);
		if (t != nullptr) this->view = GetCommuterTownView(t, COMMUTER_DESTINATIONS_SHOWN);
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		if (widget == WID_TC_CAPTION) return GetString(STR_TOWN_COMMUTERS_CAPTION, this->window_number);
		return this->Window::GetWidgetString(widget, stringid);
	}

	/**
	 * Text of the legend.
	 * @return The text.
	 */
	std::string GetLegend() const
	{
		return GetString(CommutersEnabled() ? STR_TOWN_COMMUTERS_LEGEND : STR_TOWN_COMMUTERS_DISABLED);
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		int line = GetCharacterHeight(FontSize::Normal);
		switch (widget) {
			case WID_TC_SUMMARY:
				size.height = 2 * line + padding.height;
				break;

			case WID_TC_LIST:
				size.height = static_cast<uint>(1 + COMMUTER_DESTINATIONS_SHOWN) * line + padding.height;
				break;

			case WID_TC_LEGEND:
				size.height = GetStringHeight(this->GetLegend(), size.width - padding.width) + padding.height;
				break;
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		const Town *t = Town::GetIfValid(this->window_number);
		if (t == nullptr) return;
		Rect tr = r.Shrink(WidgetDimensions::scaled.framerect);
		int line = GetCharacterHeight(FontSize::Normal);

		switch (widget) {
			case WID_TC_SUMMARY: {
				uint transit = (t->transit_share + 5) / 10;
				DrawString(tr, GetString(STR_TOWN_VIEW_TRANSIT_SHARE, transit, 100 - transit));
				tr.top += line;
				uint served = this->view.population == 0 ? 0 : this->view.served_population * 100 / this->view.population;
				DrawString(tr, GetString(STR_TOWN_COMMUTERS_COVERAGE, served));
				break;
			}

			case WID_TC_LIST:
				DrawString(tr, STR_TOWN_COMMUTERS_DESTINATIONS);
				tr.top += line;
				for (const CommuterDestination &dest : this->view.destinations) {
					StringID str = dest.town == t->index ? STR_TOWN_COMMUTERS_WITHIN : STR_TOWN_COMMUTERS_TO_TOWN;
					DrawString(tr.Indent(WidgetDimensions::scaled.hsep_indent, _current_text_dir == TD_RTL),
						GetString(str, dest.town, dest.trip_share, 1, dest.transit_share, 1));
					tr.top += line;
				}
				break;

			case WID_TC_LEGEND:
				DrawStringMultiLine(tr, this->GetLegend(), TextColour::Black);
				break;
		}
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_TC_SHOW_MAP:
				SetCommuterOverlayTown(_commuter_overlay_town == this->window_number ? TownID::Invalid() : static_cast<TownID>(this->window_number));
				break;

			case WID_TC_LIST: {
				/* Look at the town a row is about. */
				int row = (pt.y - this->GetWidget<NWidgetBase>(widget)->pos_y - WidgetDimensions::scaled.framerect.top) / GetCharacterHeight(FontSize::Normal) - 1;
				if (row < 0 || row >= static_cast<int>(this->view.destinations.size())) break;
				const Town *t = Town::GetIfValid(this->view.destinations[row].town);
				if (t == nullptr) break;
				if (IsCtrlPressed()) {
					ShowExtraViewportWindow(t->xy);
				} else {
					ScrollMainWindowToTile(t->xy);
				}
				break;
			}
		}
	}

	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		if (!gui_scope) return;
		this->SetWidgetLoweredState(WID_TC_SHOW_MAP, _commuter_overlay_town == this->window_number);
		this->SetDirty();
	}

	void Close(int data = 0) override
	{
		if (_commuter_overlay_town == this->window_number) SetCommuterOverlayTown(TownID::Invalid());
		this->Window::Close(data);
	}

	/** Follow the network as it changes. */
	const IntervalTimer<TimerWindow> refresh_interval = {std::chrono::milliseconds(2500), [this](auto) {
		this->Refresh();
		this->SetDirty();
	}};
};

/** Window definition for the town commuters window. */
static WindowDesc _town_commuters_desc(
	WindowPosition::Automatic, "view_town_commuters", 320, 200,
	WindowClass::TownCommuters, WindowClass::None,
	{},
	_nested_town_commuters_widgets
);

/**
 * Open the commuters window of a town.
 * @param town The town.
 */
void ShowTownCommutersWindow(TownID town)
{
	AllocateWindowDescFront<TownCommutersWindow>(_town_commuters_desc, town);
}
