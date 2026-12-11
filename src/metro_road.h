/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_road.h Underground roads and tramways, the road counterpart of the metro rail layer. */

#ifndef METRO_ROAD_H
#define METRO_ROAD_H

#include "metro_rail.h"
#include "road_type.h"
#include "station_type.h"
#include "vehicle_type.h"

/*
 * Underground roads use the same layer as the metro: a location is a tile on the surface or
 * underground (RailLayer), and portals link a surface road tile to a ramp that descends to the
 * underground layer under a hill.
 */

bool HasMetroRoad();
bool HasMetroRoadCell(TileIndex tile);
RailLocation MetroRoadStep(RailLocation location, DiagDirection direction);
/**
 * Whether a vehicle part is on the underground layer, as a train or as a road vehicle.
 * @param v The vehicle part.
 * @return True when it is underground.
 */
bool IsVehicleUnderground(const Vehicle *v);

RoadBits GetMetroRoadBits(RailLocation location, RoadTramType rtt);
RoadType GetMetroRoadType(RailLocation location, RoadTramType rtt);
Owner GetMetroRoadOwner(TileIndex tile);
TrackdirBits GetMetroRoadTrackdirs(TileIndex tile, RoadTramType rtt, DiagDirection side = DiagDirection::Invalid);
int GetMetroRoadZ(RailLocation location, int x, int y);
bool MetroRoadMaySlope(RailLocation location);
bool IsMetroRoadPortal(TileIndex surface);
bool IsMetroRoadFootprint(TileIndex tile);
bool IsMetroRoadRampOrPortal(TileIndex tile);
bool IsMetroRoadRampExposedAt(TileIndex tile, int min_height);
StationID GetMetroRoadStopAt(TileIndex tile);
RoadStopType GetMetroRoadStopType(TileIndex tile);
CommandCost CheckMetroRoadStopTile(TileIndex tile, RoadType roadtype, Axis axis);
void SetMetroRoadStopTile(TileIndex tile, StationID station, RoadStopType type);
/**
 * Whether a road vehicle can stop at the underground road stop of a station.
 * @param v The front of the road vehicle.
 * @param st The station.
 * @return True for a bus or truck stop of the right kind, on road or tram track the vehicle can drive on.
 */
bool CanRoadVehicleUseMetroStop(const RoadVehicle *v, const Station *st);

size_t CountMetroRoadCells();
void ChangeMetroRoadOwner(Owner old_owner, Owner new_owner);
void CountCompanyMetroRoadInfrastructure();
void ResetMetroRoad();
void ValidateMetroRoadAfterLoad();

#endif /* METRO_ROAD_H */
