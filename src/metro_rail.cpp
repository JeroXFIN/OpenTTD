/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_rail.cpp Storage and physical adjacency for the underground rail layer. */

#include "stdafx.h"
#include "metro_rail.h"
#include "bridge_map.h"
#include "landscape.h"
#include "pathfinder/yapf/yapf_cache.h"
#include "rail_map.h"
#include "tile_cmd.h"
#include "tunnel_map.h"

#include "safeguards.h"

namespace {

struct MetroCell {
	TrackBits tracks;
	Owner owner;
	RailType railtype;
	TrackBits reservation;
	DiagDirection downhill = DiagDirection::Invalid;
	int high_z = METRO_RAIL_Z;
	TileIndex surface_portal = INVALID_TILE; ///< Only set on the first underground ramp cell.
};

struct MetroPortal {
	TileIndex surface;
	TileIndex underground;
	DiagDirection towards_metro;
};

std::map<TileIndex, MetroCell> _metro_cells;
std::map<TileIndex, MetroPortal> _metro_portals;

MetroCell *FindMetroCell(TileIndex tile)
{
	auto it = _metro_cells.find(tile);
	return it == _metro_cells.end() ? nullptr : &it->second;
}

const MetroPortal *FindMetroPortal(RailLocation location)
{
	TileIndex surface = location.tile;
	if (location.layer == RailLayer::Underground) {
		const MetroCell *cell = FindMetroCell(location.tile);
		if (cell == nullptr || cell->surface_portal == INVALID_TILE) return nullptr;
		surface = cell->surface_portal;
	}

	auto it = _metro_portals.find(surface);
	return it == _metro_portals.end() ? nullptr : &it->second;
}

bool IsMetroCoordinate(TileIndex tile)
{
	return IsValidTile(tile) && TileX(tile) > 0 && TileY(tile) > 0;
}

bool IsDryMetroCoordinate(TileIndex tile)
{
	return IsMetroCoordinate(tile) && !IsWaterTile(tile) && !HasTileWaterGround(tile);
}

} // namespace

RailLocation MetroStep(RailLocation location, DiagDirection direction)
{
	if (!IsValidTile(location.tile) || !IsValidDiagDirection(direction)) return {};
	TileIndex next = AddTileIndexDiffCWrap(location.tile, TileIndexDiffCByDiagDir(direction));
	if (!IsValidTile(next)) return {};

	if (const MetroPortal *portal = FindMetroPortal(location); portal != nullptr) {
		if (location.layer == RailLayer::Surface && direction == portal->towards_metro) return {portal->underground, RailLayer::Underground};
		if (location.layer == RailLayer::Underground && direction == ReverseDiagDir(portal->towards_metro)) return {portal->surface, RailLayer::Surface};
	}

	/* The edge at the other end of a portal is reserved for its reciprocal link. */
	RailLocation target{next, location.layer};
	if (const MetroPortal *portal = FindMetroPortal(target); portal != nullptr) {
		DiagDirection portal_exit = target.layer == RailLayer::Surface ? portal->towards_metro : ReverseDiagDir(portal->towards_metro);
		if (direction == ReverseDiagDir(portal_exit)) return {};
	}
	return target;
}

bool IsMetroTrainLocation(RailLocation location)
{
	return location.layer == RailLayer::Underground || _metro_portals.contains(location.tile);
}

bool HasMetroRail()
{
	return !_metro_cells.empty();
}

bool HasMetroTrack(TileIndex tile)
{
	return _metro_cells.contains(tile);
}

TrackStatus GetMetroTrackStatus(RailLocation location, DiagDirection side)
{
	if (location.layer == RailLayer::Underground) {
		const MetroCell *cell = FindMetroCell(location.tile);
		return cell == nullptr ? TrackStatus{} : TrackStatus{TrackBitsToTrackdirBits(cell->tracks), {}};
	}
	if (!IsValidTile(location.tile)) return {};
	return GetTileTrackStatus(location.tile, TransportType::Rail, RoadTramType::Invalid, side);
}

TrackBits GetMetroTrackBits(RailLocation location)
{
	if (location.layer == RailLayer::Underground) {
		const MetroCell *cell = FindMetroCell(location.tile);
		return cell == nullptr ? TrackBits{} : cell->tracks;
	}
	return TrackdirBitsToTrackBits(GetMetroTrackStatus(location).trackdirs);
}

RailType GetMetroRailType(RailLocation location)
{
	if (location.layer == RailLayer::Underground) {
		const MetroCell *cell = FindMetroCell(location.tile);
		return cell == nullptr ? INVALID_RAILTYPE : cell->railtype;
	}
	return IsValidTile(location.tile) ? GetTileRailType(location.tile) : INVALID_RAILTYPE;
}

Owner GetMetroRailOwner(RailLocation location)
{
	if (location.layer == RailLayer::Underground) {
		const MetroCell *cell = FindMetroCell(location.tile);
		return cell == nullptr ? INVALID_OWNER : cell->owner;
	}
	return GetMetroRailType(location) != INVALID_RAILTYPE ? GetTileOwner(location.tile) : INVALID_OWNER;
}

int GetMetroRailZ(RailLocation location, int x, int y)
{
	if (location.layer == RailLayer::Surface) return GetSlopePixelZ(x, y, true);

	const MetroCell *cell = FindMetroCell(location.tile);
	if (cell == nullptr || cell->downhill == DiagDirection::Invalid) return METRO_RAIL_Z;

	/* Use a full tile length so the grade meets the adjoining cell's height exactly. */
	int progress = DiagDirToAxis(cell->downhill) == Axis::X
		? x - static_cast<int>(TileX(location.tile) * TILE_SIZE)
		: y - static_cast<int>(TileY(location.tile) * TILE_SIZE);
	if (cell->downhill == DiagDirection::NE || cell->downhill == DiagDirection::NW) progress = TILE_SIZE - progress;
	return cell->high_z - Clamp(progress, 0, static_cast<int>(TILE_SIZE)) * static_cast<int>(TILE_HEIGHT) / static_cast<int>(TILE_SIZE);
}

bool MetroRailMaySlope(RailLocation location)
{
	if (location.layer == RailLayer::Surface) return false;
	const MetroCell *cell = FindMetroCell(location.tile);
	return cell != nullptr && cell->downhill != DiagDirection::Invalid;
}

TrackBits GetMetroTrackReservation(TileIndex tile)
{
	const MetroCell *cell = FindMetroCell(tile);
	return cell == nullptr ? TrackBits{} : cell->reservation;
}

void SetMetroTrackReservation(TileIndex tile, TrackBits reservation)
{
	MetroCell *cell = FindMetroCell(tile);
	assert(cell != nullptr && !TracksOverlap(reservation) && (reservation & cell->tracks) == reservation);
	cell->reservation = reservation;
}

bool AddMetroTrack(TileIndex tile, TrackBits tracks, Owner owner, RailType railtype)
{
	if (!IsDryMetroCoordinate(tile) || tracks.None() || (tracks & TRACK_BIT_ALL) != tracks || owner >= Owner::End() || railtype != RAILTYPE_RAIL) return false;

	if (MetroCell *cell = FindMetroCell(tile); cell != nullptr) {
		if (cell->downhill != DiagDirection::Invalid || cell->owner != owner || cell->railtype != railtype || (cell->tracks & tracks) == tracks) return false;
		cell->tracks |= tracks;
	} else {
		_metro_cells.emplace(tile, MetroCell{tracks, owner, railtype, {}});
	}
	YapfNotifyTrackLayoutChange(tile, Track::Invalid);
	return true;
}

bool AddMetroPortal(TileIndex surface_tile, DiagDirection towards_metro)
{
	if (!IsMetroCoordinate(surface_tile) || !IsValidDiagDirection(towards_metro) || _metro_portals.contains(surface_tile)) return false;
	if (!IsPlainRailTile(surface_tile) || IsBridgeAbove(surface_tile) || HasTileWaterGround(surface_tile)) return false;
	TrackBits tracks = DiagDirToDiagTrack(towards_metro);
	if (GetTrackBits(surface_tile) != tracks || GetRailType(surface_tile) != RAILTYPE_RAIL) return false;

	int surface_height;
	if (!IsTileFlat(surface_tile, &surface_height) || surface_height > 1) return false;
	Owner owner = GetTileOwner(surface_tile);
	if (owner >= Owner::End()) return false;

	const size_t ramp_length = surface_height + 1;
	std::array<TileIndex, 2> ramp_tiles;
	TileIndex tile = surface_tile;
	for (TileIndex &ramp_tile : std::span{ramp_tiles}.first(ramp_length)) {
		tile = AddTileIndexDiffCWrap(tile, TileIndexDiffCByDiagDir(towards_metro));
		if (!IsDryMetroCoordinate(tile) || IsBridgeAbove(tile) || IsTunnelTile(tile)) return false;
		if (const MetroCell *cell = FindMetroCell(tile); cell != nullptr) {
			if (cell->tracks != tracks || cell->owner != owner || cell->railtype != RAILTYPE_RAIL || cell->downhill != DiagDirection::Invalid || cell->reservation.Any()) return false;
		}
		ramp_tile = tile;
	}

	/* Commit both halves only after validating the entire grade. */
	int z = surface_height * static_cast<int>(TILE_HEIGHT);
	for (TileIndex ramp_tile : std::span{ramp_tiles}.first(ramp_length)) {
		MetroCell &cell = _metro_cells.try_emplace(ramp_tile, MetroCell{tracks, owner, RAILTYPE_RAIL, {}}).first->second;
		cell.downhill = towards_metro;
		cell.high_z = z;
		z -= TILE_HEIGHT;
	}
	_metro_cells.at(ramp_tiles.front()).surface_portal = surface_tile;
	_metro_portals.emplace(surface_tile, MetroPortal{surface_tile, ramp_tiles.front(), towards_metro});
	YapfNotifyTrackLayoutChange(surface_tile, DiagDirToDiagTrack(towards_metro));
	return true;
}

void ResetMetroRail()
{
	if (!HasMetroRail()) return;
	_metro_portals.clear();
	_metro_cells.clear();
	YapfNotifyTrackLayoutChange(INVALID_TILE, Track::Invalid);
}
