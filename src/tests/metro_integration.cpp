/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */


#include "../stdafx.h"
#include "../3rdparty/catch2/catch.hpp"
#include "../cargotype.h"
#include "../bridge_map.h"
#include "../company_base.h"
#include "../core/backup_type.hpp"
#include "../company_func.h"
#include "../depot_base.h"
#include "../landscape.h"
#include "../landscape_cmd.h"
#include "../command_func.h"
#include "../metro_cmd.h"
#include "../metro_rail_internal.h"
#include "../order_cmd.h"
#include "../pathfinder/yapf/yapf.h"
#include "../pbs.h"
#include "../rail_cmd.h"
#include "../road.h"
#include "../road_func.h"
#include "../road_map.h"
#include "../settings_type.h"
#include "../signal_func.h"
#include "../station_base.h"
#include "../station_cmd.h"
#include "../station_func.h"
#include "../economy_func.h"
#include "../fileio_type.h"
#include "../language.h"
#include "../viewport_kdtree.h"
#include "../newgrf_house.h"
#include "../newgrf_station.h"
#include "../town.h"
#include "../town_cmd.h"
#include "../timer/timer.h"
#include "../timer/timer_game_tick.h"
#include "../train.h"
#include "../train_cmd.h"
#include "../tunnel_map.h"
#include "../vehicle_func.h"
#include "../vehicle_cmd.h"
#include "../water.h"
#include "../water_map.h"
#include "../table/strings.h"
#include "mock_environment.h"

#include "metro_test_util.h"
#include "../safeguards.h"

extern bool TrainController(Train *v, Vehicle *nomove, bool reverse);
extern void AfterLoadCompanyStats();
extern void FinaliseCargoArray();
extern TileIndex _cur_tileloop_tile;

namespace {

/** Build underground signals on a track: dirs bit 1 faces along the track's first trackdir, bit 0 against it. */
CommandCost BuildMetroSignals(TileIndex tile, Track track, SignalType type, uint8_t dirs)
{
	return Command<Commands::BuildMetroSignal>::Do(DoCommandFlag::Execute, tile, track, type, SignalVariant::Electric, false, false, false,
			SignalType::Block, SignalType::Block, 0, dirs);
}

constexpr Owner METRO_OWNER{0};
constexpr uint ROW = 12;

TileIndex TrackTile(uint x)
{
	return TileXY(x, ROW);
}

RailLocation Underground(uint x)
{
	return {TrackTile(x), RailLayer::Underground};
}

struct MetroFixture {
	explicit MetroFixture(bool raised_portal = false)
	{
		MockEnvironment::Instance();
		ResetMetroRail();
		Map::Allocate(64, 64);
		InitializeLandscape();
		if (raised_portal) {
			for (uint y = ROW - 1; y <= ROW + 2; y++) {
				for (uint x = 2; x <= 28; x++) SetTileHeight(TileXY(x, y), 1);
			}
		}
		ResetRailTypes();
		_settings_game.vehicle.max_train_length = 7;
		_settings_game.pf.path_backoff_interval = 255;
		REQUIRE(Company::CanAllocateItem());
		Company *company = Company::Create();
		company->avail_railtypes = RailTypes{RAILTYPE_RAIL};
		_current_company = company->index;
		for (uint x = 3; x <= 12; x++) MakeRailNormal(TrackTile(x), METRO_OWNER, Track::X, RAILTYPE_RAIL);
		for (uint x = 16; x <= 25; x++) MakeRailNormal(TrackTile(x), METRO_OWNER, Track::X, RAILTYPE_RAIL);
		MakeMetroPortalHillside(TrackTile(12), DiagDirection::SW);
		REQUIRE(Command<Commands::BuildMetroPortal>::Do(DoCommandFlag::Execute, TrackTile(12), DiagDirection::SW).Succeeded());
		for (uint x = raised_portal ? 15 : 14; x <= 25; x++) REQUIRE(Command<Commands::BuildMetroTrack>::Do(DoCommandFlag::Execute, TrackTile(x), RAILTYPE_RAIL, Track::X).Succeeded());
	}

	~MetroFixture()
	{
		PoolBase::Clean(PoolType::Normal);
		ResetVehicleHash();
		ResetMetroRail();
		_current_company = INVALID_OWNER;
	}
};

Train *AssembleConsist(TileIndex depot, DiagDirection direction, int wagons, bool shortened = false)
{
	SetupCargoForClimate(LandscapeType::Temperate);
	Engine *engine = Engine::GetIfValid(EngineID{0});
	if (engine == nullptr) engine = Engine::CreateAtIndex(EngineID{0}, VehicleType::Train, 0);
	Engine *wagon = Engine::GetIfValid(EngineID{27});
	if (wagon == nullptr) wagon = Engine::CreateAtIndex(EngineID{27}, VehicleType::Train, 27);
	engine->info.cargo_type = GetCargoTypeByLabel(CT_PASSENGERS);
	wagon->info.cargo_type = engine->info.cargo_type;
	if (shortened) wagon->VehInfo<RailVehicleInfo>().shorten_factor = 3;
	if (!IsRailDepotTile(depot)) {
		REQUIRE(Depot::CanAllocateItem());
		MakeRailDepot(depot, METRO_OWNER, Depot::Create(depot)->index, direction, RAILTYPE_RAIL);
	}

	Vehicle *front = nullptr;
	REQUIRE(Train::CanAllocateItem());
	REQUIRE(CmdBuildRailVehicle(DoCommandFlag::Execute, depot, engine, &front).Succeeded());
	for (int i = 0; i < wagons; ++i) {
		Vehicle *part = nullptr;
		REQUIRE(Train::CanAllocateItem());
		REQUIRE(CmdBuildRailVehicle(DoCommandFlag::Execute, depot, wagon, &part).Succeeded());
		REQUIRE(CmdMoveRailVehicle(DoCommandFlag::Execute, part->index, Train::From(front)->Last()->index, false).Succeeded());
	}
	return Train::From(front);
}

Train *BuildConsist(bool shortened = false)
{
	auto *train = AssembleConsist(TileXY(3, ROW + 1), DiagDirection::SW, 2, shortened);
	/* Begin on ordinary surface rail with native spacing, clear of depot operations. */
	int x = 9 * TILE_SIZE;
	int count = 0;
	for (Train *part = train; part != nullptr; part = part->Next()) {
		part->x_pos = x;
		part->y_pos = ROW * TILE_SIZE + 8;
		part->tile = TileVirtXY(part->x_pos, part->y_pos);
		part->track = Track::X;
		part->z_pos = GetSlopePixelZ(part->x_pos, part->y_pos, true);
		part->vehstatus.Reset({VehState::Hidden, VehState::Stopped});
		part->UpdatePosition();
		x -= part->CalcNextVehicleOffset();
		++count;
	}
	REQUIRE(count == 3);
	train->ReserveTrackUnderConsist();
	return train;
}

bool AllPartsOn(const Train *train, RailLayer layer)
{
	for (const Train *part = train; part != nullptr; part = part->Next()) {
		if (part->rail_layer != layer) return false;
	}
	return true;
}

void AdvanceConsist(Train *train)
{
	std::array<int, 3> last_z{};
	size_t index = 0;
	for (Train *part = train; part != nullptr; part = part->Next()) last_z.at(index++) = part->z_pos;
	REQUIRE(TrainController(train->GetMovingFront(), nullptr, false));
	index = 0;
	for (Train *part = train; part != nullptr; part = part->Next()) {
		CAPTURE(part->index.base(), part->x_pos, part->z_pos);
		CHECK(std::abs(part->z_pos - last_z.at(index++)) <= 1);
		CHECK(part->tile == TileVirtXY(part->x_pos, part->y_pos));
		CHECK(part->z_pos == GetMetroRailZ(part->GetRailLocation(), part->x_pos, part->y_pos));
		CHECK(GetReservedTrackbits(part->GetRailLocation()).Test(Track::X));
	}
}

} // namespace

TEST_CASE("Metro routes and reservations distinguish shared map coordinates", "[metro]")
{
	MetroFixture fixture;
	RailTypes railtypes{RAILTYPE_RAIL};
	RailLocation surface{TrackTile(17)};
	RailLocation metro = Underground(17);
	CHECK(surface != metro);
	REQUIRE(GetTrackBits(surface.tile).Test(Track::X));
	REQUIRE(GetMetroTrackBits(metro).Test(Track::X));

	uint portal_x = 30;
	for (DiagDirection dir : {DiagDirection::NE, DiagDirection::SE, DiagDirection::SW, DiagDirection::NW}) {
		RailLocation head{TileXY(portal_x, 30)};
		MakeRailNormal(head.tile, METRO_OWNER, DiagDirToDiagTrack(dir), RAILTYPE_RAIL);
		MakeMetroPortalHillside(head.tile, dir);
		REQUIRE(Command<Commands::BuildMetroPortal>::Do(DoCommandFlag::Execute, head.tile, dir).Succeeded());
		RailLocation foot = MetroStep(head, dir);
		CHECK(foot.tile == TileAddByDiagDir(head.tile, dir));
		CHECK(foot.layer == RailLayer::Underground);
		CHECK(MetroStep(foot, ReverseDiagDir(dir)) == head);
		portal_x += 5;
	}
	CHECK(MetroStep({TileXY(0, 30)}, DiagDirection::NE).tile == INVALID_TILE);
	CHECK_FALSE(Command<Commands::BuildMetroPortal>::Do(DoCommandFlag::Execute, TrackTile(12), DiagDirection::NE).Succeeded());

	bool found = false;
	YapfMetroChooseTrack(METRO_OWNER, railtypes, surface, Trackdir::X_SW, {TrackTile(22)}, found);
	CHECK(found);
	YapfMetroChooseTrack(METRO_OWNER, railtypes, surface, Trackdir::X_SW, Underground(22), found);
	CHECK_FALSE(found);
	YapfMetroChooseTrack(METRO_OWNER, railtypes, metro, Trackdir::X_SW, Underground(22), found);
	CHECK(found);
	YapfMetroChooseTrack(METRO_OWNER, railtypes, {TrackTile(9)}, Trackdir::X_SW, Underground(22), found);
	CHECK(found);
	YapfMetroChooseTrack(METRO_OWNER, railtypes, metro, Trackdir::X_NE, {TrackTile(8)}, found);
	CHECK(found);

	REQUIRE(TryReserveRailTrack(surface, Track::X));
	CHECK(GetReservedTrackbits(metro).None());
	REQUIRE(TryReserveRailTrack(metro, Track::X));
	CHECK_FALSE(TryReserveRailTrack(metro, Track::X));
	UnreserveRailTrack(metro, Track::X);
	CHECK(GetReservedTrackbits(surface).Test(Track::X));
	CHECK(GetReservedTrackbits(metro).None());
}

TEST_CASE("A three-part train traverses and reverses through a graded metro portal", "[metro]")
{
	_settings_game.vehicle.train_acceleration_model = AccelerationModel::Original;
	_settings_game.pf.path_backoff_interval = 255;
	_settings_game.difficulty.train_flip_reverse_allowed = TrainFlipReversingAllowed::All;

	bool reverse_on_ramp = false;
	bool shortened = false;
	bool raised_portal = false;
	SECTION("Reverse with the locomotive underground and wagons on the surface") { reverse_on_ramp = true; }
	SECTION("Reverse a mixed-length consist on the ramp") {
		reverse_on_ramp = true;
		shortened = true;
	}
	SECTION("Reverse the complete consist underground") {}
	SECTION("Use a two-tile grade from level-one terrain") { raised_portal = true; }
	MetroFixture fixture(raised_portal);
	Train *train = BuildConsist(shortened);
	if (shortened) REQUIRE(train->gcache.cached_veh_length != train->Last()->gcache.cached_veh_length);

	bool straddled = false;
	bool reached_target = false;
	for (int step = 0; step < 220; ++step) {
		AdvanceConsist(train);
		straddled |= train->rail_layer == RailLayer::Underground && train->Last()->rail_layer == RailLayer::Surface;
		if ((reverse_on_ramp && straddled && train->z_pos < 0) ||
				(!reverse_on_ramp && train->Last()->x_pos >= 17 * static_cast<int>(TILE_SIZE))) {
			if (!reverse_on_ramp) {
				CHECK(EnsureNoVehicleOnGround(train->tile).Succeeded());
				CHECK(EnsureNoTrainOnTrackBits(train->tile, Track::X).Succeeded());
				Money balance = Company::Get(_current_company)->money;
				UnreserveRailTrack(train->GetRailLocation(), Track::X);
				CHECK(Command<Commands::RemoveMetroTrack>::Do(DoCommandFlag::Execute, train->tile, Track::X).Failed());
				CHECK(Company::Get(_current_company)->money == balance);
				REQUIRE(TryReserveRailTrack(train->GetRailLocation(), Track::X));
			} else {
				CHECK(Command<Commands::RemoveMetroPortal>::Do(DoCommandFlag::Execute, TrackTile(12)).Failed());
			}
			reached_target = true;
			break;
		}
	}
	REQUIRE(reached_target);
	REQUIRE(straddled);
	REQUIRE(CmdReverseTrainDirection(DoCommandFlag::Execute, train->index, false).Succeeded());
	REQUIRE(train->GetMovingFront()->GetMovingDirection() == Direction::NE);
	for (int step = 0; step < 220 && (!AllPartsOn(train, RailLayer::Surface) || train->GetMovingBack()->x_pos >= 12 * static_cast<int>(TILE_SIZE)); ++step) {
		AdvanceConsist(train);
	}
	CHECK(AllPartsOn(train, RailLayer::Surface));
	CHECK(train->GetMovingBack()->x_pos < 12 * static_cast<int>(TILE_SIZE));
	for (uint x = 13; x <= 25; x++) CHECK(GetReservedTrackbits(Underground(x)).None());
}

TEST_CASE("A legacy rail tunnel keeps its travel time with metro track present", "[metro]")
{
	MetroFixture fixture;
	ResetMetroRail();
	for (uint x = 11; x <= 15; ++x) {
		SetTileHeight(TileXY(x, ROW), 1);
		SetTileHeight(TileXY(x, ROW + 1), 1);
	}
	MakeRailTunnel(TrackTile(10), METRO_OWNER, DiagDirection::SW, RAILTYPE_RAIL);
	MakeRailTunnel(TrackTile(15), METRO_OWNER, DiagDirection::NE, RAILTYPE_RAIL);
	SECTION("Without metro track") {}
	SECTION("With independent metro track under the tunnel") {
		REQUIRE(Command<Commands::BuildMetroTrack>::Do(DoCommandFlag::Execute, TrackTile(11), RAILTYPE_RAIL, Track::X).Succeeded());
	}
	Train *train = BuildConsist();
	_settings_game.pf.path_backoff_interval = 255;
	bool used_wormhole = false;
	for (int step = 0; step < 7 * static_cast<int>(TILE_SIZE); ++step) {
		REQUIRE(TrainController(train, nullptr, false));
		used_wormhole |= train->track == Track::Wormhole;
	}
	CHECK(used_wormhole);
	CHECK(train->tile == TrackTile(16));
	CHECK(train->x_pos == 16 * static_cast<int>(TILE_SIZE));
	CHECK(train->GetMovingDirection() == Direction::SW);
	CHECK(AllPartsOn(train, RailLayer::Surface));
}

namespace {

Track FindCurve(DiagDirection enter, DiagDirection exit)
{
	for (Trackdir direction : DiagdirReachesTrackdirs(enter)) {
		if (TrackdirToExitdir(direction) == exit) return TrackdirToTrack(direction);
	}
	FAIL("No track geometry for this corner");
	return Track::Invalid;
}

struct DepotRouteFixture : MetroFixture {
	const TileIndex west = TrackTile(3);
	const TileIndex east = TileXY(35, ROW + 2);
	const TileIndex entry_curve = TileXY(18, ROW);
	const TileIndex far_head = TileXY(30, ROW + 2);
	const Track branch = FindCurve(DiagDirection::SW, DiagDirection::SE);

	DepotRouteFixture()
	{
		_settings_game.vehicle.train_acceleration_model = AccelerationModel::Original;
		_settings_game.difficulty.train_flip_reverse_allowed = TrainFlipReversingAllowed::All;
		_settings_game.difficulty.vehicle_breakdowns = VehicleBreakdowns::None;
		_settings_game.vehicle.smoke_amount = 0;
		_settings_game.pf.reserve_paths = false;
		_settings_game.pf.forbid_90_deg = false;
		_settings_game.pf.yapf.max_search_nodes = 10000;

		auto underground = [](TileIndex tile, Track track) {
			REQUIRE(Command<Commands::BuildMetroTrack>::Do(DoCommandFlag::Execute, tile, RAILTYPE_RAIL, track).Succeeded());
		};
		underground(this->entry_curve, this->branch);
		underground(TileXY(18, ROW + 1), Track::Y);
		underground(TileXY(18, ROW + 2), FindCurve(DiagDirection::SE, DiagDirection::SW));
		for (uint x = 19; x <= 28; ++x) underground(TileXY(x, ROW + 2), Track::X);
		for (uint x = 30; x < 35; ++x) MakeRailNormal(TileXY(x, ROW + 2), METRO_OWNER, Track::X, RAILTYPE_RAIL);

		REQUIRE(Depot::CanAllocateItem());
		MakeRailDepot(this->east, METRO_OWNER, Depot::Create(this->east)->index, DiagDirection::NE, RAILTYPE_RAIL);
		MakeMetroPortalHillside(this->far_head, DiagDirection::NE);
		REQUIRE(Command<Commands::BuildMetroPortal>::Do(DoCommandFlag::Execute, this->far_head, DiagDirection::NE).Succeeded());
	}

	void InsertDepotOrder(Train *train, VehicleOrderID index, TileIndex tile)
	{
		Order order;
		order.MakeGoToDepot(GetDepotIndex(tile), OrderDepotTypeFlag::PartOfOrders);
		REQUIRE(Command<Commands::InsertOrder>::Do(DoCommandFlag::Execute, train->index, index, order).Succeeded());
	}
};

bool AtDepot(const Train *train, TileIndex depot)
{
	for (const Train *part = train; part != nullptr; part = part->Next()) {
		if (!part->IsInDepot() || part->tile != depot) return false;
	}
	return true;
}

void CheckMovingParts(const Train *train)
{
	for (const Train *part = train->GetMovingFront(); part != nullptr; part = part->GetMovingNext()) {
		REQUIRE_FALSE(part->vehstatus.Test(VehState::Crashed));
		if (part->IsInDepot()) continue;
		REQUIRE(part->tile == TileVirtXY(part->x_pos, part->y_pos));
		REQUIRE(GetMetroTrackStatus(part->GetRailLocation()).trackdirs.Test(part->GetVehicleTrackdir()));
		REQUIRE(part->z_pos == GetMetroRailZ(part->GetRailLocation(), part->x_pos, part->y_pos));
		const Train *next = part->GetMovingNext();
		if (next != nullptr && !next->IsInDepot()) {
			const int dx = std::abs(part->x_pos - next->x_pos);
			const int dy = std::abs(part->y_pos - next->y_pos);
			REQUIRE(std::max(dx, dy) <= part->CalcNextVehicleOffset() + 1);
			REQUIRE(dx + dy > 0);
		}
	}
}

} // namespace

TEST_CASE("Native depot orders drive ten metro traversals through a curved junction", "[metro]")
{
	DepotRouteFixture fixture;
	Train *train = AssembleConsist(fixture.west, DiagDirection::SW, 3);
	fixture.InsertDepotOrder(train, 0, fixture.east);
	fixture.InsertDepotOrder(train, 1, fixture.west);
	REQUIRE(Command<Commands::StartStopVehicle>::Do(DoCommandFlag::Execute, train->index, false).Succeeded());

	int arrivals = 0;
	bool saw_curve = false;
	bool saw_underground = false;
	bool departed = false;
	TileIndex current_depot = fixture.west;
	TileIndex destination = fixture.east;
	for (int ticks = 0; ticks < 20000 && arrivals < 10; ++ticks) {
		CAPTURE(ticks, arrivals, train->tile.base(), train->dest_tile.base());
		std::array<std::tuple<bool, int, int>, 4> previous;
		size_t part_index = 0;
		for (const Train *part = train; part != nullptr; part = part->Next()) {
			previous.at(part_index++) = {part->IsInDepot(), part->x_pos, part->y_pos};
		}
		CallVehicleTicks();
		CheckMovingParts(train);
		REQUIRE_FALSE(train->flags.Test(VehicleRailFlag::Reversed));
		part_index = 0;
		for (const Train *part = train; part != nullptr; part = part->Next()) {
			const auto [inside_depot, x, y] = previous.at(part_index++);
			if (!inside_depot && !part->IsInDepot()) {
				REQUIRE(std::max(std::abs(part->x_pos - x), std::abs(part->y_pos - y)) < static_cast<int>(TILE_SIZE));
			}
		}
		if (!departed && !AtDepot(train, current_depot)) {
			train->date_of_last_service = TimerGameEconomy::Date{TimerGameEconomy::date.base() - 1};
			departed = true;
		}
		saw_underground |= AllPartsOn(train, RailLayer::Underground);
		const Train *front = train->GetMovingFront();
		if (front->GetRailLocation() == RailLocation{fixture.entry_curve, RailLayer::Underground}) {
			REQUIRE(front->track == fixture.branch);
			saw_curve = true;
		}
		if (AtDepot(train, destination)) {
			REQUIRE(saw_curve);
			REQUIRE(saw_underground);
			CHECK(train->date_of_last_service == TimerGameEconomy::date);
			++arrivals;
			saw_curve = false;
			saw_underground = false;
			departed = false;
			std::swap(current_depot, destination);
		}
	}
	CHECK(arrivals == 10);
}

TEST_CASE("Layered YAPF invalidates warm portal edges after construction and demolition", "[metro]")
{
	DepotRouteFixture fixture;
	RailLocation origin{fixture.entry_curve, RailLayer::Underground};
	Trackdir td = TrackEnterdirToTrackdir(fixture.branch, DiagDirection::SW);
	bool found = false;
	auto route = [&](bool use_cache = true) {
		YapfMetroChooseTrack(METRO_OWNER, RailTypes{RAILTYPE_RAIL}, origin, td, {fixture.east}, found, use_cache);
		return found;
	};
	CHECK(route());
	CHECK(route());
	CHECK(route(false));
	REQUIRE(Command<Commands::RemoveMetroPortal>::Do(DoCommandFlag::Execute, fixture.far_head).Succeeded());
	CHECK_FALSE(route());
	CHECK_FALSE(route(false));
	MakeMetroPortalHillside(fixture.far_head, DiagDirection::NE);
	REQUIRE(Command<Commands::BuildMetroPortal>::Do(DoCommandFlag::Execute, fixture.far_head, DiagDirection::NE).Succeeded());
	CHECK(route());
	CHECK(route());
	CHECK(route(false));
}

TEST_CASE("Metro routing matches an existing surface station even when its anchor is off the platform", "[metro]")
{
	DepotRouteFixture fixture;
	Train *train = AssembleConsist(fixture.west, DiagDirection::SW, 0);
	TileIndex anchor = TileXY(34, ROW + 3);
	TileIndex platform = TileXY(34, ROW + 2);
	REQUIRE(Station::CanAllocateItem());
	Station *station = Station::Create(anchor);
	station->owner = METRO_OWNER;
	station->facilities.Set(StationFacility::Train);
	station->train_station = {platform, 1, 1};
	MakeRailStation(platform, METRO_OWNER, station->index, Axis::X, 0, RAILTYPE_RAIL);

	train->current_order.MakeGoToStation(station->index);
	train->dest_tile = anchor;
	bool uses_metro = false;
	CHECK(YapfMetroChooseTrainTrack(train, Underground(17), Trackdir::X_SW, uses_metro) == fixture.branch);
	CHECK(uses_metro);
}

TEST_CASE("Trains reverse on metro portals and curves and return to a surface depot", "[metro]")
{
	DepotRouteFixture fixture;
	Train *train = AssembleConsist(fixture.west, DiagDirection::SW, 3);
	fixture.InsertDepotOrder(train, 0, fixture.east);
	REQUIRE(Command<Commands::StartStopVehicle>::Do(DoCommandFlag::Execute, train->index, false).Succeeded());

	bool on_curve = false;
	SECTION("Reverse while spanning layers") {}
	SECTION("Reverse while on a curve") { on_curve = true; }

	bool found = false;
	for (int i = 0; i < 4000; ++i) {
		CallVehicleTicks();
		const Train *front = train->GetMovingFront();
		const Train *back = train->GetMovingBack();
		if (on_curve ? front->GetRailLocation() == RailLocation{fixture.entry_curve, RailLayer::Underground} :
				front->rail_layer == RailLayer::Underground && back->rail_layer == RailLayer::Surface) {
			found = true;
			break;
		}
	}
	REQUIRE(found);
	const auto first_location = train->GetMovingFront()->GetRailLocation();
	const auto last_location = train->GetMovingBack()->GetRailLocation();
	REQUIRE(Command<Commands::ReverseTrainDirection>::Do(DoCommandFlag::Execute, train->index, false).Succeeded());
	CHECK(train->GetMovingFront()->GetRailLocation() == last_location);
	CHECK(train->GetMovingBack()->GetRailLocation() == first_location);

	ClosestDepot depot = train->FindClosestDepot();
	REQUIRE(depot.found);
	CHECK(depot.location == fixture.west);
	CHECK_FALSE(depot.reverse);
	/* Cancel the scheduled depot visit, then issue the native nearest-depot command. */
	REQUIRE(Command<Commands::SendVehicleToDepot>::Do(DoCommandFlag::Execute, train->index, DepotCommandFlag::Service, VehicleListIdentifier{}).Succeeded());
	REQUIRE(Command<Commands::SendVehicleToDepot>::Do(DoCommandFlag::Execute, train->index, DepotCommandFlags{}, VehicleListIdentifier{}).Succeeded());
	CHECK(train->dest_tile == fixture.west);
	for (int i = 0; i < 4000 && !AtDepot(train, fixture.west); ++i) {
		CallVehicleTicks();
		CheckMovingParts(train);
	}
	CHECK(AtDepot(train, fixture.west));
	CHECK(train->vehstatus.Test(VehState::Stopped));
	for (const Train *part = train; part->Next() != nullptr; part = part->Next()) CHECK(part->index < part->Next()->index);
}

namespace {

void PlaceMovingEngine(Train *engine, RailLocation location, int offset = 0)
{
	engine->tile = location.tile;
	engine->rail_layer = location.layer;
	engine->x_pos = TileX(location.tile) * TILE_SIZE + offset;
	engine->y_pos = TileY(location.tile) * TILE_SIZE + TILE_SIZE / 2;
	engine->z_pos = GetMetroRailZ(location, engine->x_pos, engine->y_pos);
	engine->track = Track::X;
	engine->direction = Direction::SW;
	engine->cur_speed = 32;
	engine->vehstatus.Reset({VehState::Stopped, VehState::Hidden});
	engine->UpdatePosition();
}

} // namespace

TEST_CASE("Send to depot reverses an underground train when only its rear has a route", "[metro]")
{
	DepotRouteFixture fixture;
	Train *train = AssembleConsist(fixture.west, DiagDirection::SW, 0);
	PlaceMovingEngine(train, Underground(21), 4);
	ClosestDepot depot = train->FindClosestDepot();
	REQUIRE(depot.found);
	CHECK(depot.location == fixture.west);
	CHECK(depot.reverse);

	REQUIRE(Command<Commands::SendVehicleToDepot>::Do(DoCommandFlag::Execute, train->index, DepotCommandFlags{}, VehicleListIdentifier{}).Succeeded());
	CHECK(train->dest_tile == fixture.west);
	CHECK(train->GetMovingFront()->GetMovingDirection() == Direction::NE);
	for (int i = 0; i < 4000 && !AtDepot(train, fixture.west); ++i) {
		CallVehicleTicks();
		CheckMovingParts(train);
	}
	CHECK(AtDepot(train, fixture.west));
	CHECK(train->vehstatus.Test(VehState::Stopped));
}

TEST_CASE("Moving trains on different layers keep independent collision and crossing state", "[metro]")
{
	DepotRouteFixture fixture;
	ResetRoadTypes();
	TileIndex tile = TrackTile(21);
	MakeRoadCrossing(tile, METRO_OWNER, INVALID_OWNER, METRO_OWNER, Axis::Y, RAILTYPE_RAIL, ROADTYPE_ROAD, INVALID_ROADTYPE, TownID::Invalid());
	Train *lower = AssembleConsist(TileXY(5, 6), DiagDirection::SW, 0);
	Train *upper = AssembleConsist(TileXY(8, 7), DiagDirection::SW, 0);
	PlaceMovingEngine(lower, Underground(21), 4);
	PlaceMovingEngine(upper, {tile}, 4);
	UpdateLevelCrossing(tile);
	CHECK(IsCrossingBarred(tile));
	const int start = lower->x_pos;
	bool same_xy = false;
	for (int i = 0; i < 12; i++) {
		CallVehicleTicks();
		CHECK_FALSE(lower->vehstatus.Test(VehState::Crashed));
		CHECK_FALSE(upper->vehstatus.Test(VehState::Crashed));
		same_xy |= lower->x_pos == upper->x_pos && lower->y_pos == upper->y_pos;
	}
	CHECK(same_xy);
	CHECK(lower->x_pos > start);
	CHECK(upper->x_pos > start);

	PlaceMovingEngine(upper, {TrackTile(24)}, 4);
	PlaceMovingEngine(lower, Underground(21), 5);
	UpdateLevelCrossing(tile);
	CHECK_FALSE(IsCrossingBarred(tile));
	CHECK_FALSE(TrainOnCrossing(tile));

	/* Move the collision control onto the same actual rail. */
	PlaceMovingEngine(upper, Underground(21), 6);
	for (int i = 0; i < 8 && !lower->vehstatus.Test(VehState::Crashed); i++) CallVehicleTicks();
	CHECK(lower->vehstatus.Test(VehState::Crashed));
	CHECK(upper->vehstatus.Test(VehState::Crashed));
}

TEST_CASE("Surface editing and a real flood leave an enclosed train intact", "[metro]")
{
	DepotRouteFixture fixture;
	Train *train = AssembleConsist(TileXY(5, 6), DiagDirection::SW, 0);
	TileIndex tile = TrackTile(21);
	PlaceMovingEngine(train, Underground(21), 4);
	Company::Get(METRO_OWNER)->clear_limit = 10u << 16;
	Company::Get(METRO_OWNER)->infrastructure.rail[RAILTYPE_RAIL]++;
	REQUIRE(Command<Commands::BuildRail>::Do(DoCommandFlag::Execute, tile, RAILTYPE_RAIL, Track::Y, false).Succeeded());
	CHECK(GetTrackBits(tile).Test(Track::Y));
	REQUIRE(Command<Commands::RemoveRail>::Do(DoCommandFlag::Execute, tile, Track::Y).Succeeded());
	REQUIRE(Command<Commands::RemoveRail>::Do(DoCommandFlag::Execute, tile, Track::X).Succeeded());
	REQUIRE(IsTileType(tile, TileType::Clear));
	const TileIndex water = TileXY(21, ROW + 1);
	MakeSea(water);
	TileLoop_Water(water);
	CHECK(IsWaterTile(tile));
	CHECK_FALSE(train->vehstatus.Test(VehState::Crashed));
	CHECK(train->GetRailLocation() == Underground(21));
	CHECK(GetMetroTrackBits(train->GetRailLocation()).Test(Track::X));
}

TEST_CASE("A legacy rail bridge keeps the same travel time with metro track present", "[metro]")
{
	MetroFixture fixture;
	ResetMetroRail();
	MakeRailBridgeRamp(TrackTile(10), METRO_OWNER, 0, DiagDirection::SW, RAILTYPE_RAIL);
	MakeRailBridgeRamp(TrackTile(15), METRO_OWNER, 0, DiagDirection::NE, RAILTYPE_RAIL);
	for (uint x = 11; x < 15; ++x) SetBridgeMiddle(TrackTile(x), Axis::X);
	SECTION("Without metro rail") {}
	SECTION("With metro rail below the bridge") {
		REQUIRE(Command<Commands::BuildMetroTrack>::Do(DoCommandFlag::Execute, TrackTile(11), RAILTYPE_RAIL, Track::X).Succeeded());
	}
	Train *train = BuildConsist();
	bool used_wormhole = false;
	for (uint step = 0; step < 7 * TILE_SIZE; step++) {
		REQUIRE(TrainController(train, nullptr, false));
		used_wormhole |= train->track == Track::Wormhole;
	}
	CHECK(used_wormhole);
	CHECK(train->tile == TrackTile(16));
	CHECK(train->x_pos == 16 * static_cast<int>(TILE_SIZE));
	CHECK(train->GetMovingDirection() == Direction::SW);
	CHECK(AllPartsOn(train, RailLayer::Surface));
}

namespace {

void BuildSurfaceSignal(TileIndex tile, SignalType type, Trackdir direction)
{
	REQUIRE(Command<Commands::BuildSignal>::Do(DoCommandFlag::Execute, tile, TrackdirToTrack(direction), type,
			SignalVariant::Electric, false, false, false, type, type, 0, SignalAlongTrackdir(direction)).Succeeded());
}

void StartTrain(Train *train)
{
	REQUIRE(Command<Commands::StartStopVehicle>::Do(DoCommandFlag::Execute, train->index, false).Succeeded());
}

} // namespace

TEST_CASE("Contested metro junction reservations roll back and the waiting train proceeds", "[metro]")
{
	DepotRouteFixture fixture;
	Track other_branch = FindCurve(DiagDirection::NE, DiagDirection::SE);
	RailLocation junction_location{fixture.entry_curve, RailLayer::Underground};
	REQUIRE(Command<Commands::BuildMetroTrack>::Do(DoCommandFlag::Execute, fixture.entry_curve, RAILTYPE_RAIL, other_branch).Succeeded());

	const RailLocation west_signal = Underground(16);
	const RailLocation east_signal = Underground(20);
	REQUIRE(BuildMetroSignals(west_signal.tile, Track::X, SignalType::Path, 1).Succeeded());
	REQUIRE(BuildMetroSignals(east_signal.tile, Track::X, SignalType::Path, 2).Succeeded());
	BuildSurfaceSignal(east_signal.tile, SignalType::Block, Trackdir::X_NE);
	CHECK(IsRailSignalGreen({east_signal.tile}, Trackdir::X_NE));
	CHECK_FALSE(IsRailSignalGreen(east_signal, Trackdir::X_NE));
	Train *upper = AssembleConsist(TileXY(5, 7), DiagDirection::SW, 0);
	PlaceMovingEngine(upper, {TrackTile(21)}, 4);
	upper->vehstatus.Set(VehState::Stopped);
	upper->cur_speed = 0;
	REQUIRE(TryReserveRailTrack(upper->tile, Track::X));
	REQUIRE(TryReserveRailTrack(east_signal.tile, Track::X));
	REQUIRE(GetTrainForReservation(east_signal.tile, Track::X) == upper);

	Train *incumbent = AssembleConsist(fixture.west, DiagDirection::SW, 2);
	fixture.InsertDepotOrder(incumbent, 0, fixture.east);
	StartTrain(incumbent);
	for (int i = 0; i < 4000 && GetLayeredReservationOwner(junction_location, fixture.branch) != incumbent->index; ++i) CallVehicleTicks();
	REQUIRE(GetLayeredReservationOwner(junction_location, fixture.branch) == incumbent->index);
	REQUIRE(GetLayeredReservationOwner(junction_location, other_branch) == VehicleID::Invalid());
	incumbent->vehstatus.Set(VehState::Stopped);
	incumbent->cur_speed = 0;

	Train *waiting = AssembleConsist(TileXY(5, 6), DiagDirection::SW, 0);
	fixture.InsertDepotOrder(waiting, 0, fixture.east);
	PlaceMovingEngine(waiting, Underground(21), 1);
	waiting->direction = Direction::NE;
	waiting->dest_tile = fixture.east;
	const auto before = GetReservedTrackbits(junction_location);
	const Company *company = Company::Get(METRO_OWNER);
	const Money money = company->money;
	const uint infrastructure = company->infrastructure.rail[RAILTYPE_RAIL];
	CHECK(Command<Commands::RemoveMetroTrack>::Do(DoCommandFlag::Execute, junction_location.tile, fixture.branch).Failed());
	CHECK(company->money == money);
	CHECK(company->infrastructure.rail[RAILTYPE_RAIL] == infrastructure);
	CHECK(GetReservedTrackbits(junction_location) == before);
	for (int i = 0; i < 100; ++i) {
		/* This acquires the free east signal and intervening rail before encountering the incumbent. */
		const auto result = TryReserveLayeredSignal(waiting, Underground(21), Trackdir::X_NE, east_signal, Trackdir::X_NE);
		REQUIRE(result == false);
		CHECK(GetReservedTrackbits(east_signal).None());
		CHECK(GetReservedTrackbits(Underground(19)).None());
		CHECK_FALSE(IsRailSignalGreen(east_signal, Trackdir::X_NE));
		CHECK(IsRailSignalGreen({east_signal.tile}, Trackdir::X_NE));
		CHECK(GetReservedTrackbits(east_signal.tile).Test(Track::X));
		CHECK(GetReservedTrackbits(junction_location) == before);
		CHECK(GetLayeredReservationOwner(junction_location, fixture.branch) == incumbent->index);
		CHECK(GetLayeredReservationOwner(junction_location, other_branch) == VehicleID::Invalid());
	}
	const int waiting_x = 21 * TILE_SIZE;
	bool stopped = false;
	for (int i = 0; i < 150; ++i) {
		CallVehicleTicks();
		stopped |= waiting->cur_speed == 0;
		CHECK(waiting->x_pos >= waiting_x);
	}
	CHECK(waiting->x_pos == waiting_x);
	CHECK(stopped);
	CHECK_FALSE(waiting->vehstatus.Test(VehState::Crashed));
	incumbent->vehstatus.Reset(VehState::Stopped);
	bool saw_release = false;
	bool saw_waiting_owner = false;
	bool saw_independent_holds = false;
	for (int i = 0; i < 6000 && !AtDepot(waiting, fixture.east); ++i) {
		CallVehicleTicks();
		const VehicleID owner = GetLayeredReservationOwner(junction_location, fixture.branch);
		const VehicleID follower = GetLayeredReservationOwner(junction_location, other_branch);
		CHECK((owner == VehicleID::Invalid() || follower == VehicleID::Invalid()));
		if (owner == VehicleID::Invalid()) saw_release = true;
		if (follower == waiting->index) saw_waiting_owner = true;
		if (GetLayeredReservationOwner(east_signal, Track::X) == waiting->index) {
			saw_independent_holds = true;
			CHECK(GetTrainForReservation(east_signal.tile, Track::X) == upper);
			CHECK(IsRailSignalGreen({east_signal.tile}, Trackdir::X_NE));
		}
		for (const Train *part = incumbent; part != nullptr; part = part->Next()) {
			CHECK_FALSE(part->vehstatus.Test(VehState::Crashed));
			if (part->GetRailLocation() == junction_location) CHECK(owner == incumbent->index);
		}
		CHECK_FALSE(waiting->vehstatus.Test(VehState::Crashed));
	}
	CHECK(saw_release);
	CHECK(saw_waiting_owner);
	CHECK(saw_independent_holds);
	CHECK(AtDepot(waiting, fixture.east));
	CHECK(GetReservedTrackbits(junction_location).None());
}

TEST_CASE("Metro one-way signals reject wrong-way routes and turn trains back", "[metro]")
{
	DepotRouteFixture fixture;
	RailLocation location = Underground(20);
	REQUIRE(BuildMetroSignals(location.tile, Track::X, SignalType::PathOneWay, 1).Succeeded());
	CHECK(Company::Get(METRO_OWNER)->infrastructure.signal == 1);
	bool found = false;
	YapfMetroChooseTrack(METRO_OWNER, RailTypes{RAILTYPE_RAIL}, Underground(22), Trackdir::X_NE, Underground(19), found);
	CHECK_FALSE(found);
	YapfMetroChooseTrack(METRO_OWNER, RailTypes{RAILTYPE_RAIL}, Underground(19), Trackdir::X_SW, Underground(22), found);
	CHECK(found);
	Train *train = AssembleConsist(TileXY(5, 6), DiagDirection::SW, 0);
	PlaceMovingEngine(train, Underground(21), 1);
	train->direction = Direction::NE;
	bool stopped = false;
	/* Like surface rail, a train meeting the back of a one-way signal turns around instead of passing it. */
	for (int i = 0; i < 150; ++i) {
		CallVehicleTicks();
		stopped |= train->cur_speed == 0;
		CHECK(train->GetRailLocation() != location);
	}
	CHECK(stopped);
	CHECK(train->GetMovingFront()->GetMovingDirection() == Direction::SW);
	CHECK(GetReservedTrackbits(location).None());
	REQUIRE(Command<Commands::RemoveMetroSignal>::Do(DoCommandFlag::Execute, location.tile, Track::X).Succeeded());
	CHECK(Company::Get(METRO_OWNER)->infrastructure.signal == 0);
	YapfMetroChooseTrack(METRO_OWNER, RailTypes{RAILTYPE_RAIL}, Underground(22), Trackdir::X_NE, Underground(19), found);
	CHECK(found);
}

TEST_CASE("Layered path holds cross portals and remain until the tail clears", "[metro]")
{
	DepotRouteFixture fixture;
	BuildSurfaceSignal(TrackTile(9), SignalType::Path, Trackdir::X_SW);
	Train *train = AssembleConsist(fixture.west, DiagDirection::SW, 3);
	fixture.InsertDepotOrder(train, 0, fixture.east);
	StartTrain(train);
	RailLocation upper{TrackTile(12)};
	RailLocation lower = Underground(13);
	bool saw_path = false;
	bool saw_straddle = false;
	bool saw_tail_release = false;
	for (int i = 0; i < 6000 && !AtDepot(train, fixture.east); ++i) {
		CallVehicleTicks();
		const auto upper_owner = GetLayeredReservationOwner(upper, Track::X);
		const auto lower_owner = GetLayeredReservationOwner(lower, Track::X);
		saw_path |= upper_owner == train->index && lower_owner == train->index;
		if (train->GetMovingFront()->rail_layer == RailLayer::Underground && train->GetMovingBack()->rail_layer == RailLayer::Surface) {
			saw_straddle = true;
		}
		for (const Train *part = train; part != nullptr; part = part->Next()) {
			if (part->GetRailLocation() == upper) CHECK(upper_owner == train->index);
			if (part->GetRailLocation() == lower) CHECK(lower_owner == train->index);
		}
		if (train->GetMovingBack()->GetRailLocation() == Underground(14) &&
				upper_owner == VehicleID::Invalid() && lower_owner == VehicleID::Invalid()) saw_tail_release = true;
	}
	CHECK(saw_path);
	CHECK(saw_straddle);
	CHECK(saw_tail_release);
	CHECK(AtDepot(train, fixture.east));
	CHECK(GetReservedTrackbits(upper).None());
	CHECK(GetReservedTrackbits(lower).None());
	CHECK_FALSE(HasLayeredTrainReservation(train));
}

TEST_CASE("A train routed through the metro to a destination the surface cannot reach is not lost", "[metro]")
{
	DepotRouteFixture fixture;
	/* As in a common terminus: a return line joins just outside the depot, its one-way path
	 * signal facing the depot. The depot's block then has a junction and a path signal entry. */
	MakeRailNormal(TrackTile(5), METRO_OWNER, TrackBits{Track::X, Track::Right}, RAILTYPE_RAIL);
	MakeRailNormal(TileXY(5, ROW + 1), METRO_OWNER, Track::Left, RAILTYPE_RAIL);
	for (uint x = 6; x <= 8; ++x) MakeRailNormal(TileXY(x, ROW + 1), METRO_OWNER, Track::X, RAILTYPE_RAIL);
	BuildSurfaceSignal(TileXY(6, ROW + 1), SignalType::PathOneWay, Trackdir::X_NE);

	Train *train = AssembleConsist(fixture.west, DiagDirection::SW, 3);
	fixture.InsertDepotOrder(train, 0, fixture.east);
	StartTrain(train);
	bool left = false;
	bool ever_lost = false;
	for (int i = 0; i < 6000 && !AtDepot(train, fixture.east); ++i) {
		CallVehicleTicks();
		left |= !train->IsInDepot();
		ever_lost |= train->vehicle_flags.Test(VehicleFlag::PathfinderLost);
	}
	CHECK(left);
	CHECK(AtDepot(train, fixture.east));
	CHECK_FALSE(ever_lost);
}

TEST_CASE("A train leaves a depot through a path signal right in front of it into the metro", "[metro]")
{
	DepotRouteFixture fixture;
	BuildSurfaceSignal(TrackTile(4), SignalType::PathOneWay, Trackdir::X_SW);
	Train *train = AssembleConsist(fixture.west, DiagDirection::SW, 3);
	fixture.InsertDepotOrder(train, 0, fixture.east);
	StartTrain(train);
	bool left = false;
	bool ever_lost = false;
	for (int i = 0; i < 6000 && !AtDepot(train, fixture.east); ++i) {
		CallVehicleTicks();
		left |= !train->IsInDepot();
		ever_lost |= train->vehicle_flags.Test(VehicleFlag::PathfinderLost);
	}
	CHECK(left);
	CHECK(AtDepot(train, fixture.east));
	CHECK_FALSE(ever_lost);
	CHECK_FALSE(HasLayeredTrainReservation(train));
}

TEST_CASE("Underground path signals a reserving train has passed turn green once their block is empty", "[metro]")
{
	DepotRouteFixture fixture;
	const RailLocation first{TileXY(21, ROW + 2), RailLayer::Underground};
	const RailLocation second{TileXY(25, ROW + 2), RailLayer::Underground};
	REQUIRE(BuildMetroSignals(first.tile, Track::X, SignalType::PathOneWay, 1).Succeeded());
	REQUIRE(BuildMetroSignals(second.tile, Track::X, SignalType::PathOneWay, 1).Succeeded());
	REQUIRE(HasRailPathSignal(first, Trackdir::X_SW));
	REQUIRE(HasRailPathSignal(second, Trackdir::X_SW));

	Train *train = AssembleConsist(fixture.west, DiagDirection::SW, 3);
	fixture.InsertDepotOrder(train, 0, fixture.east);
	StartTrain(train);
	bool passed_second = false;
	for (int i = 0; i < 6000 && !AtDepot(train, fixture.east); ++i) {
		CallVehicleTicks();
		passed_second |= train->GetMovingBack()->GetRailLocation() == RailLocation{TileXY(26, ROW + 2), RailLayer::Underground};
	}
	REQUIRE(passed_second);
	REQUIRE(AtDepot(train, fixture.east));
	/* The block between the two signals is plain and empty, so its entry signal shows green, as on the surface. */
	CHECK(IsRailSignalGreen(first, Trackdir::X_SW));
}

TEST_CASE("An underground path signal turns green again after a train leaves a block that ends on a curve", "[metro]")
{
	DepotRouteFixture fixture;
	/* Build a one-way path signal facing the direction of travel. */
	auto build_signal = [](RailLocation location, Track track, Trackdir travel) {
		const Trackdir first = TrackToTrackdir(track);
		const Trackdir along = SignalAlongTrackdir(first) == KillFirstBit(SignalOnTrack(track)) ? first : ReverseTrackdir(first);
		REQUIRE(BuildMetroSignals(location.tile, track, SignalType::PathOneWay, travel == along ? 2 : 1).Succeeded());
		REQUIRE(HasRailPathSignal(location, travel));
	};
	const RailLocation entry{TileXY(18, ROW + 1), RailLayer::Underground};
	const RailLocation curve{TileXY(18, ROW + 2), RailLayer::Underground};
	const Track curve_track = FindCurve(DiagDirection::SE, DiagDirection::SW);
	build_signal(entry, Track::Y, Trackdir::Y_SE);
	build_signal(curve, curve_track, TrackEnterdirToTrackdir(curve_track, DiagDirection::SE));
	/* The block between them is the curve cell alone: plain, so the entry signal shows green. */
	REQUIRE(IsRailSignalGreen(entry, Trackdir::Y_SE));

	Train *train = AssembleConsist(fixture.west, DiagDirection::SW, 3);
	fixture.InsertDepotOrder(train, 0, fixture.east);
	StartTrain(train);
	bool saw_red = false;
	for (int i = 0; i < 6000 && !AtDepot(train, fixture.east); ++i) {
		CallVehicleTicks();
		saw_red |= !IsRailSignalGreen(entry, Trackdir::Y_SE);
	}
	REQUIRE(AtDepot(train, fixture.east));
	CHECK(saw_red);
	CHECK(IsRailSignalGreen(entry, Trackdir::Y_SE));
}

TEST_CASE("Connected surface block signals observe underground occupancy without aliasing", "[metro]")
{
	DepotRouteFixture fixture;
	RailLocation connected{TrackTile(9)};
	RailLocation independent{TrackTile(20)};
	BuildSurfaceSignal(connected.tile, SignalType::Block, Trackdir::X_SW);
	BuildSurfaceSignal(independent.tile, SignalType::Block, Trackdir::X_SW);
	REQUIRE(IsRailSignalGreen(connected, Trackdir::X_SW));
	REQUIRE(IsRailSignalGreen(independent, Trackdir::X_SW));

	for (uint x : {8, 9}) REQUIRE(Command<Commands::BuildMetroTrack>::Do(DoCommandFlag::Execute, TrackTile(x), RAILTYPE_RAIL, Track::X).Succeeded());
	Train *detached = AssembleConsist(TileXY(5, 7), DiagDirection::SW, 0);
	PlaceMovingEngine(detached, Underground(8), 14);
	for (int i = 0; i < 60 && detached->tile == TrackTile(8); ++i) CallVehicleTicks();
	REQUIRE(detached->GetRailLocation() == Underground(9));
	CHECK(IsRailSignalGreen(connected, Trackdir::X_SW));
	CHECK(IsRailSignalGreen(independent, Trackdir::X_SW));
	delete detached;

	Train *train = AssembleConsist(TileXY(5, 6), DiagDirection::SW, 0);
	PlaceMovingEngine(train, Underground(19), 14);
	for (int i = 0; i < 60 && train->tile == TrackTile(19); ++i) CallVehicleTicks();
	REQUIRE(train->GetRailLocation() == Underground(20));
	CHECK_FALSE(IsRailSignalGreen(connected, Trackdir::X_SW));
	CHECK(IsRailSignalGreen(independent, Trackdir::X_SW));
	delete train;
	CHECK(IsRailSignalGreen(connected, Trackdir::X_SW));
	CHECK(IsRailSignalGreen(independent, Trackdir::X_SW));
}

TEST_CASE("Reversal crash and consist removal abandon unused layered reservations", "[metro]")
{
	DepotRouteFixture fixture;
	RailLocation entry = Underground(16);
	RailLocation junction = Underground(18);
	REQUIRE(BuildMetroSignals(entry.tile, Track::X, SignalType::Path, 1).Succeeded());
	Train *train = AssembleConsist(fixture.west, DiagDirection::SW, 2);
	fixture.InsertDepotOrder(train, 0, fixture.east);
	StartTrain(train);
	for (int i = 0; i < 4000 && !HasLayeredTrainReservation(train); ++i) CallVehicleTicks();
	REQUIRE(GetLayeredReservationOwner(junction, fixture.branch) == train->index);
	SECTION("Reversal releases the planned but unoccupied junction") {
		REQUIRE(Command<Commands::ReverseTrainDirection>::Do(DoCommandFlag::Execute, train->index, false).Succeeded());
		CHECK_FALSE(HasLayeredReservation(junction));
	}
	SECTION("Crash releases its unoccupied route and protects the wreck until removal") {
		for (int i = 0; i < 200 && train->GetMovingFront()->GetRailLocation() != entry; ++i) CallVehicleTicks();
		REQUIRE(train->GetMovingFront()->GetRailLocation() == entry);
		train->Crash();
		CHECK_FALSE(HasLayeredReservation(junction));
		CHECK(GetLayeredReservationOwner(entry, Track::X) == train->index);
		CHECK(Command<Commands::RemoveMetroSignal>::Do(DoCommandFlag::Execute, entry.tile, Track::X).Failed());
		delete train;
		CHECK_FALSE(HasLayeredReservation(entry));
		CHECK(GetReservedTrackbits(entry).None());
	}
	SECTION("Removing a consist releases the plan and the entry rail") {
		delete train;
		CHECK_FALSE(HasLayeredReservation(junction));
		CHECK(GetReservedTrackbits(entry).None());
	}
	CHECK_FALSE(IsRailSignalGreen(entry, Trackdir::X_SW));
}

namespace {

void LoadStationTestLanguage()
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

struct PassengerFixture : MetroFixture {
	Town *west_town;
	Town *east_town;
	CargoType passengers;

	PassengerFixture()
	{
		_settings_game.vehicle.train_acceleration_model = AccelerationModel::Original;
		_settings_game.vehicle.smoke_amount = 0;
		_settings_game.difficulty.vehicle_breakdowns = VehicleBreakdowns::None;
		_settings_game.difficulty.train_flip_reverse_allowed = TrainFlipReversingAllowed::All;
		_settings_game.pf.reserve_paths = false;
		_settings_game.pf.yapf.max_search_nodes = 10000;
		_settings_game.station.station_spread = 12;
		_settings_game.economy.place_houses = PlaceHouses::AllowedConstructed;
		_settings_game.economy.town_cargogen_mode = TownCargoGenMode::Original;
		_settings_game.economy.inflation = false;
		_settings_game.economy.town_cargo_scale = 100;
		_settings_game.economy.industry_cargo_scale = 100;
		_settings_game.economy.cargo_aging_rate = 100;
		SetupCargoForClimate(LandscapeType::Temperate);
		FinaliseCargoArray();
		LoadStationTestLanguage();
		ResetHouses();
		StationClass::Reset();
		this->passengers = GetCargoTypeByLabel(CT_PASSENGERS);
		/* The headless fixture has no NewGRF loading pass. Resolve the stock labels as that pass does. */
		HouseSpec *house = HouseSpec::Get(0);
		for (uint i = 0; i < lengthof(house->accepts_cargo_label); ++i) {
			house->accepts_cargo[i] = GetCargoTypeByLabel(house->accepts_cargo_label[i]);
		}

		REQUIRE(Town::CanAllocateItem(2));
		this->west_town = Town::Create(TileXY(13, ROW + 4));
		this->west_town->name = "West";
		this->east_town = Town::Create(TileXY(25, ROW + 4));
		this->east_town->name = "East";
		InitializeBuildingCounts();
		RebuildTownKdtree();
		RebuildStationKdtree();
		RebuildViewportKdtree();
		Company::Get(METRO_OWNER)->money = 1000000;
	}

	StationID BuildPlatform(uint x, uint8_t length)
	{
		TileIndex tile = TrackTile(x);
		REQUIRE(Command<Commands::BuildMetroStation>::Do(DoCommandFlag::Execute, tile, RAILTYPE_RAIL, Axis::X, length, StationID::Invalid(), false).Succeeded());
		const StationID station = GetRailStationAt(Underground(x));
		REQUIRE(Station::IsValidID(station));
		return station;
	}

	void PlaceHouse(TileIndex tile)
	{
		/* Use a stock single-tile house that both produces and accepts passengers. */
		REQUIRE(Command<Commands::PlaceHouse>::Do(DoCommandFlag::Execute, tile, 0, true, false).Succeeded());
	}
};

void InsertStationOrder(Train *train, VehicleOrderID index, StationID station)
{
	Order order;
	order.MakeGoToStation(station);
	order.SetNonStopType(OrderNonStopFlag::NonStop);
	order.SetStopLocation(OrderStopLocation::Middle);
	REQUIRE(Command<Commands::InsertOrder>::Do(DoCommandFlag::Execute, train->index, index, order).Succeeded());
}

} // namespace

TEST_CASE("Scheduled underground trains carry town passengers for native revenue", "[metro]")
{
	PassengerFixture fixture;
	const StationID a = fixture.BuildPlatform(15, 2);
	const StationID b = fixture.BuildPlatform(22, 3);
	for (uint x : {11, 12, 13, 14, 24, 25, 26, 27}) {
		for (uint y : {ROW + 2, ROW + 3, ROW + 4}) fixture.PlaceHouse(TileXY(x, y));
	}
	CHECK(GetAcceptanceMask(Station::Get(a)).Test(fixture.passengers));
	CHECK(GetAcceptanceMask(Station::Get(b)).Test(fixture.passengers));
	BuildSurfaceSignal(TrackTile(9), SignalType::Path, Trackdir::X_SW);
	REQUIRE(BuildMetroSignals(TrackTile(19), Track::X, SignalType::Path, 3).Succeeded());
	Train *train = AssembleConsist(TrackTile(3), DiagDirection::SW, 1);
	REQUIRE(train->Last()->cargo_cap > 0);
	InsertStationOrder(train, 0, a);
	InsertStationOrder(train, 1, b);
	REQUIRE(AtDepot(train, TrackTile(3)));
	FinaliseCargoArray();
	InitializeSortedCargoSpecs();
	AutoRestoreBackup<Prices> prices(_price);
	InitializeEconomy();
	RecomputePrices();
	AutoRestoreBackup<GameMode> mode(_game_mode, GameMode::Normal);
	AutoRestoreBackup<TileIndex> tile_loop(_cur_tileloop_tile, TileIndex{1});
	StartTrain(train);

	const Company *company = Company::Get(METRO_OWNER);
	const Money baseline_revenue = company->yearly_expenses[0][ExpensesType::TrainRevenue];
	bool waiting_a = false, waiting_b = false, loaded = false, visited_a = false, visited_b = false;
	bool reserved_platform = false, paid = false;
	const auto start_date = TimerGameEconomy::date;
	constexpr int tick_limit = Ticks::DAY_TICKS * 30 * 12;
	for (int tick = 0; tick < tick_limit; ++tick) {
		TimerManager<TimerGameEconomy>::Elapsed({});
		TimerManager<TimerGameTick>::Elapsed(1);
		RunTileLoop();
		CallVehicleTicks();
		CHECK_FALSE(train->vehstatus.Test(VehState::Crashed));
		waiting_a |= Station::Get(a)->goods[fixture.passengers].AvailableCount() > 0;
		waiting_b |= Station::Get(b)->goods[fixture.passengers].AvailableCount() > 0;
		loaded |= train->Last()->cargo.StoredCount() > 0;
		reserved_platform |= GetLayeredReservationOwner(Underground(15), Track::X) == train->index &&
			GetLayeredReservationOwner(Underground(16), Track::X) == train->index;
		if (train->current_order.IsType(OT_LOADING)) {
			StationID current = train->last_station_visited;
			CHECK(GetRailStationAt(train->GetMovingFront()->GetRailLocation()) == current);
			CHECK((current == a || current == b));
			visited_a |= current == a;
			visited_b |= current == b;
		}
		paid = company->yearly_expenses[0][ExpensesType::TrainRevenue] < baseline_revenue;
		if (waiting_a && waiting_b && loaded && visited_a && visited_b && paid) break;
	}
	const auto elapsed_days = TimerGameEconomy::date.base() - start_date.base();
	const auto passengers_delivered = company->cur_economy.delivered_cargo[fixture.passengers];
	const Money revenue = baseline_revenue - company->yearly_expenses[0][ExpensesType::TrainRevenue];
	CAPTURE(train->GetMovingFront()->tile.base(), train->GetMovingFront()->rail_layer,
			train->last_station_visited.base(), elapsed_days, passengers_delivered, revenue.base());
	CHECK(waiting_a);
	CHECK(waiting_b);
	CHECK(loaded);
	CHECK(visited_a);
	CHECK(visited_b);
	CHECK(paid);
	CHECK(reserved_platform);
	CHECK(passengers_delivered > 0);
	CHECK(revenue > 0);
	CHECK(elapsed_days > 0);
	CHECK(elapsed_days <= 360);
	CHECK(train->GetOrder(0)->GetDestination() == a);
	CHECK(train->GetOrder(1)->GetDestination() == b);
	CHECK(Station::Get(a)->goods[fixture.passengers].status.Test(GoodsEntry::State::Rating));
	CHECK(Station::Get(b)->goods[fixture.passengers].status.Test(GoodsEntry::State::Rating));

	REQUIRE(paid);
	const size_t nearby_count = fixture.west_town->stations_near.size();
	REQUIRE(fixture.west_town->stations_near.contains(Station::Get(a)));
	for (int i = 0; i < 4000 && Command<Commands::RemoveMetroStation>::Do(DoCommandFlag::QueryCost, TrackTile(16), TrackTile(15), true).Failed(); ++i) {
		CallVehicleTicks();
	}
	REQUIRE(Command<Commands::RemoveMetroStation>::Do(DoCommandFlag::Execute, TrackTile(16), TrackTile(15), true).Succeeded());
	CHECK(fixture.west_town->stations_near.size() + 1 == nearby_count);
	/* Like a surface station, the empty station stays a while as a sign before it is deleted with its orders. */
	CHECK_FALSE(Station::Get(a)->IsInUse());
	CHECK(train->GetOrder(0)->GetDestination() == a);
	delete Station::Get(a);
	CHECK(train->GetOrder(0)->IsType(OT_DUMMY));
	CHECK(train->GetOrder(1)->GetDestination() == b);
	CHECK(GetAcceptanceMask(Station::Get(b)).Test(fixture.passengers));
}

TEST_CASE("Metro platform stopping follows the ordered layer and platform length", "[metro]")
{
	PassengerFixture fixture;
	const StationID underground = fixture.BuildPlatform(22, 2);
	REQUIRE(Command<Commands::BuildRailStation>::Do(DoCommandFlag::Execute, TrackTile(22), RAILTYPE_RAIL, Axis::X, 1, 3,
		StationClassID{0}, 0, StationID::Invalid(), true).Succeeded());
	const StationID surface = GetRailStationAt({TrackTile(22)});
	REQUIRE(Station::IsValidID(surface));
	CHECK(surface != underground);
	CHECK(GetRailPlatformLength({TrackTile(22)}) == 3);
	CHECK(GetRailPlatformLength(Underground(22)) == 2);

	StationID order = underground;
	TileIndex depot = TrackTile(3);
	DiagDirection approach = DiagDirection::SW;
	int wagons = 1;
	SECTION("The upper train calls at the surface platform") {
		depot = TrackTile(16);
		order = surface;
	}
	SECTION("The shorter lower train calls at its underground platform") {}
	SECTION("The longer lower train arrives through the east portal") {
		wagons = 5;
		for (uint x = 27; x <= 28; ++x) MakeRailNormal(TrackTile(x), METRO_OWNER, Track::X, RAILTYPE_RAIL);
		MakeMetroPortalHillside(TrackTile(27), DiagDirection::NE);
		REQUIRE(Command<Commands::BuildMetroPortal>::Do(DoCommandFlag::Execute, TrackTile(27), DiagDirection::NE).Succeeded());
		REQUIRE(BuildMetroSignals(TrackTile(25), Track::X, SignalType::Path, 2).Succeeded());
		depot = TrackTile(29);
		approach = DiagDirection::NE;
	}
	Train *train = AssembleConsist(depot, approach, wagons);
	InsertStationOrder(train, 0, order);
	StartTrain(train);
	for (int i = 0; i < 6000 && !train->current_order.IsType(OT_LOADING); ++i) CallVehicleTicks();
	REQUIRE(train->current_order.IsType(OT_LOADING));
	CHECK(train->last_station_visited == order);
	const Train *front = train->GetMovingFront();
	CHECK(front->GetMovingDirection() == DiagDirToDir(approach));
	CHECK(GetRailStationAt(front->GetRailLocation()) == order);
	if (order == surface) {
		CHECK(front->rail_layer == RailLayer::Surface);
	} else {
		CHECK(front->rail_layer == RailLayer::Underground);
		CHECK(front->tile == TrackTile(wagons == 5 ? 22 : 23));
		if (wagons == 5) {
			CHECK(GetRailStationAt(train->GetMovingBack()->GetRailLocation()) == StationID::Invalid());
			CHECK(GetLayeredReservationOwner(front->GetRailLocation(), Track::X) == train->index);
		}
	}
	CHECK_FALSE(Station::Get(order == surface ? underground : surface)->had_vehicle_of_type.Test(StationVehicleType::Train));
	if (order == underground) {
		CHECK(Command<Commands::RemoveMetroStation>::Do(DoCommandFlag::Execute, TrackTile(22), TrackTile(22), true).Failed());
	} else {
		REQUIRE(Command<Commands::RemoveMetroStation>::Do(DoCommandFlag::Execute, TrackTile(23), TrackTile(22), true).Succeeded());
		CHECK(GetRailStationAt({TrackTile(22)}) == surface);
		CHECK(Station::Get(surface)->loading_vehicles.front() == train);
	}
}

TEST_CASE("Projected catchment tracks new houses and station demolition", "[metro]")
{
	PassengerFixture fixture;
	_settings_game.station.modified_catchment = GENERATE(false, true);
	const auto start_tiles = Company::Get(METRO_OWNER)->infrastructure.station;
	const auto quote = Command<Commands::BuildMetroStation>::Do(DoCommandFlag::QueryCost, TrackTile(15), RAILTYPE_RAIL, Axis::X, 1, StationID::Invalid(), false);
	REQUIRE(quote.Succeeded());
	CHECK(Station::GetNumItems() == 0);
	CHECK(Company::Get(METRO_OWNER)->infrastructure.station == start_tiles);
	StationID id = fixture.BuildPlatform(15, 1);
	Station *station = Station::Get(id);
	CHECK(station->spread.Contains(TrackTile(15)));
	CHECK(station->train_station.IsEmpty());
	CHECK(station->TileIsInCatchment(TileXY(15, ROW + 4)));
	CHECK_FALSE(station->TileIsInCatchment(TileXY(15, ROW + 5)));
	CHECK_FALSE(fixture.west_town->stations_near.contains(station));
	CHECK_FALSE(GetAcceptanceMask(station).Test(fixture.passengers));

	fixture.PlaceHouse(TileXY(15, ROW + 5));
	CHECK_FALSE(fixture.west_town->stations_near.contains(station));
	const TileIndex inside = TileXY(15, ROW + 2);
	fixture.PlaceHouse(inside);
	CHECK(fixture.west_town->stations_near.contains(station));
	CHECK(GetAcceptanceMask(station).Test(fixture.passengers));
	ClearTownHouse(fixture.west_town, inside);
	CHECK_FALSE(fixture.west_town->stations_near.contains(station));
	for (uint x : {13, 14, 15, 16}) fixture.PlaceHouse(TileXY(x, ROW + 4));
	CHECK(fixture.west_town->stations_near.contains(station));
	CHECK(GetAcceptanceMask(station).Test(fixture.passengers));
	for (uint x : {13, 14, 15, 16}) ClearTownHouse(fixture.west_town, TileXY(x, ROW + 4));
	CHECK_FALSE(fixture.west_town->stations_near.contains(station));
	CHECK_FALSE(GetAcceptanceMask(station).Test(fixture.passengers));

	Train *train = AssembleConsist(TrackTile(3), DiagDirection::SW, 0);
	InsertStationOrder(train, 0, id);
	REQUIRE(Command<Commands::RemoveMetroStation>::Do(DoCommandFlag::Execute, TrackTile(15), TrackTile(15), true).Succeeded());
	CHECK_FALSE(station->IsInUse());
	CHECK_FALSE(station->facilities.Test(StationFacility::Train));
	CHECK(station->metro_platform.IsEmpty());
	CHECK_FALSE(station->TileIsInCatchment(TileXY(15, ROW + 2)));
	delete station;
	CHECK(train->GetOrder(0)->IsType(OT_DUMMY));
	CHECK(GetRailStationAt(Underground(15)) == StationID::Invalid());
	CHECK(GetMetroTrackBits(Underground(15)) == Track::X);
	CHECK(Company::Get(METRO_OWNER)->infrastructure.station == start_tiles);
}

TEST_CASE("Metro platform ownership and station infrastructure survive company transfer", "[metro]")
{
	PassengerFixture fixture;
	StationID id = fixture.BuildPlatform(15, 2);
	const TileIndex fresh = TileXY(32, ROW + 8);
	const TileIndex fresh_end = TileXY(32, ROW + 9);
	REQUIRE(Command<Commands::BuildMetroStation>::Do(DoCommandFlag::Execute, fresh, RAILTYPE_RAIL, Axis::Y, 2, StationID::Invalid(), false).Succeeded());
	RailLocation fresh_rail{fresh_end, RailLayer::Underground};
	CHECK(GetRailPlatformLength(fresh_rail) == 2);
	CHECK(GetMetroTrackBits(fresh_rail) == Track::Y);
	REQUIRE(Command<Commands::RemoveMetroStation>::Do(DoCommandFlag::Execute, fresh_end, fresh, false).Succeeded());
	CHECK_FALSE(HasMetroTrack(fresh));
	CHECK_FALSE(HasMetroTrack(fresh_end));

	AfterLoadCompanyStats(); // The fixture lays the surface approach directly on the map.
	const auto rail_units = Company::Get(METRO_OWNER)->infrastructure.rail[RAILTYPE_RAIL];
	REQUIRE(Company::CanAllocateItem());
	Company *buyer = Company::Create();
	ChangeOwnershipOfCompanyItems(METRO_OWNER, buyer->index);
	CHECK(Station::Get(id)->owner == buyer->index);
	CHECK(GetMetroRailOwner(Underground(15)) == buyer->index);
	CHECK(buyer->infrastructure.station == 2);
	CHECK(buyer->infrastructure.rail[RAILTYPE_RAIL] == rail_units);
	CHECK(Command<Commands::RemoveMetroStation>::Do(DoCommandFlag::Execute, TrackTile(15), TrackTile(15), false).Failed());

	ChangeOwnershipOfCompanyItems(buyer->index, INVALID_OWNER);
	CHECK_FALSE(Station::IsValidID(id));
	CHECK(GetRailStationAt(Underground(15)) == StationID::Invalid());
	CHECK(buyer->infrastructure.station == 0);
	CHECK(buyer->infrastructure.rail[RAILTYPE_RAIL] == 0);
}

TEST_CASE("Underground block signals take their aspect from the block ahead", "[metro]")
{
	MetroFixture fixture;
	const RailLocation signal = Underground(20);
	REQUIRE(BuildMetroSignals(signal.tile, Track::X, SignalType::Block, 3).Succeeded());
	CHECK(GetRailSignalType(signal, Track::X) == SignalType::Block);
	CHECK(Company::Get(METRO_OWNER)->infrastructure.signal == 2);
	CHECK(IsRailSignalGreen(signal, Trackdir::X_NE));
	CHECK(IsRailSignalGreen(signal, Trackdir::X_SW));

	/* A train in the block towards the portal turns the signal leading into it red, and only that one. */
	Train *train = AssembleConsist(TileXY(5, 6), DiagDirection::SW, 0);
	PlaceMovingEngine(train, Underground(17), 8);
	train->vehstatus.Set(VehState::Stopped);
	train->cur_speed = 0;
	UpdateSignalsOnSegment(Underground(17), DiagDirection::SW, METRO_OWNER);
	CHECK_FALSE(IsRailSignalGreen(signal, Trackdir::X_NE));
	CHECK(IsRailSignalGreen(signal, Trackdir::X_SW));
	CHECK(GetMetroTrackStatus(signal).signals.Test(Trackdir::X_NE));

	/* The back of a block signal stops traffic, as on the surface. */
	REQUIRE(Command<Commands::BuildMetroSignal>::Do(DoCommandFlag::Execute, signal.tile, Track::X, SignalType::Block, SignalVariant::Electric,
			false, false, false, SignalType::Block, SignalType::Block, 0, 0).Succeeded());
	CHECK(HasRailSignal(signal, Trackdir::X_NE));
	CHECK_FALSE(HasRailSignal(signal, Trackdir::X_SW));
	CHECK(IsRailOnewaySignalBlocking(signal, Trackdir::X_SW));
	CHECK(Company::Get(METRO_OWNER)->infrastructure.signal == 1);
}

TEST_CASE("Underground signals cycle, convert and change variant like surface signals", "[metro]")
{
	MetroFixture fixture;
	const RailLocation signal = Underground(20);
	auto build = [&](SignalType type, SignalVariant variant, bool convert, bool ctrl) {
		return Command<Commands::BuildMetroSignal>::Do(DoCommandFlag::Execute, signal.tile, Track::X, type, variant, convert, false, ctrl,
				SignalType::Path, SignalType::PathOneWay, 0, 0);
	};
	REQUIRE(build(SignalType::Path, SignalVariant::Electric, false, false).Succeeded());
	/* A new path signal faces one way only. */
	CHECK(GetMetroTrackStatus(signal).trackdirs.Test(Trackdir::X_NE));
	CHECK(HasRailSignal(signal, Trackdir::X_NE) != HasRailSignal(signal, Trackdir::X_SW));
	const bool first_ne = HasRailSignal(signal, Trackdir::X_NE);
	REQUIRE(build(SignalType::Path, SignalVariant::Electric, false, false).Succeeded());
	CHECK(HasRailSignal(signal, Trackdir::X_NE) != first_ne);

	REQUIRE(build(SignalType::Path, SignalVariant::Electric, false, true).Succeeded());
	CHECK(GetRailSignalType(signal, Track::X) == SignalType::PathOneWay);
	REQUIRE(build(SignalType::Combo, SignalVariant::Electric, true, false).Succeeded());
	CHECK(GetRailSignalType(signal, Track::X) == SignalType::Combo);
	REQUIRE(build(SignalType::Combo, SignalVariant::Electric, true, true).Succeeded());
	CHECK(GetMetroCell(signal.tile)->GetSignalVariant(Track::X) == SignalVariant::Semaphore);
	CHECK(build(SignalType::Block, SignalVariant::Electric, true, false).Succeeded());
	CHECK(GetRailSignalType(signal, Track::X) == SignalType::Block);
	CHECK(GetMetroCell(signal.tile)->GetSignalVariant(Track::X) == SignalVariant::Electric);

	CHECK(Command<Commands::RemoveMetroSignal>::Do(DoCommandFlag::Execute, signal.tile, Track::X).Succeeded());
	CHECK_FALSE(GetMetroCell(signal.tile)->HasSignalOnTrack(Track::X));
	CHECK(Command<Commands::RemoveMetroSignal>::Do(DoCommandFlag::Execute, signal.tile, Track::X).Failed());
	CHECK(build(SignalType::Block, SignalVariant::Electric, true, false).Failed());
	CHECK(Company::Get(METRO_OWNER)->infrastructure.signal == 0);
}

TEST_CASE("Underground presignals follow their exits", "[metro]")
{
	MetroFixture fixture;
	const RailLocation entry = Underground(21);
	const RailLocation exit = Underground(18);
	REQUIRE(BuildMetroSignals(entry.tile, Track::X, SignalType::Entry, 2).Succeeded());
	REQUIRE(BuildMetroSignals(exit.tile, Track::X, SignalType::Exit, 2).Succeeded());
	CHECK(IsRailSignalGreen(exit, Trackdir::X_NE));
	CHECK(IsRailSignalGreen(entry, Trackdir::X_NE));

	/* A train beyond the only exit turns it red, and the entry follows although its own block is empty. */
	Train *train = AssembleConsist(TileXY(5, 6), DiagDirection::SW, 0);
	PlaceMovingEngine(train, Underground(16), 8);
	train->vehstatus.Set(VehState::Stopped);
	train->cur_speed = 0;
	UpdateSignalsOnSegment(Underground(16), DiagDirection::SW, METRO_OWNER);
	CHECK_FALSE(IsRailSignalGreen(exit, Trackdir::X_NE));
	CHECK_FALSE(IsRailSignalGreen(entry, Trackdir::X_NE));
}

TEST_CASE("Trains wait at a red underground block signal and go on when it clears", "[metro]")
{
	MetroFixture fixture;
	_settings_game.difficulty.vehicle_breakdowns = VehicleBreakdowns::None;
	const RailLocation signal = Underground(20);
	REQUIRE(BuildMetroSignals(signal.tile, Track::X, SignalType::Block, 2).Succeeded());

	Train *blocker = AssembleConsist(TileXY(5, 6), DiagDirection::SW, 0);
	PlaceMovingEngine(blocker, Underground(16), 8);
	blocker->vehstatus.Set(VehState::Stopped);
	blocker->cur_speed = 0;
	UpdateSignalsOnSegment(Underground(16), DiagDirection::SW, METRO_OWNER);
	REQUIRE_FALSE(IsRailSignalGreen(signal, Trackdir::X_NE));

	Train *train = AssembleConsist(TileXY(6, 6), DiagDirection::SW, 0);
	PlaceMovingEngine(train, Underground(23), 8);
	train->direction = Direction::NE;
	for (int i = 0; i < 400; ++i) {
		CallVehicleTicks();
		REQUIRE(train->GetRailLocation() != signal);
	}
	CHECK(train->GetRailLocation() == Underground(21));
	CHECK(train->cur_speed == 0);

	/* The blocker leaves the block: the signal clears and the waiting train passes it. */
	blocker->tile = TileXY(5, 6);
	blocker->rail_layer = RailLayer::Surface;
	blocker->x_pos = TileX(blocker->tile) * TILE_SIZE + 8;
	blocker->y_pos = TileY(blocker->tile) * TILE_SIZE + 8;
	blocker->UpdatePosition();
	UpdateSignalsOnSegment(Underground(16), DiagDirection::SW, METRO_OWNER);
	CHECK(IsRailSignalGreen(signal, Trackdir::X_NE));
	bool passed = false;
	for (int i = 0; i < 400 && !passed; ++i) {
		CallVehicleTicks();
		passed = train->GetRailLocation() == Underground(19);
	}
	CHECK(passed);
}

TEST_CASE("Underground block signals turn red as a train enters their block and green once it has left", "[metro]")
{
	MetroFixture fixture;
	_settings_game.difficulty.vehicle_breakdowns = VehicleBreakdowns::None;
	const RailLocation first = Underground(21);
	const RailLocation second = Underground(17);
	REQUIRE(BuildMetroSignals(first.tile, Track::X, SignalType::Block, 2).Succeeded());
	REQUIRE(BuildMetroSignals(second.tile, Track::X, SignalType::Block, 2).Succeeded());
	REQUIRE(IsRailSignalGreen(first, Trackdir::X_NE));
	REQUIRE(IsRailSignalGreen(second, Trackdir::X_NE));

	Train *train = AssembleConsist(TileXY(6, 6), DiagDirection::SW, 0);
	PlaceMovingEngine(train, Underground(24), 8);
	train->direction = Direction::NE;
	for (Train *u = train->Next(); u != nullptr; u = u->Next()) {
		PlaceMovingEngine(u, Underground(25), 8);
		u->direction = Direction::NE;
	}

	/* Each signal turns red the moment the front reaches it, as on the surface. */
	auto run_until = [&](auto done) {
		for (int i = 0; i < 2000; ++i) {
			if (done()) return true;
			CallVehicleTicks();
		}
		return done();
	};
	REQUIRE(run_until([&] { return train->GetRailLocation() == first; }));
	CHECK_FALSE(IsRailSignalGreen(first, Trackdir::X_NE));

	/* Once the whole train has passed the second signal, the block behind it is empty again. */
	REQUIRE(run_until([&] { return train->Last()->GetRailLocation() == Underground(16); }));
	CHECK(IsRailSignalGreen(first, Trackdir::X_NE));
	CHECK_FALSE(IsRailSignalGreen(second, Trackdir::X_NE));
}

TEST_CASE("Underground path signals into a plain block turn green again once a train has left it", "[metro]")
{
	MetroFixture fixture;
	_settings_game.difficulty.vehicle_breakdowns = VehicleBreakdowns::None;
	const RailLocation first = Underground(21);
	const RailLocation second = Underground(17);
	REQUIRE(BuildMetroSignals(first.tile, Track::X, SignalType::PathOneWay, 2).Succeeded());
	REQUIRE(BuildMetroSignals(second.tile, Track::X, SignalType::PathOneWay, 2).Succeeded());
	/* Like surface path signals, they show green into a free block without junctions. */
	REQUIRE(IsRailSignalGreen(first, Trackdir::X_NE));
	REQUIRE(IsRailSignalGreen(second, Trackdir::X_NE));

	Train *train = AssembleConsist(TileXY(6, 6), DiagDirection::SW, 0);
	PlaceMovingEngine(train, Underground(24), 8);
	train->direction = Direction::NE;
	for (Train *u = train->Next(); u != nullptr; u = u->Next()) {
		PlaceMovingEngine(u, Underground(25), 8);
		u->direction = Direction::NE;
	}

	auto run_until = [&](auto done) {
		for (int i = 0; i < 2000; ++i) {
			if (done()) return true;
			CallVehicleTicks();
		}
		return done();
	};
	REQUIRE(run_until([&] { return train->GetRailLocation() == Underground(19); }));
	CHECK_FALSE(IsRailSignalGreen(first, Trackdir::X_NE));

	/* Once the whole train has passed the second signal, the block behind it is empty again. */
	REQUIRE(run_until([&] { return train->Last()->GetRailLocation() == Underground(15); }));
	CHECK(IsRailSignalGreen(first, Trackdir::X_NE));
}

TEST_CASE("Underground path signals clear before a train reaches them, so it does not brake", "[metro]")
{
	MetroFixture fixture;
	_settings_game.difficulty.vehicle_breakdowns = VehicleBreakdowns::None;
	_settings_game.pf.path_backoff_interval = 20;
	const RailLocation signal = Underground(20);
	/* A junction beyond the signal keeps it red until a train reserves a path. */
	REQUIRE(Command<Commands::BuildMetroTrack>::Do(DoCommandFlag::Execute, TrackTile(18), RAILTYPE_RAIL, Track::Upper).Succeeded());
	REQUIRE(BuildMetroSignals(signal.tile, Track::X, SignalType::PathOneWay, 2).Succeeded());
	REQUIRE(HasRailPathSignal(signal, Trackdir::X_NE));
	REQUIRE_FALSE(IsRailSignalGreen(signal, Trackdir::X_NE));

	Train *train = AssembleConsist(TileXY(6, 6), DiagDirection::SW, 0);
	PlaceMovingEngine(train, Underground(24), 8);
	train->direction = Direction::NE;
	train->cur_speed = 0;

	bool green_before = false;
	int slowest_near_signal = INT_MAX;
	for (int i = 0; i < 2000 && train->GetRailLocation() != signal; ++i) {
		CallVehicleTicks();
		if (train->GetRailLocation() == Underground(21)) {
			green_before |= IsRailSignalGreen(signal, Trackdir::X_NE);
			slowest_near_signal = std::min<int>(slowest_near_signal, train->cur_speed);
		}
	}
	REQUIRE(train->GetRailLocation() == signal);
	CHECK(green_before);
	CHECK_FALSE(train->vehstatus.Test(VehState::TrainSlowing));
	CHECK(slowest_near_signal > 30);
}

TEST_CASE("Dragging places and removes underground signals at the chosen spacing", "[metro]")
{
	MetroFixture fixture;
	REQUIRE(Command<Commands::BuildMetroSignalLong>::Do(DoCommandFlag::Execute, TrackTile(15), TrackTile(25), Track::X,
			SignalType::Block, SignalVariant::Semaphore, false, false, false, 2).Succeeded());
	uint count = 0;
	for (uint x = 15; x <= 25; ++x) {
		const MetroCell *cell = GetMetroCell(TrackTile(x));
		bool has = cell->HasSignalOnTrack(Track::X);
		CHECK(has == ((x - 15) % 2 == 0));
		if (has) {
			CHECK(cell->GetSignalVariant(Track::X) == SignalVariant::Semaphore);
			count++;
		}
	}
	CHECK(count == 6);
	CHECK(Company::Get(METRO_OWNER)->infrastructure.signal == 12);

	/* Autofill follows the track to its end in the dragged direction. */
	REQUIRE(Command<Commands::RemoveMetroSignalLong>::Do(DoCommandFlag::Execute, TrackTile(15), TrackTile(16), Track::X, true).Succeeded());
	CHECK(Company::Get(METRO_OWNER)->infrastructure.signal == 0);
}

TEST_CASE("Underground track takes every rail type and converts like surface track", "[metro]")
{
	MetroFixture fixture;
	Company *company = Company::Get(METRO_OWNER);
	company->avail_railtypes = RailTypes{RAILTYPE_RAIL, RAILTYPE_ELECTRIC, RAILTYPE_MONO, RAILTYPE_MAGLEV};

	/* Each rail type can be laid underground and is counted under its own type. */
	for (RailType rt : {RAILTYPE_ELECTRIC, RAILTYPE_MONO, RAILTYPE_MAGLEV}) {
		const TileIndex tile = TileXY(30 + to_underlying(rt), ROW + 4);
		REQUIRE(Command<Commands::BuildMetroTrack>::Do(DoCommandFlag::Execute, tile, rt, Track::X).Succeeded());
		CHECK(GetMetroRailType({tile, RailLayer::Underground}) == rt);
		CHECK(company->infrastructure.rail[rt] == 1);
	}

	/* Incompatible types cannot share a cell, while electric track upgrades a plain rail cell. */
	CHECK(Command<Commands::BuildMetroTrack>::Do(DoCommandFlag::Execute, TrackTile(20), RAILTYPE_MONO, Track::Y).Failed());
	REQUIRE(Command<Commands::BuildMetroTrack>::Do(DoCommandFlag::Execute, TrackTile(21), RAILTYPE_ELECTRIC, Track::Y).Succeeded());
	CHECK(GetMetroRailType(Underground(21)) == RAILTYPE_ELECTRIC);
	CHECK(company->infrastructure.rail[RAILTYPE_ELECTRIC] == 1 + 4);

	/* Converting an area changes every underground cell in it, and leaves the surface alone. */
	REQUIRE(Command<Commands::ConvertMetroRail>::Do(DoCommandFlag::Execute, TrackTile(25), TrackTile(14), RAILTYPE_MAGLEV, false).Succeeded());
	for (uint x = 14; x <= 25; ++x) CHECK(GetMetroRailType(Underground(x)) == RAILTYPE_MAGLEV);
	CHECK(GetRailType(TrackTile(20)) == RAILTYPE_RAIL);
	CHECK(company->infrastructure.rail[RAILTYPE_ELECTRIC] == 1);
	/* Its own cell, eleven plain cells, and the crossing cell, which counts four pieces. */
	CHECK(company->infrastructure.rail[RAILTYPE_MAGLEV] == 1 + 11 + 4);
	CHECK(Command<Commands::ConvertMetroRail>::Do(DoCommandFlag::Execute, TrackTile(25), TrackTile(14), RAILTYPE_MAGLEV, false).Failed());

	/* Converting a portal head on the surface converts its ramp with it, and a portal takes its head's type. */
	const MetroPortal *portal = GetMetroPortalAt(TrackTile(12));
	REQUIRE(portal != nullptr);
	REQUIRE(Command<Commands::ConvertRail>::Do(DoCommandFlag::Execute, TrackTile(12), TrackTile(12), RAILTYPE_ELECTRIC, false).Succeeded());
	CHECK(GetRailType(TrackTile(12)) == RAILTYPE_ELECTRIC);
	CHECK(GetMetroRailType({portal->underground, RailLayer::Underground}) == RAILTYPE_ELECTRIC);
	REQUIRE(Command<Commands::RemoveMetroPortal>::Do(DoCommandFlag::Execute, TrackTile(12)).Succeeded());
	REQUIRE(Command<Commands::BuildMetroPortal>::Do(DoCommandFlag::Execute, TrackTile(12), DiagDirection::SW).Succeeded());
	CHECK(GetMetroRailType({GetMetroPortalAt(TrackTile(12))->underground, RailLayer::Underground}) == RAILTYPE_ELECTRIC);

	/* A train underground uses the rail type of the cell it is on. */
	Train *train = AssembleConsist(TileXY(5, 6), DiagDirection::SW, 0);
	PlaceMovingEngine(train, Underground(20), 8);
	CHECK(train->GetCurrentRailType() == RAILTYPE_MAGLEV);
	CHECK(train->GetLayerRailType() == RAILTYPE_MAGLEV);
}

TEST_CASE("Underground platforms join, extend and leave stations like surface platforms", "[metro]")
{
	PassengerFixture fixture;
	const auto start_tiles = Company::Get(METRO_OWNER)->infrastructure.station;
	const StationID a = fixture.BuildPlatform(15, 2);

	/* A platform built on in line joins the station as one longer platform. */
	CHECK(fixture.BuildPlatform(17, 2) == a);
	CHECK(GetRailPlatformLength(Underground(15)) == 4);
	CHECK(Station::Get(a)->metro_platform.tile == TrackTile(15));
	CHECK(Station::Get(a)->metro_platform.w == 4);
	CHECK(Company::Get(METRO_OWNER)->infrastructure.station == start_tiles + 4);

	/* A surface platform over it joins the same station; the station keeps its trains when the surface part goes. */
	REQUIRE(Command<Commands::BuildRailStation>::Do(DoCommandFlag::Execute, TrackTile(17), RAILTYPE_RAIL, Axis::X, 1, 3,
		StationClassID{0}, 0, StationID::Invalid(), false).Succeeded());
	CHECK(GetRailStationAt({TrackTile(19)}) == a);
	CHECK(GetRailPlatformLength({TrackTile(17)}) == 3);
	CHECK(Station::Get(a)->GetTileArea(StationType::Rail).w == 5);
	REQUIRE(Command<Commands::RemoveFromRailStation>::Do(DoCommandFlag::Execute, TrackTile(17), TrackTile(19), true).Succeeded());
	CHECK(Station::Get(a)->train_station.IsEmpty());
	CHECK(Station::Get(a)->facilities.Test(StationFacility::Train));
	CHECK(Station::Get(a)->IsInUse());
	CHECK(Station::Get(a)->spread.tile == TrackTile(15));
	CHECK(Station::Get(a)->spread.w == 4);

	/* Removing tiles shortens the platform and shrinks the station's bounds. */
	REQUIRE(Command<Commands::RemoveMetroStation>::Do(DoCommandFlag::Execute, TrackTile(15), TrackTile(15), true).Succeeded());
	CHECK(GetRailPlatformLength(Underground(16)) == 3);
	CHECK(Station::Get(a)->metro_platform.tile == TrackTile(16));
	CHECK(Station::Get(a)->metro_platform.w == 3);
	CHECK(Station::Get(a)->spread.tile == TrackTile(16));
	CHECK(Company::Get(METRO_OWNER)->infrastructure.station == start_tiles + 3);

	/* With Ctrl a part next to a station is a station of its own, and the platforms stay apart. */
	REQUIRE(Command<Commands::BuildMetroStation>::Do(DoCommandFlag::Execute, TrackTile(19), RAILTYPE_RAIL, Axis::X, 1, StationID::Invalid(), true).Succeeded());
	const StationID c = GetRailStationAt(Underground(19));
	REQUIRE(Station::IsValidID(c));
	CHECK(c != a);
	CHECK(GetRailPlatformLength(Underground(18)) == 3);
	CHECK(GetRailPlatformLength(Underground(19)) == 1);

	/* A part touching two stations cannot tell which to join. */
	CHECK(Command<Commands::BuildMetroStation>::Do(DoCommandFlag::Execute, TileXY(18, ROW + 1), RAILTYPE_RAIL, Axis::Y, 1, StationID::Invalid(), false).GetErrorMessage() == STR_ERROR_ADJOINS_MORE_THAN_ONE_EXISTING);

	/* Picking a station joins it from a distance, when the setting allows. */
	_settings_game.station.distant_join_stations = false;
	CHECK(Command<Commands::BuildMetroStation>::Do(DoCommandFlag::Execute, TileXY(22, ROW + 3), RAILTYPE_RAIL, Axis::Y, 2, a, true).Failed());
	_settings_game.station.distant_join_stations = true;
	REQUIRE(Command<Commands::BuildMetroStation>::Do(DoCommandFlag::Execute, TileXY(22, ROW + 3), RAILTYPE_RAIL, Axis::Y, 2, a, true).Succeeded());
	CHECK(GetRailStationAt({TileXY(22, ROW + 4), RailLayer::Underground}) == a);
	CHECK(Station::Get(a)->metro_platform.h == 5);

	/* A removed station stays a while, and a new part close by takes it back. */
	REQUIRE(Command<Commands::RemoveMetroStation>::Do(DoCommandFlag::Execute, TrackTile(19), TrackTile(19), true).Succeeded());
	CHECK_FALSE(Station::Get(c)->IsInUse());
	CHECK_FALSE(Station::Get(c)->facilities.Test(StationFacility::Train));
	REQUIRE(Command<Commands::BuildMetroStation>::Do(DoCommandFlag::Execute, TrackTile(19), RAILTYPE_RAIL, Axis::X, 1, StationID::Invalid(), true).Succeeded());
	CHECK(GetRailStationAt(Underground(19)) == c);
	CHECK(Station::Get(c)->IsInUse());

	ValidateMetroRailAfterLoad();
}

TEST_CASE("A surface platform joins the underground station below it, unless built with Ctrl", "[metro]")
{
	PassengerFixture fixture;
	const StationID below = fixture.BuildPlatform(20, 2);
	const bool adjacent = GENERATE(false, true);
	REQUIRE(Command<Commands::BuildRailStation>::Do(DoCommandFlag::Execute, TrackTile(20), RAILTYPE_RAIL, Axis::X, 1, 2,
		StationClassID{0}, 0, StationID::Invalid(), adjacent).Succeeded());
	const StationID above = GetRailStationAt({TrackTile(20)});
	CHECK((above == below) == !adjacent);

	/* Removing the underground part of a shared station leaves the surface platform in use. */
	REQUIRE(Command<Commands::RemoveMetroStation>::Do(DoCommandFlag::Execute, TrackTile(21), TrackTile(20), true).Succeeded());
	CHECK(Station::Get(above)->IsInUse());
	CHECK(Station::Get(above)->facilities.Test(StationFacility::Train));
	CHECK(Station::Get(above)->metro_platform.IsEmpty());
	CHECK(Station::Get(above)->spread.tile == TrackTile(20));
	if (adjacent) CHECK_FALSE(Station::Get(below)->IsInUse());
}
