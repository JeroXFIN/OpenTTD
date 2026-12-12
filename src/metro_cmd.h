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
#include "signal_type.h"
#include "rail_type.h"
#include "road_type.h"
#include "station_type.h"
#include "cargo_type.h"
#include "engine_type.h"
#include "network/network_type.h"
#include "vehicle_type.h"

CommandCost CmdBuildMetroTrack(DoCommandFlags flags, TileIndex tile, RailType railtype, Track track);
CommandCost CmdRemoveMetroTrack(DoCommandFlags flags, TileIndex tile, Track track);
CommandCost CmdBuildMetroPortal(DoCommandFlags flags, TileIndex tile, DiagDirection direction);
CommandCost CmdRemoveMetroPortal(DoCommandFlags flags, TileIndex tile);
CommandCost CmdBuildMetroSignal(DoCommandFlags flags, TileIndex tile, Track track, SignalType sigtype, SignalVariant sigvar, bool convert_signal,
		bool skip_existing_signals, bool ctrl_pressed, SignalType cycle_start, SignalType cycle_stop, uint8_t num_dir_cycle, uint8_t signals_copy);
CommandCost CmdRemoveMetroSignal(DoCommandFlags flags, TileIndex tile, Track track);
CommandCost CmdBuildMetroSignalTrack(DoCommandFlags flags, TileIndex tile, TileIndex end_tile, Track track, SignalType sigtype, SignalVariant sigvar,
		bool mode, bool autofill, bool minimise_gaps, uint8_t signal_density);
CommandCost CmdRemoveMetroSignalTrack(DoCommandFlags flags, TileIndex tile, TileIndex end_tile, Track track, bool autofill);

CommandCost CmdBuildMetroTrackLong(DoCommandFlags flags, TileIndex end_tile, TileIndex start_tile, RailType railtype, Track track);
CommandCost CmdRemoveMetroTrackLong(DoCommandFlags flags, TileIndex end_tile, TileIndex start_tile, Track track);

CommandCost CmdBuildMetroStation(DoCommandFlags flags, TileIndex tile, RailType railtype, Axis axis, uint8_t length, StationID station_to_join, bool adjacent);
CommandCost CmdConvertMetroRail(DoCommandFlags flags, TileIndex tile, TileIndex area_start, RailType totype, bool diagonal);
CommandCost CmdRemoveMetroStation(DoCommandFlags flags, TileIndex end, TileIndex start, bool keep_rail);

CommandCost CmdBuildMetroRoad(DoCommandFlags flags, TileIndex tile, RoadType roadtype, RoadBits bits);
CommandCost CmdRemoveMetroRoad(DoCommandFlags flags, TileIndex tile, RoadTramType rtt, RoadBits bits);
CommandCost CmdBuildMetroRoadLong(DoCommandFlags flags, TileIndex end_tile, TileIndex start_tile, RoadType roadtype, Axis axis, bool start_half, bool end_half);
CommandCost CmdRemoveMetroRoadLong(DoCommandFlags flags, TileIndex end_tile, TileIndex start_tile, RoadType roadtype, Axis axis, bool start_half, bool end_half);
CommandCost CmdBuildMetroRoadPortal(DoCommandFlags flags, TileIndex tile, DiagDirection direction);
CommandCost CmdRemoveMetroRoadPortal(DoCommandFlags flags, TileIndex tile);
CommandCost CmdConvertMetroRoad(DoCommandFlags flags, TileIndex tile, TileIndex area_start, RoadType totype, bool diagonal);
CommandCost CmdBuildMetroRoadStop(DoCommandFlags flags, TileIndex tile, RoadType roadtype, RoadStopType stop_type, Axis axis, uint8_t length, StationID station_to_join, bool adjacent);
CommandCost CmdRemoveMetroRoadStop(DoCommandFlags flags, TileIndex end, TileIndex start);

DEF_CMD_TRAIT(Commands::BuildMetroTrack, CmdBuildMetroTrack, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroTrack, CmdRemoveMetroTrack, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::BuildMetroPortal, CmdBuildMetroPortal, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroPortal, CmdRemoveMetroPortal, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::BuildMetroSignal, CmdBuildMetroSignal, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroSignal, CmdRemoveMetroSignal, CommandFlags{}, CommandType::LandscapeConstruction)

DEF_CMD_TRAIT(Commands::BuildMetroStation, CmdBuildMetroStation, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroStation, CmdRemoveMetroStation, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::BuildMetroSignalLong, CmdBuildMetroSignalTrack, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroSignalLong, CmdRemoveMetroSignalTrack, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::ConvertMetroRail, CmdConvertMetroRail, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::BuildMetroTrackLong, CmdBuildMetroTrackLong, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroTrackLong, CmdRemoveMetroTrackLong, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::BuildMetroRoad, CmdBuildMetroRoad, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroRoad, CmdRemoveMetroRoad, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::BuildMetroRoadLong, CmdBuildMetroRoadLong, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroRoadLong, CmdRemoveMetroRoadLong, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::BuildMetroRoadPortal, CmdBuildMetroRoadPortal, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroRoadPortal, CmdRemoveMetroRoadPortal, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::ConvertMetroRoad, CmdConvertMetroRoad, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::BuildMetroRoadStop, CmdBuildMetroRoadStop, CommandFlags{}, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroRoadStop, CmdRemoveMetroRoadStop, CommandFlags{}, CommandType::LandscapeConstruction)

void CcMetroConsole(Commands cmd, const CommandCost &result, TileIndex tile);
void CcMetroDemoStep(Commands cmd, const CommandCost &result, TileIndex tile);
void CcMetroDemoTrain(Commands, const CommandCost &result, VehicleID, uint, uint16_t, CargoArray, TileIndex depot, EngineID, bool, CargoType, ClientID);
void CcMetroDemoWagon(Commands, const CommandCost &result, VehicleID new_veh_id, uint, uint16_t, CargoArray, TileIndex depot, EngineID, bool, CargoType, ClientID);
bool BuildMetroDemoLine(std::optional<TileIndex> origin, RoadType roadtype = INVALID_ROADTYPE);

#endif /* METRO_CMD_H */
