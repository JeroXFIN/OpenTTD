/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file commuters.cpp Tests for the commuter model. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../commuters_internal.h"

#include "../safeguards.h"

using namespace Commuters;

TEST_CASE("Commuters choose the faster mode", "[commuters]")
{
	CHECK(ModeShare(100, 100) == 500);
	CHECK(ModeShare(100, 50) == 800);
	CHECK(ModeShare(50, 100) == 200);
	CHECK(ModeShare(100, 0) == 1000);
	CHECK(ModeShare(0, 100) == 0);
	CHECK(ModeShare(0, 0) == 500);
	/* Huge times must not overflow. */
	CHECK(ModeShare(UINT32_MAX, UINT32_MAX) == 500);
}

TEST_CASE("Commuter waits and car speeds", "[commuters]")
{
	CHECK(WaitTicks(0) == MAX_WAIT_TICKS);
	CHECK(WaitTicks(1) == MAX_WAIT_TICKS);
	CHECK(WaitTicks(750) == 59);
	CHECK(WaitTicks(1000000) == MIN_WAIT_TICKS);

	CHECK(CarTicksPerTile(0) == CAR_TICKS_PER_TILE);
	CHECK(CarTicksPerTile(8000) == CAR_TICKS_PER_TILE * 2);
	CHECK(CarTicksPerTile(1000000) == CAR_TICKS_PER_TILE * 4);
}

TEST_CASE("Commuter passenger multiplier", "[commuters]")
{
	CHECK(CommuterPassengerMultiplier(0) == 128);
	CHECK(CommuterPassengerMultiplier(100) == 256);
	CHECK(CommuterPassengerMultiplier(300) == 512);
	CHECK(CommuterPassengerMultiplier(COMMUTER_SCORE_MAX) == 512);
	for (uint16_t s = 1; s <= COMMUTER_SCORE_MAX; s++) CHECK(CommuterPassengerMultiplier(s) >= CommuterPassengerMultiplier(s - 1));
	/* Stations without passenger links yet change nothing. */
	CHECK(CommuterPassengerMultiplier(COMMUTER_SCORE_UNKNOWN) == 256);
	CHECK(CommuterScalePassengers(37, COMMUTER_SCORE_UNKNOWN) == 37);
}

/**
 * A town of 4000 people with two stops ten tiles apart, each covering a quarter of the town,
 * and a neighbouring town 60 tiles away, as far from both stops.
 */
static Network TwoStopTown(uint32_t travel_ticks, uint32_t monthly_capacity)
{
	Network net;
	net.towns.push_back({100, 100, 4000, 30});
	net.towns.push_back({100, 160, 2000, 20});
	net.nodes.push_back({95, 100, 0, 1000, {{1, travel_ticks, monthly_capacity}}});
	net.nodes.push_back({105, 100, 0, 1000, {{0, travel_ticks, monthly_capacity}}});
	return net;
}

TEST_CASE("Commuter score follows the quality of service", "[commuters]")
{
	SECTION("A stop without links wins no trips") {
		Network net = TwoStopTown(100, 1000);
		net.nodes[0].edges.clear();
		CHECK(StationScore(net, 0) == 0);
	}

	SECTION("Faster and more frequent service wins more trips") {
		uint16_t slow = StationScore(TwoStopTown(600, 200), 0);
		uint16_t medium = StationScore(TwoStopTown(200, 1000), 0);
		uint16_t fast = StationScore(TwoStopTown(60, 5000), 0);
		CHECK(slow > 0);
		CHECK(slow < medium);
		CHECK(medium < fast);
		CHECK(fast <= COMMUTER_SCORE_MAX);
	}

	SECTION("Both directions of a symmetric line score the same") {
		Network net = TwoStopTown(200, 1000);
		CHECK(StationScore(net, 0) == StationScore(net, 1));
	}

	SECTION("A destination nobody lives near is worth nothing") {
		Network net = TwoStopTown(100, 1000);
		net.nodes[1].catchment_population = 0;
		CHECK(StationScore(net, 0) == 0);
	}

	SECTION("A link to the neighbouring town adds trips") {
		Network net = TwoStopTown(200, 1000);
		uint16_t before = StationScore(net, 0);
		net.nodes.push_back({100, 160, 1, 1000, {}});
		net.nodes[0].edges.push_back({2, 400, 1000});
		CHECK(StationScore(net, 0) > before);
	}

	SECTION("Cars are slower in big towns, so the same line wins more there") {
		Network small = TwoStopTown(200, 1000);
		Network big = TwoStopTown(200, 1000);
		big.towns[0].population = 20000;
		big.nodes[0].catchment_population = 5000;
		big.nodes[1].catchment_population = 5000;
		CHECK(StationScore(big, 0) > StationScore(small, 0));
	}

	SECTION("Journeys continue through transfers, and stop at the time limit") {
		Network net = TwoStopTown(200, 1000);
		net.nodes[1].catchment_population = 0;
		net.nodes.push_back({110, 100, 0, 1000, {}});
		net.nodes[1].edges.push_back({2, 100, 1000});
		CHECK(StationScore(net, 0) > 0);

		net.nodes[1].edges.back().travel_ticks = MAX_TRANSIT_TICKS;
		CHECK(StationScore(net, 0) == 0);
	}

	SECTION("Unmeasured links are estimated from distance") {
		Network net = TwoStopTown(0, 1000);
		CHECK(StationScore(net, 0) == StationScore(TwoStopTown(10 * UNKNOWN_TRAVEL_TICKS_PER_TILE, 1000), 0));
	}

	SECTION("Bad edges and towns are ignored") {
		Network net = TwoStopTown(200, 1000);
		uint16_t before = StationScore(net, 0);
		net.nodes[0].edges.push_back({7, 10, 1000});
		net.nodes.push_back({50, 50, NO_TOWN, 500, {}});
		net.nodes[0].edges.push_back({2, 10, 1000});
		CHECK(StationScore(net, 0) == before);
	}
}

TEST_CASE("Commuters walk short trips", "[commuters]")
{
	/* Inside a big town, only the walking circle is walked. */
	CHECK(WalkingShare(80, 0) == WALK_TILES * WALK_TILES * COMMUTER_SCORE_MAX / (80 * 80));
	/* A village smaller than walking distance is walked entirely, from anywhere in it. */
	CHECK(WalkingShare(5, 0) == COMMUTER_SCORE_MAX);
	CHECK(WalkingShare(5, 5) == COMMUTER_SCORE_MAX);
	/* The walkable part fades out at the edge and is gone once the town is out of reach. */
	CHECK(WalkingShare(5, 5 + WALK_TILES / 2) == COMMUTER_SCORE_MAX / 2);
	CHECK(WalkingShare(5, 5 + WALK_TILES) == 0);
	CHECK(WalkingShare(30, 200) == 0);

	CHECK(TripWeight({0, 0, 500, 5}, 0) == 0);
	CHECK(TripWeight({0, 0, 500, 40}, 0) > 0);
	CHECK(TripWeight({0, 0, 500, 40}, 200) == TripWeight({0, 0, 500, 0}, 200));

	SECTION("A stop within walking distance wins no trips") {
		Network net = TwoStopTown(100, 1000);
		net.nodes[1].x = 94 + WALK_TILES;
		CHECK(StationScore(net, 0) == 0);
		/* Stops a walking distance apart cover a town edge to edge, and a ride between them counts. */
		net.nodes[1].x = 95 + WALK_TILES;
		CHECK(StationScore(net, 0) > 0);
	}

	SECTION("Local trips matter less in a small town, where many are walked") {
		Network big = TwoStopTown(200, 1000);
		Network small = TwoStopTown(200, 1000);
		small.towns[0].radius = 12;
		CHECK(StationScore(small, 0) < StationScore(big, 0));
	}
}
