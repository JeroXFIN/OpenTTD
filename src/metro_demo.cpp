/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_demo.cpp Build a small working metro line from ordinary commands. */

#include "stdafx.h"
#include "metro_cmd.h"
#include "metro_rail.h"
#include "cargotype.h"
#include "clear_map.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "console_func.h"
#include "engine_base.h"
#include "engine_func.h"
#include "landscape_cmd.h"
#include "order_cmd.h"
#include "rail_cmd.h"
#include "station_base.h"
#include "terraform_cmd.h"
#include "tile_map.h"
#include "town.h"
#include "train.h"
#include "train_cmd.h"
#include "vehicle_cmd.h"
#include "vehicle_func.h"
#include "water_map.h"

#include "table/strings.h"

#include "safeguards.h"

namespace {

/* Offsets along the X axis from the depot tile. The line runs towards the south-west. */
constexpr uint DEMO_PORTAL = 6; ///< Surface rail tile that becomes the portal head.
constexpr uint DEMO_STATION_A = 12; ///< First tile of the first underground platform.
constexpr uint DEMO_STATION_A_LENGTH = 3;
constexpr uint DEMO_STATION_B = 25; ///< First tile of the second underground platform.
constexpr uint DEMO_STATION_B_LENGTH = 4;
constexpr uint DEMO_END = 30; ///< Last underground track tile.

bool IsDemoSurfaceTile(TileIndex tile)
{
	if (!IsValidTile(tile) || IsWaterTile(tile) || HasTileWaterGround(tile)) return false;
	if (!IsTileType(tile, TileType::Clear) && !IsTileType(tile, TileType::Trees)) return false;
	return GetTileMaxZ(tile) <= 1;
}

/** Check whether a demo line fits with its depot at the given tile. */
bool CanPlaceDemo(TileIndex origin)
{
	uint x = TileX(origin);
	uint y = TileY(origin);
	if (x < 1 || y < 1 || x + DEMO_END + 1 >= Map::SizeX() || y + 2 >= Map::SizeY()) return false;
	if (TileHeight(origin) > 1) return false;
	for (uint dx = 0; dx <= DEMO_PORTAL + 3; ++dx) {
		if (!IsDemoSurfaceTile(TileXY(x + dx, y)) || !IsDemoSurfaceTile(TileXY(x + dx, y + 1))) return false;
	}
	for (uint dx = DEMO_PORTAL + 1; dx <= DEMO_END; ++dx) {
		if (HasMetroTrack(TileXY(x + dx, y))) return false;
	}
	return true;
}

/** Look for low, open ground next to a town so the underground stations sit below houses. */
std::optional<TileIndex> FindDemoOrigin()
{
	std::vector<const Town *> towns;
	for (const Town *town : Town::Iterate()) towns.push_back(town);
	std::ranges::sort(towns, [](const Town *a, const Town *b) { return a->cache.population > b->cache.population; });

	for (const Town *town : towns) {
		int cx = TileX(town->xy);
		int cy = TileY(town->xy);
		for (int dy : {0, 1, -1, 2, -2, 3, -3, 4, -4}) {
			for (int dx = -18; dx >= -26; --dx) {
				int x = cx + dx;
				int y = cy + dy;
				if (x < 1 || y < 1) continue;
				TileIndex origin = TileXY(x, y);
				if (CanPlaceDemo(origin)) return origin;
			}
		}
	}
	return std::nullopt;
}

EngineID FindDemoEngine(bool wagon)
{
	const CargoType passengers = GetCargoTypeByLabel(CT_PASSENGERS);
	EngineID best = EngineID::Invalid();
	uint best_speed = 0;
	for (const Engine *engine : Engine::IterateType(VehicleType::Train)) {
		const RailVehicleInfo &info = engine->VehInfo<RailVehicleInfo>();
		if ((info.railveh_type == RailVehicleType::Wagon) != wagon) continue;
		if (!info.railtypes.Test(RAILTYPE_RAIL)) continue;
		if (!IsEngineBuildable(engine->index, VehicleType::Train, _local_company)) continue;
		if (wagon && engine->GetDefaultCargoType() != passengers) continue;
		uint speed = wagon ? 1 : engine->GetDisplayMaxSpeed();
		if (best == EngineID::Invalid() || speed > best_speed) {
			best = engine->index;
			best_speed = speed;
		}
	}
	return best;
}

} // namespace

/**
 * After the demo locomotive is bought, buy a passenger carriage for it.
 * Runs on the client that started the demo.
 */
void CcMetroDemoTrain(Commands, const CommandCost &result, VehicleID, uint, uint16_t, CargoArray, TileIndex depot, EngineID, bool, CargoType, ClientID)
{
	if (result.Failed()) return;
	EngineID wagon = FindDemoEngine(true);
	if (wagon == EngineID::Invalid()) {
		IConsolePrint(CC_WARNING, "No passenger carriage is available; the demo train runs without one.");
		CcMetroDemoWagon(Commands::BuildVehicle, CMD_ERROR, VehicleID::Invalid(), 0, 0, {}, depot, EngineID::Invalid(), true, INVALID_CARGO, ClientID::Invalid);
		return;
	}
	Command<Commands::BuildVehicle>::Post(STR_ERROR_CAN_T_BUY_TRAIN, CcMetroDemoWagon, depot, wagon, true, INVALID_CARGO, ClientID::Invalid);
}

/**
 * Attach the carriage, give the train orders for both underground stations and start it.
 * Runs on the client that started the demo.
 */
void CcMetroDemoWagon(Commands, const CommandCost &result, VehicleID new_veh_id, uint, uint16_t, CargoArray, TileIndex depot, EngineID, bool, CargoType, ClientID)
{
	const Train *locomotive = nullptr;
	for (const Vehicle *v : VehiclesOnTile(depot)) {
		if (v->type != VehicleType::Train || v->owner != _local_company) continue;
		const Train *t = Train::From(v);
		if (!t->IsFrontEngine() || !t->IsStoppedInDepot() || t->GetNumOrders() != 0) continue;
		if (locomotive == nullptr || t->index < locomotive->index) locomotive = t;
	}
	if (locomotive == nullptr) return;

	if (result.Succeeded()) Command<Commands::MoveRailVehicle>::Post(STR_ERROR_CAN_T_MOVE_VEHICLE, depot, new_veh_id, locomotive->Last()->index, false);

	VehicleOrderID index = 0;
	for (uint offset : {DEMO_STATION_A, DEMO_STATION_B}) {
		StationID station = GetRailStationAt({TileAddXY(depot, offset, 0), RailLayer::Underground});
		if (station == StationID::Invalid()) continue;
		Order order;
		order.MakeGoToStation(station);
		order.SetNonStopType(OrderNonStopFlag::NonStop);
		Command<Commands::InsertOrder>::Post(STR_ERROR_CAN_T_INSERT_NEW_ORDER, depot, locomotive->index, index++, order);
	}
	Command<Commands::StartStopVehicle>::Post(STR_ERROR_CAN_T_STOP_START_TRAIN, depot, locomotive->index, false);
	IConsolePrint(CC_INFO, "Demo metro train {} is on its way.", locomotive->unitnumber);
}

/**
 * Build a short demo metro line as the local company: surface depot and track, a portal,
 * an underground line with two stations and a train serving them.
 * @param origin Depot tile, or nullopt to search next to a town.
 * @return Whether construction was started.
 */
bool BuildMetroDemoLine(std::optional<TileIndex> origin)
{
	if (!Company::IsValidID(_local_company)) {
		IConsolePrint(CC_ERROR, "Join a company before building a metro line.");
		return false;
	}
	if (!origin.has_value()) origin = FindDemoOrigin();
	if (!origin.has_value()) {
		IConsolePrint(CC_ERROR, "No open, low ground of 10 x 2 tiles was found next to a town. Give coordinates with 'metro demo <x> <y>'.");
		return false;
	}
	if (!CanPlaceDemo(*origin)) {
		IConsolePrint(CC_ERROR, "The demo needs 10 x 2 tiles of open ground at height 0 or 1 starting at the depot tile, and 31 tiles free underground.");
		return false;
	}

	const TileIndex depot = *origin;
	const uint x = TileX(depot);
	const uint y = TileY(depot);
	const uint height = TileHeight(depot);
	const uint ramp_length = height + 1;
	auto at = [&](uint offset) { return TileXY(x + offset, y); };

	IConsolePrint(CC_INFO, "Building a demo metro line from tile {} x {} towards the south-west. Use 'scrollto {} {}' to look at it.", x, y, x, y);

	Command<Commands::LevelLand>::Post(STR_ERROR_CAN_T_LEVEL_LAND_HERE, TileXY(x + DEMO_PORTAL + 3, y + 1), depot, false, LevelMode::Level);
	for (uint offset = DEMO_PORTAL + 1; offset <= DEMO_PORTAL + ramp_length; ++offset) {
		Command<Commands::LandscapeClear>::Post(STR_ERROR_CAN_T_CLEAR_THIS_AREA, at(offset));
	}
	Command<Commands::BuildRailDepot>::Post(STR_ERROR_CAN_T_BUILD_TRAIN_DEPOT, depot, RAILTYPE_RAIL, DiagDirection::SW);
	Command<Commands::BuildRailLong>::Post(STR_ERROR_CAN_T_BUILD_RAILROAD_TRACK, at(DEMO_PORTAL), at(1), RAILTYPE_RAIL, Track::X, false, false);
	Command<Commands::BuildMetroPortal>::Post(STR_ERROR_CAN_T_BUILD_TUNNEL_HERE, at(DEMO_PORTAL), DiagDirection::SW);
	for (uint offset = DEMO_PORTAL + ramp_length + 1; offset <= DEMO_END; ++offset) {
		Command<Commands::BuildMetroTrack>::Post(STR_ERROR_CAN_T_BUILD_RAILROAD_TRACK, at(offset), Track::X);
	}
	Command<Commands::BuildMetroStation>::Post(STR_ERROR_CAN_T_BUILD_RAILROAD_STATION, at(DEMO_STATION_A), Axis::X, DEMO_STATION_A_LENGTH);
	Command<Commands::BuildMetroStation>::Post(STR_ERROR_CAN_T_BUILD_RAILROAD_STATION, at(DEMO_STATION_B), Axis::X, DEMO_STATION_B_LENGTH);

	EngineID engine = FindDemoEngine(false);
	if (engine == EngineID::Invalid()) {
		IConsolePrint(CC_WARNING, "No standard rail locomotive is available yet, so the line has no train.");
		return true;
	}
	Command<Commands::BuildVehicle>::Post(STR_ERROR_CAN_T_BUY_TRAIN, CcMetroDemoTrain, depot, engine, true, INVALID_CARGO, ClientID::Invalid);
	return true;
}
