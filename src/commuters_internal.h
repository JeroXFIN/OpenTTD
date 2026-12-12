/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file commuters_internal.h The commuter model on plain data, so it can be tested without a game. */

#ifndef COMMUTERS_INTERNAL_H
#define COMMUTERS_INTERNAL_H

#include "commuters.h"

namespace Commuters {

/* All times are in ticks. Everything is integer maths, so every machine in a network game gets the same answer. */
static constexpr uint32_t CAR_TICKS_PER_TILE = 24; ///< A car on an empty road, about an 80 km/h road vehicle.
static constexpr uint32_t CAR_CONGESTION_POPULATION = 8000; ///< Each this many people in the busier town adds the empty-road time again.
static constexpr uint32_t CAR_MAX_CONGESTION_POPULATION = 24000; ///< Congestion stops growing here, at four times the empty-road time.
static constexpr uint32_t CAR_OVERHEAD_TICKS = 60; ///< Getting the car out and parking it.
static constexpr uint32_t ACCESS_TICKS = 40; ///< Walking to the first stop.
static constexpr uint32_t EGRESS_TICKS = 40; ///< Walking from the last stop.
static constexpr uint32_t TRANSFER_TICKS = 30; ///< Changing vehicles, on top of the wait for the next one.
static constexpr uint32_t MIN_WAIT_TICKS = 8; ///< Shortest average wait, for a very frequent service.
static constexpr uint32_t MAX_WAIT_TICKS = 1110; ///< Longest average wait, half a month.
static constexpr uint32_t WAIT_CAPACITY_FACTOR = 2220 * 20; ///< Average wait is this divided by monthly capacity: a month of ticks, half the headway of 40-seat vehicles.
static constexpr uint32_t UNKNOWN_TRAVEL_TICKS_PER_TILE = 32; ///< Travel time of a link that has not been measured yet.
static constexpr uint32_t MAX_TRANSIT_TICKS = 2220 * 12; ///< Journeys longer than a year are not considered; trains between far cities on big maps take months.
static constexpr uint32_t WALK_TILES = 6; ///< Trips shorter than this are walked: they count for neither car nor public transport. Bus stops this far apart cover a town edge to edge.
static constexpr uint32_t TRIP_DISTANCE_OFFSET = 64; ///< Tiles added to every trip distance, so trips within a town do not dwarf the rest.
static constexpr uint32_t NO_TOWN = UINT32_MAX; ///< Node or origin that belongs to no town.

/** A link from one stop to another, as the link graph measures it. */
struct Edge {
	uint32_t to; ///< Index of the destination node.
	uint32_t travel_ticks; ///< Average travel time, or 0 when not measured yet.
	uint32_t monthly_capacity; ///< Seats per month on this link.
};

/** A station with passenger service. */
struct Node {
	int x; ///< Tile x of the station.
	int y; ///< Tile y of the station.
	uint32_t town; ///< Index of the station's town in Network::towns, or NO_TOWN.
	uint32_t catchment_population; ///< People living in the station's catchment.
	std::vector<Edge> edges; ///< Outgoing links.
};

/** A town people may want to travel to. */
struct TownInfo {
	int x; ///< Tile x of the town centre.
	int y; ///< Tile y of the town centre.
	uint32_t population; ///< Town population.
	uint32_t radius = 0; ///< Rough radius of the built-up area, in tiles.
};

/** Everything the model needs: the passenger network and every town on the map. */
struct Network {
	std::vector<Node> nodes;
	std::vector<TownInfo> towns;
};

uint32_t CarTicksPerTile(uint32_t population);
uint32_t WaitTicks(uint32_t monthly_capacity);
uint32_t ModeShare(uint32_t car_ticks, uint32_t transit_ticks);
uint32_t WalkingShare(uint32_t radius, uint32_t distance);
uint64_t TripWeight(const TownInfo &town, uint32_t distance);
std::vector<uint32_t> StationReach(const Network &net, uint32_t origin);
uint16_t StationScore(const Network &net, uint32_t origin);

} // namespace Commuters

#endif /* COMMUTERS_INTERNAL_H */
