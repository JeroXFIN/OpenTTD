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

CommandCost CmdBuildMetroTrack(DoCommandFlags flags, TileIndex tile, Track track);
CommandCost CmdRemoveMetroTrack(DoCommandFlags flags, TileIndex tile, Track track);
CommandCost CmdBuildMetroPortal(DoCommandFlags flags, TileIndex tile, DiagDirection direction);
CommandCost CmdRemoveMetroPortal(DoCommandFlags flags, TileIndex tile);
CommandCost CmdBuildMetroSignal(DoCommandFlags flags, TileIndex tile, Trackdir direction, bool one_way);
CommandCost CmdRemoveMetroSignal(DoCommandFlags flags, TileIndex tile, Trackdir direction);

CommandCost CmdBuildMetroStation(DoCommandFlags flags, TileIndex tile, Axis axis, uint8_t length);
CommandCost CmdRemoveMetroStation(DoCommandFlags flags, TileIndex tile, bool keep_rail);

DEF_CMD_TRAIT(Commands::BuildMetroTrack, CmdBuildMetroTrack, CommandFlag::Offline, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroTrack, CmdRemoveMetroTrack, CommandFlag::Offline, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::BuildMetroPortal, CmdBuildMetroPortal, CommandFlag::Offline, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroPortal, CmdRemoveMetroPortal, CommandFlag::Offline, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::BuildMetroSignal, CmdBuildMetroSignal, CommandFlag::Offline, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroSignal, CmdRemoveMetroSignal, CommandFlag::Offline, CommandType::LandscapeConstruction)

DEF_CMD_TRAIT(Commands::BuildMetroStation, CmdBuildMetroStation, CommandFlag::Offline, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RemoveMetroStation, CmdRemoveMetroStation, CommandFlag::Offline, CommandType::LandscapeConstruction)

#endif /* METRO_CMD_H */
