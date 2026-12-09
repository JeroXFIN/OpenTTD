/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */


#include "../stdafx.h"
#include "../3rdparty/catch2/catch.hpp"
#include "../cargotype.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../depot_base.h"
#include "../landscape.h"
#include "../pathfinder/yapf/yapf.h"
#include "../pbs.h"
#include "../settings_type.h"
#include "../train.h"
#include "../train_cmd.h"
#include "../tunnel_map.h"
#include "../vehicle_func.h"
#include "mock_environment.h"

#include "../safeguards.h"

extern bool TrainController(Train *v, Vehicle *nomove, bool reverse);

namespace {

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
	MetroFixture()
	{
		MockEnvironment::Instance();
		ResetMetroRail();
		Map::Allocate(64, 64);
		InitializeLandscape();
		ResetRailTypes();
		_settings_game.vehicle.max_train_length = 7;
		_settings_game.pf.path_backoff_interval = 255;
		REQUIRE(Company::CanAllocateItem());
		_current_company = Company::Create()->index;
		for (uint x = 3; x <= 12; x++) MakeRailNormal(TrackTile(x), METRO_OWNER, Track::X, RAILTYPE_RAIL);
		for (uint x = 16; x <= 25; x++) MakeRailNormal(TrackTile(x), METRO_OWNER, Track::X, RAILTYPE_RAIL);
		REQUIRE(AddMetroPortal(TrackTile(12), DiagDirection::SW));
		for (uint x = 14; x <= 25; x++) REQUIRE(AddMetroTrack(TrackTile(x), Track::X, METRO_OWNER));
	}

	~MetroFixture()
	{
		PoolBase::Clean(PoolType::Normal);
		ResetVehicleHash();
		ResetMetroRail();
		_current_company = INVALID_OWNER;
	}
};

Train *BuildConsist(bool shortened = false)
{
	SetupCargoForClimate(LandscapeType::Temperate);
	Engine *engine = Engine::CreateAtIndex(EngineID{0}, VehicleType::Train, 0);
	Engine *wagon = Engine::CreateAtIndex(EngineID{27}, VehicleType::Train, 27);
	engine->info.cargo_type = GetCargoTypeByLabel(CT_PASSENGERS);
	wagon->info.cargo_type = engine->info.cargo_type;
	if (shortened) wagon->VehInfo<RailVehicleInfo>().shorten_factor = 3;
	TileIndex depot = TileXY(3, ROW + 1);
	REQUIRE(Depot::CanAllocateItem());
	MakeRailDepot(depot, METRO_OWNER, Depot::Create(depot)->index, DiagDirection::SW, RAILTYPE_RAIL);

	Vehicle *front = nullptr;
	REQUIRE(Train::CanAllocateItem());
	REQUIRE(CmdBuildRailVehicle(DoCommandFlag::Execute, depot, engine, &front).Succeeded());
	for (int i = 0; i < 2; ++i) {
		Vehicle *part = nullptr;
		REQUIRE(Train::CanAllocateItem());
		REQUIRE(CmdBuildRailVehicle(DoCommandFlag::Execute, depot, wagon, &part).Succeeded());
		REQUIRE(CmdMoveRailVehicle(DoCommandFlag::Execute, part->index, Train::From(front)->Last()->index, false).Succeeded());
	}
	auto *train = Train::From(front);

	/* Begin on ordinary surface rail with native spacing, clear of depot operations. */
	int x = 9 * TILE_SIZE;
	int count = 0;
	for (Train *part = train; part != nullptr; part = part->Next()) {
		part->x_pos = x;
		part->y_pos = ROW * TILE_SIZE + 8;
		part->tile = TileVirtXY(part->x_pos, part->y_pos);
		part->track = Track::X;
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
		REQUIRE(AddMetroPortal(head.tile, dir));
		RailLocation foot = MetroStep(head, dir);
		CHECK(foot.tile == TileAddByDiagDir(head.tile, dir));
		CHECK(foot.layer == RailLayer::Underground);
		CHECK(MetroStep(foot, ReverseDiagDir(dir)) == head);
		portal_x += 5;
	}
	CHECK(MetroStep({TileXY(0, 30)}, DiagDirection::NE).tile == INVALID_TILE);
	CHECK_FALSE(AddMetroPortal(TrackTile(12), DiagDirection::NE));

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
	MetroFixture fixture;
	_settings_game.vehicle.train_acceleration_model = AccelerationModel::Original;
	_settings_game.pf.path_backoff_interval = 255;
	_settings_game.difficulty.train_flip_reverse_allowed = TrainFlipReversingAllowed::All;

	bool reverse_on_ramp = false;
	bool shortened = false;
	SECTION("Reverse with the locomotive underground and wagons on the surface") { reverse_on_ramp = true; }
	SECTION("Reverse a mixed-length consist on the ramp") {
		reverse_on_ramp = true;
		shortened = true;
	}
	SECTION("Reverse the complete consist underground") {}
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
		REQUIRE(AddMetroTrack(TrackTile(11), Track::X, METRO_OWNER));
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
