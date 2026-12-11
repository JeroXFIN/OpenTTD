/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_rail.cpp Storage and physical adjacency for the underground rail layer. */

#include "stdafx.h"
#include "metro_rail.h"
#include "metro_rail_internal.h"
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

void AdjustInfrastructure(Owner owner, int change)
{
	auto &rail = Company::Get(owner)->infrastructure.rail[RAILTYPE_RAIL];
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

bool CanBuildMetro()
{
	return Company::IsValidID(_current_company) && ValParamRailType(RAILTYPE_RAIL);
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
		for (Trackdir td : cell->one_way) red.Set(ReverseTrackdir(td));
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
	return HasRailSignal(location, direction);
}

bool IsRailOnewaySignalBlocking(RailLocation location, Trackdir direction)
{
	if (location.layer == RailLayer::Surface) return HasOnewaySignalBlockingTrackdir(location.tile, direction);
	const MetroCell *cell = FindMetroCell(location.tile);
	return cell != nullptr && cell->one_way.Test(ReverseTrackdir(direction));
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
	if (location.layer == RailLayer::Surface) {
		SetSignalStateByTrackdir(location.tile, direction, green ? SignalState::Green : SignalState::Red);
		MarkTileDirtyByTile(location.tile);
	} else {
		_metro_cells.at(location.tile).green.Set(direction, green);
	}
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
	if (_metro_portals.empty()) return false;
	if (_metro_portals.contains(tile)) return true;
	const MetroCell *cell = FindMetroCell(tile);
	return cell != nullptr && cell->downhill != DiagDirection::Invalid;
}

bool IsMetroPortalFootprint(TileIndex tile)
{
	if (_metro_portals.empty()) return false;
	if (_metro_portals.contains(tile)) return true;
	const MetroCell *cell = FindMetroCell(tile);
	return cell != nullptr && cell->surface_portal != INVALID_TILE;
}

bool IsMetroRampExposedAt(TileIndex tile, int min_height)
{
	if (_metro_portals.empty()) return false;
	const MetroCell *cell = FindMetroCell(tile);
	return cell != nullptr && cell->downhill != DiagDirection::Invalid && min_height * static_cast<int>(TILE_HEIGHT) < cell->high_z;
}

size_t CountMetroTrackCells()
{
	return _metro_cells.size();
}

CommandCost CmdBuildMetroTrack(DoCommandFlags flags, TileIndex tile, Track track)
{
	if (!CanBuildMetro() || !IsValidTrack(track) || !IsMetroCoordinate(tile)) return CMD_ERROR;
	if (!IsDryMetroCoordinate(tile)) return CommandCost(STR_ERROR_CAN_T_BUILD_ON_WATER);
	if (IsMetroRampOrPortal(tile)) return CommandCost(STR_ERROR_MUST_DEMOLISH_TUNNEL_FIRST);

	const MetroCell *cell = FindMetroCell(tile);
	TrackBits tracks{};
	if (cell != nullptr) {
		CommandCost ownership = CheckOwnership(cell->owner);
		if (ownership.Failed()) return ownership;
		tracks = cell->tracks;
		if (tracks.Test(track)) return CommandCost(STR_ERROR_ALREADY_BUILT);
		if (cell->station != StationID::Invalid()) return CMD_ERROR;
		if (cell->signals.Any() && TracksOverlap(tracks | track)) return CommandCost(STR_ERROR_MUST_REMOVE_SIGNALS_FIRST);
		if (IsOccupiedOrReserved({tile, RailLayer::Underground})) return CommandCost(STR_ERROR_TRAIN_IN_THE_WAY);
	}

	if (flags.Test(DoCommandFlag::Execute)) {
		_metro_cells.try_emplace(tile, MetroCell{tracks, _current_company, RAILTYPE_RAIL, {}}).first->second.tracks.Set(track);
		AdjustInfrastructure(_current_company, InfrastructureUnits(tracks | track) - InfrastructureUnits(tracks));
		YapfNotifyTrackLayoutChange(tile, track);
		MarkTileDirtyByTile(tile);
		RefreshRailTrackSignals({tile, RailLayer::Underground}, track, _current_company);
	}
	return {ExpensesType::Construction, RailBuildCost(RAILTYPE_RAIL) + _price[Price::BuildTunnel]};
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

	if (flags.Test(DoCommandFlag::Execute)) {
		TrackBits remaining = cell->tracks;
		remaining.Reset(track);
		AdjustInfrastructure(cell->owner, InfrastructureUnits(remaining) - InfrastructureUnits(cell->tracks));
		if (remaining.None()) {
			_metro_cells.erase(tile);
		} else {
			_metro_cells.at(tile).tracks = remaining;
		}
		YapfNotifyTrackLayoutChange(tile, track);
		MarkTileDirtyByTile(tile);
		RefreshRailTrackSignals({tile, RailLayer::Underground}, track, _current_company);
	}
	return {ExpensesType::Construction, RailClearCost(RAILTYPE_RAIL) + _price[Price::ClearTunnel]};
}

extern CommandCost ValidateAutoDrag(Trackdir *trackdir, TileIndex start, TileIndex end);
extern const TrackdirIndexArray<TileIndexDiffC> _trackdelta;
extern Trackdir GetOtherTrackdir(Trackdir trackdir);

/**
 * Build or remove a dragged stretch of underground track, following the same path as surface autorail.
 * Tiles that already have the track, or cannot take it, are skipped once some track has been placed.
 */
static CommandCost MetroTrackHelper(DoCommandFlags flags, TileIndex start_tile, TileIndex end_tile, Track track, bool remove)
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
				Command<Commands::BuildMetroTrack>::Do(flags, tile, TrackdirToTrack(trackdir));
		if (ret.Succeeded()) {
			had_success = true;
			total.AddCost(ret.GetCost());
		} else {
			if (!remove && ret.GetErrorMessage() == STR_ERROR_ALREADY_BUILT) had_success = true;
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

CommandCost CmdBuildMetroTrackLong(DoCommandFlags flags, TileIndex end_tile, TileIndex start_tile, Track track)
{
	return MetroTrackHelper(flags, start_tile, end_tile, track, false);
}

CommandCost CmdRemoveMetroTrackLong(DoCommandFlags flags, TileIndex end_tile, TileIndex start_tile, Track track)
{
	return MetroTrackHelper(flags, start_tile, end_tile, track, true);
}

CommandCost CmdBuildMetroPortal(DoCommandFlags flags, TileIndex tile, DiagDirection direction)
{
	if (!CanBuildMetro() || !IsMetroCoordinate(tile) || !IsValidDiagDirection(direction)) return CMD_ERROR;
	if (IsMetroRampOrPortal(tile)) return CommandCost(STR_ERROR_MUST_DEMOLISH_TUNNEL_FIRST);
	Track track = DiagDirToDiagTrack(direction);
	if (!IsDryMetroCoordinate(tile) || !IsPlainRailTile(tile) || HasSignals(tile) || GetTrackBits(tile) != track ||
			GetRailType(tile) != RAILTYPE_RAIL || IsBridgeAbove(tile)) return CommandCost(STR_ERROR_SITE_UNSUITABLE_FOR_TUNNEL);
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
		if (!IsDryMetroCoordinate(cursor) || HasMetroTrack(cursor)) return CommandCost(STR_ERROR_SITE_UNSUITABLE_FOR_TUNNEL);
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
			_metro_cells.emplace(ramp_tile, MetroCell{track, _current_company, RAILTYPE_RAIL, {}, direction, z});
			MarkTileDirtyByTile(ramp_tile);
			z -= static_cast<int>(TILE_HEIGHT);
		}
		_metro_cells.at(ramp.front()).surface_portal = tile;
		_metro_portals.emplace(tile, MetroPortal{tile, ramp.front(), direction, ramp_length});
		AdjustInfrastructure(_current_company, ramp_length);
		YapfNotifyTrackLayoutChange(tile, track);
		MarkTileDirtyByTile(tile);
		RefreshRailTrackSignals({tile}, track, _current_company);
	}
	return {ExpensesType::Construction, (_price[Price::BuildTunnel] + RailBuildCost(RAILTYPE_RAIL)) * ramp_length + _price[Price::BuildTunnel]};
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
			_metro_cells.erase(cursor);
			MarkTileDirtyByTile(cursor);
		}
		_metro_portals.erase(it);
		AdjustInfrastructure(owner, -portal.ramp_length);
		Track track = DiagDirToDiagTrack(portal.towards_metro);
		YapfNotifyTrackLayoutChange(tile, track);
		MarkTileDirtyByTile(tile);
		RefreshRailTrackSignals({tile}, track, owner);
		TileIndex ramp_end = AddTileIndexDiffCWrap(cursor, TileIndexDiffCByDiagDir(ReverseDiagDir(portal.towards_metro)));
		RefreshRailTrackSignals({ramp_end, RailLayer::Underground}, track, owner);
	}
	return {ExpensesType::Construction, _price[Price::ClearTunnel] * (portal.ramp_length + 1)};
}

CommandCost CmdBuildMetroSignal(DoCommandFlags flags, TileIndex tile, Trackdir direction, bool one_way)
{
	if (!CanBuildMetro() || !IsValidTrackdir(direction) || !IsMetroCoordinate(tile)) return CMD_ERROR;
	MetroCell *cell = FindMetroCell(tile);
	if (cell == nullptr || !cell->tracks.Test(TrackdirToTrack(direction)) || TracksOverlap(cell->tracks) ||
			cell->station != StationID::Invalid() || cell->downhill != DiagDirection::Invalid) return CommandCost(STR_ERROR_NO_SUITABLE_RAILROAD_TRACK);
	if (cell->owner != _current_company) return CheckOwnership(cell->owner);
	if (IsOccupiedOrReserved({tile, RailLayer::Underground})) return CommandCost(STR_ERROR_TRAIN_IN_THE_WAY);
	if (cell->signals.Test(direction)) return CommandCost(STR_ERROR_ALREADY_BUILT);
	Trackdir reverse = ReverseTrackdir(direction);
	if (cell->one_way.Test(reverse) || (one_way && cell->signals.Test(reverse))) return CMD_ERROR;

	if (flags.Test(DoCommandFlag::Execute)) {
		cell->signals.Set(direction);
		cell->one_way.Set(direction, one_way);
		Company::Get(cell->owner)->infrastructure.signal++;
		DirtyCompanyInfrastructureWindows(cell->owner);
		YapfNotifyTrackLayoutChange(tile, TrackdirToTrack(direction));
		MarkTileDirtyByTile(tile);
		RefreshRailTrackSignals({tile, RailLayer::Underground}, TrackdirToTrack(direction), cell->owner);
	}
	return {ExpensesType::Construction, _price[Price::BuildSignals]};
}

CommandCost CmdRemoveMetroSignal(DoCommandFlags flags, TileIndex tile, Trackdir direction)
{
	if (!Company::IsValidID(_current_company) || !IsValidTrackdir(direction) || !IsMetroCoordinate(tile)) return CMD_ERROR;
	MetroCell *cell = FindMetroCell(tile);
	if (cell == nullptr || !cell->signals.Test(direction)) return CMD_ERROR;
	if (cell->owner != _current_company) return CheckOwnership(cell->owner);
	if (IsOccupiedOrReserved({tile, RailLayer::Underground})) return CommandCost(STR_ERROR_TRAIN_IN_THE_WAY);

	if (flags.Test(DoCommandFlag::Execute)) {
		cell->signals.Reset(direction);
		cell->one_way.Reset(direction);
		cell->green.Reset(direction);
		Company::Get(cell->owner)->infrastructure.signal--;
		DirtyCompanyInfrastructureWindows(cell->owner);
		YapfNotifyTrackLayoutChange(tile, TrackdirToTrack(direction));
		MarkTileDirtyByTile(tile);
		RefreshRailTrackSignals({tile, RailLayer::Underground}, TrackdirToTrack(direction), cell->owner);
	}
	return {ExpensesType::Construction, _price[Price::ClearSignals]};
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

CommandCost CheckMetroPlatformTile(TileIndex tile, Track track)
{
	if (!CanBuildMetro() || !IsMetroCoordinate(tile)) return CMD_ERROR;
	if (IsMetroRampOrPortal(tile)) return CommandCost(STR_ERROR_MUST_DEMOLISH_TUNNEL_FIRST);
	const MetroCell *cell = FindMetroCell(tile);
	if (cell == nullptr) return CmdBuildMetroTrack({}, tile, track);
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
	int units = 0;
	uint signals = 0;
	uint platforms = 0;
	for (auto &[tile, cell] : _metro_cells) {
		if (cell.owner != old_owner) continue;
		units += InfrastructureUnits(cell.tracks);
		signals += cell.signals.Count();
		platforms += cell.station != StationID::Invalid();
		if (new_owner != INVALID_OWNER) cell.owner = new_owner;
	}
	if (units == 0) return;

	if (new_owner == INVALID_OWNER) {
		std::erase_if(_metro_portals, [&](const auto &entry) {
			return _metro_cells.at(entry.second.underground).owner == old_owner;
		});
		std::erase_if(_metro_cells, [&](const auto &entry) { return entry.second.owner == old_owner; });
	} else {
		AdjustInfrastructure(new_owner, units);
		Company::Get(new_owner)->infrastructure.signal += signals;
		Company::Get(new_owner)->infrastructure.station += platforms;
	}
	AdjustInfrastructure(old_owner, -units);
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
		if ((cell.signals & trackdirs) != cell.signals || (cell.one_way & cell.signals) != cell.one_way || (cell.green & cell.signals) != cell.green) {
			SlErrorCorrupt("Metro cell with invalid signals");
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
