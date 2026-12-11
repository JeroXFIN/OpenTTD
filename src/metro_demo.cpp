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
#include "settings_type.h"
#include "station_base.h"
#include "terraform_cmd.h"
#include "tile_map.h"
#include "town.h"
#include "train.h"
#include "train_cmd.h"
#include "vehicle_cmd.h"
#include "vehicle_func.h"
#include "water_map.h"
#include "strings_func.h"
#include "network/network.h"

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

/** Whether a tile can be levelled or shaped for the demo: open land within one level of the depot. */
bool IsDemoSurfaceTile(TileIndex tile, int height)
{
	if (!IsValidTile(tile) || IsWaterTile(tile) || HasTileWaterGround(tile)) return false;
	if (!IsTileType(tile, TileType::Clear) && !IsTileType(tile, TileType::Trees)) return false;
	return GetTileZ(tile) + 1 >= height && GetTileMaxZ(tile) <= height + 1;
}

/** Check whether a demo line fits with its depot at the given tile. */
bool CanPlaceDemo(TileIndex origin)
{
	uint x = TileX(origin);
	uint y = TileY(origin);
	if (x < 1 || y < 1 || x + DEMO_END + 1 >= Map::SizeX() || y + 2 >= Map::SizeY()) return false;
	const int height = TileHeight(origin);
	if (height + 1 > static_cast<int>(_settings_game.construction.map_height_limit)) return false;
	for (uint dx = 0; dx <= DEMO_PORTAL + 3; ++dx) {
		if (!IsDemoSurfaceTile(TileXY(x + dx, y), height) || !IsDemoSurfaceTile(TileXY(x + dx, y + 1), height)) return false;
	}
	/* Raising the hillside beyond the portal also tilts the tiles beside it. */
	for (uint dx = DEMO_PORTAL + 1; dx <= DEMO_PORTAL + 2; ++dx) {
		if (!IsDemoSurfaceTile(TileXY(x + dx, y - 1), height)) return false;
	}
	for (uint dx = DEMO_PORTAL + 1; dx <= DEMO_END; ++dx) {
		TileIndex tile = TileXY(x + dx, y);
		if (HasMetroTrack(tile) || IsWaterTile(tile) || HasTileWaterGround(tile)) return false;
	}
	return true;
}

/** Look for open ground next to a town so the underground stations sit below houses. */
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

/** Progress of the demo line being built by this client. */
struct DemoProgress {
	TileIndex depot = INVALID_TILE;
	uint ramp_length = 0;
	uint step = 0;
};
DemoProgress _demo;

} // namespace

/** Levelling and clearing fail when the ground is already flat and clear, which is fine. */
static bool IsOptionalDemoStep(uint step)
{
	return step <= 1;
}

/** Send the next construction step of the demo line. */
static void PostDemoStep()
{
	const TileIndex depot = _demo.depot;
	const uint x = TileX(depot);
	const uint y = TileY(depot);
	auto at = [&](uint offset) { return TileXY(x + offset, y); };
	const uint ramp_end = DEMO_PORTAL + _demo.ramp_length;

	bool sent = true;
	switch (_demo.step) {
		case 0:
			sent = Command<Commands::LevelLand>::Post(STR_ERROR_CAN_T_LEVEL_LAND_HERE, CcMetroDemoStep, TileXY(x + DEMO_PORTAL + 3, y + 1), depot, false, LevelMode::Level);
			break;
		case 1:
			/* The tunnel entrance must be bare land. */
			sent = Command<Commands::ClearArea>::Post(STR_ERROR_CAN_T_CLEAR_THIS_AREA, CcMetroDemoStep, at(DEMO_PORTAL + 1), at(DEMO_PORTAL + 1), false);
			break;
		case 2:
			/* Raise the far edge of the tile past the portal so it rises into a hill, like a tunnel entrance. */
			sent = Command<Commands::TerraformLand>::Post(STR_ERROR_CAN_T_RAISE_LAND_HERE, CcMetroDemoStep, at(DEMO_PORTAL + 2), SLOPE_NE, true);
			break;
		case 3:
			sent = Command<Commands::BuildRailDepot>::Post(STR_ERROR_CAN_T_BUILD_TRAIN_DEPOT, CcMetroDemoStep, depot, RAILTYPE_RAIL, DiagDirection::SW);
			break;
		case 4:
			sent = Command<Commands::BuildRailLong>::Post(STR_ERROR_CAN_T_BUILD_RAILROAD_TRACK, CcMetroDemoStep, at(DEMO_PORTAL), at(1), RAILTYPE_RAIL, Track::X, false, false);
			break;
		case 5:
			sent = Command<Commands::BuildMetroPortal>::Post(STR_ERROR_CAN_T_BUILD_TUNNEL_HERE, CcMetroDemoStep, at(DEMO_PORTAL), DiagDirection::SW);
			break;
		case 6:
			sent = Command<Commands::BuildMetroTrackLong>::Post(STR_ERROR_CAN_T_BUILD_RAILROAD_TRACK, CcMetroDemoStep, at(DEMO_END), at(ramp_end + 1), RAILTYPE_RAIL, Track::X);
			break;
		case 7:
			sent = Command<Commands::BuildMetroStation>::Post(STR_ERROR_CAN_T_BUILD_RAILROAD_STATION, CcMetroDemoStep, at(DEMO_STATION_A), RAILTYPE_RAIL, Axis::X, DEMO_STATION_A_LENGTH);
			break;
		case 8:
			sent = Command<Commands::BuildMetroStation>::Post(STR_ERROR_CAN_T_BUILD_RAILROAD_STATION, CcMetroDemoStep, at(DEMO_STATION_B), RAILTYPE_RAIL, Axis::X, DEMO_STATION_B_LENGTH);
			break;
		case 9: {
			EngineID engine = FindDemoEngine(false);
			if (engine == EngineID::Invalid()) {
				IConsolePrint(CC_WARNING, "No standard rail locomotive is available yet, so the line has no train.");
				break;
			}
			Command<Commands::BuildVehicle>::Post(STR_ERROR_CAN_T_BUY_TRAIN, CcMetroDemoTrain, depot, engine, true, INVALID_CARGO, ClientID::Invalid);
			break;
		}
		default: break;
	}
	if (sent) return;
	if (IsOptionalDemoStep(_demo.step)) {
		/* In multiplayer a refused command gets no callback; skip ahead ourselves. In single player the callback already did. */
		if (_networking) {
			_demo.step++;
			PostDemoStep();
		}
		return;
	}
	IConsolePrint(CC_ERROR, "The demo metro line stopped at step {}: the command was refused before it was sent.", _demo.step);
}

/**
 * Continue building the demo line after one of its steps, or report why it stopped.
 * Runs on the client that started the demo.
 */
void CcMetroDemoStep(Commands cmd, const CommandCost &result, TileIndex tile)
{
	if (result.Failed() && !IsOptionalDemoStep(_demo.step)) {
		CcMetroConsole(cmd, result, tile);
		IConsolePrint(CC_ERROR, "The demo metro line stopped at step {}.", _demo.step);
		return;
	}
	_demo.step++;
	PostDemoStep();
}

/**
 * Report the result of a metro command started from the console, since informational
 * errors are otherwise only shown as error windows.
 */
void CcMetroConsole(Commands cmd, const CommandCost &result, TileIndex tile)
{
	if (result.Succeeded()) return;
	std::string message = result.GetErrorMessage() != INVALID_STRING_ID ? GetString(result.GetErrorMessage()) : std::string{"command failed"};
	IConsolePrint(CC_ERROR, "Command {} at tile {} x {} failed: {}", to_underlying(cmd), TileX(tile), TileY(tile), message);
}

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

	/* Insert at the front in reverse, so each order is valid when tested before the previous one
	 * has come back from the server. */
	for (uint offset : {DEMO_STATION_B, DEMO_STATION_A}) {
		StationID station = GetRailStationAt({TileAddXY(depot, offset, 0), RailLayer::Underground});
		if (station == StationID::Invalid()) continue;
		Order order;
		order.MakeGoToStation(station);
		order.SetNonStopType(OrderNonStopFlag::NonStop);
		Command<Commands::InsertOrder>::Post(STR_ERROR_CAN_T_INSERT_NEW_ORDER, depot, locomotive->index, 0, order);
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
		IConsolePrint(CC_ERROR, "The demo needs 10 x 2 tiles of open ground at height 0 or 1 starting at the depot tile, and 31 dry tiles free underground.");
		return false;
	}

	const TileIndex depot = *origin;
	const uint x = TileX(depot);
	const uint y = TileY(depot);
	IConsolePrint(CC_INFO, "Building a demo metro line from tile {} x {} towards the south-west. Use 'scrollto {} {}' to look at it.", x, y, x, y);

	/* In multiplayer every command is tested against the current map before it is sent, so each
	 * step is sent only once the step it depends on has been executed. */
	_demo = {depot, TileHeight(depot) + 1, 0};
	PostDemoStep();
	return true;
}
