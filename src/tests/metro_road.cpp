/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_road.cpp Tests for underground roads, tramways, their portals and stops. */

#include "../stdafx.h"
#include "../3rdparty/catch2/catch.hpp"
#include "../cargotype.h"
#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../depot_base.h"
#include "../depot_map.h"
#include "../engine_base.h"
#include "../landscape.h"
#include "../landscape_cmd.h"
#include "../language.h"
#include "../metro_cmd.h"
#include "../metro_road_internal.h"
#include "../order_cmd.h"
#include "../road.h"
#include "../road_cmd.h"
#include "../road_func.h"
#include "../road_map.h"
#include "../roadveh.h"
#include "../roadveh_cmd.h"
#include "../station_base.h"
#include "../strings_func.h"
#include "../town.h"
#include "../vehicle_cmd.h"
#include "../vehicle_func.h"
#include "../viewport_kdtree.h"
#include "../fileio_type.h"
#include "mock_environment.h"

#include "table/strings.h"

#include "metro_test_util.h"
#include "../safeguards.h"

extern void FinaliseCargoArray();

namespace {

constexpr Owner ROAD_OWNER{0};
constexpr uint ROW = 12;

TileIndex RoadTile(uint x)
{
	return TileXY(x, ROW);
}

RailLocation UndergroundRoad(uint x)
{
	return {RoadTile(x), RailLayer::Underground};
}

void LoadRoadTestLanguage()
{
	if (_current_language != nullptr) return;
	static LanguageMetadata english;
	english.file = "lang/english.lng";
	if (!std::filesystem::exists(english.file)) english.file = "build/lang/english.lng";
	auto file = FileHandle::Open(english.file.string(), "rb");
	REQUIRE(file.has_value());
	REQUIRE(fread(static_cast<LanguagePackHeader *>(&english), sizeof(LanguagePackHeader), 1, *file) == 1);
	REQUIRE(ReadLanguagePack(&english));
}

/** A surface road or tramway from a depot to a portal, and an underground stretch beyond it. */
struct RoadMetroFixture {
	RoadType type;

	explicit RoadMetroFixture(RoadType type = ROADTYPE_ROAD) : type(type)
	{
		MockEnvironment::Instance();
		ResetMetroRail();
		ResetMetroRoad();
		Map::Allocate(64, 64);
		InitializeLandscape();
		ResetRailTypes();
		ResetRoadTypes();
		SetupCargoForClimate(LandscapeType::Temperate);
		FinaliseCargoArray();
		LoadRoadTestLanguage();
		_settings_game.vehicle.roadveh_acceleration_model = AccelerationModel::Original;
		_settings_game.vehicle.smoke_amount = 0;
		_settings_game.difficulty.vehicle_breakdowns = VehicleBreakdowns::None;
		_settings_game.pf.yapf.max_search_nodes = 10000;
		_settings_game.station.station_spread = 12;

		REQUIRE(Company::CanAllocateItem());
		Company *company = Company::Create();
		company->avail_roadtypes = RoadTypes{ROADTYPE_ROAD, ROADTYPE_TRAM};
		company->avail_railtypes = RailTypes{RAILTYPE_RAIL};
		company->money = 1000000;
		_current_company = company->index;

		REQUIRE(Town::CanAllocateItem());
		Town *town = Town::Create(TileXY(20, ROW + 6));
		town->name = "Below";
		RebuildTownKdtree();
		RebuildStationKdtree();
		RebuildViewportKdtree();

		const bool tram = RoadTypeIsTram(type);
		for (uint x = 3; x <= 12; x++) {
			MakeRoadNormal(RoadTile(x), ROAD_X, tram ? INVALID_ROADTYPE : type, tram ? type : INVALID_ROADTYPE, town->index, ROAD_OWNER, ROAD_OWNER);
		}
		REQUIRE(Depot::CanAllocateItem());
		MakeRoadDepot(RoadTile(2), ROAD_OWNER, Depot::Create(RoadTile(2))->index, DiagDirection::SW, type);
		MakeMetroPortalHillside(RoadTile(12), DiagDirection::SW);
		REQUIRE(Command<Commands::BuildMetroRoadPortal>::Do(DoCommandFlag::Execute, RoadTile(12), DiagDirection::SW).Succeeded());
		REQUIRE(Command<Commands::BuildMetroRoadLong>::Do(DoCommandFlag::Execute, RoadTile(25), RoadTile(14), type, Axis::X, false, false).Succeeded());
	}

	~RoadMetroFixture()
	{
		PoolBase::Clean(PoolType::Normal);
		ResetVehicleHash();
		ResetMetroRail();
		ResetMetroRoad();
		_current_company = INVALID_OWNER;
	}

	StationID BuildStop(uint x, uint8_t length = 1)
	{
		REQUIRE(Command<Commands::BuildMetroRoadStop>::Do(DoCommandFlag::Execute, RoadTile(x), this->type, RoadStopType::Bus, Axis::X, length, StationID::Invalid(), false).Succeeded());
		StationID station = GetMetroRoadStopAt(RoadTile(x));
		REQUIRE(Station::IsValidID(station));
		return station;
	}

	RoadVehicle *BuildVehicle()
	{
		Engine *engine = Engine::GetIfValid(EngineID{200});
		if (engine == nullptr) engine = Engine::CreateAtIndex(EngineID{200}, VehicleType::Road, 0);
		engine->VehInfo<RoadVehicleInfo>().roadtype = this->type;
		engine->info.cargo_type = GetCargoTypeByLabel(CT_PASSENGERS);
		Vehicle *front = nullptr;
		REQUIRE(RoadVehicle::CanAllocateItem());
		REQUIRE(CmdBuildRoadVehicle(DoCommandFlag::Execute, RoadTile(2), engine, &front).Succeeded());
		return RoadVehicle::From(front);
	}

	void Order(RoadVehicle *v, VehicleOrderID index, StationID station)
	{
		::Order order;
		order.MakeGoToStation(station);
		order.SetNonStopType(OrderNonStopFlag::NonStop);
		order.SetStopLocation(OrderStopLocation::FarEnd);
		REQUIRE(Command<Commands::InsertOrder>::Do(DoCommandFlag::Execute, v->index, index, order).Succeeded());
	}
};

void CheckPosition(const RoadVehicle *v)
{
	for (const RoadVehicle *part = v; part != nullptr; part = part->Next()) {
		if (part->IsInDepot()) continue;
		CAPTURE(part->tile.base(), part->road_layer, part->x_pos, part->y_pos, part->z_pos, part->state, part->frame);
		REQUIRE(part->tile == TileVirtXY(part->x_pos, part->y_pos));
		REQUIRE_FALSE(part->vehstatus.Test(VehState::Crashed));
		if (part->road_layer == RailLayer::Underground) {
			REQUIRE(HasMetroRoadCell(part->tile));
			REQUIRE(part->z_pos == GetMetroRoadZ(part->GetRoadLocation(), part->x_pos, part->y_pos));
		}
	}
}

} // namespace

TEST_CASE("Underground road is built, counted and kept apart from metro rail and the surface", "[metro]")
{
	RoadMetroFixture fixture;
	const Company *company = Company::Get(ROAD_OWNER);
	/* Ramp cell: 2 pieces; then 12 cells from 14 to 25: the drag joins the ramp and ends in a half piece. */
	CHECK(GetMetroRoadBits(UndergroundRoad(13), RoadTramType::Road) == ROAD_X);
	CHECK(GetMetroRoadBits(UndergroundRoad(14), RoadTramType::Road) == ROAD_X);
	CHECK(GetMetroRoadBits(UndergroundRoad(25), RoadTramType::Road) == RoadBits{RoadBit::NE});
	CHECK(company->infrastructure.road[ROADTYPE_ROAD] == 2 + 2 + 10 * 2 + 1);
	CHECK(IsTileType(RoadTile(20), TileType::Clear));

	CHECK(Command<Commands::BuildMetroRoad>::Do(DoCommandFlag::Execute, RoadTile(14), ROADTYPE_ROAD, RoadBits{RoadBit::SW}).GetErrorMessage() == STR_ERROR_ALREADY_BUILT);
	CHECK(MetroRoadStep({RoadTile(12)}, DiagDirection::SW) == UndergroundRoad(13));
	CHECK(MetroRoadStep(UndergroundRoad(13), DiagDirection::NE) == RailLocation{RoadTile(12)});
	CHECK(GetMetroRoadZ(UndergroundRoad(13), 13 * TILE_SIZE, ROW * TILE_SIZE + 8) == 0);
	CHECK(GetMetroRoadZ(UndergroundRoad(13), 14 * TILE_SIZE - 1, ROW * TILE_SIZE + 8) < 0);

	/* Rail and road do not share an underground cell, and the portal keeps its surface road. */
	CHECK(Command<Commands::BuildMetroTrack>::Do(DoCommandFlag::Execute, RoadTile(20), RAILTYPE_RAIL, Track::X).Failed());
	REQUIRE(Command<Commands::BuildMetroTrack>::Do(DoCommandFlag::Execute, TileXY(20, ROW + 2), RAILTYPE_RAIL, Track::X).Succeeded());
	CHECK(Command<Commands::BuildMetroRoad>::Do(DoCommandFlag::Execute, TileXY(20, ROW + 2), ROADTYPE_ROAD, ROAD_X).Failed());
	CHECK(Command<Commands::LandscapeClear>::Do(DoCommandFlag::Execute, RoadTile(12)).Failed());
	CHECK(Command<Commands::LandscapeClear>::Do(DoCommandFlag::Execute, RoadTile(13)).Failed());
	CHECK(Command<Commands::BuildRoad>::Do(DoCommandFlag::Execute, RoadTile(12), RoadBits{RoadBit::NW}, ROADTYPE_ROAD, {}, TownID::Invalid()).Failed());
	CHECK(Command<Commands::RemoveMetroRoad>::Do(DoCommandFlag::Execute, RoadTile(13), RoadTramType::Road, ROAD_X).Failed());

	/* Trams convert separately from road; converting road to road changes the counts. */
	REQUIRE(Command<Commands::BuildMetroRoad>::Do(DoCommandFlag::Execute, RoadTile(20), ROADTYPE_TRAM, ROAD_X).Succeeded());
	CHECK(company->infrastructure.road[ROADTYPE_TRAM] == 2);
	CHECK(GetMetroRoadTrackdirs(RoadTile(20), RoadTramType::Tram).Test(Trackdir::X_SW));

	/* Removing the portal takes its ramp and leaves the surface road alone. */
	const uint before = company->infrastructure.road[ROADTYPE_ROAD];
	REQUIRE(Command<Commands::RemoveMetroRoadPortal>::Do(DoCommandFlag::Execute, RoadTile(12)).Succeeded());
	CHECK_FALSE(HasMetroRoadCell(RoadTile(13)));
	CHECK(company->infrastructure.road[ROADTYPE_ROAD] == before - 2);
	CHECK(GetRoadBits(RoadTile(12), RoadTramType::Road) == ROAD_X);
	CHECK_FALSE(IsMetroPortalFootprint(RoadTile(12)));
	CHECK_FALSE(IsMetroPortalFootprint(RoadTile(13)));

	/* A drag up to the hillside leaves half a piece on the head; the portal completes it. */
	SetRoadBits(RoadTile(12), RoadBits{RoadBit::NE}, RoadTramType::Road);
	CHECK(Command<Commands::BuildMetroRoadPortal>::Do(DoCommandFlag::Execute, RoadTile(12), DiagDirection::NE).Failed());
	REQUIRE(Command<Commands::BuildMetroRoadPortal>::Do(DoCommandFlag::Execute, RoadTile(12), DiagDirection::SW).Succeeded());
	CHECK(GetRoadBits(RoadTile(12), RoadTramType::Road) == ROAD_X);
	CHECK(company->infrastructure.road[ROADTYPE_ROAD] == before - 2 + 1 + 2);

	ValidateMetroRoadAfterLoad();
	for (const Company *c : Company::Iterate()) Company::Get(c->index)->infrastructure.road = {};
	CountCompanyMetroRoadInfrastructure();
	CHECK(company->infrastructure.road[ROADTYPE_ROAD] == before);
}

TEST_CASE("A bus drives through a road portal and loads at two underground stops", "[metro]")
{
	RoadMetroFixture fixture;
	const StationID a = fixture.BuildStop(17);
	const StationID b = fixture.BuildStop(22, 2);
	CHECK(Station::Get(b)->metro_road_stop.w == 2);
	CHECK(Station::Get(a)->facilities.Test(StationFacility::BusStop));

	RoadVehicle *bus = fixture.BuildVehicle();
	CHECK(CanVehicleUseStation(bus, Station::Get(a)));
	fixture.Order(bus, 0, a);
	fixture.Order(bus, 1, b);
	REQUIRE(Command<Commands::StartStopVehicle>::Do(DoCommandFlag::Execute, bus->index, false).Succeeded());

	bool went_under = false, back_up = false;
	int visits_a = 0, visits_b = 0;
	bool was_loading = false;
	for (int tick = 0; tick < 40000 && (visits_a < 2 || visits_b < 1); ++tick) {
		CallVehicleTicks();
		CheckPosition(bus);
		went_under |= bus->road_layer == RailLayer::Underground;
		back_up |= went_under && bus->road_layer == RailLayer::Surface;
		const bool loading = bus->current_order.IsType(OT_LOADING);
		if (loading && !was_loading) {
			CHECK(bus->road_layer == RailLayer::Underground);
			CHECK(GetMetroRoadStopAt(bus->tile) == bus->last_station_visited);
			visits_a += bus->last_station_visited == a;
			visits_b += bus->last_station_visited == b;
		}
		was_loading = loading;
	}
	CAPTURE(bus->tile.base(), bus->road_layer, bus->state, bus->frame, bus->x_pos);
	CHECK(went_under);
	CHECK(visits_a >= 2);
	CHECK(visits_b >= 1);
	CHECK_FALSE(back_up);

	/* From underground, the nearest depot is found back through the portal. */
	ClosestDepot depot = bus->FindClosestDepot();
	CHECK(depot.location == RoadTile(2));
	REQUIRE(Command<Commands::SendVehicleToDepot>::Do(DoCommandFlag::Execute, bus->index, {}, {}).Succeeded());
	for (int tick = 0; tick < 20000 && !bus->IsInDepot(); ++tick) {
		CallVehicleTicks();
		CheckPosition(bus);
	}
	CHECK(bus->IsInDepot());
	CHECK(bus->road_layer == RailLayer::Surface);

	/* Stops come out again, leaving their road. */
	CHECK(Command<Commands::RemoveMetroRoadStop>::Do(DoCommandFlag::Execute, RoadTile(23), RoadTile(22)).Succeeded());
	CHECK(GetMetroRoadStopAt(RoadTile(22)) == StationID::Invalid());
	CHECK(GetMetroRoadBits(UndergroundRoad(22), RoadTramType::Road) == ROAD_X);
	ValidateMetroRoadAfterLoad();
}

TEST_CASE("A tram goes underground, turns at the end of its track and comes back up", "[metro]")
{
	RoadMetroFixture fixture(ROADTYPE_TRAM);
	CHECK(GetMetroRoadBits(UndergroundRoad(25), RoadTramType::Tram).Count() == 1);
	const StationID a = fixture.BuildStop(24);
	const StationID b = fixture.BuildStop(16);
	RoadVehicle *tram = fixture.BuildVehicle();
	REQUIRE(RoadTypeIsTram(tram->roadtype));
	fixture.Order(tram, 0, a);
	fixture.Order(tram, 1, b);
	REQUIRE(Command<Commands::StartStopVehicle>::Do(DoCommandFlag::Execute, tram->index, false).Succeeded());

	bool reached_end = false, turned = false;
	int visits = 0;
	bool was_loading = false;
	for (int tick = 0; tick < 40000 && visits < 3; ++tick) {
		CallVehicleTicks();
		CheckPosition(tram);
		reached_end |= tram->tile == RoadTile(25) && tram->road_layer == RailLayer::Underground;
		turned |= reached_end && tram->x_pos < 24 * static_cast<int>(TILE_SIZE);
		const bool loading = tram->current_order.IsType(OT_LOADING);
		if (loading && !was_loading) ++visits;
		was_loading = loading;
	}
	CAPTURE(tram->tile.base(), tram->road_layer, tram->state, tram->frame, tram->x_pos);
	CHECK(reached_end);
	CHECK(turned);
	CHECK(visits >= 3);
}

TEST_CASE("A bankrupt company's underground road stays for others; stops cannot go under portals", "[metro]")
{
	RoadMetroFixture fixture;
	const StationID stop = fixture.BuildStop(17, 2);

	/* Nothing underground may go below the portal head or along its ramp. */
	CHECK(Command<Commands::BuildMetroRoadStop>::Do(DoCommandFlag::Execute, RoadTile(12), ROADTYPE_ROAD, RoadStopType::Bus, Axis::X, 1, StationID::Invalid(), false).GetErrorMessage() == STR_ERROR_MUST_DEMOLISH_TUNNEL_FIRST);
	CHECK(Command<Commands::BuildMetroRoadStop>::Do(DoCommandFlag::Execute, RoadTile(13), ROADTYPE_ROAD, RoadStopType::Bus, Axis::X, 1, StationID::Invalid(), false).GetErrorMessage() == STR_ERROR_MUST_DEMOLISH_TUNNEL_FIRST);

	/* Bankruptcy: the road and portal stay, owned by nobody; the stop goes with its station. */
	const size_t cells = CountMetroRoadCells();
	ChangeMetroRoadOwner(ROAD_OWNER, INVALID_OWNER);
	Station::Get(stop)->metro_road_stop = {}; // The station itself is deleted by the bankruptcy code.
	CHECK(CountMetroRoadCells() == cells);
	CHECK(IsMetroRoadPortal(RoadTile(12)));
	CHECK(GetMetroRoadOwner(RoadTile(20)) == OWNER_NONE);
	CHECK(GetMetroRoadStopAt(RoadTile(17)) == StationID::Invalid());
	CHECK(GetMetroRoadBits(UndergroundRoad(17), RoadTramType::Road) == ROAD_X);
	ValidateMetroRoadAfterLoad();

	/* Anyone may build on or remove road that belongs to nobody, but not put a stop on it. */
	CHECK(Command<Commands::BuildMetroRoad>::Do(DoCommandFlag::Execute, RoadTile(20), ROADTYPE_ROAD, ROAD_Y).Succeeded());
	CHECK(Command<Commands::BuildMetroRoadStop>::Do(DoCommandFlag::Execute, RoadTile(22), ROADTYPE_ROAD, RoadStopType::Bus, Axis::X, 1, StationID::Invalid(), false).Failed());
	CHECK(Command<Commands::RemoveMetroRoad>::Do(DoCommandFlag::Execute, RoadTile(24), RoadTramType::Road, ROAD_X).Succeeded());
	CHECK(Command<Commands::RemoveMetroRoadPortal>::Do(DoCommandFlag::Execute, RoadTile(12)).Succeeded());
	ValidateMetroRoadAfterLoad();
}

TEST_CASE("A shared bus line splits into two directions", "[metro][orders]")
{
	RoadMetroFixture fixture;
	const StationID a = fixture.BuildStop(16);
	const StationID b = fixture.BuildStop(20);
	const StationID c = fixture.BuildStop(24);
	const DepotID depot = GetDepotIndex(RoadTile(2));

	std::vector<RoadVehicle *> buses;
	for (int i = 0; i < 5; i++) buses.push_back(fixture.BuildVehicle());
	RoadVehicle *lone = buses.back();
	buses.pop_back();
	RoadVehicle *first = buses[0];

	/* A - B (no loading) - service at the depot - C, each with its own wait, travel time and speed limit. */
	fixture.Order(first, 0, a);
	fixture.Order(first, 1, b);
	REQUIRE(Command<Commands::ModifyOrder>::Do(DoCommandFlag::Execute, first->index, 1, MOF_LOAD, to_underlying(OrderLoadType::NoLoad)).Succeeded());
	::Order service;
	service.MakeGoToDepot(depot, OrderDepotTypeFlags{OrderDepotTypeFlag::PartOfOrders, OrderDepotTypeFlag::Service});
	REQUIRE(Command<Commands::InsertOrder>::Do(DoCommandFlag::Execute, first->index, 2, service).Succeeded());
	fixture.Order(first, 3, c);
	for (VehicleOrderID i = 0; i < 4; i++) {
		::Order *order = first->GetOrder(i);
		order->SetTravelTime(100 * (i + 1));
		order->SetTravelTimetabled(true);
		order->SetWaitTime(10 * (i + 1));
		order->SetWaitTimetabled(i != 2);
		order->SetMaxSpeed(1000 + i);
	}

	/* Not shared yet: nothing to split. */
	CHECK(Command<Commands::SplitSharedOrders>::Do(DoCommandFlag::Execute, first->index).GetErrorMessage() == STR_ERROR_SPLIT_ORDERS_NOT_SHARED);
	for (size_t i = 1; i < buses.size(); i++) {
		REQUIRE(Command<Commands::CloneOrder>::Do(DoCommandFlag::Execute, CO_SHARE, buses[i]->index, first->index).Succeeded());
	}
	REQUIRE(first->orders->GetNumVehicles() == 4);

	/* Two stops, or out and back, already run the same way both ways. */
	fixture.Order(lone, 0, a);
	fixture.Order(lone, 1, b);
	REQUIRE(Command<Commands::CloneOrder>::Do(DoCommandFlag::Execute, CO_SHARE, buses[3]->index, lone->index).Succeeded());
	CHECK(Command<Commands::SplitSharedOrders>::Do(DoCommandFlag::Execute, lone->index).GetErrorMessage() == STR_ERROR_SPLIT_ORDERS_ALREADY_BOTH_WAYS);
	fixture.Order(lone, 2, c);
	fixture.Order(lone, 3, b);
	CHECK(Command<Commands::SplitSharedOrders>::Do(DoCommandFlag::Execute, lone->index).GetErrorMessage() == STR_ERROR_SPLIT_ORDERS_ALREADY_BOTH_WAYS);

	/* Conditional orders have no reverse. */
	::Order conditional;
	conditional.MakeConditional(0);
	conditional.SetConditionVariable(OrderConditionVariable::Unconditionally);
	conditional.SetConditionComparator(OrderConditionComparator::Equal);
	REQUIRE(Command<Commands::InsertOrder>::Do(DoCommandFlag::Execute, lone->index, 2, conditional).Succeeded());
	CHECK(Command<Commands::SplitSharedOrders>::Do(DoCommandFlag::Execute, lone->index).GetErrorMessage() == STR_ERROR_SPLIT_ORDERS_CONDITIONAL);
	CHECK(lone->orders->GetNumVehicles() == 2);
	REQUIRE(Command<Commands::CloneOrder>::Do(DoCommandFlag::Execute, CO_SHARE, buses[3]->index, first->index).Succeeded());

	/* A test run changes nothing. */
	const OrderList *line = first->orders;
	REQUIRE(Command<Commands::SplitSharedOrders>::Do(DoCommandFlags{}, buses[1]->index).Succeeded());
	CHECK(line->GetNumVehicles() == 4);

	/* Bus 0 is on its way to B, bus 2 to C. */
	buses[0]->cur_real_order_index = buses[0]->cur_implicit_order_index = 1;
	buses[2]->cur_real_order_index = buses[2]->cur_implicit_order_index = 3;
	REQUIRE(Command<Commands::SplitSharedOrders>::Do(DoCommandFlag::Execute, buses[1]->index).Succeeded());

	/* The pressed bus and every other one by vehicle ID keep the line; the rest share the reverse. */
	CHECK(buses[1]->orders == line);
	CHECK(buses[3]->orders == line);
	CHECK(line->GetNumVehicles() == 2);
	const OrderList *back = buses[0]->orders;
	REQUIRE(back != nullptr);
	CHECK(back != line);
	CHECK(buses[2]->orders == back);
	CHECK(back->GetNumVehicles() == 2);
	CHECK(buses[0]->IsOrderListShared());

	REQUIRE(line->GetNumOrders() == 4);
	CHECK(line->GetOrderAt(0)->GetDestination() == a);
	CHECK(line->GetOrderAt(3)->GetDestination() == c);

	REQUIRE(back->GetNumOrders() == 4);
	const ::Order *rc = back->GetOrderAt(0);
	const ::Order *rdepot = back->GetOrderAt(1);
	const ::Order *rb = back->GetOrderAt(2);
	const ::Order *ra = back->GetOrderAt(3);
	CHECK((rc->IsType(OT_GOTO_STATION) && rc->GetDestination() == c));
	CHECK((rdepot->IsType(OT_GOTO_DEPOT) && rdepot->GetDestination() == DestinationID(depot)));
	CHECK(rdepot->GetDepotOrderType().Test(OrderDepotTypeFlag::Service));
	CHECK((rb->IsType(OT_GOTO_STATION) && rb->GetDestination() == b));
	CHECK(rb->GetLoadType() == OrderLoadType::NoLoad);
	CHECK((ra->IsType(OT_GOTO_STATION) && ra->GetDestination() == a));
	CHECK(ra->GetNonStopType() == OrderNonStopFlags{OrderNonStopFlag::NonStop});

	/* Waits stay at their stop; a travel time and speed limit belong to the same stretch of road, driven back. */
	CHECK(rc->GetWaitTime() == 40);
	CHECK(rdepot->GetWaitTime() == 30);
	CHECK_FALSE(rdepot->IsWaitTimetabled());
	CHECK(rb->GetWaitTime() == 20);
	CHECK(ra->GetWaitTime() == 10);
	CHECK(rc->GetTravelTime() == 100); // A -> C, the original C -> A
	CHECK(rc->GetMaxSpeed() == 1000);
	CHECK(rdepot->GetTravelTime() == 400); // C -> depot, the original depot -> C
	CHECK(rb->GetTravelTime() == 300);
	CHECK(ra->GetTravelTime() == 200);
	CHECK(ra->GetMaxSpeed() == 1001);

	/* Moving buses keep heading for the same place, now going the other way. */
	CHECK(buses[0]->cur_real_order_index == 2);
	CHECK(buses[2]->cur_real_order_index == 0);

	/* Out in the world, the reversed bus calls at C, B and A in that order. */
	RoadVehicle *bus = buses[0];
	REQUIRE(Command<Commands::StartStopVehicle>::Do(DoCommandFlag::Execute, bus->index, false).Succeeded());
	std::vector<StationID> visits;
	bool was_loading = false;
	for (int tick = 0; tick < 60000 && visits.size() < 4; ++tick) {
		CallVehicleTicks();
		CheckPosition(bus);
		const bool loading = bus->current_order.IsType(OT_LOADING);
		if (loading && !was_loading) visits.push_back(bus->last_station_visited);
		was_loading = loading;
	}
	REQUIRE(visits.size() == 4);
	CHECK(visits == std::vector<StationID>{b, a, c, b});
}

TEST_CASE("Underground road stops join stations like surface stops", "[metro]")
{
	RoadMetroFixture fixture;
	const StationID a = fixture.BuildStop(17);
	CHECK(fixture.BuildStop(18) == a);
	CHECK(Station::Get(a)->metro_road_stop.w == 2);

	/* A truck stop next to it joins the same station, which then has both kinds. */
	REQUIRE(Command<Commands::BuildMetroRoadStop>::Do(DoCommandFlag::Execute, RoadTile(19), ROADTYPE_ROAD, RoadStopType::Truck, Axis::X, 1, StationID::Invalid(), false).Succeeded());
	CHECK(GetMetroRoadStopAt(RoadTile(19)) == a);
	CHECK(GetMetroRoadStopType(RoadTile(19)) == RoadStopType::Truck);
	CHECK(Station::Get(a)->facilities.Test(StationFacility::BusStop));
	CHECK(Station::Get(a)->facilities.Test(StationFacility::TruckStop));
	RoadVehicle *bus = fixture.BuildVehicle();
	CHECK(CanVehicleUseStation(bus, Station::Get(a)));

	/* With Ctrl a stop next to it is a station of its own. */
	REQUIRE(Command<Commands::BuildMetroRoadStop>::Do(DoCommandFlag::Execute, RoadTile(20), ROADTYPE_ROAD, RoadStopType::Bus, Axis::X, 1, StationID::Invalid(), true).Succeeded());
	const StationID b = GetMetroRoadStopAt(RoadTile(20));
	CHECK(b != a);

	/* Removing the bus tiles leaves a truck station: buses can no longer stop there. */
	REQUIRE(Command<Commands::RemoveMetroRoadStop>::Do(DoCommandFlag::Execute, RoadTile(18), RoadTile(17)).Succeeded());
	CHECK_FALSE(Station::Get(a)->facilities.Test(StationFacility::BusStop));
	CHECK(Station::Get(a)->facilities.Test(StationFacility::TruckStop));
	CHECK(Station::Get(a)->metro_road_stop.tile == RoadTile(19));
	CHECK(Station::Get(a)->metro_road_stop.w == 1);
	CHECK_FALSE(CanVehicleUseStation(bus, Station::Get(a)));
	CHECK(CanVehicleUseStation(bus, Station::Get(b)));
	ValidateMetroRoadAfterLoad();
}
