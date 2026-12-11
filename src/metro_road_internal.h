/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_road_internal.h Storage of underground roads, shared by the commands, drawing and saving. */

#ifndef METRO_ROAD_INTERNAL_H
#define METRO_ROAD_INTERNAL_H

#include "metro_road.h"
#include "metro_rail_internal.h"
#include "road.h"

/** Both kinds of road, in the order they are stored. */
static constexpr std::array<RoadTramType, 2> METRO_ROAD_TRAM_TYPES{RoadTramType::Road, RoadTramType::Tram};

/** An underground road or tramway cell. A cell holds road, tram or both, never metro rail. */
struct MetroRoadCell {
	std::array<RoadBits, 2> bits{}; ///< Road pieces, indexed by RoadTramType.
	std::array<RoadType, 2> types{INVALID_ROADTYPE, INVALID_ROADTYPE}; ///< Road and tram type, indexed by RoadTramType.
	Owner owner = INVALID_OWNER;
	DiagDirection downhill = DiagDirection::Invalid; ///< Direction the ramp descends, or invalid for level road.
	int high_z = METRO_RAIL_Z; ///< Road height at the uphill edge of a ramp cell.
	TileIndex surface_portal = INVALID_TILE; ///< Only set on the first underground ramp cell.
	StationID station = StationID::Invalid(); ///< Station of a drive-through stop on this cell.
	RoadStopType stop_type = RoadStopType::Bus; ///< Kind of stop, when there is one.

	RoadBits GetBits(RoadTramType rtt) const { return this->bits[to_underlying(rtt)]; }
	RoadType GetType(RoadTramType rtt) const { return this->types[to_underlying(rtt)]; }
	RoadBits AllBits() const { return this->bits[0] | this->bits[1]; }
};

extern std::map<TileIndex, MetroRoadCell> _metro_road_cells;
extern std::map<TileIndex, MetroPortal> _metro_road_portals;

const MetroRoadCell *GetMetroRoadCell(TileIndex tile);
const MetroPortal *GetMetroRoadPortalAt(TileIndex surface);
const MetroPortal *FindMetroRoadPortal(RailLocation location);

#endif /* METRO_ROAD_INTERNAL_H */
