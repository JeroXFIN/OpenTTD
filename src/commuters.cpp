/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file commuters.cpp Commuters: town people choose between their car and public transport. */

#include "stdafx.h"
#include "commuters_internal.h"
#include "cargotype.h"
#include "core/random_func.hpp"
#include "house.h"
#include "linkgraph/linkgraph.h"
#include "settings_type.h"
#include "station_base.h"
#include "timer/timer.h"
#include "timer/timer_game_economy.h"
#include "town.h"
#include "town_map.h"
#include "window_func.h"

#include <chrono>
#include <queue>

#include "safeguards.h"

namespace Commuters {

/**
 * Ticks a car needs per tile, slower in bigger towns.
 * @param population Population of the busier town at either end of the trip.
 * @return Ticks per tile.
 */
uint32_t CarTicksPerTile(uint32_t population)
{
	uint32_t pop = std::min(population, CAR_MAX_CONGESTION_POPULATION);
	return CAR_TICKS_PER_TILE * (CAR_CONGESTION_POPULATION + pop) / CAR_CONGESTION_POPULATION;
}

/**
 * Average wait for a link: half the time between departures, estimated from its seats per month.
 * @param monthly_capacity Seats per month.
 * @return Average wait in ticks.
 */
uint32_t WaitTicks(uint32_t monthly_capacity)
{
	if (monthly_capacity == 0) return MAX_WAIT_TICKS;
	return std::clamp<uint32_t>(WAIT_CAPACITY_FACTOR / monthly_capacity, MIN_WAIT_TICKS, MAX_WAIT_TICKS);
}

/**
 * Share of travellers who take public transport, given both door-to-door times.
 * Equal times split half and half; transit twice as fast wins four out of five.
 * @param car_ticks Time by car.
 * @param transit_ticks Time by public transport.
 * @return Share in permille.
 */
uint32_t ModeShare(uint32_t car_ticks, uint32_t transit_ticks)
{
	/* Keep the squares and the permille product well inside 64 bits. */
	while (std::max(car_ticks, transit_ticks) >= (1U << 26)) {
		car_ticks >>= 1;
		transit_ticks >>= 1;
	}
	uint64_t car = static_cast<uint64_t>(car_ticks) * car_ticks;
	uint64_t transit = static_cast<uint64_t>(transit_ticks) * transit_ticks;
	if (car + transit == 0) return COMMUTER_SCORE_MAX / 2;
	return static_cast<uint32_t>(car * COMMUTER_SCORE_MAX / (car + transit));
}

/**
 * Share of the trips to a town that are short enough to walk: the part of the town within walking distance.
 * From inside the town that is the walking circle against the whole town; it fades out once the town is out of reach.
 * @param radius Radius of the town in tiles.
 * @param distance Tiles to its centre.
 * @return Share in permille.
 */
uint32_t WalkingShare(uint32_t radius, uint32_t distance)
{
	uint32_t r = std::max<uint32_t>(radius, 1);
	uint32_t inside = r <= WALK_TILES ? COMMUTER_SCORE_MAX : WALK_TILES * WALK_TILES * COMMUTER_SCORE_MAX / (r * r);
	if (distance <= r) return inside;
	if (distance >= r + WALK_TILES) return 0;
	return inside * (r + WALK_TILES - distance) / WALK_TILES;
}

/**
 * How much people want to travel to a town at some distance: big and close towns attract most trips, and walks are left out.
 * @param town The destination town.
 * @param distance Tiles to its centre.
 * @return Relative weight.
 */
uint64_t TripWeight(const TownInfo &town, uint32_t distance)
{
	/* Falls off with distance to the power 1.5: most trips stay local, but big towns further away still draw a good share. */
	uint64_t d = static_cast<uint64_t>(distance) + TRIP_DISTANCE_OFFSET;
	uint64_t weight = static_cast<uint64_t>(town.population) * ((1ULL << 30) / (d * IntSqrt(static_cast<uint32_t>(d))));
	/* People walk to the part of the town that is close by. */
	return weight / COMMUTER_SCORE_MAX * (COMMUTER_SCORE_MAX - WalkingShare(town.radius, distance));
}

/**
 * For every town, the share of its people public transport takes a station's people to, weighted by how often it wins over the car.
 * @param net The passenger network the station is part of, and all towns.
 * @param origin Index of the station's node.
 * @return Permille per town, indexed like Network::towns.
 */
std::vector<uint32_t> StationReach(const Network &net, uint32_t origin)
{
	const Node &o = net.nodes[origin];

	/* Fastest door-to-door journeys from the origin to every stop it can reach. */
	std::vector<uint32_t> cost(net.nodes.size(), UINT32_MAX);
	using Entry = std::pair<uint32_t, uint32_t>; // cost, node; ties go to the lower node so every machine agrees.
	std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> queue;
	cost[origin] = 0;
	queue.emplace(0, origin);
	while (!queue.empty()) {
		auto [c, u] = queue.top();
		queue.pop();
		if (c != cost[u]) continue;
		const Node &from = net.nodes[u];
		for (const Edge &e : from.edges) {
			if (e.to >= net.nodes.size()) continue;
			uint32_t travel = e.travel_ticks;
			if (travel == 0) {
				const Node &to = net.nodes[e.to];
				travel = (std::abs(from.x - to.x) + std::abs(from.y - to.y)) * UNKNOWN_TRAVEL_TICKS_PER_TILE;
			}
			uint64_t next = static_cast<uint64_t>(c) + WaitTicks(e.monthly_capacity) + travel + (u == origin ? 0 : TRANSFER_TICKS);
			if (next > MAX_TRANSIT_TICKS || next >= cost[e.to]) continue;
			cost[e.to] = static_cast<uint32_t>(next);
			queue.emplace(cost[e.to], e.to);
		}
	}

	/* For each town, the share of its people public transport takes the origin's people to. */
	std::vector<uint32_t> reached(net.towns.size(), 0);
	uint32_t origin_pop = o.town < net.towns.size() ? net.towns[o.town].population : 0;
	for (uint32_t d = 0; d < net.nodes.size(); d++) {
		if (d == origin || cost[d] == UINT32_MAX) continue;
		const Node &dest = net.nodes[d];
		if (dest.town >= net.towns.size()) continue;
		const TownInfo &town = net.towns[dest.town];
		if (town.population == 0) continue;

		uint32_t distance = std::abs(o.x - dest.x) + std::abs(o.y - dest.y);
		if (distance <= WALK_TILES) continue; // People walk to stops this close; a bus would not win them.
		uint32_t car = CAR_OVERHEAD_TICKS + distance * CarTicksPerTile(std::max(origin_pop, town.population));
		uint32_t transit = ACCESS_TICKS + cost[d] + EGRESS_TICKS;
		uint32_t share = ModeShare(car, transit);

		/* A stop serving a third of a town covers it fully; people walk a bit further at the other end. */
		uint64_t coverage = std::min<uint64_t>(COMMUTER_SCORE_MAX, static_cast<uint64_t>(dest.catchment_population) * 3 * COMMUTER_SCORE_MAX / town.population);
		reached[dest.town] = static_cast<uint32_t>(std::min<uint64_t>(COMMUTER_SCORE_MAX, reached[dest.town] + coverage * share / COMMUTER_SCORE_MAX));
	}
	return reached;
}

/**
 * Commuter score of a station: of all trips people near it want to make, the share public transport wins.
 * @param net The passenger network the station is part of, and all towns.
 * @param origin Index of the station's node.
 * @return Score in permille.
 */
uint16_t StationScore(const Network &net, uint32_t origin)
{
	const Node &o = net.nodes[origin];
	std::vector<uint32_t> reached = StationReach(net, origin);

	/* Weigh every town on the map by how many trips go there. */
	uint64_t total = 0;
	uint64_t won = 0;
	for (uint32_t t = 0; t < net.towns.size(); t++) {
		const TownInfo &town = net.towns[t];
		uint32_t distance = std::abs(o.x - town.x) + std::abs(o.y - town.y);
		uint64_t weight = TripWeight(town, distance);
		total += weight;
		won += weight / COMMUTER_SCORE_MAX * reached[t];
	}
	if (total < COMMUTER_SCORE_MAX) return 0;
	return static_cast<uint16_t>(std::min<uint64_t>(COMMUTER_SCORE_MAX, won / (total / COMMUTER_SCORE_MAX)));
}

} // namespace Commuters

using namespace Commuters;

uint32_t _commuter_update_micros_last = 0; ///< Real time the last daily update took, for the console.
uint32_t _commuter_update_micros_max = 0; ///< Longest daily update since the game started, for the console.

/**
 * Whether commuters choose between car and public transport in this game.
 * @return True when the setting is on.
 */
bool CommutersEnabled()
{
	return _settings_game.economy.commuters;
}

/**
 * The best commuter score among the stations a house can use.
 * @param stations Stations near the house.
 * @return Score in permille; COMMUTER_SCORE_UNKNOWN when only stations without passenger links are near.
 */
uint16_t GetHouseCommuterScore(const StationList &stations)
{
	uint16_t best = 0;
	bool known = false;
	for (const Station *st : stations) {
		if (st->commuter_score == COMMUTER_SCORE_UNKNOWN) continue;
		best = std::max(best, st->commuter_score);
		known = true;
	}
	return (known || stations.empty()) ? best : COMMUTER_SCORE_UNKNOWN;
}

/**
 * Passenger multiplier for a house, in 1/256: half the usual passengers when public transport
 * loses every trip, the usual amount at a score of 10% (a typical station of an established network),
 * and double from a score of 30%.
 * @param score Best commuter score near the house.
 * @return Multiplier in 1/256.
 */
uint CommuterPassengerMultiplier(uint16_t score)
{
	if (score == COMMUTER_SCORE_UNKNOWN) return 256;
	return std::min<uint>(512, 128 + score * 128 / 100);
}

/**
 * Scale the passengers a house sends to its stations by how well public transport serves it.
 * Rounds randomly, so small amounts still average out right.
 * @param amount Passengers the house would send without commuters.
 * @param score Best commuter score near the house.
 * @return Passengers to send.
 */
uint CommuterScalePassengers(uint amount, uint16_t score)
{
	if (amount == 0 || score == COMMUTER_SCORE_UNKNOWN) return amount;
	uint scaled = amount * CommuterPassengerMultiplier(score);
	return (scaled + GB(Random(), 0, 8)) >> 8;
}

/**
 * Count a house in its town's public transport share for this month.
 * @param t The house's town.
 * @param population People living in the house.
 * @param score Best commuter score near the house, 0 when no station is near.
 */
void CommuterRecordHouse(Town *t, uint population, uint16_t score)
{
	if (population == 0) return;
	if (score == COMMUTER_SCORE_UNKNOWN) score = 0;
	t->commuter_population += population;
	t->commuter_score_sum += static_cast<uint64_t>(population) * score;
}

/**
 * Close the month for a town: its public transport share becomes the average over its people.
 * @param t The town.
 */
void CommuterTownMonthly(Town *t)
{
	t->transit_share = t->commuter_population == 0 ? 0 : static_cast<uint16_t>(std::min<uint64_t>(COMMUTER_SCORE_MAX, t->commuter_score_sum / t->commuter_population));
	t->commuter_population = 0;
	t->commuter_score_sum = 0;
}

/**
 * Towns where many people use public transport grow faster: up to 40% faster when everyone does.
 * @param t The town.
 * @param rate Growth interval without commuters.
 * @return Growth interval.
 */
uint CommuterGrowthRate(const Town *t, uint rate)
{
	if (!CommutersEnabled()) return rate;
	return rate * (COMMUTER_SCORE_MAX - t->transit_share * 2 / 5) / COMMUTER_SCORE_MAX;
}

/** The cargo commuters travel as: the first passenger cargo. */
static CargoType GetCommuterCargo()
{
	const auto &cargoes = CargoSpec::town_production_cargoes[TownProductionEffect::Passengers];
	return cargoes.empty() ? INVALID_CARGO : cargoes.front()->Index();
}

/**
 * People living in a station's catchment.
 * @param st The station.
 * @return Population.
 */
static uint32_t CatchmentPopulation(const Station *st)
{
	uint32_t pop = 0;
	for (TileIndex tile : st->catchment_tiles) {
		if (!IsTileType(tile, TileType::House)) continue;
		pop += HouseSpec::Get(GetHouseType(tile))->population;
	}
	return pop;
}

/**
 * Build the model's view of one link graph and every town on the map.
 * @param lg The link graph.
 * @param town_index Index of every town in the network's town list.
 * @param towns All towns.
 * @return The network.
 */
static Network BuildNetwork(const LinkGraph &lg, const std::vector<TownInfo> &towns, const std::vector<uint32_t> &town_index)
{
	Network net;
	net.towns = towns;
	net.nodes.resize(lg.Size());
	for (NodeID i = 0; i < lg.Size(); i++) {
		const LinkGraph::BaseNode &n = lg[i];
		Node &node = net.nodes[i];
		node.x = TileX(n.xy);
		node.y = TileY(n.xy);
		const Station *st = Station::GetIfValid(n.station);
		node.town = (st != nullptr && st->town != nullptr && st->town->index < town_index.size()) ? town_index[st->town->index.base()] : NO_TOWN;
		node.catchment_population = st != nullptr ? CatchmentPopulation(st) : 0;
		for (const LinkGraph::BaseEdge &e : n.edges) {
			if (e.capacity == 0) continue;
			node.edges.push_back({e.dest_node, e.TravelTime(), lg.Monthly(e.capacity)});
		}
	}
	return net;
}

/**
 * List every town for the model, in index order.
 * @param[out] towns The towns.
 * @param[out] town_index Position of each TownID in \p towns, or NO_TOWN.
 * @param[out] town_ids TownID of each entry of \p towns, when not null.
 */
static void BuildTownList(std::vector<TownInfo> &towns, std::vector<uint32_t> &town_index, std::vector<TownID> *town_ids = nullptr)
{
	for (const Town *t : Town::Iterate()) {
		if (t->index >= town_index.size()) town_index.resize(t->index.base() + 1, NO_TOWN);
		town_index[t->index.base()] = static_cast<uint32_t>(towns.size());
		towns.push_back({static_cast<int>(TileX(t->xy)), static_cast<int>(TileY(t->xy)), t->cache.population, IntSqrt(t->cache.squared_town_zone_radius[0])});
		if (town_ids != nullptr) town_ids->push_back(t->index);
	}
}

/**
 * Recompute the commuter score of every station whose turn it is today.
 * Each station has its own day of the month, so the work spreads over the month.
 * @param day_slot Today's slot, 0 to 27.
 */
void CommuterUpdateStations(uint day_slot)
{
	auto start = std::chrono::steady_clock::now();
	CargoType cargo = GetCommuterCargo();

	std::vector<TownInfo> towns;
	std::vector<uint32_t> town_index;
	std::map<LinkGraphID, Network> networks;

	for (Station *st : Station::Iterate()) {
		if (st->index.base() % 28 != day_slot) continue;

		uint16_t score = COMMUTER_SCORE_UNKNOWN;
		if (IsValidCargoType(cargo)) {
			const GoodsEntry &ge = st->goods[cargo];
			const LinkGraph *lg = LinkGraph::GetIfValid(ge.link_graph);
			if (lg != nullptr && ge.node < lg->Size() && lg->Cargo() == cargo) {
				if (towns.empty()) BuildTownList(towns, town_index);
				auto it = networks.find(lg->index);
				if (it == networks.end()) it = networks.emplace(lg->index, BuildNetwork(*lg, towns, town_index)).first;
				score = StationScore(it->second, ge.node);
			}
		}
		if (st->commuter_score != score) {
			st->commuter_score = score;
			SetWindowDirty(WindowClass::StationView, st->index);
		}
	}

	/* Only for the console's information; it never touches the game state. */
	uint32_t micros = static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
	_commuter_update_micros_last = micros;
	_commuter_update_micros_max = std::max(_commuter_update_micros_max, micros);
}

/**
 * Where a town's people travel and how well public transport serves them. Only reads the game, for windows and the map overlay.
 * @param t The town.
 * @param max_destinations How many destinations to list at most.
 * @return The view.
 */
CommuterTownView GetCommuterTownView(const Town *t, size_t max_destinations)
{
	CommuterTownView view;
	std::vector<TownInfo> towns;
	std::vector<uint32_t> town_index;
	std::vector<TownID> town_ids;
	BuildTownList(towns, town_index, &town_ids);

	/* How much of each destination the town's stations reach, weighted by how much of the town they serve. */
	std::vector<uint64_t> transit(towns.size(), 0);
	CargoType cargo = GetCommuterCargo();
	if (IsValidCargoType(cargo) && t->cache.population > 0) {
		std::map<LinkGraphID, Network> networks;
		for (const Station *st : Station::Iterate()) {
			if (st->town != t) continue;
			const GoodsEntry &ge = st->goods[cargo];
			const LinkGraph *lg = LinkGraph::GetIfValid(ge.link_graph);
			if (lg == nullptr || ge.node >= lg->Size() || lg->Cargo() != cargo) continue;
			auto it = networks.find(lg->index);
			if (it == networks.end()) it = networks.emplace(lg->index, BuildNetwork(*lg, towns, town_index)).first;
			const Network &net = it->second;
			uint64_t coverage = std::min<uint64_t>(COMMUTER_SCORE_MAX, static_cast<uint64_t>(net.nodes[ge.node].catchment_population) * COMMUTER_SCORE_MAX / t->cache.population);
			std::vector<uint32_t> reach = StationReach(net, ge.node);
			for (size_t i = 0; i < reach.size(); i++) transit[i] += coverage * reach[i] / COMMUTER_SCORE_MAX;
		}
	}

	/* Rank the destinations by how many trips go there. */
	std::vector<std::pair<uint64_t, uint32_t>> weights;
	uint64_t total = 0;
	for (uint32_t i = 0; i < towns.size(); i++) {
		uint32_t distance = std::abs(towns[i].x - static_cast<int>(TileX(t->xy))) + std::abs(towns[i].y - static_cast<int>(TileY(t->xy)));
		uint64_t weight = TripWeight(towns[i], distance);
		if (weight == 0) continue;
		total += weight;
		weights.emplace_back(weight, i);
	}
	std::ranges::sort(weights, [](const auto &a, const auto &b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
	for (size_t i = 0; i < weights.size() && i < max_destinations; i++) {
		auto [weight, index] = weights[i];
		view.destinations.push_back({town_ids[index], static_cast<uint32_t>(weight * COMMUTER_SCORE_MAX / total), static_cast<uint32_t>(std::min<uint64_t>(COMMUTER_SCORE_MAX, transit[index]))});
	}

	/* Every house of the town and the best station near it. */
	uint radius = IntSqrt(t->cache.squared_town_zone_radius[0]) + 2;
	int x0 = std::max<int>(0, TileX(t->xy) - radius);
	int y0 = std::max<int>(0, TileY(t->xy) - radius);
	int x1 = std::min<int>(Map::MaxX(), TileX(t->xy) + radius);
	int y1 = std::min<int>(Map::MaxY(), TileY(t->xy) + radius);
	for (TileIndex tile : TileArea(TileXY(x0, y0), TileXY(x1, y1))) {
		if (!IsTileType(tile, TileType::House) || GetTownIndex(tile) != t->index) continue;
		uint population = HouseSpec::Get(GetHouseType(tile))->population;
		StationFinder stations(TileArea(tile, 1, 1));
		const StationList &list = stations.GetStations();
		view.houses.push_back({tile, GetHouseCommuterScore(list), !list.empty()});
		view.population += population;
		if (!list.empty()) view.served_population += population;
	}
	return view;
}

/** Recompute a slice of the commuter scores every day. */
static const IntervalTimer<TimerGameEconomy> _economy_commuters_daily({TimerGameEconomy::Trigger::Day, TimerGameEconomy::Priority::Station}, [](auto)
{
	if (!CommutersEnabled()) return;
	TimerGameEconomy::YearMonthDay ymd = TimerGameEconomy::ConvertDateToYMD(TimerGameEconomy::date);
	if (ymd.day > 28) return;
	CommuterUpdateStations(ymd.day - 1);
});
