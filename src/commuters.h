/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file commuters.h Commuters: town people choose between their car and public transport.
 *
 * Every station with passenger service gets a commuter score: of all the trips people near it want to make,
 * weighted by how far and how big the destination town is, the share that public transport wins over the car.
 * Transit wins a trip when the door-to-door time (walk, wait, ride, transfers, walk) beats driving,
 * and cars get slower in bigger towns. Houses near a high-scoring station send more passengers,
 * and a town where many people use public transport grows faster.
 */

#ifndef COMMUTERS_H
#define COMMUTERS_H

#include "station_type.h"
#include "tile_type.h"
#include "town_type.h"

/** Permille scale of commuter scores and transit shares. */
static constexpr uint16_t COMMUTER_SCORE_MAX = 1000;
/** Score of a station without passenger links yet: its houses send the usual passengers. */
static constexpr uint16_t COMMUTER_SCORE_UNKNOWN = UINT16_MAX;

bool CommutersEnabled();
uint16_t GetHouseCommuterScore(const StationList &stations);
uint CommuterScalePassengers(uint amount, uint16_t score);
uint CommuterPassengerMultiplier(uint16_t score);
void CommuterRecordHouse(Town *t, uint population, uint16_t score);
void CommuterTownMonthly(Town *t);
uint CommuterGrowthRate(const Town *t, uint rate);
void CommuterUpdateStations(uint day_slot);

/** A town people travel to, for display. */
struct CommuterDestination {
	TownID town; ///< The destination; the town itself for trips within it.
	uint32_t trip_share; ///< Share of all the town's trips that go there, in permille.
	uint32_t transit_share; ///< Share of those trips public transport wins, in permille.

	bool operator==(const CommuterDestination &) const = default;
};

/** A house and how well public transport serves it, for display. */
struct CommuterHouse {
	TileIndex tile; ///< The house tile.
	uint16_t score; ///< Best commuter score near it, or COMMUTER_SCORE_UNKNOWN.
	bool near_station; ///< Whether any station is near at all.

	bool operator==(const CommuterHouse &) const = default;
};

/** Where a town's people travel and how well they are served, for display only. */
struct CommuterTownView {
	std::vector<CommuterDestination> destinations; ///< Most trips first.
	std::vector<CommuterHouse> houses; ///< Every house of the town.
	uint32_t population = 0; ///< People in those houses.
	uint32_t served_population = 0; ///< People living near a station.
};

CommuterTownView GetCommuterTownView(const Town *t, size_t max_destinations);

extern uint32_t _commuter_update_micros_last;
extern uint32_t _commuter_update_micros_max;

#endif /* COMMUTERS_H */
