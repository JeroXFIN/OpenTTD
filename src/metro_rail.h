/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_rail.h Rail locations and sparse underground track. */

#ifndef METRO_RAIL_H
#define METRO_RAIL_H

#include "company_type.h"
#include "direction_type.h"
#include "rail_type.h"
#include "tile_type.h"
#include "track_type.h"

enum class RailLayer : uint8_t {
	Surface,
	Underground,
};

/** A projected map tile and the rail layer at that position. */
struct RailLocation {
	TileIndex tile = INVALID_TILE;
	RailLayer layer = RailLayer::Surface;

	constexpr auto operator<=>(const RailLocation &) const = default;
};

/** Height of level underground rail in world units. */
static constexpr int METRO_RAIL_Z = -static_cast<int>(TILE_HEIGHT);

/** Resolve a single adjacent rail position, including either direction through a portal. */
RailLocation MetroStep(RailLocation location, DiagDirection direction);
bool IsMetroTrainLocation(RailLocation location);
bool HasMetroRail();
bool HasMetroTrack(TileIndex tile);

TrackStatus GetMetroTrackStatus(RailLocation location, DiagDirection side = DiagDirection::Invalid);
TrackBits GetMetroTrackBits(RailLocation location);
RailType GetMetroRailType(RailLocation location);
Owner GetMetroRailOwner(RailLocation location);
int GetMetroRailZ(RailLocation location, int x, int y);
bool MetroRailMaySlope(RailLocation location);

TrackBits GetMetroTrackReservation(TileIndex tile);
void SetMetroTrackReservation(TileIndex tile, TrackBits reservation);

/** Set up the proof-of-concept fixtures without touching the surface map. */
bool AddMetroTrack(TileIndex tile, TrackBits tracks, Owner owner, RailType railtype = RAILTYPE_RAIL);
bool AddMetroPortal(TileIndex surface_tile, DiagDirection towards_metro);
void ResetMetroRail();

#endif /* METRO_RAIL_H */
