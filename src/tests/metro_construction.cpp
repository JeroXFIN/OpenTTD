/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */


/** @file metro_construction.cpp Regression coverage for native metro construction commands. */

#include "../stdafx.h"
#include "../3rdparty/catch2/catch.hpp"
#include "../bridge_map.h"
#include "../clear_map.h"
#include "../command_func.h"
#include "../company_base.h"
#include "../core/backup_type.hpp"
#include "../landscape.h"
#include "../landscape_cmd.h"
#include "../metro_cmd.h"
#include "../metro_gui.h"
#include "../metro_rail.h"
#include "../metro_rail_internal.h"
#include "../pbs.h"
#include "../rail_cmd.h"
#include "../rail_map.h"
#include "../road.h"
#include "../road_map.h"
#include "../station_map.h"
#include "../terraform_cmd.h"
#include "../town_map.h"
#include "../tunnelbridge_cmd.h"
#include "../tunnel_map.h"
#include "../water_map.h"
#include "../table/strings.h"
#include "metro_test_util.h"
#include "../safeguards.h"

extern void AfterLoadCompanyStats();

namespace {

constexpr auto Execute = DoCommandFlag::Execute;
constexpr auto Quote = DoCommandFlag::QueryCost;

struct ConstructionFixture {
	AutoRestoreBackup<CompanyID> company_backup{_current_company};
	AutoRestoreBackup<bool> edge_backup{_settings_game.construction.freeform_edges};
	AutoRestoreBackup<uint8_t> height_limit{_settings_game.construction.map_height_limit, 15};
	AutoRestoreBackup<Money> build_rail{_price[Price::BuildRail], Money{100}};
	AutoRestoreBackup<Money> build_tunnel{_price[Price::BuildTunnel], Money{200}};
	AutoRestoreBackup<Money> clear_tunnel{_price[Price::ClearTunnel], Money{50}};

	ConstructionFixture()
	{
		ResetRailTypes();
		ResetRoadTypes();
		Map::Allocate(64, 64);
		InitializeLandscape();
		_current_company = this->MakeCompany()->index;
	}

	~ConstructionFixture()
	{
		ResetMetroRail();
		PoolBase::Clean(PoolType::Normal);
	}

	Company *MakeCompany()
	{
		REQUIRE(Company::CanAllocateItem());
		Company *company = Company::Create();
		company->money = 1000000;
		company->clear_limit = 10u << 16;
		company->terraform_limit = 10u << 16;
		company->avail_railtypes = RailTypes{RAILTYPE_RAIL, RAILTYPE_ELECTRIC};
		return company;
	}
};

auto SurfaceFields(Tile tile)
{
	return std::tuple{tile.type(), tile.height(), tile.m1(), tile.m2(), tile.m3(), tile.m4(),
		tile.m5(), tile.m6(), tile.m7(), tile.m8()};
}

auto Ledger()
{
	const Company *company = Company::Get(_current_company);
	return std::tuple{company->money, company->infrastructure.rail[RAILTYPE_RAIL], CountMetroTrackCells()};
}

} // namespace

TEST_CASE("Metro construction prices and counts track pieces without changing the surface", "[metro]")
{
	ConstructionFixture fixture;
	const std::array<TileIndex, 4> tiles{TileXY(20, 20), TileXY(20, 21), TileXY(20, 22), TileXY(20, 23)};
	MakeRoadNormal(tiles[0], ROAD_X, ROADTYPE_ROAD, INVALID_ROADTYPE, TownID::Invalid(), _current_company, INVALID_OWNER);
	MakeHouseTile(tiles[1], TownID{0}, 0, 0, HouseID{0}, 0, false);
	MakeRailNormal(tiles[2], _current_company, Track::Y, RAILTYPE_RAIL);
	MakeRailStation(tiles[3], _current_company, StationID{0}, Axis::X, 0, RAILTYPE_RAIL);
	REQUIRE(TryReserveRailTrack(tiles[2], Track::Y));
	const auto initial = Ledger();
	for (TileIndex tile : tiles) {
		const auto surface = SurfaceFields(tile);
		const auto [money, units, count] = Ledger();
		auto estimate = Command<Commands::BuildMetroTrack>::Do(Quote, tile, RAILTYPE_RAIL, Track::X);
		REQUIRE(estimate.Succeeded());
		CHECK(estimate.GetCost() > 0);
		CHECK(Ledger() == std::tuple{money, units, count});
		CHECK(SurfaceFields(tile) == surface);
		REQUIRE(Command<Commands::BuildMetroTrack>::Do(Execute, tile, RAILTYPE_RAIL, Track::X).Succeeded());
		CHECK(Ledger() == std::tuple{money - estimate.GetCost(), units + 1, count + 1});
		REQUIRE(Command<Commands::BuildMetroTrack>::Do(Execute, tile, RAILTYPE_RAIL, Track::Upper).Succeeded());
		CHECK(SurfaceFields(tile) == surface);
		CHECK(GetMetroTrackBits({tile, RailLayer::Underground}) == (TrackBits{Track::X, Track::Upper}));
		CHECK(Company::Get(_current_company)->infrastructure.rail[RAILTYPE_RAIL] == units + 4);
		const auto junction = Ledger();
		REQUIRE(TryReserveRailTrack(RailLocation{tile, RailLayer::Underground}, Track::X));
		CHECK(Command<Commands::RemoveMetroTrack>::Do(Execute, tile, Track::X).Failed());
		CHECK(Command<Commands::BuildMetroTrack>::Do(Execute, tile, RAILTYPE_RAIL, Track::Y).Failed());
		CHECK(Ledger() == junction);
		CHECK(GetMetroTrackReservation(tile).Test(Track::X));
		UnreserveRailTrack(RailLocation{tile, RailLayer::Underground}, Track::X);
		auto demolition = Command<Commands::RemoveMetroTrack>::Do(Quote, tile, Track::X);
		REQUIRE(demolition.Succeeded());
		CHECK(Ledger() == junction);
		REQUIRE(Command<Commands::RemoveMetroTrack>::Do(Execute, tile, Track::X).Succeeded());
		CHECK(std::get<0>(Ledger()) == std::get<0>(junction) - demolition.GetCost());
		CHECK(GetMetroTrackBits({tile, RailLayer::Underground}) == Track::Upper);
		REQUIRE(Command<Commands::RemoveMetroTrack>::Do(Execute, tile, Track::Upper).Succeeded());
		CHECK(SurfaceFields(tile) == surface);
		CHECK(CountMetroTrackCells() == count);
		CHECK(Company::Get(_current_company)->infrastructure.rail[RAILTYPE_RAIL] == units);
	}
	CHECK(std::get<1>(Ledger()) == std::get<1>(initial));
	CHECK(GetReservedTrackbits(tiles[2]).Test(Track::Y));
	const auto dry = Ledger();
	TileIndex water = TileXY(41, 20);
	MakeSea(water);
	CHECK(Command<Commands::BuildMetroTrack>::Do(Execute, water, RAILTYPE_RAIL, Track::X).Failed());
	CHECK(Ledger() == dry);
	auto *company = Company::Get(_current_company);
	company->money = 0;
	const auto before = Ledger();
	CHECK(Command<Commands::BuildMetroTrack>::Do(Execute, tiles[0], RAILTYPE_RAIL, Track::X).Failed());
	CHECK(Ledger() == before);
}

TEST_CASE("Metro portal protects its footprint until safe demolition", "[metro]")
{
	ConstructionFixture fixture;
	const TileIndex head = TileXY(20, 20);
	const TileIndex ramp = TileXY(21, 20);
	MakeRailNormal(head, _current_company, Track::X, RAILTYPE_RAIL);
	MakeMetroPortalHillside(head, DiagDirection::SW);
	const auto head_surface = SurfaceFields(head);
	const auto ramp_surface = SurfaceFields(ramp);
	const auto before = Ledger();
	SetBridgeMiddle(ramp, Axis::Y);
	CHECK(Command<Commands::BuildMetroPortal>::Do(Execute, head, DiagDirection::SW).Failed());
	CHECK(Ledger() == before);
	ClearSingleBridgeMiddle(ramp, Axis::Y);
	CHECK(Command<Commands::BuildMetroPortal>::Do(Execute, head, DiagDirection::SE).Failed());
	CHECK(Ledger() == before);

	auto quote = Command<Commands::BuildMetroPortal>::Do(Quote, head, DiagDirection::SW);
	REQUIRE(quote.Succeeded());
	CHECK(Ledger() == before);
	CHECK_FALSE(IsMetroPortalFootprint(head));
	REQUIRE(Command<Commands::BuildMetroPortal>::Do(Execute, head, DiagDirection::SW).Succeeded());
	CHECK(Ledger() == std::tuple{std::get<0>(before) - quote.GetCost(), 1u, size_t{1}});
	CHECK(IsMetroPortalFootprint(head));
	CHECK(IsMetroPortalFootprint(ramp));
	const auto built = Ledger();
	CHECK(Command<Commands::LandscapeClear>::Do(Execute, ramp).Failed());
	CHECK(Command<Commands::RemoveRail>::Do(Execute, head, Track::X).Failed());
	CHECK(std::get<0>(Command<Commands::TerraformLand>::Do(Execute, TileXY(22, 20), SLOPE_N, false)).Failed());
	REQUIRE(TryReserveRailTrack(RailLocation{ramp, RailLayer::Underground}, Track::X));
	CHECK(Command<Commands::RemoveMetroPortal>::Do(Execute, head).Failed());
	CHECK(Ledger() == built);
	CHECK(SurfaceFields(head) == head_surface);
	CHECK(SurfaceFields(ramp) == ramp_surface);

	UnreserveRailTrack(RailLocation{ramp, RailLayer::Underground}, Track::X);
	REQUIRE(Command<Commands::RemoveMetroPortal>::Do(Execute, head).Succeeded());
	CHECK_FALSE(IsMetroPortalFootprint(head));
	CHECK_FALSE(IsMetroPortalFootprint(ramp));
	CHECK(MetroStep({head}, DiagDirection::SW) == RailLocation{ramp});
	CHECK_FALSE(HasMetroTrack(ramp));
	CHECK(Command<Commands::LandscapeClear>::Do(Quote, ramp).Succeeded());
	CHECK(std::get<0>(Command<Commands::TerraformLand>::Do(Quote, TileXY(22, 20), SLOPE_N, false)).Succeeded());
}

TEST_CASE("Metro portal needs a hillside and validates the whole grade and existing tunnel clearance", "[metro]")
{
	ConstructionFixture fixture;
	for (uint y = 19; y <= 22; y++) {
		for (uint x = 10; x <= 14; x++) SetTileHeight(TileXY(x, y), 1);
	}
	TileIndex head = TileXY(10, 20);
	TileIndex first = TileXY(11, 20);
	TileIndex last = TileXY(12, 20);
	MakeRailNormal(head, _current_company, Track::X, RAILTYPE_RAIL);
	const auto before = Ledger();
	/* Flat ground beyond the head is no tunnel entrance. */
	auto flat = Command<Commands::BuildMetroPortal>::Do(Execute, head, DiagDirection::SW);
	CHECK(flat.Failed());
	CHECK(flat.GetErrorMessage() == STR_ERROR_METRO_PORTAL_NEEDS_HILLSIDE);
	/* Neither is a hill that slopes the other way. */
	SetTileHeight(TileXY(11, 20), 2);
	SetTileHeight(TileXY(11, 21), 2);
	CHECK(Command<Commands::BuildMetroPortal>::Do(Execute, head, DiagDirection::SW).Failed());
	SetTileHeight(TileXY(11, 20), 1);
	SetTileHeight(TileXY(11, 21), 1);
	CHECK(Ledger() == before);
	CHECK_FALSE(HasMetroTrack(first));
	MakeMetroPortalHillside(head, DiagDirection::SW);

	TileIndex tunnel_start = TileXY(11, 18);
	TileIndex tunnel_end = TileXY(11, 22);
	const auto clear_start = SurfaceFields(tunnel_start);
	const auto clear_end = SurfaceFields(tunnel_end);
	MakeRailTunnel(tunnel_start, _current_company, DiagDirection::SE, RAILTYPE_RAIL);
	MakeRailTunnel(tunnel_end, _current_company, DiagDirection::NW, RAILTYPE_RAIL);
	REQUIRE(GetTileZ(tunnel_start) == GetTileZ(tunnel_end));
	REQUIRE(GetOtherTunnelEnd(tunnel_start) == tunnel_end);
	CHECK(Command<Commands::BuildMetroPortal>::Do(Execute, head, DiagDirection::SW).Failed());
	CHECK(Ledger() == before);
	CHECK_FALSE(HasMetroTrack(first));
	MakeClear(tunnel_start, ClearGround::Grass, 3);
	MakeClear(tunnel_end, ClearGround::Grass, 3);
	CHECK(SurfaceFields(tunnel_start) == clear_start);
	CHECK(SurfaceFields(tunnel_end) == clear_end);

	REQUIRE(Command<Commands::BuildMetroPortal>::Do(Execute, head, DiagDirection::SW).Succeeded());
	CHECK(IsMetroPortalFootprint(first));
	CHECK_FALSE(IsMetroPortalFootprint(last));
	CHECK(IsMetroRampOrPortal(last));
	CHECK(CountMetroTrackCells() == 2);
	const RailLocation first_rail{first, RailLayer::Underground};
	const RailLocation last_rail{last, RailLayer::Underground};
	const int y = 20 * TILE_SIZE + TILE_SIZE / 2;
	CHECK(GetMetroRailZ(first_rail, 11 * TILE_SIZE, y) == 8);
	CHECK(GetMetroRailZ(first_rail, 12 * TILE_SIZE, y) == 0);
	CHECK(GetMetroRailZ(last_rail, 12 * TILE_SIZE, y) == 0);
	CHECK(GetMetroRailZ(last_rail, 13 * TILE_SIZE, y) == METRO_RAIL_Z);
	const auto built = Ledger();
	auto crossing = Command<Commands::BuildTunnel>::Do(Execute, tunnel_start, TransportType::Rail, RAILTYPE_RAIL, INVALID_ROADTYPE);
	REQUIRE(crossing.Failed());
	CHECK(crossing.GetErrorMessage() == STR_ERROR_ANOTHER_TUNNEL_IN_THE_WAY);
	CHECK(Ledger() == built);
	REQUIRE(Command<Commands::RemoveMetroPortal>::Do(Execute, head).Succeeded());
	CHECK(CountMetroTrackCells() == 0);
}

TEST_CASE("Metro portal works at any height with one ramp tile per level", "[metro]")
{
	ConstructionFixture fixture;
	for (uint y = 17; y <= 24; y++) {
		for (uint x = 8; x <= 20; x++) SetTileHeight(TileXY(x, y), 4);
	}
	const TileIndex head = TileXY(10, 20);
	MakeRailNormal(head, _current_company, Track::X, RAILTYPE_RAIL);
	MakeMetroPortalHillside(head, DiagDirection::SW);
	REQUIRE(Command<Commands::BuildMetroPortal>::Do(Execute, head, DiagDirection::SW).Succeeded());
	const MetroPortal *portal = GetMetroPortalAt(head);
	REQUIRE(portal != nullptr);
	CHECK(portal->ramp_length == 5);
	CHECK(CountMetroTrackCells() == 5);
	const int y = 20 * TILE_SIZE + TILE_SIZE / 2;
	for (uint i = 0; i < 5; i++) {
		const RailLocation cell{TileXY(11 + i, 20), RailLayer::Underground};
		CHECK(GetMetroRailZ(cell, (11 + i) * TILE_SIZE, y) == static_cast<int>((4 - i) * TILE_HEIGHT));
	}
	CHECK(GetMetroRailZ({TileXY(15, 20), RailLayer::Underground}, 16 * TILE_SIZE, y) == METRO_RAIL_Z);
	/* Only the hillside entrance is part of the surface; the land over the deeper ramp stays usable. */
	CHECK(IsMetroPortalFootprint(TileXY(11, 20)));
	CHECK_FALSE(IsMetroPortalFootprint(TileXY(13, 20)));
	CHECK(IsMetroRampOrPortal(TileXY(13, 20)));
	CHECK(Command<Commands::BuildMetroTrack>::Do(Execute, TileXY(13, 20), RAILTYPE_RAIL, Track::Y).Failed());
	CHECK(Command<Commands::LandscapeClear>::Do(Quote, TileXY(13, 20)).Succeeded());
	REQUIRE(Command<Commands::RemoveMetroPortal>::Do(Execute, head).Succeeded());
	CHECK(CountMetroTrackCells() == 0);
}

TEST_CASE("Metro storage stays sparse on different maps and rejects border commands", "[metro]")
{
	ConstructionFixture fixture;
	for (uint side : {64u, 4096u}) {
		Map::Allocate(side, side);
		CHECK(CountMetroTrackCells() == 0);
		for (uint i = 10; i < 20; i++) {
			REQUIRE(Command<Commands::BuildMetroTrack>::Do(Execute, TileXY(i, 10), RAILTYPE_RAIL, Track::X).Succeeded());
		}
		CHECK(CountMetroTrackCells() == 10);
	}
	for (bool freeform : {false, true}) {
		_settings_game.construction.freeform_edges = freeform;
		Map::Allocate(64, 128);
		InitializeLandscape();
		auto before = Ledger();
		for (TileIndex bad : {TileXY(0, 16), TileXY(16, 0), TileXY(63, 49), TileXY(45, 127), INVALID_TILE}) {
			CHECK(Command<Commands::BuildMetroTrack>::Do(Execute, bad, RAILTYPE_RAIL, Track::X).Failed());
		}
		TileIndex head = TileXY(1, 40);
		MakeRailNormal(head, _current_company, Track::X, RAILTYPE_RAIL);
		CHECK(Command<Commands::BuildMetroPortal>::Do(Execute, head, DiagDirection::NE).Failed());
		CHECK(Ledger() == before);
	}
}

TEST_CASE("Metro infrastructure transfers, recounts and clears with ordinary company ownership", "[metro]")
{
	ConstructionFixture fixture;
	Owner old_owner = _current_company;
	Owner new_owner = fixture.MakeCompany()->index;
	TileIndex head = TileXY(20, 20);
	TileIndex track = TileXY(23, 20);
	MakeRailNormal(head, old_owner, Track::X, RAILTYPE_RAIL);
	MakeMetroPortalHillside(head, DiagDirection::SW);
	Company::Get(old_owner)->infrastructure.rail[RAILTYPE_RAIL] = 1;
	REQUIRE(Command<Commands::BuildMetroPortal>::Do(Execute, head, DiagDirection::SW).Succeeded());
	REQUIRE(Command<Commands::BuildMetroTrack>::Do(Execute, track, RAILTYPE_RAIL, Track::X).Succeeded());
	const auto original = Ledger();
	_current_company = new_owner;
	const auto other = Ledger();
	CHECK(Command<Commands::RemoveMetroPortal>::Do(Execute, head).Failed());
	CHECK(Command<Commands::BuildMetroTrack>::Do(Execute, track, RAILTYPE_RAIL, Track::Y).Failed());
	CHECK(Ledger() == other);
	_current_company = old_owner;
	CHECK(Ledger() == original);

	ChangeOwnershipOfCompanyItems(old_owner, new_owner);
	CHECK(GetTileOwner(head) == new_owner);
	CHECK(GetMetroRailOwner({track, RailLayer::Underground}) == new_owner);
	CHECK(GetMetroRailOwner(MetroStep({head}, DiagDirection::SW)) == new_owner);
	CHECK(Company::Get(old_owner)->infrastructure.rail[RAILTYPE_RAIL] == 0);
	CHECK(Company::Get(new_owner)->infrastructure.rail[RAILTYPE_RAIL] == 3);
	AfterLoadCompanyStats();
	CHECK(Company::Get(new_owner)->infrastructure.rail[RAILTYPE_RAIL] == 3);

	ChangeOwnershipOfCompanyItems(new_owner, INVALID_OWNER);
	CHECK_FALSE(HasMetroRail());
	CHECK_FALSE(IsMetroPortalFootprint(head));
	CHECK(Company::Get(new_owner)->infrastructure.rail[RAILTYPE_RAIL] == 0);
	CHECK(IsTileType(head, TileType::Clear));
}

TEST_CASE("Metro preview identifies gaps without building or charging", "[metro]")
{
	ConstructionFixture fixture;
	const auto start = TileXY(10, 12);
	const auto end = TileXY(14, 12);
	const auto gap = TileXY(12, 12);
	MakeSea(gap);
	const auto before = Ledger();
	std::vector<TileIndex> blocked;
	auto preview = QuoteMetroTrack(start, end, RAILTYPE_RAIL, Track::X, blocked);
	REQUIRE(preview.Succeeded());
	REQUIRE(blocked == std::vector<TileIndex>{gap});
	CHECK(Ledger() == before);
	auto built = Command<Commands::BuildMetroTrackLong>::Do(Execute, end, start, RAILTYPE_RAIL, Track::X);
	REQUIRE(built.Succeeded());
	CHECK(built.GetCost() == preview.GetCost());
	CHECK(CountMetroTrackCells() == 4);
	CHECK_FALSE(HasMetroTrack(gap));
}

TEST_CASE("Metro platform orientation follows the drag or a single existing rail", "[metro]")
{
	ConstructionFixture fixture;
	const auto tile = TileXY(18, 18);
	CHECK(GetMetroStationAxis(tile, tile) == Axis::X);
	REQUIRE(Command<Commands::BuildMetroTrack>::Do(Execute, tile, RAILTYPE_RAIL, Track::Y).Succeeded());
	CHECK(GetMetroStationAxis(tile, tile) == Axis::Y);
	CHECK(GetMetroStationAxis(tile, TileXY(14, 18)) == Axis::X);
	CHECK(GetMetroStationAxis(tile, TileXY(18, 20)) == Axis::Y);
}

TEST_CASE("Metro ramp preview chooses the hillside end and includes every grade tile", "[metro]")
{
	ConstructionFixture fixture;
	for (uint y = 10; y <= 24; ++y) {
		for (uint x = 10; x <= 24; ++x) SetTileHeight(TileXY(x, y), 3);
	}
	const auto head = TileXY(18, 18);
	MakeRailNormal(head, _current_company, Track::Y, RAILTYPE_RAIL);
	MakeMetroPortalHillside(head, DiagDirection::NW);
	const auto direction = GetMetroPortalDirection(head);
	REQUIRE(direction == DiagDirection::NW);
	CHECK(GetMetroRampEnd(head, direction) == TileXY(18, 14));
	CHECK(CountMetroTrackCells() == 0);
	REQUIRE(Command<Commands::BuildMetroPortal>::Do(Execute, head, direction).Succeeded());
	CHECK(CountMetroTrackCells() == 4);
}
