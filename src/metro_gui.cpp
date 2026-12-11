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
#include "station_map.h"
#include "water_map.h"
#include "tree_map.h"
#include "road_map.h"
#include "rail_gui.h"
#include "toolbar_gui.h"
#include "tilearea_type.h"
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
	/* The rail toolbar builds underground while the view is underground. */
	InvalidateWindowData(WindowClass::BuildToolbar, TransportType::Rail);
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

/** Flat ground matching the surface above, so fields, water, towns and terrain stay recognisable underground. */
static SpriteID GetMetroViewGround(TileIndex tile)
{
	switch (GetTileType(tile)) {
		case TileType::Water: return IsWaterTile(tile) ? SPR_FLAT_WATER_TILE : SPR_FLAT_GRASS_TILE;
		case TileType::House:
		case TileType::Station:
		case TileType::Industry:
		case TileType::Object:
			return SPR_CONCRETE_GROUND;
		case TileType::Clear:
			if (IsSnowTile(tile) || IsClearGround(tile, ClearGround::Desert)) return SPR_FLAT_SNOW_DESERT_TILE;
			if (IsClearGround(tile, ClearGround::Rough) || IsClearGround(tile, ClearGround::Rocks)) return SPR_FLAT_ROUGH_LAND;
			return SPR_FLAT_GRASS_TILE;
		case TileType::Trees:
			switch (GetTreeGround(tile)) {
				case TreeGround::SnowOrDesert: case TreeGround::RoughSnow: return SPR_FLAT_SNOW_DESERT_TILE;
				case TreeGround::Rough: return SPR_FLAT_ROUGH_LAND;
				default: return SPR_FLAT_GRASS_TILE;
			}
		default: return SPR_FLAT_GRASS_TILE;
	}
}

/** Road pieces by #RoadBits, the same original sprites the surface uses for flat road. */
static constexpr std::array<SpriteID, 16> _metro_view_road_sprites = {
	0, 0x546, 0x545, 0x53B, 0x544, 0x534, 0x53E, 0x539,
	0x543, 0x53C, 0x535, 0x538, 0x53D, 0x537, 0x53A, 0x536
};

/** Draw the roads and rails of the surface, so lines can be laid out against the streets above. */
static void DrawMetroViewSurfaceGuides(TileIndex tile)
{
	switch (GetTileType(tile)) {
		case TileType::Road:
			if (IsNormalRoad(tile)) {
				SpriteID road = _metro_view_road_sprites[GetAllRoadBits(tile).base()];
				if (road != 0) DrawGroundSprite(road, PAL_NONE);
			} else if (IsLevelCrossing(tile)) {
				DrawGroundSprite(GetSingleTrackSprite(GetRailTypeInfo(GetRailType(tile)), GetCrossingRailTrack(tile)), PAL_NONE);
			}
			break;
		case TileType::Railway:
			if (IsPlainRail(tile)) {
				const RailTypeInfo *rti = GetRailTypeInfo(GetRailType(tile));
				for (Track track : GetTrackBits(tile)) DrawGroundSprite(GetSingleTrackSprite(rti, track), PAL_NONE);
			}
			break;
		case TileType::Station:
			if (HasStationRail(tile)) DrawGroundSprite(GetSingleTrackSprite(GetRailTypeInfo(GetRailType(tile)), GetRailStationTrack(tile)), PAL_NONE);
			break;
		default: break;
	}
}

/** Outline the tile in blue, placed like the game's own tile selection, which lifts the sprite by 7. */
static void DrawMetroPortalOutline()
{
	DrawGroundSpriteAt(SPR_SELECT_TILE, PALETTE_SEL_TILE_BLUE, 0, 0, 7);
}

/**
 * Draw a tile of the underground view. The surface shows through dimmed, in its own colours and
 * with its roads and rails, while the metro is drawn at full brightness on a lit tunnel bed.
 */
void DrawMetroViewTile(TileInfo *ti)
{
	TileIndex tile = ti->tile;
	const MetroCell *cell = GetMetroCell(tile);
	const MetroPortal *portal = GetMetroPortalAt(tile);

	if (cell == nullptr && portal == nullptr) {
		DrawGroundSprite(GetMetroViewGround(tile), PAL_NONE);
		DrawMetroViewSurfaceGuides(tile);
		/* Looking up through the ground: dim everything that is on the surface, twice, so surface
		 * rail is clearly fainter than the metro. */
		SpriteID dim = SPR_FLAT_BARE_LAND;
		SetBit(dim, PALETTE_MODIFIER_TRANSPARENT);
		DrawGroundSprite(dim, PALETTE_TO_TRANSPARENT);
		DrawGroundSprite(dim, PALETTE_TO_TRANSPARENT);
		return;
	}

	const RailTypeInfo *rti = GetRailTypeInfo(RAILTYPE_RAIL);
	if (portal != nullptr) {
		/* The surface rail that leads into a portal, marked so portals are easy to find. */
		DrawGroundSprite(GetMetroViewGround(tile), PAL_NONE);
		DrawMetroTrackPieces(rti, TrackBits{DiagDirToDiagTrack(portal->towards_metro)}, GetReservedTrackbits(tile));
		DrawMetroPortalOutline();
		return;
	}

	/* The tunnel bed of the metro line. */
	DrawGroundSprite(SPR_FLAT_BARE_LAND, PAL_NONE);
	rti = GetRailTypeInfo(cell->railtype);
	DrawMetroTrackPieces(rti, cell->tracks, cell->reservation);

	/* The ramp of a portal climbs to the surface here; nothing else can be built on it. */
	if (cell->downhill != DiagDirection::Invalid) DrawMetroPortalOutline();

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

extern const DiagDirectionIndexArray<uint8_t> _tunnel_visibility_frame;

bool IsVehicleHiddenInCurrentView(const Vehicle *v)
{
	if (!HasMetroRail()) return false;
	if (v->type != VehicleType::Train) return _metro_view;

	const Train *t = Train::From(v);
	if (_metro_view) return t->rail_layer != RailLayer::Underground;
	if (t->rail_layer != RailLayer::Underground) return false;

	/* On the surface, show the part of a train that is still in the mouth of the tunnel entrance,
	 * using the same point as an ordinary tunnel for where a train vanishes into the hill. */
	const MetroCell *cell = GetMetroCell(t->tile);
	if (cell == nullptr || cell->surface_portal == INVALID_TILE) return true;
	const DiagDirection dir = cell->downhill;
	const uint pos = (DiagDirToAxis(dir) == Axis::X ? t->x_pos : t->y_pos) & TILE_UNIT_MASK;
	const uint depth = (dir == DiagDirection::NE || dir == DiagDirection::NW) ? TILE_SIZE - 1 - pos : pos;
	return depth >= _tunnel_visibility_frame[dir];
}

/* Underground construction with the rail toolbar. Each click posts commands that are valid on their own, so they work in multiplayer. */

/** Build a portal on surface rail, choosing the direction in which the rail runs into a hillside. */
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

/** Remove the portal whose head or entrance is on the tile. */
static void RemovePortalAt(TileIndex tile)
{
	const MetroCell *cell = GetMetroCell(tile);
	if (cell != nullptr && cell->surface_portal != INVALID_TILE) tile = cell->surface_portal;
	Command<Commands::RemoveMetroPortal>::Post(STR_ERROR_CAN_T_REMOVE_RAILROAD_TRACK, CcPlaySound_CONSTRUCTION_RAIL, tile);
}

/** Remove every underground signal on the tile. */
static void RemoveSignalsAt(TileIndex tile)
{
	const MetroCell *cell = GetMetroCell(tile);
	if (cell == nullptr || cell->signals.None()) {
		Command<Commands::RemoveMetroSignal>::Post(STR_ERROR_CAN_T_REMOVE_SIGNALS_FROM, tile, Trackdir::X_NE);
		return;
	}
	for (Trackdir td : cell->signals) Command<Commands::RemoveMetroSignal>::Post(STR_ERROR_CAN_T_REMOVE_SIGNALS_FROM, CcPlaySound_CONSTRUCTION_RAIL, tile, td);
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

void PlaceMetroTrack(TileIndex start, TileIndex end, Track track, bool remove)
{
	if (remove) {
		Command<Commands::RemoveMetroTrackLong>::Post(STR_ERROR_CAN_T_REMOVE_RAILROAD_TRACK, CcPlaySound_CONSTRUCTION_RAIL, end, start, track);
	} else {
		Command<Commands::BuildMetroTrackLong>::Post(STR_ERROR_CAN_T_BUILD_RAILROAD_TRACK, CcPlaySound_CONSTRUCTION_RAIL, end, start, track);
	}
}

void PlaceMetroDemolish(TileIndex start, TileIndex end, Track track)
{
	if (start == end) {
		RemoveAt(end, track);
	} else {
		Command<Commands::RemoveMetroTrackLong>::Post(STR_ERROR_CAN_T_REMOVE_RAILROAD_TRACK, CcPlaySound_CONSTRUCTION_RAIL, end, start, track);
	}
}

void PlaceMetroPortal(TileIndex tile, bool remove)
{
	if (remove) {
		RemovePortalAt(tile);
	} else {
		PlacePortal(tile);
	}
}

void PlaceMetroSignal(TileIndex tile, bool remove)
{
	if (remove) {
		RemoveSignalsAt(tile);
	} else {
		PlaceSignal(tile);
	}
}

void PlaceMetroStation(TileIndex start, TileIndex end, bool remove)
{
	TileArea area(start, end);
	if (remove) {
		/* One command per underground station in the area, keeping the track like surface station removal. */
		std::vector<StationID> seen;
		for (TileIndex tile : area) {
			const MetroCell *cell = GetMetroCell(tile);
			if (cell == nullptr || cell->station == StationID::Invalid()) continue;
			if (std::ranges::find(seen, cell->station) != seen.end()) continue;
			seen.push_back(cell->station);
			Command<Commands::RemoveMetroStation>::Post(STR_ERROR_CAN_T_REMOVE_PART_OF_STATION, CcPlaySound_CONSTRUCTION_RAIL, tile, true);
		}
		if (seen.empty()) Command<Commands::RemoveMetroStation>::Post(STR_ERROR_CAN_T_REMOVE_PART_OF_STATION, area.tile, true);
		return;
	}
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
}

/**
 * Open the rail toolbar with underground construction switched on.
 * @return The toolbar, or nullptr when the local player has no company.
 */
Window *ShowMetroToolbar()
{
	if (!Company::IsValidID(_local_company)) return nullptr;
	Window *w = ShowBuildRailToolbar(_last_built_railtype);
	if (w != nullptr) SetMetroView(true);
	return w;
}
