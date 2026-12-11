/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_gui.cpp Underground view and metro construction toolbar. */

#include "stdafx.h"
#include "metro_gui.h"
#include "metro_cmd.h"
#include "metro_rail_internal.h"
#include "clear_map.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "pbs.h"
#include "rail_cmd.h"
#include "gfx_func.h"
#include "rail.h"
#include "rail_map.h"
#include "settings_type.h"
#include "sound_func.h"
#include "sprite.h"
#include "station_base.h"
#include "station_func.h"
#include "tile_cmd.h"
#include "tilehighlight_func.h"
#include "train.h"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"
#include "widgets/rail_widget.h"

#include "table/sprites.h"
#include "table/strings.h"

#include "safeguards.h"

static bool _metro_view = false; ///< Local view state: draw the underground layer instead of the surface.

bool IsMetroViewActive()
{
	return _metro_view;
}

void SetMetroView(bool underground)
{
	if (_metro_view == underground) return;
	_metro_view = underground;
	MarkWholeScreenDirty();
	SetWindowWidgetDirty(WindowClass::MetroToolbar, 0, WID_MT_VIEW);
}

/** Sprite for one track piece without ground, as used for reservation overlays. */
static SpriteID GetSingleTrackSprite(const RailTypeInfo *rti, Track track)
{
	switch (track) {
		case Track::X: return rti->base_sprites.single_x;
		case Track::Y: return rti->base_sprites.single_y;
		case Track::Upper: return rti->base_sprites.single_n;
		case Track::Lower: return rti->base_sprites.single_s;
		case Track::Left: return rti->base_sprites.single_w;
		case Track::Right: return rti->base_sprites.single_e;
		default: NOT_REACHED();
	}
}

/** Draw track pieces, with reserved pieces highlighted like surface track. */
static void DrawMetroTrackPieces(const RailTypeInfo *rti, TrackBits tracks, TrackBits reserved)
{
	const bool show_reservation = _settings_client.gui.show_track_reservation;
	for (Track track : tracks) {
		DrawGroundSprite(GetSingleTrackSprite(rti, track), show_reservation && reserved.Test(track) ? PALETTE_CRASH : PAL_NONE);
	}
}

/** Whether signals are drawn on the right side of the track, matching surface rail. */
static bool SignalsOnRightSide()
{
	switch (_settings_game.construction.train_signal_side) {
		case TrainSignalSide::Left: return false;
		case TrainSignalSide::Right: return true;
		default: return _settings_game.vehicle.road_side == RoadVehicleDrivingSide::Right;
	}
}

/** Draw one underground path signal. The sprite faces traffic moving along the trackdir. */
static void DrawMetroSignal(const TileInfo *ti, Trackdir trackdir, bool one_way, bool green)
{
	/* Same order as the signal sprite sheet, see rail_cmd.cpp. */
	enum SignalOffsets : uint8_t {
		SIGNAL_TO_SOUTHWEST, SIGNAL_TO_NORTHEAST, SIGNAL_TO_SOUTHEAST, SIGNAL_TO_NORTHWEST,
		SIGNAL_TO_EAST, SIGNAL_TO_WEST, SIGNAL_TO_SOUTH, SIGNAL_TO_NORTH,
	};
	struct SignalDrawing {
		SignalOffsets image;
		uint pos;
	};
	static const TrackdirIndexArray<SignalDrawing> drawings{{{
		{SIGNAL_TO_SOUTHWEST, 8}, // X_NE
		{SIGNAL_TO_NORTHWEST, 11}, // Y_SE
		{SIGNAL_TO_WEST, 4}, // Upper_E
		{SIGNAL_TO_WEST, 6}, // Lower_E
		{SIGNAL_TO_NORTH, 0}, // Left_S
		{SIGNAL_TO_NORTH, 2}, // Right_S
		{SIGNAL_TO_SOUTHWEST, 8}, // RvRev_NE (unused)
		{SIGNAL_TO_NORTHWEST, 11}, // RvRev_SE (unused)
		{SIGNAL_TO_NORTHEAST, 9}, // X_SW
		{SIGNAL_TO_SOUTHEAST, 10}, // Y_NW
		{SIGNAL_TO_EAST, 5}, // Upper_W
		{SIGNAL_TO_EAST, 7}, // Lower_W
		{SIGNAL_TO_SOUTH, 1}, // Left_N
		{SIGNAL_TO_SOUTH, 3}, // Right_N
		{SIGNAL_TO_NORTHEAST, 9}, // RvRev_SW (unused)
		{SIGNAL_TO_SOUTHEAST, 10}, // RvRev_NW (unused)
	}}};
	static const Point positions[2][12] = {
		{ { 8,  5}, {14,  1}, { 1, 14}, { 9, 11}, { 1,  0}, { 3, 10}, {11,  4}, {14, 14}, {11,  3}, { 4, 13}, { 3,  4}, {11, 13} },
		{ {14,  1}, {12, 10}, { 4,  6}, { 1, 14}, {10,  4}, { 0,  1}, {14, 14}, { 5, 12}, {11, 13}, { 4,  3}, {13,  4}, { 3, 11} },
	};

	const SignalDrawing &drawing = drawings[trackdir];
	const Point &offset = positions[SignalsOnRightSide()][drawing.pos];
	SignalType type = one_way ? SignalType::PathOneWay : SignalType::Path;
	SpriteID sprite = SPR_SIGNALS_BASE - 16 + to_underlying(type) * 16 + to_underlying(SignalVariant::Electric) * 64 +
			drawing.image * 2 + (green ? 1 : 0) + 64;
	AddSortableSpriteToDraw(sprite, PAL_NONE, ti->x + offset.x, ti->y + offset.y, ti->z, {{}, {1, 1, BB_HEIGHT_UNDER_BRIDGE}, {}});
}

/**
 * Draw one tile of the underground view. The underground layer is drawn as a flat plane at
 * height zero so drawing and picking agree regardless of the terrain above.
 */
void DrawMetroViewTile(TileInfo *ti)
{
	TileIndex tile = ti->tile;

	/* Faint surface cues, so the player can see where towns and water are above. */
	SpriteID ground;
	switch (GetTileType(tile)) {
		case TileType::Water: ground = SPR_FLAT_WATER_TILE; break;
		case TileType::House:
		case TileType::Road:
		case TileType::Station:
		case TileType::Industry:
		case TileType::Object: ground = SPR_CONCRETE_GROUND; break;
		default: ground = SPR_FLAT_BARE_LAND; break;
	}
	DrawGroundSprite(ground, PALETTE_NEWSPAPER);

	const RailTypeInfo *rti = GetRailTypeInfo(RAILTYPE_RAIL);

	/* Surface rail that leads into a portal, so the connection is visible from below. */
	if (const MetroPortal *portal = GetMetroPortalAt(tile); portal != nullptr) {
		DrawMetroTrackPieces(rti, TrackBits{DiagDirToDiagTrack(portal->towards_metro)}, GetReservedTrackbits(tile));
	}

	const MetroCell *cell = GetMetroCell(tile);
	if (cell == nullptr) return;
	rti = GetRailTypeInfo(cell->railtype);

	DrawMetroTrackPieces(rti, cell->tracks, cell->reservation);

	if (cell->station != StationID::Invalid()) {
		Axis axis = cell->tracks.Test(Track::X) ? Axis::X : Axis::Y;
		const DrawTileSprites *layout = GetStationTileLayout(StationType::Rail, axis == Axis::X ? 0 : 1);
		DrawRailTileSeq(ti, layout, TransparencyOption::Buildings, rti->GetRailtypeSpriteOffset(), 0, GetCompanyPalette(cell->owner));
	}

	for (Trackdir trackdir : cell->signals) {
		DrawMetroSignal(ti, trackdir, cell->one_way.Test(trackdir), cell->green.Test(trackdir));
	}

}

/** Draw the descending cutting of a portal ramp on the surface. */
void DrawMetroSurfaceTile(const TileInfo *ti)
{
	const MetroCell *cell = GetMetroCell(ti->tile);
	if (cell == nullptr || cell->downhill == DiagDirection::Invalid) return;

	/* Trains leave the surface at the uphill edge of the first ramp cell, so that cell is drawn as an
	 * ordinary rail tunnel entrance leading the way the ramp descends. */
	if (cell->surface_portal == INVALID_TILE) return;

	static constexpr DiagDirectionIndexArray<SpriteBounds> roof_bounds{{{
		{{0, 1, BB_Z_SEPARATOR}, {TILE_SIZE, TILE_SIZE - 1, 1}, {TILE_SIZE - 1, TILE_SIZE - 2, -BB_Z_SEPARATOR}}, // NE
		{{1, 0, BB_Z_SEPARATOR}, {TILE_SIZE - 1, TILE_SIZE, 1}, {TILE_SIZE - 2, TILE_SIZE - 1, -BB_Z_SEPARATOR}}, // SE
		{{0, 1, BB_Z_SEPARATOR}, {TILE_SIZE, TILE_SIZE - 1, 1}, {TILE_SIZE - 1, TILE_SIZE - 2, -BB_Z_SEPARATOR}}, // SW
		{{1, 0, BB_Z_SEPARATOR}, {TILE_SIZE - 1, TILE_SIZE, 1}, {TILE_SIZE - 2, TILE_SIZE - 1, -BB_Z_SEPARATOR}}, // NW
	}}};
	static constexpr DiagDirectionIndexArray<SpriteBounds> rear_sep{{{
		{{}, {TILE_SIZE, 1, TILE_HEIGHT}, {}}, // NE
		{{}, {1, TILE_SIZE, TILE_HEIGHT}, {}}, // SE
		{{}, {TILE_SIZE, 1, TILE_HEIGHT}, {}}, // SW
		{{}, {1, TILE_SIZE, TILE_HEIGHT}, {}}, // NW
	}}};
	static constexpr DiagDirectionIndexArray<SpriteBounds> front_sep{{{
		{{0, TILE_SIZE - 1, 0}, {TILE_SIZE, 1, TILE_HEIGHT}, {}}, // NE
		{{TILE_SIZE - 1, 0, 0}, {1, TILE_SIZE, TILE_HEIGHT}, {}}, // SE
		{{0, TILE_SIZE - 1, 0}, {TILE_SIZE, 1, TILE_HEIGHT}, {}}, // SW
		{{TILE_SIZE - 1, 0, 0}, {1, TILE_SIZE, TILE_HEIGHT}, {}}, // NW
	}}};

	const DiagDirection direction = cell->downhill;
	const RailTypeInfo *rti = GetRailTypeInfo(cell->railtype);
	SpriteID image = rti->base_sprites.tunnel;
	/* Match the snow or desert variant to the ground the ramp was dug into. */
	if (IsTileType(ti->tile, TileType::Clear) && (IsSnowTile(ti->tile) || IsClearGround(ti->tile, ClearGround::Desert))) image += 32;
	image += to_underlying(direction) * 2;

	/* The tunnel ground carries the hill slope and the rails leading into the mouth. */
	DrawGroundSprite(image, PAL_NONE);
	if (_settings_client.gui.show_track_reservation && cell->reservation.Any()) {
		DrawGroundSprite(DiagDirToAxis(direction) == Axis::X ? rti->base_sprites.single_x : rti->base_sprites.single_y, PALETTE_CRASH);
	}
	AddSortableSpriteToDraw(image + 1, PAL_NONE, *ti, roof_bounds[direction], false);
	AddSortableSpriteToDraw(SPR_EMPTY_BOUNDING_BOX, PAL_NONE, *ti, rear_sep[direction]);
	AddSortableSpriteToDraw(SPR_EMPTY_BOUNDING_BOX, PAL_NONE, *ti, front_sep[direction]);
}

bool IsVehicleHiddenInCurrentView(const Vehicle *v)
{
	if (!HasMetroRail()) return false;
	if (v->type != VehicleType::Train) return _metro_view;

	const Train *t = Train::From(v);
	if (_metro_view) return t->rail_layer != RailLayer::Underground;
	if (t->rail_layer != RailLayer::Underground) return false;

	/* On the surface, show the part of a train that is still on the open ramp. */
	const MetroCell *cell = GetMetroCell(t->tile);
	return cell == nullptr || cell->downhill == DiagDirection::Invalid || t->z_pos < 0;
}

/** Underground construction toolbar. */
struct MetroToolbarWindow : Window {
	WidgetID last_user_action = INVALID_WIDGET;

	MetroToolbarWindow(WindowDesc &desc, WindowNumber window_number) : Window(desc)
	{
		this->InitNested(window_number);
		SetMetroView(true);
	}

	void Close(int data = 0) override
	{
		if (_thd.GetCallbackWnd() == this) this->OnPlaceObjectAbort();
		SetMetroView(false);
		this->Window::Close(data);
	}

	void OnPaint() override
	{
		this->SetWidgetLoweredState(WID_MT_VIEW, _metro_view);
		this->DrawWidgets();
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_MT_VIEW:
				SetMetroView(!_metro_view);
				this->SetDirty();
				return;

			case WID_MT_TRACK:
				HandlePlacePushButton(this, widget, SPR_CURSOR_AUTORAIL, HT_RAIL);
				break;

			case WID_MT_PORTAL:
				HandlePlacePushButton(this, widget, SPR_CURSOR_TUNNEL_RAIL, HT_RECT);
				break;

			case WID_MT_SIGNAL:
				HandlePlacePushButton(this, widget, ANIMCURSOR_BUILDSIGNALS, HT_RECT);
				break;

			case WID_MT_STATION:
				HandlePlacePushButton(this, widget, SPR_CURSOR_RAIL_STATION, HT_RECT);
				break;

			case WID_MT_REMOVE:
				HandlePlacePushButton(this, widget, ANIMCURSOR_DEMOLISH, HT_RAIL);
				break;

			default:
				return;
		}
		this->last_user_action = widget;
		/* Construction always happens in the underground view. */
		if (this->IsWidgetLowered(widget)) SetMetroView(true);
	}

	void OnPlaceObject([[maybe_unused]] Point pt, TileIndex tile) override
	{
		switch (this->last_user_action) {
			case WID_MT_TRACK:
				VpStartPlaceSizing(tile, VPM_RAILDIRS, DDSP_PLACE_RAIL);
				break;

			case WID_MT_REMOVE:
				VpStartPlaceSizing(tile, VPM_RAILDIRS, DDSP_DEMOLISH_AREA);
				break;

			case WID_MT_STATION:
				VpStartPlaceSizing(tile, VPM_X_OR_Y, DDSP_BUILD_STATION);
				break;

			case WID_MT_PORTAL:
				PlacePortal(tile);
				break;

			case WID_MT_SIGNAL:
				PlaceSignal(tile);
				break;

			default: break;
		}
	}

	void OnPlaceDrag(ViewportPlaceMethod select_method, [[maybe_unused]] ViewportDragDropSelectionProcess select_proc, Point pt) override
	{
		VpSelectTilesWithMethod(pt.x, pt.y, select_method);
	}

	void OnPlaceMouseUp([[maybe_unused]] ViewportPlaceMethod select_method, ViewportDragDropSelectionProcess select_proc, Point pt, TileIndex start_tile, TileIndex end_tile) override
	{
		if (pt.x == -1) return;
		switch (select_proc) {
			case DDSP_PLACE_RAIL: {
				Track track = static_cast<Track>(_thd.drawstyle & HT_DIR_MASK);
				TileIndex start = TileVirtXY(_thd.selstart.x, _thd.selstart.y);
				TileIndex end = TileVirtXY(_thd.selend.x, _thd.selend.y);
				if (IsCtrlPressed()) {
					Command<Commands::RemoveMetroTrackLong>::Post(STR_ERROR_CAN_T_REMOVE_RAILROAD_TRACK, CcPlaySound_CONSTRUCTION_RAIL, end, start, track);
				} else {
					Command<Commands::BuildMetroTrackLong>::Post(STR_ERROR_CAN_T_BUILD_RAILROAD_TRACK, CcPlaySound_CONSTRUCTION_RAIL, end, start, track);
				}
				break;
			}

			case DDSP_DEMOLISH_AREA: {
				TileIndex start = TileVirtXY(_thd.selstart.x, _thd.selstart.y);
				TileIndex end = TileVirtXY(_thd.selend.x, _thd.selend.y);
				if (start == end) {
					RemoveAt(end, static_cast<Track>(_thd.drawstyle & HT_DIR_MASK));
				} else {
					Command<Commands::RemoveMetroTrackLong>::Post(STR_ERROR_CAN_T_REMOVE_RAILROAD_TRACK, CcPlaySound_CONSTRUCTION_RAIL, end, start, static_cast<Track>(_thd.drawstyle & HT_DIR_MASK));
				}
				break;
			}

			case DDSP_BUILD_STATION: {
				TileArea area(start_tile, end_tile);
				Axis axis;
				if (area.w > 1) {
					axis = Axis::X;
				} else if (area.h > 1) {
					axis = Axis::Y;
				} else {
					const MetroCell *cell = GetMetroCell(area.tile);
					axis = cell != nullptr && cell->tracks.Test(Track::Y) ? Axis::Y : Axis::X;
				}
				uint length = std::min<uint>(std::max<uint>(area.w, area.h), UINT8_MAX);
				Command<Commands::BuildMetroStation>::Post(STR_ERROR_CAN_T_BUILD_RAILROAD_STATION, CcPlaySound_CONSTRUCTION_RAIL, area.tile, axis, static_cast<uint8_t>(length));
				break;
			}

			default: break;
		}
	}

	void OnPlaceObjectAbort() override
	{
		this->RaiseButtons();
		this->SetWidgetLoweredState(WID_MT_VIEW, _metro_view);
	}

	/** Build a portal on surface rail, choosing the direction that has room for a ramp. */
	static void PlacePortal(TileIndex tile)
	{
		if (!IsPlainRailTile(tile)) {
			Command<Commands::BuildMetroPortal>::Post(STR_ERROR_CAN_T_BUILD_TUNNEL_HERE, tile, DiagDirection::NE);
			return;
		}
		TrackBits tracks = GetTrackBits(tile);
		Axis axis = tracks == TrackBits{Track::Y} ? Axis::Y : Axis::X;
		DiagDirection first = axis == Axis::X ? DiagDirection::SW : DiagDirection::SE;
		DiagDirection second = ReverseDiagDir(first);
		DiagDirection chosen = first;
		if (Command<Commands::BuildMetroPortal>::Do({}, tile, first).Failed() && Command<Commands::BuildMetroPortal>::Do({}, tile, second).Succeeded()) {
			chosen = second;
		}
		Command<Commands::BuildMetroPortal>::Post(STR_ERROR_CAN_T_BUILD_TUNNEL_HERE, CcPlaySound_CONSTRUCTION_RAIL, tile, chosen);
	}

	/**
	 * Change the path signals on a metro tile with one command per click, so each click is valid
	 * on its own in multiplayer: none, one direction, both directions, the other direction, none.
	 */
	static void PlaceSignal(TileIndex tile)
	{
		const MetroCell *cell = GetMetroCell(tile);
		if (cell == nullptr || cell->tracks.None()) {
			Command<Commands::BuildMetroSignal>::Post(STR_ERROR_CAN_T_BUILD_SIGNALS_HERE, tile, Trackdir::X_NE, false);
			return;
		}
		Track track = FindFirstTrack(cell->tracks);
		Trackdir first = TrackToTrackdir(track);
		Trackdir second = ReverseTrackdir(first);
		bool has_first = cell->signals.Test(first);
		bool has_second = cell->signals.Test(second);

		auto build = [&](Trackdir td, bool one_way) {
			Command<Commands::BuildMetroSignal>::Post(STR_ERROR_CAN_T_BUILD_SIGNALS_HERE, CcPlaySound_CONSTRUCTION_RAIL, tile, td, one_way);
		};
		auto remove = [&](Trackdir td) {
			Command<Commands::RemoveMetroSignal>::Post(STR_ERROR_CAN_T_REMOVE_SIGNALS_FROM, CcPlaySound_CONSTRUCTION_RAIL, tile, td);
		};

		if (!has_first && !has_second) {
			/* The signal faces traffic leaving through the half of the tile that was clicked. */
			bool far_half = (track == Track::Y) ? _tile_fract_coords.y >= 8 : _tile_fract_coords.x >= 8;
			Trackdir clicked = TrackdirToExitdir(first) == (far_half ? DiagDirection::SW : DiagDirection::NE) || TrackdirToExitdir(first) == (far_half ? DiagDirection::SE : DiagDirection::NW) ? first : second;
			build(clicked, IsCtrlPressed());
		} else if (has_first && has_second) {
			remove(first);
		} else {
			Trackdir existing = has_first ? first : second;
			if (cell->one_way.Test(existing) || IsCtrlPressed()) {
				remove(existing);
			} else {
				build(ReverseTrackdir(existing), false);
			}
		}
	}

	/** Remove whatever metro object is on a single tile. */
	static void RemoveAt(TileIndex tile, Track track)
	{
		if (GetMetroPortalAt(tile) != nullptr) {
			Command<Commands::RemoveMetroPortal>::Post(STR_ERROR_CAN_T_REMOVE_RAILROAD_TRACK, CcPlaySound_CONSTRUCTION_RAIL, tile);
			return;
		}
		const MetroCell *cell = GetMetroCell(tile);
		if (cell == nullptr) {
			Command<Commands::RemoveMetroTrack>::Post(STR_ERROR_CAN_T_REMOVE_RAILROAD_TRACK, tile, track);
			return;
		}
		if (cell->surface_portal != INVALID_TILE) {
			Command<Commands::RemoveMetroPortal>::Post(STR_ERROR_CAN_T_REMOVE_RAILROAD_TRACK, CcPlaySound_CONSTRUCTION_RAIL, cell->surface_portal);
			return;
		}
		if (cell->station != StationID::Invalid()) {
			Command<Commands::RemoveMetroStation>::Post(STR_ERROR_CAN_T_REMOVE_PART_OF_STATION, CcPlaySound_CONSTRUCTION_RAIL, tile, false);
			return;
		}
		if (cell->signals.Any()) {
			for (Trackdir td : cell->signals) Command<Commands::RemoveMetroSignal>::Post(STR_ERROR_CAN_T_REMOVE_SIGNALS_FROM, CcPlaySound_CONSTRUCTION_RAIL, tile, td);
			return;
		}
		if (!cell->tracks.Test(track)) track = FindFirstTrack(cell->tracks);
		Command<Commands::RemoveMetroTrack>::Post(STR_ERROR_CAN_T_REMOVE_RAILROAD_TRACK, CcPlaySound_CONSTRUCTION_RAIL, tile, track);
	}

	Point OnInitialPosition([[maybe_unused]] int16_t sm_width, int16_t sm_height, [[maybe_unused]] int window_number) override
	{
		Point pt = GetToolbarAlignedWindowPosition(sm_width);
		pt.y += sm_height;
		return pt;
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_metro_toolbar_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::DarkGreen),
		NWidget(WWT_CAPTION, Colours::DarkGreen, WID_MT_CAPTION), SetStringTip(STR_METRO_TOOLBAR_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS), SetTextStyle(TextColour::White),
		NWidget(WWT_STICKYBOX, Colours::DarkGreen),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_IMGBTN, Colours::DarkGreen, WID_MT_TRACK), SetFill(0, 1), SetToolbarMinimalSize(1), SetSpriteTip(SPR_IMG_AUTORAIL, STR_METRO_TOOLBAR_TOOLTIP_TRACK),
		NWidget(WWT_IMGBTN, Colours::DarkGreen, WID_MT_PORTAL), SetFill(0, 1), SetToolbarMinimalSize(1), SetSpriteTip(SPR_IMG_TUNNEL_RAIL, STR_METRO_TOOLBAR_TOOLTIP_PORTAL),
		NWidget(WWT_IMGBTN, Colours::DarkGreen, WID_MT_SIGNAL), SetFill(0, 1), SetToolbarMinimalSize(1), SetSpriteTip(SPR_IMG_SIGNAL_ELECTRIC_PBS, STR_METRO_TOOLBAR_TOOLTIP_SIGNAL),
		NWidget(WWT_IMGBTN, Colours::DarkGreen, WID_MT_STATION), SetFill(0, 1), SetToolbarMinimalSize(2), SetSpriteTip(SPR_IMG_RAIL_STATION, STR_METRO_TOOLBAR_TOOLTIP_STATION),
		NWidget(WWT_IMGBTN, Colours::DarkGreen, WID_MT_REMOVE), SetFill(0, 1), SetToolbarMinimalSize(1), SetSpriteTip(SPR_IMG_DYNAMITE, STR_METRO_TOOLBAR_TOOLTIP_REMOVE),
		NWidget(WWT_TEXTBTN, Colours::DarkGreen, WID_MT_VIEW), SetFill(0, 1), SetStringTip(STR_METRO_TOOLBAR_VIEW, STR_METRO_TOOLBAR_TOOLTIP_VIEW),
	EndContainer(),
};

static WindowDesc _metro_toolbar_desc(
	WindowPosition::Manual, "toolbar_metro", 0, 0,
	WindowClass::MetroToolbar, WindowClass::None,
	WindowDefaultFlag::Construction,
	_nested_metro_toolbar_widgets
);

/**
 * Open the metro construction toolbar, which also switches to the underground view.
 * @return The toolbar, or nullptr when the local player has no company.
 */
Window *ShowMetroToolbar()
{
	if (!Company::IsValidID(_local_company)) return nullptr;
	return AllocateWindowDescFront<MetroToolbarWindow>(_metro_toolbar_desc, 0);
}
