/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */


/** @file metro_cmd.h Commands for constructing and removing metro rail. */

#ifndef METRO_CMD_H
#define METRO_CMD_H

#include "command_type.h"
#include "direction_type.h"
#include "track_type.h"
#include "cargo_type.h"
#include "engine_type.h"
#include "network/network_type.h"
#include "vehicle_type.h"

CommandCost CmdBuildMetroTrack(DoCommandFlags flags, TileIndex tile, Track track);
CommandCost CmdRemoveMetroTrack(DoCommandFlags flags, TileIndex tile, Track track);
CommandCost CmdBuildMetroPortal(DoCommandFlags flags, TileIndex tile, DiagDirection direction);
CommandCost CmdRemoveMetroPortal(DoCommandFlags flags, TileIndex tile);
CommandCost CmdBuildMetroSignal(DoCommandFlags flags, TileIndex tile, Trackdir direction, bool one_way);
CommandCost CmdRemoveMetroSignal(DoCommandFlags flags, TileIndex tile, Trackdir direction);

CommandCost CmdBuildMetroTrackLong(DoCommandFlags flags, TileIndex end_tile, TileIndex start_tile, Track track);
CommandCost CmdRemoveMetroTrackLong(DoCommandFlags flags, TileIndex end_tile, TileIndex start_tile, Track track);

CommandCost CmdBuildMetroStation(DoCommandFlags flags, TileIndex tile, Axis axis, uint8_t length);
CommandCost CmdRemoveMetroStation(DoCommandFlags flags, TileIndex tile, bool keep_rail);

DEF_CMD_TRAIT(Commands::BuildMetroTrack, CmdBuildMetroTrack, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroTrack, CmdRemoveMetroTrack, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::BuildMetroPortal, CmdBuildMetroPortal, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroPortal, CmdRemoveMetroPortal, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::BuildMetroSignal, CmdBuildMetroSignal, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroSignal, CmdRemoveMetroSignal, CommandFlags{}, CommandType::LandscapeConstruction)

DEF_CMD_TRAIT(Commands::BuildMetroStation, CmdBuildMetroStation, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroStation, CmdRemoveMetroStation, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::BuildMetroTrackLong, CmdBuildMetroTrackLong, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroTrackLong, CmdRemoveMetroTrackLong, CommandFlags{}, CommandType::LandscapeConstruction)

void CcMetroConsole(Commands cmd, const CommandCost &result, TileIndex tile);
void CcMetroDemoStep(Commands cmd, const CommandCost &result, TileIndex tile);
void CcMetroDemoTrain(Commands, const CommandCost &result, VehicleID, uint, uint16_t, CargoArray, TileIndex depot, EngineID, bool, CargoType, ClientID);
void CcMetroDemoWagon(Commands, const CommandCost &result, VehicleID new_veh_id, uint, uint16_t, CargoArray, TileIndex depot, EngineID, bool, CargoType, ClientID);
bool BuildMetroDemoLine(std::optional<TileIndex> origin);

#endif /* METRO_CMD_H */
