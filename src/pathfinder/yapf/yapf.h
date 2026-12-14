/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file yapf.h Entry point for OpenTTD to YAPF. */

#ifndef YAPF_H
#define YAPF_H

#include "../../company_type.h"
#include "../../direction_type.h"
#include "../../rail_type.h"
#include "../../track_type.h"
#include "../../vehicle_type.h"
#include "../../ship.h"
#include "../../roadveh.h"
#include "../pathfinder_type.h"

struct RailLocation;

/**
 * Finds the best path for given ship using YAPF.
 * @param v        the ship that needs to find a path
 * @param tile     the tile to find the path from (should be next tile the ship is about to enter)
 * @param path_found [out] Whether a path has been found (true) or has been guessed (false)
 * @param path_cache Cache of a previously chosen path.
 * @return         the best trackdir for next turn or Track::Invalid if the path could not be found
 */
Track YapfShipChooseTrack(const Ship *v, TileIndex tile, bool &path_found, ShipPathCache &path_cache);

/**
 * Returns true if it is better to reverse the ship before leaving depot using YAPF.
 * @param v the ship leaving the depot
 * @param trackdir [out] the best of all possible reversed trackdirs
 * @return true if reversing is better
 */
bool YapfShipCheckReverse(const Ship *v, Trackdir *trackdir);

/**
 * Finds the best path for given road vehicle using YAPF.
 * @param v         the RV that needs to find a path
 * @param tile      the tile to find the path from (should be next tile the RV is about to enter)
 * @param enterdir  diagonal direction which the RV will enter this new tile from
 * @param trackdirs available trackdirs on the new tile (to choose from)
 * @param path_found [out] Whether a path has been found (true) or has been guessed (false)
 * @param path_cache Cache of a previously chosen path.
 * @return          the best trackdir for next turn or Trackdir::Invalid if the path could not be found
 */
Trackdir YapfRoadVehicleChooseTrack(const RoadVehicle *v, TileIndex tile, DiagDirection enterdir, TrackdirBits trackdirs, bool &path_found, RoadVehPathCache &path_cache);

/**
 * Finds the best path for given train using YAPF.
 * @param v        the train that needs to find a path
 * @param tile     the tile to find the path from (should be next tile the train is about to enter)
 * @param enterdir diagonal direction which the RV will enter this new tile from
 * @param tracks   available trackdirs on the new tile (to choose from)
 * @param path_found [out] Whether a path has been found (true) or has been guessed (false)
 * @param reserve_track indicates whether YAPF should try to reserve the found path
 * @param target   [out] the target tile of the reservation, free is set to true if path was reserved
 * @param dest     [out] the final tile of the best path found
 * @return         the best track for next turn
 */
Track YapfTrainChooseTrack(const Train *v, TileIndex tile, DiagDirection enterdir, TrackBits tracks, bool &path_found, bool reserve_track, struct PBSTileInfo *target, TileIndex *dest);

/**
 * Find a route to an exact rail location through surface and metro tracks.
 * @return The first successor's track, the origin track for a zero-length route,
 *         or Track::Invalid if a path was not found.
 */
Track YapfMetroChooseTrack(Owner owner, RailTypes railtypes, RailLocation origin, Trackdir origin_trackdir, RailLocation destination, bool &path_found, bool use_cache = true);

/** Resolve the train's current order over both rail layers. */
Track YapfMetroChooseTrainTrack(const Train *train, RailLocation origin, Trackdir trackdir, bool &uses_metro);

/**
 * Choose a track on a surface tile for the train's current order with a route search over both rail layers.
 * The surface pathfinder does not follow metro portals, so this finds routes it cannot.
 * @param train The train.
 * @param tile The surface tile the train is about to enter.
 * @param enterdir The direction the train enters the tile from.
 * @param tracks The tracks to choose from.
 * @param[out] path_found Whether a route to the destination was found.
 * @return The track of the cheapest route, or Track::Invalid if none was found.
 */
Track YapfMetroChooseTrainTrackAt(const Train *train, TileIndex tile, DiagDirection enterdir, TrackBits tracks, bool &path_found);
struct LayeredRailTrack;
std::vector<LayeredRailTrack> YapfFindLayeredSignalPath(const Train *train, RailLocation origin, Trackdir trackdir);

/**
 * Used when user sends road vehicle to the nearest depot or if road vehicle needs servicing using YAPF.
 * @param v            vehicle that needs to go to some depot
 * @param max_penalty  max distance (in pathfinder penalty) from the current vehicle position
 *                     (used also as optimization - the pathfinder can stop path finding if max_penalty
 *                     was reached and no depot was seen)
 * @return             the data about the depot
 */
FindDepotData YapfRoadVehicleFindNearestDepot(const RoadVehicle *v, int max_penalty);

/**
 * Choose a trackdir for a road vehicle with a route search over the surface and underground road layers.
 * @param v The road vehicle.
 * @param location The tile and layer the vehicle is about to enter.
 * @param trackdirs The trackdirs available there.
 * @param[out] choice The chosen trackdir.
 * @param[out] path_found Whether a route to the destination was found.
 * @return True when the choice should be used: the route passes underground or starts there.
 */
bool YapfRoadVehicleChooseLayeredTrack(const RoadVehicle *v, RailLocation location, TrackdirBits trackdirs, Trackdir &choice, bool &path_found);

/**
 * Used when user sends train to the nearest depot or if train needs servicing using YAPF.
 * @param v            train that needs to go to some depot
 * @param max_distance max distance (int pathfinder penalty) from the current train position
 *                     (used also as optimization - the pathfinder can stop path finding if max_penalty
 *                     was reached and no depot was seen)
 * @return             the data about the depot
 */
FindDepotData YapfTrainFindNearestDepot(const Train *v, int max_distance);

/**
 * Returns true if it is better to reverse the train before leaving station using YAPF.
 * @param v the train leaving the station
 * @return true if reversing is better
 */
bool YapfTrainCheckReverse(const Train *v);

/**
 * Try to extend the reserved path of a train to the nearest safe tile using YAPF.
 *
 * @param v    The train that needs to find a safe tile.
 * @param tile Last tile of the current reserved path.
 * @param td   Last trackdir of the current reserved path.
 * @param override_railtype Should all physically compatible railtypes be searched, even if the vehicle can't run on them on its own?
 * @return True if the path could be extended to a safe tile.
 */
bool YapfTrainFindNearestSafeTile(const Train *v, TileIndex tile, Trackdir td, bool override_railtype);

#endif /* YAPF_H */
