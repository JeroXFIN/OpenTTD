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
#include "station_type.h"
#include "signal_type.h"

class CommandCost;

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

struct LayeredRailTrack {
	RailLocation location;
	Trackdir direction;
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
bool HasRailSignal(RailLocation location, Trackdir direction);
bool HasRailPathSignal(RailLocation location, Trackdir direction);
bool IsRailOnewaySignalBlocking(RailLocation location, Trackdir direction);
bool IsRailSignalGreen(RailLocation location, Trackdir direction);
void SetRailPathSignalGreen(RailLocation location, Trackdir direction, bool green);
SignalType GetRailSignalType(RailLocation location, Track track);
void SetRailSignalGreen(RailLocation location, Trackdir direction, bool green);

StationID GetRailStationAt(RailLocation location);
std::array<StationID, 2> GetMetroStationsAt(TileIndex tile);
uint GetRailPlatformLength(RailLocation location, DiagDirection direction = DiagDirection::Invalid);

CommandCost CheckMetroPlatformTile(TileIndex tile, RailType railtype, Track track);
void SetMetroPlatformTile(TileIndex tile, StationID station);

TrackBits GetMetroTrackReservation(TileIndex tile);
void SetMetroTrackReservation(TileIndex tile, TrackBits reservation);

/** Whether the surface tile is part of a protected portal footprint. */
/** Whether the tile is a portal head or the hillside entrance, whose surface the portal owns. */
bool IsMetroPortalFootprint(TileIndex tile);
/** Whether the tile is a portal head or any cell of its ramp, where no other metro rail may go. */
bool IsMetroRampOrPortal(TileIndex tile);
/** Whether lowering the ground of the tile to the given height would uncover a portal ramp. */
bool IsMetroRampExposedAt(TileIndex tile, int min_height);
size_t CountMetroTrackCells();
void ChangeMetroOwner(Owner old_owner, Owner new_owner);
void CountCompanyMetroInfrastructure();
void ResetMetroRail();

#endif /* METRO_RAIL_H */
