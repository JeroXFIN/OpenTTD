/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_rail.cpp Storage and physical adjacency for the underground rail layer. */

#include "stdafx.h"
#include "metro_rail.h"
#include "tilearea_type.h"
#include "metro_rail_internal.h"
#include "metro_road.h"
#include "bridge_map.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "company_gui.h"
#include "landscape.h"
#include "metro_cmd.h"
#include "pathfinder/yapf/yapf_cache.h"
#include "pbs.h"
#include "rail_map.h"
#include "signal_func.h"
#include "station_base.h"
#include "tile_cmd.h"
#include "train.h"
#include "tunnel_map.h"
#include "vehicle_func.h"
#include "viewport_func.h"
#include "saveload/saveload_error.hpp"

#include "table/strings.h"

#include "safeguards.h"

std::map<TileIndex, MetroCell> _metro_cells;
std::map<TileIndex, MetroPortal> _metro_portals;

namespace {

MetroCell *FindMetroCell(TileIndex tile)
{
	auto it = _metro_cells.find(tile);
	return it == _metro_cells.end() ? nullptr : &it->second;
}

const MetroPortal *FindMetroPortal(RailLocation location)
{
	TileIndex surface = location.tile;
	if (location.layer == RailLayer::Underground) {
		const MetroCell *cell = FindMetroCell(location.tile);
		if (cell == nullptr || cell->surface_portal == INVALID_TILE) return nullptr;
		surface = cell->surface_portal;
	}

	auto it = _metro_portals.find(surface);
	return it == _metro_portals.end() ? nullptr : &it->second;
}

bool IsMetroCoordinate(TileIndex tile)
{
	return IsValidTile(tile) && TileX(tile) > 0 && TileY(tile) > 0;
}

bool IsDryMetroCoordinate(TileIndex tile)
{
	return IsMetroCoordinate(tile) && !IsWaterTile(tile) && !HasTileWaterGround(tile);
}

/** Use the same accounting for track combinations as ordinary rail. */
int InfrastructureUnits(TrackBits tracks)
{
	int count = tracks.Count();
	return TracksOverlap(tracks) ? count * count : count;
}

void AdjustInfrastructure(Owner owner, RailType railtype, int change)
{
	auto &rail = Company::Get(owner)->infrastructure.rail[railtype];
	assert(change >= 0 || rail >= static_cast<uint>(-change));
	if (change < 0) {
		rail -= -change;
	} else {
		rail += change;
	}
	DirtyCompanyInfrastructureWindows(owner);
}

bool IsOccupiedOrReserved(RailLocation location)
{
	if (GetReservedTrackbits(location).Any()) return true;
	if (location.layer == RailLayer::Surface) return EnsureNoVehicleOnGround(location.tile).Failed();
	return HasVehicleOnTile(location.tile, [](const Vehicle *vehicle) {
		return vehicle->type == VehicleType::Train && Train::From(vehicle)->rail_layer == RailLayer::Underground;
	});
}

bool CanBuildMetro(RailType railtype)
{
	return Company::IsValidID(_current_company) && ValParamRailType(railtype);
}

void RefreshRailTrackSignals(RailLocation location, Track track, Owner owner)
{
	for (Trackdir direction : TrackToTrackdirBits(track)) {
		UpdateSignalsOnSegment(location, TrackdirToExitdir(direction), owner);
	}
}

} // namespace

RailLocation MetroStep(RailLocation location, DiagDirection direction)
{
	if (!IsValidTile(location.tile) || !IsValidDiagDirection(direction)) return {};
	TileIndex next = AddTileIndexDiffCWrap(location.tile, TileIndexDiffCByDiagDir(direction));
	if (!IsValidTile(next)) return {};

	if (const MetroPortal *portal = FindMetroPortal(location); portal != nullptr) {
		if (location.layer == RailLayer::Surface && direction == portal->towards_metro) return {portal->underground, RailLayer::Underground};
		if (location.layer == RailLayer::Underground && direction == ReverseDiagDir(portal->towards_metro)) return {portal->surface, RailLayer::Surface};
	}

	/* The edge at the other end of a portal is reserved for its reciprocal link. */
	RailLocation target{next, location.layer};
	if (const MetroPortal *portal = FindMetroPortal(target); portal != nullptr) {
		DiagDirection portal_exit = target.layer == RailLayer::Surface ? portal->towards_metro : ReverseDiagDir(portal->towards_metro);
		if (direction == ReverseDiagDir(portal_exit)) return {};
	}
	return target;
}

bool IsMetroTrainLocation(RailLocation location)
{
	return location.layer == RailLayer::Underground || _metro_portals.contains(location.tile);
}

bool HasMetroRail()
{
	return !_metro_cells.empty();
}

bool HasMetroTrack(TileIndex tile)
{
	return _metro_cells.contains(tile);
}

TrackStatus GetMetroTrackStatus(RailLocation location, DiagDirection side)
{
	if (location.layer == RailLayer::Underground) {
		const MetroCell *cell = FindMetroCell(location.tile);
		if (cell == nullptr) return {};
		TrackdirBits directions = TrackBitsToTrackdirBits(cell->tracks);
		TrackdirBits red = cell->signals;
		red.Reset(cell->green);
		/* Like surface rail, the back of a signal blocks unless it is a two-way path signal. */
		for (Trackdir td : cell->signals) {
			if (!cell->signals.Test(ReverseTrackdir(td)) && cell->GetSignalType(TrackdirToTrack(td)) != SignalType::Path) red.Set(ReverseTrackdir(td));
		}
		return {directions, red};
	}
	if (!IsValidTile(location.tile)) return {};
	return GetTileTrackStatus(location.tile, TransportType::Rail, RoadTramType::Invalid, side);
}

TrackBits GetMetroTrackBits(RailLocation location)
{
	if (location.layer == RailLayer::Underground) {
		const MetroCell *cell = FindMetroCell(location.tile);
		return cell == nullptr ? TrackBits{} : cell->tracks;
	}
	return TrackdirBitsToTrackBits(GetMetroTrackStatus(location).trackdirs);
}

RailType GetMetroRailType(RailLocation location)
{
	if (location.layer == RailLayer::Underground) {
		const MetroCell *cell = FindMetroCell(location.tile);
		return cell == nullptr ? INVALID_RAILTYPE : cell->railtype;
	}
	return IsValidTile(location.tile) ? GetTileRailType(location.tile) : INVALID_RAILTYPE;
}

Owner GetMetroRailOwner(RailLocation location)
{
	if (location.layer == RailLayer::Underground) {
		const MetroCell *cell = FindMetroCell(location.tile);
		return cell == nullptr ? INVALID_OWNER : cell->owner;
	}
	return GetMetroRailType(location) != INVALID_RAILTYPE ? GetTileOwner(location.tile) : INVALID_OWNER;
}

int GetMetroRailZ(RailLocation location, int x, int y)
{
	if (location.layer == RailLayer::Surface) return GetSlopePixelZ(x, y, true);

	const MetroCell *cell = FindMetroCell(location.tile);
	if (cell == nullptr || cell->downhill == DiagDirection::Invalid) return METRO_RAIL_Z;

	/* Use a full tile length so the grade meets the adjoining cell's height exactly. */
	int progress = DiagDirToAxis(cell->downhill) == Axis::X
		? x - static_cast<int>(TileX(location.tile) * TILE_SIZE)
		: y - static_cast<int>(TileY(location.tile) * TILE_SIZE);
	if (cell->downhill == DiagDirection::NE || cell->downhill == DiagDirection::NW) progress = TILE_SIZE - progress;
	return cell->high_z - Clamp(progress, 0, static_cast<int>(TILE_SIZE)) * static_cast<int>(TILE_HEIGHT) / static_cast<int>(TILE_SIZE);
}

bool MetroRailMaySlope(RailLocation location)
{
	if (location.layer == RailLayer::Surface) return false;
	const MetroCell *cell = FindMetroCell(location.tile);
	return cell != nullptr && cell->downhill != DiagDirection::Invalid;
}

bool HasRailSignal(RailLocation location, Trackdir direction)
{
	if (location.layer == RailLayer::Surface) return HasSignalOnTrackdir(location.tile, direction);
	const MetroCell *cell = FindMetroCell(location.tile);
	return cell != nullptr && cell->signals.Test(direction);
}

bool HasRailPathSignal(RailLocation location, Trackdir direction)
{
	if (location.layer == RailLayer::Surface) return HasPbsSignalOnTrackdir(location.tile, direction);
	const MetroCell *cell = FindMetroCell(location.tile);
	return cell != nullptr && cell->signals.Test(direction) && IsPbsSignal(cell->GetSignalType(TrackdirToTrack(direction)));
}

bool IsRailOnewaySignalBlocking(RailLocation location, Trackdir direction)
{
	if (location.layer == RailLayer::Surface) return HasOnewaySignalBlockingTrackdir(location.tile, direction);
	const MetroCell *cell = FindMetroCell(location.tile);
	return cell != nullptr && cell->signals.Test(ReverseTrackdir(direction)) && !cell->signals.Test(direction) &&
			cell->GetSignalType(TrackdirToTrack(direction)) != SignalType::Path;
}

SignalType GetRailSignalType(RailLocation location, Track track)
{
	if (location.layer == RailLayer::Surface) return GetSignalType(location.tile, track);
	return _metro_cells.at(location.tile).GetSignalType(track);
}

void SetRailSignalGreen(RailLocation location, Trackdir direction, bool green)
{
	if (location.layer == RailLayer::Surface) {
		SetSignalStateByTrackdir(location.tile, direction, green ? SignalState::Green : SignalState::Red);
	} else {
		_metro_cells.at(location.tile).green.Set(direction, green);
	}
	MarkTileDirtyByTile(location.tile);
}

bool IsRailSignalGreen(RailLocation location, Trackdir direction)
{
	if (location.layer == RailLayer::Surface) return GetSignalStateByTrackdir(location.tile, direction) == SignalState::Green;
	const MetroCell *cell = FindMetroCell(location.tile);
	return cell != nullptr && cell->green.Test(direction);
}

void SetRailPathSignalGreen(RailLocation location, Trackdir direction, bool green)
{
	assert(HasRailPathSignal(location, direction));
	SetRailSignalGreen(location, direction, green);
}

TrackBits GetMetroTrackReservation(TileIndex tile)
{
	const MetroCell *cell = FindMetroCell(tile);
	return cell == nullptr ? TrackBits{} : cell->reservation;
}

void SetMetroTrackReservation(TileIndex tile, TrackBits reservation)
{
	MetroCell *cell = FindMetroCell(tile);
	assert(cell != nullptr && !TracksOverlap(reservation) && (reservation & cell->tracks) == reservation);
	cell->reservation = reservation;
	/* Like surface rail, redraw the tile so a reservation shown in red clears as soon as it is released. */
	if (_settings_client.gui.show_track_reservation) MarkTileDirtyByTile(tile);
}

bool IsMetroRampOrPortal(TileIndex tile)
{
	if (IsMetroRoadRampOrPortal(tile)) return true;
	if (_metro_portals.empty()) return false;
	if (_metro_portals.contains(tile)) return true;
	const MetroCell *cell = FindMetroCell(tile);
	return cell != nullptr && cell->downhill != DiagDirection::Invalid;
}

bool IsMetroPortalFootprint(TileIndex tile)
{
	if (IsMetroRoadFootprint(tile)) return true;
	if (_metro_portals.empty()) return false;
	if (_metro_portals.contains(tile)) return true;
	const MetroCell *cell = FindMetroCell(tile);
	return cell != nullptr && cell->surface_portal != INVALID_TILE;
}

bool IsMetroRampExposedAt(TileIndex tile, int min_height)
{
	if (IsMetroRoadRampExposedAt(tile, min_height)) return true;
	if (_metro_portals.empty()) return false;
	const MetroCell *cell = FindMetroCell(tile);
	return cell != nullptr && cell->downhill != DiagDirection::Invalid && min_height * static_cast<int>(TILE_HEIGHT) < cell->high_z;
}

size_t CountMetroTrackCells()
{
	return _metro_cells.size();
}

CommandCost CmdBuildMetroTrack(DoCommandFlags flags, TileIndex tile, RailType railtype, Track track)
{
	if (!CanBuildMetro(railtype) || !IsValidTrack(track) || !IsMetroCoordinate(tile)) return CMD_ERROR;
	if (!IsDryMetroCoordinate(tile)) return CommandCost(STR_ERROR_CAN_T_BUILD_ON_WATER);
	if (IsMetroRampOrPortal(tile)) return CommandCost(STR_ERROR_MUST_DEMOLISH_TUNNEL_FIRST);
	if (HasMetroRoadCell(tile)) return CommandCost(STR_ERROR_MUST_REMOVE_ROAD_FIRST);

	const MetroCell *cell = FindMetroCell(tile);
	TrackBits tracks{};
	CommandCost cost(ExpensesType::Construction, RailBuildCost(railtype) + _price[Price::BuildTunnel]);
	if (cell != nullptr) {
		CommandCost ownership = CheckOwnership(cell->owner);
		if (ownership.Failed()) return ownership;
		tracks = cell->tracks;
		if (tracks.Test(track)) return CommandCost(STR_ERROR_ALREADY_BUILT);
		if (cell->station != StationID::Invalid()) return CMD_ERROR;
		if (cell->signals.Any() && TracksOverlap(tracks | track)) return CommandCost(STR_ERROR_MUST_REMOVE_SIGNALS_FIRST);
		if (IsOccupiedOrReserved({tile, RailLayer::Underground})) return CommandCost(STR_ERROR_TRAIN_IN_THE_WAY);
		if (!IsCompatibleRail(cell->railtype, railtype)) return CommandCost(STR_ERROR_IMPOSSIBLE_TRACK_COMBINATION);
		/* As on the surface, upgrade the cell when engines for the present type also run on the new one. */
		if (cell->railtype != railtype && !HasPowerOnRail(railtype, cell->railtype)) {
			if (!HasPowerOnRail(cell->railtype, railtype)) return CMD_ERROR;
			CommandCost ret = Command<Commands::ConvertMetroRail>::Do(flags, tile, tile, railtype, false);
			if (ret.Failed()) return ret;
			cost.AddCost(ret.GetCost());
		}
	}

	if (flags.Test(DoCommandFlag::Execute)) {
		MetroCell &target = _metro_cells.try_emplace(tile, MetroCell{tracks, _current_company, railtype, {}}).first->second;
		target.tracks.Set(track);
		AdjustInfrastructure(_current_company, target.railtype, InfrastructureUnits(tracks | track) - InfrastructureUnits(tracks));
		YapfNotifyTrackLayoutChange(tile, track);
		MarkTileDirtyByTile(tile);
		RefreshRailTrackSignals({tile, RailLayer::Underground}, track, _current_company);
	}
	return cost;
}

CommandCost CmdRemoveMetroTrack(DoCommandFlags flags, TileIndex tile, Track track)
{
	if (!Company::IsValidID(_current_company) || !IsValidTrack(track) || !IsMetroCoordinate(tile)) return CMD_ERROR;
	const MetroCell *cell = FindMetroCell(tile);
	if (cell == nullptr || !cell->tracks.Test(track)) return CommandCost(STR_ERROR_THERE_IS_NO_RAILROAD_TRACK);
	CommandCost ownership = CheckOwnership(cell->owner);
	if (ownership.Failed()) return ownership;
	if (cell->downhill != DiagDirection::Invalid) return CommandCost(STR_ERROR_MUST_DEMOLISH_TUNNEL_FIRST);
	if (cell->station != StationID::Invalid()) return CMD_ERROR;
	if (cell->signals.Any(TrackToTrackdirBits(track))) return CommandCost(STR_ERROR_MUST_REMOVE_SIGNALS_FIRST);
	if (IsOccupiedOrReserved({tile, RailLayer::Underground})) return CommandCost(STR_ERROR_TRAIN_IN_THE_WAY);

	const RailType railtype = cell->railtype;
	if (flags.Test(DoCommandFlag::Execute)) {
		TrackBits remaining = cell->tracks;
		remaining.Reset(track);
		AdjustInfrastructure(cell->owner, railtype, InfrastructureUnits(remaining) - InfrastructureUnits(cell->tracks));
		if (remaining.None()) {
			_metro_cells.erase(tile);
		} else {
			_metro_cells.at(tile).tracks = remaining;
		}
		YapfNotifyTrackLayoutChange(tile, track);
		MarkTileDirtyByTile(tile);
		RefreshRailTrackSignals({tile, RailLayer::Underground}, track, _current_company);
	}
	return {ExpensesType::Construction, RailClearCost(railtype) + _price[Price::ClearTunnel]};
}

extern CommandCost ValidateAutoDrag(Trackdir *trackdir, TileIndex start, TileIndex end);
extern const TrackdirIndexArray<TileIndexDiffC> _trackdelta;
extern Trackdir GetOtherTrackdir(Trackdir trackdir);

/**
 * Build or remove a dragged stretch of underground track, following the same path as surface autorail.
 * Tiles that already have the track, or cannot take it, are skipped once some track has been placed.
 */
static CommandCost MetroTrackHelper(DoCommandFlags flags, TileIndex start_tile, TileIndex end_tile, RailType railtype, Track track, bool remove, std::vector<TileIndex> *blocked = nullptr)
{
	if (!IsValidTrack(track) || !IsValidTile(start_tile) || !IsValidTile(end_tile)) return CMD_ERROR;
	Trackdir trackdir = TrackToTrackdir(track);
	CommandCost ret = ValidateAutoDrag(&trackdir, start_tile, end_tile);
	if (ret.Failed()) return ret;

	CommandCost total(ExpensesType::Construction);
	CommandCost last_error = CMD_ERROR;
	bool had_success = false;
	TileIndex tile = start_tile;
	for (;;) {
		ret = remove ? Command<Commands::RemoveMetroTrack>::Do(flags, tile, TrackdirToTrack(trackdir)) :
				Command<Commands::BuildMetroTrack>::Do(flags, tile, railtype, TrackdirToTrack(trackdir));
		if (ret.Succeeded()) {
			had_success = true;
			total.AddCost(ret.GetCost());
		} else {
			if (!remove && ret.GetErrorMessage() == STR_ERROR_ALREADY_BUILT) {
				had_success = true;
			} else if (blocked != nullptr) {
				blocked->push_back(tile);
			}
			last_error = std::move(ret);
			if (last_error.GetErrorMessage() == STR_ERROR_OWNED_BY) break;
		}
		if (tile == end_tile) break;
		tile = AddTileIndexDiffCWrap(tile, _trackdelta[trackdir]);
		if (!IsValidTile(tile)) break;
		if (!IsDiagonalTrackdir(trackdir)) trackdir = GetOtherTrackdir(trackdir);
	}
	return had_success ? total : last_error;
}

/** Dry run the same walk as construction, recording gaps for the viewport. */
CommandCost QuoteMetroTrack(TileIndex start, TileIndex end, RailType railtype, Track track, std::vector<TileIndex> &blocked)
{
	blocked.clear();
	if (!ValParamRailType(railtype)) return CMD_ERROR;
	return MetroTrackHelper(DoCommandFlag::QueryCost, start, end, railtype, track, false, &blocked);
}

CommandCost CmdBuildMetroTrackLong(DoCommandFlags flags, TileIndex end_tile, TileIndex start_tile, RailType railtype, Track track)
{
	if (!ValParamRailType(railtype)) return CMD_ERROR;
	return MetroTrackHelper(flags, start_tile, end_tile, railtype, track, false);
}

CommandCost CmdRemoveMetroTrackLong(DoCommandFlags flags, TileIndex end_tile, TileIndex start_tile, Track track)
{
	return MetroTrackHelper(flags, start_tile, end_tile, INVALID_RAILTYPE, track, true);
}

/**
 * Convert underground rail in an area to another rail type, as CmdConvertRail does on the surface.
 * Track with a train on it or a path reserved through it is left alone.
 */
CommandCost CmdConvertMetroRail(DoCommandFlags flags, TileIndex tile, TileIndex area_start, RailType totype, bool diagonal)
{
	if (!Company::IsValidID(_current_company) || !ValParamRailType(totype) || !IsValidTile(tile) || !IsValidTile(area_start)) return CMD_ERROR;

	CommandCost cost(ExpensesType::Construction);
	CommandCost error(STR_ERROR_NO_SUITABLE_RAILROAD_TRACK);
	bool converted = false;
	for (TileIndex cur_tile : CreateOrthoDiagonalArea(tile, area_start, diagonal)) {
		MetroCell *cell = FindMetroCell(cur_tile);
		if (cell == nullptr || cell->tracks.None() || cell->railtype == totype) continue;
		if (cell->owner != _current_company) {
			error = CheckOwnership(cell->owner);
			continue;
		}
		if (IsOccupiedOrReserved({cur_tile, RailLayer::Underground})) {
			error = CommandCost(STR_ERROR_TRAIN_IN_THE_WAY);
			continue;
		}

		converted = true;
		cost.AddCost(RailConvertCost(cell->railtype, totype) * cell->tracks.Count());
		if (flags.Test(DoCommandFlag::Execute)) {
			int units = InfrastructureUnits(cell->tracks);
			AdjustInfrastructure(cell->owner, cell->railtype, -units);
			AdjustInfrastructure(cell->owner, totype, units);
			cell->railtype = totype;
			for (Track track : cell->tracks) YapfNotifyTrackLayoutChange(cur_tile, track);
			MarkTileDirtyByTile(cur_tile);
		}
	}
	return converted ? cost : error;
}

CommandCost CmdBuildMetroPortal(DoCommandFlags flags, TileIndex tile, DiagDirection direction)
{
	if (!Company::IsValidID(_current_company) || !IsMetroCoordinate(tile) || !IsValidDiagDirection(direction)) return CMD_ERROR;
	if (IsMetroRampOrPortal(tile)) return CommandCost(STR_ERROR_MUST_DEMOLISH_TUNNEL_FIRST);
	Track track = DiagDirToDiagTrack(direction);
	if (!IsDryMetroCoordinate(tile) || !IsPlainRailTile(tile) || HasSignals(tile) || GetTrackBits(tile) != track ||
			IsBridgeAbove(tile)) return CommandCost(STR_ERROR_SITE_UNSUITABLE_FOR_TUNNEL);
	/* The ramp takes the rail type of the surface track it continues. */
	const RailType railtype = GetRailType(tile);
	CommandCost ownership = CheckTileOwnership(tile);
	if (ownership.Failed()) return ownership;

	int height;
	if (!IsTileFlat(tile, &height) || IsTunnelInWay(tile, height)) return CommandCost(STR_ERROR_SITE_UNSUITABLE_FOR_TUNNEL);
	if (IsOccupiedOrReserved({tile})) return CommandCost(STR_ERROR_TRAIN_IN_THE_WAY);
	if (height + 1 > UINT8_MAX) return CommandCost(STR_ERROR_SITE_UNSUITABLE_FOR_TUNNEL);

	/* The head is existing surface rail. Beyond it the tunnel enters a hillside, exactly like an
	 * ordinary tunnel entrance, and then descends one height level per tile under the hill to
	 * the metro. The ramp needs one tile per height level above the metro. */
	const uint8_t ramp_length = height + 1;
	std::vector<TileIndex> ramp;
	ramp.reserve(ramp_length);
	TileIndex cursor = tile;
	for (int i = 0; i < ramp_length; i++) {
		cursor = AddTileIndexDiffCWrap(cursor, TileIndexDiffCByDiagDir(direction));
		if (!IsDryMetroCoordinate(cursor) || HasMetroTrack(cursor) || HasMetroRoadCell(cursor)) return CommandCost(STR_ERROR_SITE_UNSUITABLE_FOR_TUNNEL);
		for (int z = 0; z <= height; z++) {
			if (IsTunnelInWay(cursor, z)) return CommandCost(STR_ERROR_ANOTHER_TUNNEL_IN_THE_WAY);
		}
		if (i == 0) {
			auto [slope, z] = GetTileSlopeZ(cursor);
			if (!IsTileType(cursor, TileType::Clear) || GetInclinedSlopeDirection(slope) != direction || z != height || IsBridgeAbove(cursor)) {
				return CommandCost(STR_ERROR_METRO_PORTAL_NEEDS_HILLSIDE);
			}
			if (IsOccupiedOrReserved({cursor})) return CommandCost(STR_ERROR_TRAIN_IN_THE_WAY);
		} else if (GetTileZ(cursor) < height - i) {
			/* The ramp would come out of the ground. */
			return CommandCost(STR_ERROR_METRO_PORTAL_GROUND_TOO_LOW);
		}
		ramp.push_back(cursor);
	}

	if (flags.Test(DoCommandFlag::Execute)) {
		int z = height * static_cast<int>(TILE_HEIGHT);
		for (TileIndex ramp_tile : ramp) {
			_metro_cells.emplace(ramp_tile, MetroCell{track, _current_company, railtype, {}, direction, z});
			MarkTileDirtyByTile(ramp_tile);
			z -= static_cast<int>(TILE_HEIGHT);
		}
		_metro_cells.at(ramp.front()).surface_portal = tile;
		_metro_portals.emplace(tile, MetroPortal{tile, ramp.front(), direction, ramp_length});
		AdjustInfrastructure(_current_company, railtype, ramp_length);
		YapfNotifyTrackLayoutChange(tile, track);
		MarkTileDirtyByTile(tile);
		RefreshRailTrackSignals({tile}, track, _current_company);
	}
	return {ExpensesType::Construction, (_price[Price::BuildTunnel] + RailBuildCost(railtype)) * ramp_length + _price[Price::BuildTunnel]};
}

CommandCost CmdRemoveMetroPortal(DoCommandFlags flags, TileIndex tile)
{
	if (!Company::IsValidID(_current_company) || !IsMetroCoordinate(tile)) return CMD_ERROR;
	auto it = _metro_portals.find(tile);
	if (it == _metro_portals.end()) return CommandCost(STR_ERROR_THERE_IS_NO_RAILROAD_TRACK);
	const MetroPortal portal = it->second;
	Owner owner = _metro_cells.at(portal.underground).owner;
	CommandCost ownership = CheckOwnership(owner);
	if (ownership.Failed()) return ownership;

	if (IsOccupiedOrReserved({tile})) return CommandCost(STR_ERROR_TRAIN_IN_THE_WAY);
	auto step = TileIndexDiffCByDiagDir(portal.towards_metro);
	TileIndex cursor = portal.underground;
	for (uint8_t i = 0; i < portal.ramp_length; i++, cursor = AddTileIndexDiffCWrap(cursor, step)) {
		if (IsOccupiedOrReserved({cursor, RailLayer::Underground}) || IsOccupiedOrReserved({cursor})) {
			return CommandCost(STR_ERROR_TRAIN_IN_THE_WAY);
		}
	}

	if (flags.Test(DoCommandFlag::Execute)) {
		cursor = portal.underground;
		for (uint8_t i = 0; i < portal.ramp_length; i++, cursor = AddTileIndexDiffCWrap(cursor, step)) {
			AdjustInfrastructure(owner, _metro_cells.at(cursor).railtype, -1);
			_metro_cells.erase(cursor);
			MarkTileDirtyByTile(cursor);
		}
		_metro_portals.erase(it);
		Track track = DiagDirToDiagTrack(portal.towards_metro);
		YapfNotifyTrackLayoutChange(tile, track);
		MarkTileDirtyByTile(tile);
		RefreshRailTrackSignals({tile}, track, owner);
		TileIndex ramp_end = AddTileIndexDiffCWrap(cursor, TileIndexDiffCByDiagDir(ReverseDiagDir(portal.towards_metro)));
		RefreshRailTrackSignals({ramp_end, RailLayer::Underground}, track, owner);
	}
	return {ExpensesType::Construction, _price[Price::ClearTunnel] * (portal.ramp_length + 1)};
}

/**
 * The direction surface rail keeps in the higher of a track's two signal bits, so new one-way signals face, and signals
 * cycle and copy, as they do on the surface. For the left and right pieces that is the northbound direction.
 * @param track The track.
 * @return The trackdir counted first.
 */
static Trackdir GetMetroSignalFirstTrackdir(Track track)
{
	const Trackdir first = TrackToTrackdir(track);
	return SignalAlongTrackdir(first) == KillFirstBit(SignalOnTrack(track)) ? first : ReverseTrackdir(first);
}

/** Signal directions on a track: bit 1 along its first trackdir, bit 0 against it, as surface CycleSignalSide counts them. */
static uint8_t GetMetroSignalDirs(const MetroCell &cell, Track track)
{
	Trackdir along = GetMetroSignalFirstTrackdir(track);
	return (cell.signals.Test(along) ? 2 : 0) | (cell.signals.Test(ReverseTrackdir(along)) ? 1 : 0);
}

static void SetMetroSignalDirs(MetroCell &cell, Track track, uint8_t dirs)
{
	Trackdir along = GetMetroSignalFirstTrackdir(track);
	cell.signals.Set(along, HasBit(dirs, 1));
	cell.signals.Set(ReverseTrackdir(along), HasBit(dirs, 0));
	cell.green &= cell.signals;
}

/**
 * Build, cycle or convert underground signals, with the same options as CmdBuildSingleSignal.
 * @param signals_copy Signal directions to copy when dragging, as GetMetroSignalDirs gives them; 0 when not copying.
 */
CommandCost CmdBuildMetroSignal(DoCommandFlags flags, TileIndex tile, Track track, SignalType sigtype, SignalVariant sigvar, bool convert_signal,
		bool skip_existing_signals, bool ctrl_pressed, SignalType cycle_start, SignalType cycle_stop, uint8_t num_dir_cycle, uint8_t signals_copy)
{
	if (!Company::IsValidID(_current_company) || !IsValidTrack(track) || !IsMetroCoordinate(tile)) return CMD_ERROR;
	if (sigtype >= SignalType::End || sigvar >= SignalVariant::End) return CMD_ERROR;
	if (cycle_start > cycle_stop || cycle_stop >= SignalType::End || signals_copy > 3) return CMD_ERROR;

	if (ctrl_pressed) sigvar = (sigvar == SignalVariant::Electric ? SignalVariant::Semaphore : SignalVariant::Electric);

	MetroCell *cell = FindMetroCell(tile);
	if (cell == nullptr || !cell->tracks.Test(track)) return CommandCost(STR_ERROR_THERE_IS_NO_RAILROAD_TRACK);
	if (cell->owner != _current_company) return CheckOwnership(cell->owner);
	if (TracksOverlap(cell->tracks) || cell->station != StationID::Invalid() || cell->downhill != DiagDirection::Invalid) {
		return CommandCost(STR_ERROR_NO_SUITABLE_RAILROAD_TRACK);
	}

	bool has_signal = cell->HasSignalOnTrack(track);
	if (skip_existing_signals && has_signal) return CommandCost();
	if (convert_signal && !has_signal) return CommandCost(STR_ERROR_THERE_ARE_NO_SIGNALS);
	if (IsOccupiedOrReserved({tile, RailLayer::Underground})) return CommandCost(STR_ERROR_TRAIN_IN_THE_WAY);

	CommandCost cost;
	if (!has_signal) {
		cost = CommandCost(ExpensesType::Construction, _price[Price::BuildSignals]);
	} else if ((signals_copy != 0 && sigvar != cell->GetSignalVariant(track)) ||
			(convert_signal && (ctrl_pressed || cell->GetSignalVariant(track) != sigvar))) {
		/* Changing between lights and semaphores costs money; type and direction changes are free. */
		cost = CommandCost(ExpensesType::Construction, _price[Price::BuildSignals] + _price[Price::ClearSignals]);
	}

	if (flags.Test(DoCommandFlag::Execute)) {
		Company *company = Company::Get(cell->owner);
		company->infrastructure.signal -= cell->signals.Count();

		uint8_t dirs = GetMetroSignalDirs(*cell, track);
		auto keep_one_way_for_path = [&](SignalType type) {
			if (IsPbsSignal(type) && dirs == 3) dirs = 2;
		};
		if (signals_copy != 0) {
			dirs = signals_copy;
			cell->SetSignalType(track, sigtype);
			cell->SetSignalVariant(track, sigvar);
		} else if (!has_signal) {
			dirs = IsPbsSignal(sigtype) ? 2 : 3;
			cell->SetSignalType(track, sigtype);
			cell->SetSignalVariant(track, sigvar);
			while (num_dir_cycle-- > 0) {
				if (--dirs == 0) dirs = IsPbsSignal(sigtype) ? 2 : 3;
			}
		} else if (convert_signal) {
			if (ctrl_pressed) {
				cell->SetSignalVariant(track, cell->GetSignalVariant(track) == SignalVariant::Electric ? SignalVariant::Semaphore : SignalVariant::Electric);
			} else {
				cell->SetSignalType(track, sigtype);
				cell->SetSignalVariant(track, sigvar);
				keep_one_way_for_path(sigtype);
			}
		} else if (ctrl_pressed) {
			/* Cycle the signal type between cycle_start and cycle_stop. */
			SignalType next = static_cast<SignalType>(to_underlying(cell->GetSignalType(track)) + 1);
			if (next < cycle_start || next > cycle_stop) next = cycle_start;
			cell->SetSignalType(track, next);
			keep_one_way_for_path(next);
		} else {
			/* Cycle the signal side: both -> one -> other -> both; path signals skip both. */
			if (--dirs == 0) dirs = IsPbsSignal(cell->GetSignalType(track)) ? 2 : 3;
		}
		SetMetroSignalDirs(*cell, track, dirs);

		/* Path signals are red until a train reserves through them; block signals are set by their blocks. */
		TrackdirBits on_track = TrackToTrackdirBits(track);
		cell->green.Reset(on_track);
		if (!IsPbsSignal(cell->GetSignalType(track))) cell->green |= cell->signals & on_track;

		company->infrastructure.signal += cell->signals.Count();
		DirtyCompanyInfrastructureWindows(cell->owner);
		YapfNotifyTrackLayoutChange(tile, track);
		MarkTileDirtyByTile(tile);
		RefreshRailTrackSignals({tile, RailLayer::Underground}, track, cell->owner);
	}
	return cost;
}

CommandCost CmdRemoveMetroSignal(DoCommandFlags flags, TileIndex tile, Track track)
{
	if (!Company::IsValidID(_current_company) || !IsValidTrack(track) || !IsMetroCoordinate(tile)) return CMD_ERROR;
	MetroCell *cell = FindMetroCell(tile);
	if (cell == nullptr || !cell->tracks.Test(track)) return CommandCost(STR_ERROR_THERE_IS_NO_RAILROAD_TRACK);
	if (!cell->HasSignalOnTrack(track)) return CommandCost(STR_ERROR_THERE_ARE_NO_SIGNALS);
	if (cell->owner != _current_company) return CheckOwnership(cell->owner);
	if (IsOccupiedOrReserved({tile, RailLayer::Underground})) return CommandCost(STR_ERROR_TRAIN_IN_THE_WAY);

	if (flags.Test(DoCommandFlag::Execute)) {
		Company *company = Company::Get(cell->owner);
		company->infrastructure.signal -= cell->signals.Count();
		SetMetroSignalDirs(*cell, track, 0);
		cell->SetSignalType(track, SignalType::Block);
		cell->SetSignalVariant(track, SignalVariant::Electric);
		company->infrastructure.signal += cell->signals.Count();
		DirtyCompanyInfrastructureWindows(cell->owner);
		YapfNotifyTrackLayoutChange(tile, track);
		MarkTileDirtyByTile(tile);
		RefreshRailTrackSignals({tile, RailLayer::Underground}, track, cell->owner);
	}
	return {ExpensesType::Construction, _price[Price::ClearSignals]};
}

/** Follow underground track to the next cell for signal autofill; stops at junctions, ramps, stations and, when building, existing signals. */
static bool AdvanceMetroSignalAutoFill(TileIndex &tile, Trackdir &trackdir, bool remove)
{
	tile = AddTileIndexDiffCWrap(tile, _trackdelta[trackdir]);
	if (tile == INVALID_TILE) return false;
	const MetroCell *cell = FindMetroCell(tile);
	if (cell == nullptr || TracksOverlap(cell->tracks) || cell->downhill != DiagDirection::Invalid || cell->station != StationID::Invalid()) return false;

	TrackdirBits trackdirs = TrackBitsToTrackdirBits(cell->tracks) & TrackdirReachesTrackdirs(trackdir);
	if (trackdirs.Count() != 1) return false;
	trackdir = FindFirstTrackdir(trackdirs);
	return remove || !cell->HasSignalOnTrack(TrackdirToTrack(trackdir));
}

/** Build or remove signals along a dragged stretch of underground track, like CmdSignalTrackHelper. */
static CommandCost MetroSignalTrackHelper(DoCommandFlags flags, TileIndex tile, TileIndex end_tile, Track track, SignalType sigtype, SignalVariant sigvar,
		bool mode, bool remove, bool autofill, bool minimise_gaps, int signal_density)
{
	if (!IsValidTile(tile) || !IsValidTile(end_tile) || !IsValidTrack(track)) return CMD_ERROR;
	if (signal_density == 0 || signal_density > 20) return CMD_ERROR;
	if (!remove && (sigtype >= SignalType::End || sigvar >= SignalVariant::End)) return CMD_ERROR;

	const MetroCell *start_cell = FindMetroCell(tile);
	if (start_cell == nullptr) return CommandCost(STR_ERROR_THERE_IS_NO_RAILROAD_TRACK);

	signal_density *= TILE_AXIAL_DISTANCE;
	Trackdir trackdir = TrackToTrackdir(track);
	CommandCost ret = ValidateAutoDrag(&trackdir, tile, end_tile);
	if (ret.Failed()) return ret;
	track = TrackdirToTrack(trackdir);
	if (!start_cell->tracks.Test(track)) return CMD_ERROR;
	const TileIndex start_tile = tile;
	const Trackdir start_trackdir = trackdir;

	/* Copy the style of a signal on the first tile; otherwise drag two-way block or one-way path signals. */
	bool along = true;
	bool against = !IsPbsSignal(sigtype);
	if (start_cell->HasSignalOnTrack(track)) {
		along = start_cell->signals.Test(trackdir);
		against = start_cell->signals.Test(ReverseTrackdir(trackdir));
		sigvar = start_cell->GetSignalVariant(track);
		sigtype = start_cell->GetSignalType(track);
		if (sigtype == SignalType::Entry || sigtype == SignalType::Exit) sigtype = SignalType::Block;
	}

	int signal_ctr = 0;
	int last_used_ctr = -signal_density;
	int last_suitable_ctr = 0;
	TileIndex last_suitable_tile = INVALID_TILE;
	Trackdir last_suitable_trackdir = Trackdir::Invalid;
	CommandCost total_cost(ExpensesType::Construction);
	CommandCost last_error = CMD_ERROR;
	bool had_success = false;
	auto build_signal = [&](TileIndex at, Trackdir td, bool test_only) {
		Track at_track = TrackdirToTrack(td);
		bool first_is_along = td == GetMetroSignalFirstTrackdir(at_track);
		uint8_t dirs = 0;
		if (along) dirs |= first_is_along ? 2 : 1;
		if (against) dirs |= first_is_along ? 1 : 2;

		DoCommandFlags do_flags = test_only ? DoCommandFlags{flags}.Reset(DoCommandFlag::Execute) : flags;
		CommandCost result = remove ? Command<Commands::RemoveMetroSignal>::Do(do_flags, at, at_track) :
				Command<Commands::BuildMetroSignal>::Do(do_flags, at, at_track, sigtype, sigvar, false, signal_ctr == 0, mode, SignalType::Block, SignalType::Block, 0, dirs);
		if (test_only) return result.Succeeded();
		if (result.Succeeded()) {
			had_success = true;
			total_cost.AddCost(result.GetCost());
		} else if (result.GetErrorMessage() != STR_ERROR_THERE_IS_NO_RAILROAD_TRACK || last_error.GetErrorMessage() == INVALID_STRING_ID) {
			last_error = result;
		}
		return result.Succeeded();
	};

	for (;;) {
		if (remove) {
			build_signal(tile, trackdir, false);
		} else if (minimise_gaps) {
			if (signal_ctr > last_used_ctr + signal_density && last_suitable_tile != INVALID_TILE) {
				if (build_signal(last_suitable_tile, last_suitable_trackdir, false)) {
					last_suitable_tile = INVALID_TILE;
					last_used_ctr = last_suitable_ctr;
				}
			}
			if (signal_ctr == last_used_ctr + signal_density) {
				if (build_signal(tile, trackdir, false)) {
					last_used_ctr = signal_ctr;
					last_suitable_tile = INVALID_TILE;
				}
			} else if (build_signal(tile, trackdir, true)) {
				last_suitable_tile = tile;
				last_suitable_ctr = signal_ctr;
				last_suitable_trackdir = trackdir;
			}
		} else if (signal_ctr >= last_used_ctr + signal_density) {
			build_signal(tile, trackdir, false);
			last_used_ctr = signal_ctr;
		}

		signal_ctr += IsDiagonalTrackdir(trackdir) ? TILE_AXIAL_DISTANCE : TILE_CORNER_DISTANCE;
		if (autofill) {
			if (!AdvanceMetroSignalAutoFill(tile, trackdir, remove)) break;
			if (tile == start_tile && trackdir == start_trackdir) break;
		} else {
			if (tile == end_tile) break;
			tile = AddTileIndexDiffCWrap(tile, _trackdelta[trackdir]);
			if (tile == INVALID_TILE) break;
			if (!IsDiagonalTrackdir(trackdir)) trackdir = GetOtherTrackdir(trackdir);
		}
	}

	if (!remove && minimise_gaps && signal_ctr > last_used_ctr + signal_density && last_suitable_tile != INVALID_TILE) {
		build_signal(last_suitable_tile, last_suitable_trackdir, false);
	}
	return had_success ? total_cost : last_error;
}

CommandCost CmdBuildMetroSignalTrack(DoCommandFlags flags, TileIndex tile, TileIndex end_tile, Track track, SignalType sigtype, SignalVariant sigvar,
		bool mode, bool autofill, bool minimise_gaps, uint8_t signal_density)
{
	return MetroSignalTrackHelper(flags, tile, end_tile, track, sigtype, sigvar, mode, false, autofill, minimise_gaps, signal_density);
}

CommandCost CmdRemoveMetroSignalTrack(DoCommandFlags flags, TileIndex tile, TileIndex end_tile, Track track, bool autofill)
{
	return MetroSignalTrackHelper(flags, tile, end_tile, track, SignalType::Block, SignalVariant::Electric, false, true, autofill, false, 1);
}

StationID GetRailStationAt(RailLocation location)
{
	if (location.layer == RailLayer::Surface) {
		return IsValidTile(location.tile) && IsRailStationTile(location.tile) ? GetStationIndex(location.tile) : StationID::Invalid();
	}
	const MetroCell *cell = FindMetroCell(location.tile);
	return cell == nullptr ? StationID::Invalid() : cell->station;
}

uint GetRailPlatformLength(RailLocation location, DiagDirection direction)
{
	StationID id = GetRailStationAt(location);
	if (id == StationID::Invalid()) return 0;
	if (location.layer == RailLayer::Surface) {
		const Station *station = Station::Get(id);
		return direction == DiagDirection::Invalid ? station->GetPlatformLength(location.tile) : station->GetPlatformLength(location.tile, direction);
	}

	Track track = FindFirstTrack(GetMetroTrackBits(location));
	auto count_ahead = [&](DiagDirection dir) {
		uint count = 0;
		RailLocation next = MetroStep(location, dir);
		while (next.layer == location.layer && GetRailStationAt(next) == id && GetMetroTrackBits(next).Test(track)) {
			++count;
			next = MetroStep(next, dir);
		}
		return count;
	};
	if (direction != DiagDirection::Invalid) return 1 + count_ahead(direction);
	DiagDirection end = TrackdirToExitdir(TrackToTrackdir(track));
	return 1 + count_ahead(end) + count_ahead(ReverseDiagDir(end));
}

CommandCost CheckMetroPlatformTile(TileIndex tile, RailType railtype, Track track)
{
	if (!CanBuildMetro(railtype) || !IsMetroCoordinate(tile)) return CMD_ERROR;
	if (IsMetroRampOrPortal(tile)) return CommandCost(STR_ERROR_MUST_DEMOLISH_TUNNEL_FIRST);
	const MetroCell *cell = FindMetroCell(tile);
	if (cell == nullptr) return CmdBuildMetroTrack({}, tile, railtype, track);
	if (cell->owner != _current_company) return CheckOwnership(cell->owner);
	if (cell->station != StationID::Invalid() || cell->tracks != track) return CommandCost(STR_ERROR_NO_SUITABLE_RAILROAD_TRACK);
	if (cell->signals.Any()) return CommandCost(STR_ERROR_MUST_REMOVE_SIGNALS_FIRST);
	if (IsOccupiedOrReserved({tile, RailLayer::Underground})) return CommandCost(STR_ERROR_TRAIN_IN_THE_WAY);
	return CommandCost();
}

void SetMetroPlatformTile(TileIndex tile, StationID station)
{
	auto &cell = _metro_cells.at(tile);
	cell.station = station;
	YapfNotifyTrackLayoutChange(tile, FindFirstTrack(cell.tracks));
	MarkTileDirtyByTile(tile);
}

void ChangeMetroOwner(Owner old_owner, Owner new_owner)
{
	std::array<int, RAILTYPE_END> units{};
	bool any = false;
	uint signals = 0;
	uint platforms = 0;
	for (auto &[tile, cell] : _metro_cells) {
		if (cell.owner != old_owner) continue;
		any = true;
		units[cell.railtype] += InfrastructureUnits(cell.tracks);
		signals += cell.signals.Count();
		platforms += cell.station != StationID::Invalid();
		if (new_owner != INVALID_OWNER) cell.owner = new_owner;
	}
	if (!any) return;

	if (new_owner == INVALID_OWNER) {
		std::erase_if(_metro_portals, [&](const auto &entry) {
			return _metro_cells.at(entry.second.underground).owner == old_owner;
		});
		std::erase_if(_metro_cells, [&](const auto &entry) { return entry.second.owner == old_owner; });
	} else {
		for (uint rt = 0; rt < RAILTYPE_END; rt++) {
			if (units[rt] != 0) AdjustInfrastructure(new_owner, static_cast<RailType>(rt), units[rt]);
		}
		Company::Get(new_owner)->infrastructure.signal += signals;
		Company::Get(new_owner)->infrastructure.station += platforms;
	}
	for (uint rt = 0; rt < RAILTYPE_END; rt++) {
		if (units[rt] != 0) AdjustInfrastructure(old_owner, static_cast<RailType>(rt), -units[rt]);
	}
	Company::Get(old_owner)->infrastructure.signal -= signals;
	Company::Get(old_owner)->infrastructure.station -= platforms;
	YapfNotifyTrackLayoutChange(INVALID_TILE, Track::Invalid);
}

void CountCompanyMetroInfrastructure()
{
	for (const auto &[tile, cell] : _metro_cells) {
		if (Company *company = Company::GetIfValid(cell.owner); company != nullptr) {
			company->infrastructure.rail[cell.railtype] += InfrastructureUnits(cell.tracks);
			company->infrastructure.signal += cell.signals.Count();
			company->infrastructure.station += cell.station != StationID::Invalid();
		}
	}
}

void ResetMetroRail()
{
	ResetLayeredReservations();
	if (!HasMetroRail()) return;
	_metro_portals.clear();
	_metro_cells.clear();
	YapfNotifyTrackLayoutChange(INVALID_TILE, Track::Invalid);
}

const MetroCell *GetMetroCell(TileIndex tile)
{
	return FindMetroCell(tile);
}

const MetroPortal *GetMetroPortalAt(TileIndex surface)
{
	auto it = _metro_portals.find(surface);
	return it == _metro_portals.end() ? nullptr : &it->second;
}

/**
 * Check loaded metro records for consistency and rebuild the derived station spread.
 * Any inconsistency is reported as a corrupt savegame before the simulation reads the records.
 */
void ValidateMetroRailAfterLoad()
{
	for (const auto &[tile, cell] : _metro_cells) {
		if (!IsMetroCoordinate(tile)) SlErrorCorrupt("Metro cell outside the map");
		if (cell.tracks.None() || (cell.tracks & TRACK_BIT_ALL) != cell.tracks) SlErrorCorrupt("Metro cell without valid track");
		if (!Company::IsValidID(cell.owner)) SlErrorCorrupt("Metro cell with invalid owner");
		if (cell.railtype >= RAILTYPE_END) SlErrorCorrupt("Metro cell with invalid rail type");
		if ((cell.reservation & cell.tracks) != cell.reservation || TracksOverlap(cell.reservation)) SlErrorCorrupt("Metro cell with invalid reservation");
		TrackdirBits trackdirs = TrackBitsToTrackdirBits(cell.tracks);
		if ((cell.signals & trackdirs) != cell.signals || (cell.green & cell.signals) != cell.green ||
				(cell.semaphores & cell.tracks) != cell.semaphores || cell.signal_types >= (1U << 18)) {
			SlErrorCorrupt("Metro cell with invalid signals");
		}
		for (Track track : cell.tracks) {
			if (cell.GetSignalType(track) >= SignalType::End) SlErrorCorrupt("Metro cell with invalid signal type");
		}
		if (cell.signals.Any() && (TracksOverlap(cell.tracks) || cell.station != StationID::Invalid() || cell.downhill != DiagDirection::Invalid)) {
			SlErrorCorrupt("Metro signal on unsuitable track");
		}
		if (cell.downhill != DiagDirection::Invalid && (!IsValidDiagDirection(cell.downhill) || cell.tracks != TrackBits{DiagDirToDiagTrack(cell.downhill)})) {
			SlErrorCorrupt("Metro ramp cell with invalid grade");
		}
		if (cell.surface_portal != INVALID_TILE) {
			const MetroPortal *portal = GetMetroPortalAt(cell.surface_portal);
			if (portal == nullptr || portal->underground != tile) SlErrorCorrupt("Metro ramp without reciprocal portal");
		}
		if (cell.station != StationID::Invalid()) {
			const Station *station = Station::GetIfValid(cell.station);
			if (station == nullptr || station->owner != cell.owner || !station->metro_platform.Contains(tile)) SlErrorCorrupt("Metro platform with invalid station");
		}
	}

	for (const auto &[surface, portal] : _metro_portals) {
		if (portal.surface != surface || !IsValidDiagDirection(portal.towards_metro) || portal.ramp_length < 1) {
			SlErrorCorrupt("Metro portal with invalid geometry");
		}
		if (!IsPlainRailTile(surface) || GetTrackBits(surface) != TrackBits{DiagDirToDiagTrack(portal.towards_metro)}) SlErrorCorrupt("Metro portal without surface rail");
		if (AddTileIndexDiffCWrap(surface, TileIndexDiffCByDiagDir(portal.towards_metro)) != portal.underground) SlErrorCorrupt("Metro portal with detached ramp");
		TileIndex cursor = portal.underground;
		for (uint8_t i = 0; i < portal.ramp_length; i++) {
			const MetroCell *cell = FindMetroCell(cursor);
			if (cell == nullptr || cell->downhill != portal.towards_metro) SlErrorCorrupt("Metro portal with missing ramp");
			cursor = AddTileIndexDiffCWrap(cursor, TileIndexDiffCByDiagDir(portal.towards_metro));
		}
		if (FindMetroCell(portal.underground)->surface_portal != surface) SlErrorCorrupt("Metro portal without reciprocal ramp");
	}

	for (Station *station : Station::Iterate()) {
		if (station->metro_platform.IsEmpty()) continue;
		for (TileIndex tile : station->metro_platform) {
			const MetroCell *cell = FindMetroCell(tile);
			if (cell == nullptr || cell->station != station->index) SlErrorCorrupt("Metro station without platform cells");
		}
		station->spread.Add(station->metro_platform);
	}

	for (const Train *train : Train::Iterate()) {
		if (train->rail_layer == RailLayer::Surface || train->track == Track::Depot) continue;
		if (train->rail_layer != RailLayer::Underground) SlErrorCorrupt("Train on invalid rail layer");
		const MetroCell *cell = FindMetroCell(train->tile);
		if (cell == nullptr || (train->track & cell->tracks) != train->track) SlErrorCorrupt("Underground train without metro track");
	}
}
