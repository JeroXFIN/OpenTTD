/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_gui.cpp Underground view and metro construction toolbar. */

#include "stdafx.h"
#include "metro_gui.h"
#include "metro_road_internal.h"
#include "metro_cmd.h"
#include "metro_rail_internal.h"
#include "clear_map.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "pbs.h"
#include "rail_cmd.h"
#include "road_cmd.h"
#include "gfx_func.h"
#include "rail.h"
#include "rail_map.h"
#include "newgrf_railtype.h"
#include "elrail_func.h"
#include "station_map.h"
#include "water_map.h"
#include "tree_map.h"
#include "road_map.h"
#include "road.h"
#include "slope_func.h"
#include "newgrf_roadtype.h"
#include "road_func.h"
#include "rail_gui.h"
#include "toolbar_gui.h"
#include "tilearea_type.h"
#include "settings_type.h"
#include "sound_func.h"
#include "sprite.h"
#include "station_base.h"
#include "station_func.h"
#include "station_gui.h"
#include "tile_cmd.h"
#include "tilehighlight_func.h"
#include "train.h"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"

#include "table/sprites.h"
#include "table/strings.h"

#include <set>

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
	/* The rail, road and tram toolbars build underground while the view is underground. */
	InvalidateWindowData(WindowClass::BuildToolbar, TransportType::Rail);
	InvalidateWindowData(WindowClass::BuildToolbar, TransportType::Road);
}

/** Sprite for one track piece without ground, as used for junctions and reservation overlays. */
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

/** Offset of one track piece in a NewGRF rail type's ground and overlay sprites. */
static RailTrackOffset GetOverlayTrackOffset(Track track)
{
	switch (track) {
		case Track::X: return RailTrackOffset::X;
		case Track::Y: return RailTrackOffset::Y;
		case Track::Upper: return RailTrackOffset::N;
		case Track::Lower: return RailTrackOffset::S;
		case Track::Left: return RailTrackOffset::W;
		case Track::Right: return RailTrackOffset::E;
		default: NOT_REACHED();
	}
}

/**
 * Draw track on a flat tile as DrawTrackBits does on the surface, so every rail type, monorail and
 * maglev included, looks the same underground as above.
 * @param rti The rail type.
 * @param tracks The track pieces.
 * @param reserved The pieces to highlight as reserved.
 * @param barren Whether the track bed is bare earth rather than grass.
 */
static void DrawMetroTrackPieces(const RailTypeInfo *rti, TrackBits tracks, TrackBits reserved, bool barren)
{
	if (tracks.None()) return;
	if (!_settings_client.gui.show_track_reservation) reserved = {};
	reserved &= tracks;

	if (rti->UsesOverlay()) {
		/* NewGRF rail types: the caller drew the ground, so add the track bed and then the rails. */
		const bool no_combine = rti->flags.Test(RailTypeFlag::NoSpriteCombine);
		SpriteID ground = GetCustomRailSprite(rti, INVALID_TILE, no_combine ? RailSpriteType::GroundComplete : RailSpriteType::Ground);
		SpriteID overlay = GetCustomRailSprite(rti, INVALID_TILE, RailSpriteType::Overlay);
		if (no_combine) {
			DrawGroundSprite(ground + tracks.base() - 1, PAL_NONE);
		} else if (tracks == TRACK_BIT_CROSS) {
			DrawGroundSprite(ground + RailTrackOffset::CrossingXY, PAL_NONE);
		} else if (tracks.Count() == 1 || tracks == TRACK_BIT_HORZ || tracks == TRACK_BIT_VERT) {
			for (Track track : tracks) DrawGroundSprite(ground + GetOverlayTrackOffset(track), PAL_NONE);
		} else {
			static constexpr RailTrackOffset junctions[] = {RailTrackOffset::JunctionSW, RailTrackOffset::JunctionNE, RailTrackOffset::JunctionSE, RailTrackOffset::JunctionNW, RailTrackOffset::JunctionNSEW};
			DrawGroundSprite(ground + junctions[GetJunctionGroundSpriteOffset(tracks)], PAL_NONE);
			for (Track track : tracks) {
				if (!reserved.Test(track)) DrawGroundSprite(overlay + GetOverlayTrackOffset(track), PAL_NONE);
			}
		}
		for (Track track : reserved) DrawGroundSprite(overlay + GetOverlayTrackOffset(track), PALETTE_CRASH);
		return;
	}

	/* Original rail types: one sprite holds the ground and the track, except at junctions. */
	SpriteID image;
	bool junction = false;
	switch (tracks.base()) {
		case TrackBits{Track::Y}.base(): image = rti->base_sprites.track_y; break;
		case TrackBits{Track::X}.base(): image = rti->base_sprites.track_y + 1; break;
		case TrackBits{Track::Upper}.base(): image = rti->base_sprites.track_y + 2; break;
		case TrackBits{Track::Lower}.base(): image = rti->base_sprites.track_y + 3; break;
		case TrackBits{Track::Right}.base(): image = rti->base_sprites.track_y + 4; break;
		case TrackBits{Track::Left}.base(): image = rti->base_sprites.track_y + 5; break;
		case TRACK_BIT_CROSS.base(): image = rti->base_sprites.track_y + 6; break;
		case TRACK_BIT_HORZ.base(): image = rti->base_sprites.track_ns; break;
		case TRACK_BIT_VERT.base(): image = rti->base_sprites.track_ns + 1; break;
		default:
			junction = true;
			image = rti->base_sprites.ground + GetJunctionGroundSpriteOffset(tracks);
			break;
	}
	DrawGroundSprite(image, barren ? PALETTE_TO_BARE_LAND : PAL_NONE);
	if (junction) {
		for (Track track : tracks) DrawGroundSprite(GetSingleTrackSprite(rti, track), PAL_NONE);
	}
	for (Track track : reserved) DrawGroundSprite(GetSingleTrackSprite(rti, track), PALETTE_CRASH);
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

/** Draw one underground signal like DrawSingleSignal does on the surface. The sprite faces traffic moving along the trackdir. */
static void DrawMetroSignal(const TileInfo *ti, const RailTypeInfo *rti, Trackdir trackdir, SignalType type, SignalVariant variant, bool green)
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
	SignalState condition = green ? SignalState::Green : SignalState::Red;
	SpriteID sprite = GetCustomSignalSprite(rti, INVALID_TILE, type, variant, condition);
	if (sprite != 0) {
		sprite += drawing.image;
	} else {
		/* Normal electric signals are stored in a different sprite block than all other signals. */
		sprite = (type == SignalType::Block && variant == SignalVariant::Electric) ? SPR_ORIGINAL_SIGNALS_BASE : SPR_SIGNALS_BASE - 16;
		sprite += to_underlying(type) * 16 + to_underlying(variant) * 64 + drawing.image * 2 + to_underlying(condition) + (type >= SignalType::Path ? 64 : 0);
	}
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

/** The road and tram types of a cell, as type infos, or nullptr where there is none. */
static std::pair<const RoadTypeInfo *, const RoadTypeInfo *> GetMetroRoadTypeInfos(const MetroRoadCell &cell)
{
	RoadType road = cell.GetType(RoadTramType::Road);
	RoadType tram = cell.GetType(RoadTramType::Tram);
	return {road == INVALID_ROADTYPE ? nullptr : GetRoadTypeInfo(road), tram == INVALID_ROADTYPE ? nullptr : GetRoadTypeInfo(tram)};
}

/** Draw the overhead wires of the road and tram types of an underground cell that have them. */
static void DrawMetroRoadCatenary(const TileInfo *ti, const MetroRoadCell &cell)
{
	for (RoadTramType rtt : METRO_ROAD_TRAM_TYPES) {
		RoadType type = cell.GetType(rtt);
		if (type != INVALID_ROADTYPE && HasRoadCatenaryDrawn(type)) DrawRoadTypeCatenaryPieces(ti, type, cell.GetBits(rtt), cell.owner);
	}
}

/** Draw an underground road or tram cell: its road on the tunnel bed, or a drive-through stop. */
static void DrawMetroRoadCell(TileInfo *ti, const MetroRoadCell &cell)
{
	/* Road sprites are resolved without a map tile: nothing on the surface tile describes this road. */
	TileInfo road_ti = *ti;
	road_ti.tile = INVALID_TILE;
	road_ti.tileh = SLOPE_FLAT;
	auto [road_rti, tram_rti] = GetMetroRoadTypeInfos(cell);

	if (cell.station != StationID::Invalid()) {
		const Axis axis = cell.AllBits() == ROAD_Y ? Axis::Y : Axis::X;
		const DrawTileSprites *layout = GetStationTileLayout(cell.stop_type == RoadStopType::Bus ? StationType::Bus : StationType::Truck,
				GFX_TRUCK_BUS_DRIVETHROUGH_OFFSET + to_underlying(axis));
		DrawGroundSprite(layout->ground.sprite, PAL_NONE);
		const uint offset = axis == Axis::X ? 1 : 0;
		DrawRoadOverlays(&road_ti, PAL_NONE, road_rti, tram_rti, offset, offset);
		DrawMetroRoadCatenary(&road_ti, cell);
		DrawRailTileSeq(ti, layout, TransparencyOption::Buildings, 0, 0, GetCompanyPalette(cell.owner));
		return;
	}

	DrawRoadGroundSprites(&road_ti, cell.GetBits(RoadTramType::Road), cell.GetBits(RoadTramType::Tram), road_rti, tram_rti, Roadside::Barren, false);
	DrawMetroRoadCatenary(&road_ti, cell);
	if (cell.downhill != DiagDirection::Invalid) DrawMetroPortalOutline();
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
		if (const MetroRoadCell *road = GetMetroRoadCell(tile); road != nullptr) {
			DrawMetroRoadCell(ti, *road);
			return;
		}
		if (IsMetroRoadPortal(tile)) {
			/* The surface road that leads into a portal, marked so portals are easy to find. */
			DrawGroundSprite(GetMetroViewGround(tile), PAL_NONE);
			DrawMetroViewSurfaceGuides(tile);
			DrawMetroPortalOutline();
			return;
		}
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

	const RailTypeInfo *rti = GetRailTypeInfo(portal != nullptr ? GetRailType(tile) : cell->railtype);
	if (portal != nullptr) {
		/* The surface rail that leads into a portal, marked so portals are easy to find. */
		DrawGroundSprite(GetMetroViewGround(tile), PAL_NONE);
		DrawMetroTrackPieces(rti, TrackBits{DiagDirToDiagTrack(portal->towards_metro)}, GetReservedTrackbits(tile), false);
		DrawMetroPortalOutline();
		return;
	}

	/* The tunnel bed of the metro line. */
	DrawGroundSprite(SPR_FLAT_BARE_LAND, PAL_NONE);
	DrawMetroTrackPieces(rti, cell->tracks, cell->reservation, true);
	if (HasRailCatenaryDrawn(cell->railtype) && cell->station == StationID::Invalid()) DrawMetroCatenary(ti, cell->railtype, cell->tracks);

	/* The ramp of a portal climbs to the surface here; nothing else can be built on it. */
	if (cell->downhill != DiagDirection::Invalid) DrawMetroPortalOutline();

	if (cell->station != StationID::Invalid()) {
		Axis axis = cell->tracks.Test(Track::X) ? Axis::X : Axis::Y;
		const DrawTileSprites *layout = GetStationTileLayout(StationType::Rail, axis == Axis::X ? 0 : 1);
		DrawRailTileSeq(ti, layout, TransparencyOption::Buildings, rti->GetRailtypeSpriteOffset(), 0, GetCompanyPalette(cell->owner));
	}

	for (Trackdir trackdir : cell->signals) {
		Track track = TrackdirToTrack(trackdir);
		DrawMetroSignal(ti, rti, trackdir, cell->GetSignalType(track), cell->GetSignalVariant(track), cell->green.Test(trackdir));
	}
}

/** Draw the descending cutting of a portal ramp on the surface. */
/** Draw the entrance of an underground road portal on the hillside, like a road tunnel entrance. */
static void DrawMetroRoadSurfaceTile(const TileInfo *ti, const MetroRoadCell &cell, const DiagDirectionIndexArray<SpriteBounds> &roof_bounds,
		const DiagDirectionIndexArray<SpriteBounds> &rear_sep, const DiagDirectionIndexArray<SpriteBounds> &front_sep)
{
	static constexpr DiagDirectionIndexArray<SpriteBounds> catenary_bounds{{{
		{{0, 1, BB_Z_SEPARATOR}, {TILE_SIZE, TILE_SIZE - 1, 1}, {0, -1, -BB_Z_SEPARATOR}}, // NE
		{{1, 0, BB_Z_SEPARATOR}, {TILE_SIZE - 1, TILE_SIZE, 1}, {-1, 0, -BB_Z_SEPARATOR}}, // SE
		{{0, 1, BB_Z_SEPARATOR}, {TILE_SIZE, TILE_SIZE - 1, 1}, {0, -1, -BB_Z_SEPARATOR}}, // SW
		{{1, 0, BB_Z_SEPARATOR}, {TILE_SIZE - 1, TILE_SIZE, 1}, {-1, 0, -BB_Z_SEPARATOR}}, // NW
	}}};

	const DiagDirection direction = cell.downhill;
	SpriteID image = SPR_TUNNEL_ENTRY_REAR_ROAD;
	if (IsTileType(ti->tile, TileType::Clear) && (IsSnowTile(ti->tile) || IsClearGround(ti->tile, ClearGround::Desert))) image += 32;
	image += to_underlying(direction) * 2;
	DrawGroundSprite(image, PAL_NONE);

	TileInfo road_ti = *ti;
	road_ti.tile = INVALID_TILE;
	auto [road_rti, tram_rti] = GetMetroRoadTypeInfos(cell);
	const uint sprite_offset = DiagDirToAxis(direction) == Axis::X ? 1 : 0;
	DrawRoadOverlays(&road_ti, PAL_NONE, road_rti, tram_rti, sprite_offset, sprite_offset);

	/* Wires into the mouth, combined with the roof as for a road tunnel. */
	SpriteID catenary = 0;
	for (RoadTramType rtt : METRO_ROAD_TRAM_TYPES) {
		RoadType type = cell.GetType(rtt);
		if (catenary == 0 && type != INVALID_ROADTYPE && HasRoadCatenaryDrawn(type)) {
			catenary = GetCustomRoadSprite(GetRoadTypeInfo(type), INVALID_TILE, RoadSpriteType::CatenaryFront);
			catenary = catenary == 0 ? SPR_TRAMWAY_TUNNEL_WIRES : catenary + NUM_SLOPES;
		}
	}
	if (catenary != 0) {
		StartSpriteCombine();
		AddSortableSpriteToDraw(catenary + to_underlying(direction), PAL_NONE, *ti, catenary_bounds[direction], IsTransparencySet(TransparencyOption::Catenary));
		AddSortableSpriteToDraw(image + 1, PAL_NONE, *ti, roof_bounds[direction], false);
		EndSpriteCombine();
	} else {
		AddSortableSpriteToDraw(image + 1, PAL_NONE, *ti, roof_bounds[direction], false);
	}
	AddSortableSpriteToDraw(SPR_EMPTY_BOUNDING_BOX, PAL_NONE, *ti, rear_sep[direction]);
	AddSortableSpriteToDraw(SPR_EMPTY_BOUNDING_BOX, PAL_NONE, *ti, front_sep[direction]);
}

void DrawMetroSurfaceTile(const TileInfo *ti)
{
	const MetroCell *cell = GetMetroCell(ti->tile);
	const MetroRoadCell *road_cell = cell == nullptr ? GetMetroRoadCell(ti->tile) : nullptr;
	if (road_cell != nullptr && road_cell->surface_portal == INVALID_TILE) return;
	if (road_cell == nullptr && (cell == nullptr || cell->downhill == DiagDirection::Invalid)) return;

	/* Trains leave the surface at the uphill edge of the first ramp cell, so that cell is drawn as an
	 * ordinary rail tunnel entrance leading the way the ramp descends. */
	if (cell != nullptr && cell->surface_portal == INVALID_TILE) return;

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

	if (road_cell != nullptr) {
		DrawMetroRoadSurfaceTile(ti, *road_cell, roof_bounds, rear_sep, front_sep);
		return;
	}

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
	if (HasRailCatenaryDrawn(cell->railtype)) {
		/* Wire into the mouth, combined with the roof as for a rail tunnel. */
		StartSpriteCombine();
		AddSortableSpriteToDraw(image + 1, PAL_NONE, *ti, roof_bounds[direction], false);
		DrawMetroPortalCatenary(ti, cell->railtype, direction);
		EndSpriteCombine();
	} else {
		AddSortableSpriteToDraw(image + 1, PAL_NONE, *ti, roof_bounds[direction], false);
	}
	AddSortableSpriteToDraw(SPR_EMPTY_BOUNDING_BOX, PAL_NONE, *ti, rear_sep[direction]);
	AddSortableSpriteToDraw(SPR_EMPTY_BOUNDING_BOX, PAL_NONE, *ti, front_sep[direction]);
}

extern const DiagDirectionIndexArray<uint8_t> _tunnel_visibility_frame;

bool IsVehicleHiddenInCurrentView(const Vehicle *v)
{
	if (!HasMetroRail() && !HasMetroRoad()) return false;
	if (v->type != VehicleType::Train && v->type != VehicleType::Road) return _metro_view;

	const bool underground = IsVehicleUnderground(v);
	if (_metro_view) return !underground;
	if (!underground) return false;

	/* On the surface, show the part of a vehicle that is still in the mouth of the tunnel entrance,
	 * using the same point as an ordinary tunnel for where a vehicle vanishes into the hill. */
	DiagDirection dir;
	if (v->type == VehicleType::Train) {
		const MetroCell *cell = GetMetroCell(v->tile);
		if (cell == nullptr || cell->surface_portal == INVALID_TILE) return true;
		dir = cell->downhill;
	} else {
		const MetroRoadCell *cell = GetMetroRoadCell(v->tile);
		if (cell == nullptr || cell->surface_portal == INVALID_TILE) return true;
		dir = cell->downhill;
	}
	const uint pos = (DiagDirToAxis(dir) == Axis::X ? v->x_pos : v->y_pos) & TILE_UNIT_MASK;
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

/**
 * The straight platform of one station that runs through a tile.
 * @param tile A platform tile.
 * @return The platform's tiles.
 */
static TileArea GetMetroPlatformRun(TileIndex tile)
{
	TileArea run(tile, 1, 1);
	const MetroCell *cell = GetMetroCell(tile);
	if (cell == nullptr || cell->station == StationID::Invalid()) return run;
	const DiagDirection end = TrackdirToExitdir(TrackToTrackdir(FindFirstTrack(cell->tracks)));
	for (DiagDirection dir : {end, ReverseDiagDir(end)}) {
		for (TileIndex next = AddTileIndexDiffCWrap(tile, TileIndexDiffCByDiagDir(dir)); next != INVALID_TILE; next = AddTileIndexDiffCWrap(next, TileIndexDiffCByDiagDir(dir))) {
			const MetroCell *other = GetMetroCell(next);
			if (other == nullptr || other->station != cell->station || other->tracks != cell->tracks) break;
			run.Add(next);
		}
	}
	return run;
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
		/* Demolishing a platform tile takes the whole platform and its track, as on the surface. */
		const TileArea run = GetMetroPlatformRun(tile);
		Command<Commands::RemoveMetroStation>::Post(STR_ERROR_CAN_T_REMOVE_PART_OF_STATION, CcPlaySound_CONSTRUCTION_RAIL, TileAddXY(run.tile, run.w - 1, run.h - 1), run.tile, false);
		return;
	}
	if (cell->signals.Any()) {
		for (Track signal_track : TrackdirBitsToTrackBits(cell->signals)) {
			Command<Commands::RemoveMetroSignal>::Post(STR_ERROR_CAN_T_REMOVE_SIGNALS_FROM, CcPlaySound_CONSTRUCTION_RAIL, tile, signal_track);
		}
		return;
	}
	if (!cell->tracks.Test(track)) track = FindFirstTrack(cell->tracks);
	Command<Commands::RemoveMetroTrack>::Post(STR_ERROR_CAN_T_REMOVE_RAILROAD_TRACK, CcPlaySound_CONSTRUCTION_RAIL, tile, track);
}

void PlaceMetroTrack(TileIndex start, TileIndex end, RailType railtype, Track track, bool remove)
{
	if (remove) {
		Command<Commands::RemoveMetroTrackLong>::Post(STR_ERROR_CAN_T_REMOVE_RAILROAD_TRACK, CcPlaySound_CONSTRUCTION_RAIL, end, start, track);
	} else {
		Command<Commands::BuildMetroTrackLong>::Post(STR_ERROR_CAN_T_BUILD_RAILROAD_TRACK, CcPlaySound_CONSTRUCTION_RAIL, end, start, railtype, track);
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

void PlaceMetroConvertRail(TileIndex start, TileIndex end, RailType railtype, bool diagonal)
{
	Command<Commands::ConvertMetroRail>::Post(STR_ERROR_CAN_T_CONVERT_RAIL, CcPlaySound_CONSTRUCTION_RAIL, end, start, railtype, diagonal);
}

void PlaceMetroStation(TileIndex start, TileIndex end, RailType railtype, bool remove)
{
	TileArea area(start, end);
	if (remove) {
		/* Remove the platform tiles in the area, keeping the track like surface station removal. */
		Command<Commands::RemoveMetroStation>::Post(STR_ERROR_CAN_T_REMOVE_PART_OF_STATION, CcPlaySound_CONSTRUCTION_RAIL, end, start, true);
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
	const uint8_t length = static_cast<uint8_t>(std::min<uint>(std::max<uint>(area.w, area.h), UINT8_MAX));
	const TileIndex tile = area.tile;
	const bool adjacent = IsCtrlPressed();

	/* Like a surface station: join what is next to it, or with Ctrl pick the station to join or build a separate one. */
	auto proc = [=](bool test, StationID to_join) -> bool {
		if (test) {
			return Command<Commands::BuildMetroStation>::Do(CommandFlagsToDCFlags(GetCommandFlags<Commands::BuildMetroStation>()), tile, railtype, axis, length, StationID::Invalid(), adjacent).Succeeded();
		}
		return Command<Commands::BuildMetroStation>::Post(STR_ERROR_CAN_T_BUILD_RAILROAD_STATION, CcPlaySound_CONSTRUCTION_RAIL, tile, railtype, axis, length, to_join, adjacent);
	};
	ShowSelectStationIfNeeded(TileArea(tile, axis == Axis::X ? length : 1, axis == Axis::Y ? length : 1), proc);
}

/**
 * Open the rail toolbar with underground construction switched on.
 * @return The toolbar, or nullptr when the local player has no company.
 */
/* Underground construction with the road and tram toolbars; again every click posts self-contained commands. */

void PlaceMetroRoad(TileIndex start, TileIndex end, RoadType roadtype, Axis axis, bool start_half, bool end_half, bool remove)
{
	const RoadTypeInfo *rti = GetRoadTypeInfo(roadtype);
	if (!IsValidAxis(axis)) axis = TileX(start) == TileX(end) && TileY(start) != TileY(end) ? Axis::Y : Axis::X;
	if (remove) {
		Command<Commands::RemoveMetroRoadLong>::Post(rti->strings.err_remove_road, CcPlaySound_CONSTRUCTION_OTHER, end, start, roadtype, axis, start_half, end_half);
	} else {
		Command<Commands::BuildMetroRoadLong>::Post(rti->strings.err_build_road, CcPlaySound_CONSTRUCTION_OTHER, end, start, roadtype, axis, start_half, end_half);
	}
}

/**
 * Remove the underground road in an area: each portal and stop once, then the road in one command per row and column,
 * so a large drag does not flood a multiplayer server with commands.
 */
void PlaceMetroRoadDemolish(TileIndex start, TileIndex end)
{
	const TileArea area(start, end);
	std::set<TileIndex> portals;
	bool stops = false;
	std::array<RoadType, 2> types{INVALID_ROADTYPE, INVALID_ROADTYPE};
	for (TileIndex tile : area) {
		if (IsMetroRoadPortal(tile)) portals.insert(tile);
		const MetroRoadCell *cell = GetMetroRoadCell(tile);
		if (cell == nullptr) continue;
		if (cell->surface_portal != INVALID_TILE) portals.insert(cell->surface_portal);
		if (cell->station != StationID::Invalid() && !stops) {
			/* One command takes every stop tile in the area. */
			stops = true;
			Command<Commands::RemoveMetroRoadStop>::Post(STR_ERROR_CAN_T_REMOVE_PART_OF_STATION, CcPlaySound_CONSTRUCTION_OTHER, end, start);
		}
		for (RoadTramType rtt : METRO_ROAD_TRAM_TYPES) {
			if (cell->GetType(rtt) != INVALID_ROADTYPE) types[to_underlying(rtt)] = cell->GetType(rtt);
		}
	}
	for (TileIndex portal : portals) {
		Command<Commands::RemoveMetroRoadPortal>::Post(STR_ERROR_CAN_T_REMOVE_ROAD_FROM, CcPlaySound_CONSTRUCTION_OTHER, portal);
	}

	const uint x0 = TileX(area.tile), y0 = TileY(area.tile);
	for (RoadType type : types) {
		if (type == INVALID_ROADTYPE) continue;
		const StringID error = GetRoadTypeInfo(type)->strings.err_remove_road;
		auto remove_line = [&](TileIndex from, TileIndex to, Axis axis) {
			/* Only send a command for a line that has pieces along it. */
			for (TileIndex tile : TileArea(from, to)) {
				const MetroRoadCell *cell = GetMetroRoadCell(tile);
				if (cell == nullptr || cell->downhill != DiagDirection::Invalid || cell->station != StationID::Invalid()) continue;
				if (cell->GetBits(GetRoadTramType(type)).Any(AxisToRoadBits(axis))) {
					Command<Commands::RemoveMetroRoadLong>::Post(error, CcPlaySound_CONSTRUCTION_OTHER, to, from, type, axis, false, true);
					return;
				}
			}
		};
		for (uint y = y0; y < y0 + area.h; y++) remove_line(TileXY(x0, y), TileXY(x0 + area.w - 1, y), Axis::X);
		for (uint x = x0; x < x0 + area.w; x++) remove_line(TileXY(x, y0), TileXY(x, y0 + area.h - 1), Axis::Y);
	}
}

void PlaceMetroRoadPortal(TileIndex tile, RoadType roadtype, bool remove)
{
	if (remove) {
		const MetroRoadCell *cell = GetMetroRoadCell(tile);
		if (cell != nullptr && cell->downhill != DiagDirection::Invalid) {
			/* Any cell of a ramp finds its portal by walking up the grade. */
			TileIndex head = tile;
			while (GetMetroRoadCell(head) != nullptr && GetMetroRoadCell(head)->surface_portal == INVALID_TILE) {
				head = AddTileIndexDiffCWrap(head, TileIndexDiffCByDiagDir(ReverseDiagDir(cell->downhill)));
			}
			if (GetMetroRoadCell(head) != nullptr) tile = GetMetroRoadCell(head)->surface_portal;
		}
		Command<Commands::RemoveMetroRoadPortal>::Post(STR_ERROR_CAN_T_REMOVE_ROAD_FROM, CcPlaySound_CONSTRUCTION_OTHER, tile);
		return;
	}
	if (!IsNormalRoadTile(tile)) {
		Command<Commands::BuildMetroRoadPortal>::Post(STR_ERROR_CAN_T_BUILD_TUNNEL_HERE, tile, DiagDirection::NE);
		return;
	}
	/* A half piece left by a drag up to the hillside counts too: the portal completes it. */
	RoadBits bits = GetAllRoadBits(tile);
	Axis axis = (bits & ROAD_Y).Any() && (bits & ROAD_X).None() ? Axis::Y : Axis::X;
	(void)roadtype;
	DiagDirection first = axis == Axis::X ? DiagDirection::SW : DiagDirection::SE;
	DiagDirection chosen = first;
	if (Command<Commands::BuildMetroRoadPortal>::Do({}, tile, first).Failed() && Command<Commands::BuildMetroRoadPortal>::Do({}, tile, ReverseDiagDir(first)).Succeeded()) {
		chosen = ReverseDiagDir(first);
	}
	Command<Commands::BuildMetroRoadPortal>::Post(STR_ERROR_CAN_T_BUILD_TUNNEL_HERE, CcPlaySound_CONSTRUCTION_OTHER, tile, chosen);
}

void PlaceMetroRoadStop(TileIndex start, TileIndex end, RoadType roadtype, RoadStopType stop_type, bool remove)
{
	const RoadTypeInfo *rti = GetRoadTypeInfo(roadtype);
	if (remove) {
		Command<Commands::RemoveMetroRoadStop>::Post(rti->strings.err_remove_station[stop_type], CcPlaySound_CONSTRUCTION_OTHER, end, start);
		return;
	}
	TileArea area(start, end);
	Axis axis = area.w >= area.h ? Axis::X : Axis::Y;
	if (area.w == 1 && area.h == 1) {
		/* A single tile takes the direction of the road already there. */
		const MetroRoadCell *cell = GetMetroRoadCell(area.tile);
		if (cell != nullptr && cell->AllBits() == ROAD_Y) axis = Axis::Y;
	}
	const uint8_t length = static_cast<uint8_t>(std::min<uint>(axis == Axis::X ? area.w : area.h, UINT8_MAX));
	const TileIndex tile = area.tile;
	const bool adjacent = IsCtrlPressed();
	const StringID error = rti->strings.err_build_station[stop_type];

	/* Like a surface stop: join what is next to it, or with Ctrl pick the station to join or build a separate one. */
	auto proc = [=](bool test, StationID to_join) -> bool {
		if (test) {
			return Command<Commands::BuildMetroRoadStop>::Do(CommandFlagsToDCFlags(GetCommandFlags<Commands::BuildMetroRoadStop>()), tile, roadtype, stop_type, axis, length, StationID::Invalid(), adjacent).Succeeded();
		}
		return Command<Commands::BuildMetroRoadStop>::Post(error, CcPlaySound_CONSTRUCTION_OTHER, tile, roadtype, stop_type, axis, length, to_join, adjacent);
	};
	ShowSelectStationIfNeeded(TileArea(tile, axis == Axis::X ? length : 1, axis == Axis::Y ? length : 1), proc);
}

void PlaceMetroConvertRoad(TileIndex start, TileIndex end, RoadType roadtype, bool diagonal)
{
	Command<Commands::ConvertMetroRoad>::Post(GetRoadTypeInfo(roadtype)->strings.err_convert_road, CcPlaySound_CONSTRUCTION_OTHER, end, start, roadtype, diagonal);
}

Window *ShowMetroToolbar()
{
	if (!Company::IsValidID(_local_company)) return nullptr;
	Window *w = ShowBuildRailToolbar(_last_built_railtype);
	if (w != nullptr) SetMetroView(true);
	return w;
}
