/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_road.cpp Storage, adjacency and construction of underground roads and tramways. */

#include "stdafx.h"
#include "metro_road_internal.h"
#include "bridge_map.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "company_gui.h"
#include "landscape.h"
#include "metro_cmd.h"
#include "road_cmd.h"
#include "road_func.h"
#include "road_map.h"
#include "roadveh.h"
#include "station_base.h"
#include "train.h"
#include "tilearea_type.h"
#include "tunnel_map.h"
#include "vehicle_func.h"
#include "viewport_func.h"
#include "water_map.h"
#include "saveload/saveload_error.hpp"

#include "table/strings.h"

#include "safeguards.h"

std::map<TileIndex, MetroRoadCell> _metro_road_cells;
std::map<TileIndex, MetroPortal> _metro_road_portals;

namespace {

MetroRoadCell *FindMetroRoadCell(TileIndex tile)
{
	auto it = _metro_road_cells.find(tile);
	return it == _metro_road_cells.end() ? nullptr : &it->second;
}

bool IsRoadCoordinate(TileIndex tile)
{
	return IsValidTile(tile) && TileX(tile) > 0 && TileY(tile) > 0;
}

bool IsDryRoadCoordinate(TileIndex tile)
{
	return IsRoadCoordinate(tile) && !IsWaterTile(tile) && !HasTileWaterGround(tile);
}

void AdjustRoadInfrastructure(Owner owner, RoadType roadtype, int change)
{
	/* Road left behind by a bankrupt company belongs to nobody and is not counted, as on the surface. */
	if (change == 0 || roadtype == INVALID_ROADTYPE || !Company::IsValidID(owner)) return;
	auto &road = Company::Get(owner)->infrastructure.road[roadtype];
	assert(change >= 0 || road >= static_cast<uint>(-change));
	if (change < 0) {
		road -= -change;
	} else {
		road += change;
	}
	DirtyCompanyInfrastructureWindows(owner);
}

/** As for surface road, anyone may change underground road that belongs to nobody. */
CommandCost CheckMetroRoadOwnership(Owner owner)
{
	return owner == OWNER_NONE ? CommandCost() : CheckOwnership(owner);
}

/** Whether a road vehicle is driving on this underground cell. */
bool HasUndergroundRoadVehicle(TileIndex tile)
{
	return HasVehicleOnTile(tile, [](const Vehicle *v) {
		return v->type == VehicleType::Road && RoadVehicle::From(v)->road_layer == RailLayer::Underground;
	});
}

/** Whether a road vehicle is on a surface tile. */
bool HasSurfaceRoadVehicle(TileIndex tile)
{
	return HasVehicleOnTile(tile, [](const Vehicle *v) {
		return v->type == VehicleType::Road && RoadVehicle::From(v)->road_layer == RailLayer::Surface;
	});
}

/** Track bits that a road vehicle can drive along for some road bits, as on the surface. */
TrackBits RoadBitsToRoadTracks(RoadBits bits)
{
	static const TrackBits road_trackbits[16] = {
		{}, {}, {}, Track::Left, {}, Track::Y, Track::Lower, {Track::Left, Track::Lower, Track::Y},
		{}, Track::Upper, Track::X, {Track::Left, Track::Upper, Track::X}, Track::Right,
		{Track::Right, Track::Upper, Track::Y}, {Track::Right, Track::Lower, Track::X}, TRACK_BIT_ALL,
	};
	return road_trackbits[bits.base() & 0xF];
}

/** The road pieces a portal leads into the ground. */
RoadBits PortalBits(DiagDirection direction)
{
	return AxisToRoadBits(DiagDirToAxis(direction));
}

/** Whether a surface road tile can be the head of a portal descending in a direction. */
CommandCost CheckPortalHead(TileIndex tile, DiagDirection direction)
{
	if (!IsDryRoadCoordinate(tile) || !IsNormalRoadTile(tile) || HasRoadWorks(tile) || GetDisallowedRoadDirections(tile).Any() ||
			IsBridgeAbove(tile)) {
		return CommandCost(STR_ERROR_SITE_UNSUITABLE_FOR_TUNNEL);
	}
	bool any = false;
	for (RoadTramType rtt : METRO_ROAD_TRAM_TYPES) {
		RoadBits bits = GetRoadBits(tile, rtt);
		if (bits.None()) continue;
		/* Half a piece, as a drag up to the hillside leaves it, is completed by the portal. */
		if (!PortalBits(direction).All(bits)) return CommandCost(STR_ERROR_SITE_UNSUITABLE_FOR_TUNNEL);
		Owner owner = GetRoadOwner(tile, rtt);
		if (owner != OWNER_TOWN && owner != OWNER_NONE) {
			CommandCost ownership = CheckMetroRoadOwnership(owner);
			if (ownership.Failed()) return ownership;
		}
		any = true;
	}
	if (!any) return CommandCost(STR_ERROR_THERE_IS_NO_ROAD);
	return CommandCost();
}

} // namespace

const MetroRoadCell *GetMetroRoadCell(TileIndex tile)
{
	return FindMetroRoadCell(tile);
}

const MetroPortal *GetMetroRoadPortalAt(TileIndex surface)
{
	auto it = _metro_road_portals.find(surface);
	return it == _metro_road_portals.end() ? nullptr : &it->second;
}

const MetroPortal *FindMetroRoadPortal(RailLocation location)
{
	TileIndex surface = location.tile;
	if (location.layer == RailLayer::Underground) {
		const MetroRoadCell *cell = FindMetroRoadCell(location.tile);
		if (cell == nullptr || cell->surface_portal == INVALID_TILE) return nullptr;
		surface = cell->surface_portal;
	}
	return GetMetroRoadPortalAt(surface);
}

bool IsVehicleUnderground(const Vehicle *v)
{
	if (v->type == VehicleType::Train) return Train::From(v)->rail_layer == RailLayer::Underground;
	if (v->type == VehicleType::Road) return RoadVehicle::From(v)->road_layer == RailLayer::Underground;
	return false;
}

bool HasMetroRoad()
{
	return !_metro_road_cells.empty();
}

bool HasMetroRoadCell(TileIndex tile)
{
	return _metro_road_cells.contains(tile);
}

RailLocation MetroRoadStep(RailLocation location, DiagDirection direction)
{
	if (!IsValidTile(location.tile) || !IsValidDiagDirection(direction)) return {};
	TileIndex next = AddTileIndexDiffCWrap(location.tile, TileIndexDiffCByDiagDir(direction));
	if (!IsValidTile(next)) return {};

	if (const MetroPortal *portal = FindMetroRoadPortal(location); portal != nullptr) {
		if (location.layer == RailLayer::Surface && direction == portal->towards_metro) return {portal->underground, RailLayer::Underground};
		if (location.layer == RailLayer::Underground && direction == ReverseDiagDir(portal->towards_metro)) return {portal->surface, RailLayer::Surface};
	}

	/* The edge at the other end of a portal belongs to its link between the layers. */
	RailLocation target{next, location.layer};
	if (const MetroPortal *portal = FindMetroRoadPortal(target); portal != nullptr) {
		DiagDirection portal_exit = target.layer == RailLayer::Surface ? portal->towards_metro : ReverseDiagDir(portal->towards_metro);
		if (direction == ReverseDiagDir(portal_exit)) return {};
	}
	return target;
}

RoadBits GetMetroRoadBits(RailLocation location, RoadTramType rtt)
{
	if (location.layer == RailLayer::Underground) {
		const MetroRoadCell *cell = FindMetroRoadCell(location.tile);
		return cell == nullptr ? RoadBits{} : cell->GetBits(rtt);
	}
	return IsValidTile(location.tile) ? GetAnyRoadBits(location.tile, rtt, true) : RoadBits{};
}

RoadType GetMetroRoadType(RailLocation location, RoadTramType rtt)
{
	if (location.layer == RailLayer::Underground) {
		const MetroRoadCell *cell = FindMetroRoadCell(location.tile);
		return cell == nullptr ? INVALID_ROADTYPE : cell->GetType(rtt);
	}
	return IsValidTile(location.tile) && MayHaveRoad(location.tile) ? GetRoadType(location.tile, rtt) : INVALID_ROADTYPE;
}

Owner GetMetroRoadOwner(TileIndex tile)
{
	const MetroRoadCell *cell = FindMetroRoadCell(tile);
	return cell == nullptr ? INVALID_OWNER : cell->owner;
}

TrackdirBits GetMetroRoadTrackdirs(TileIndex tile, RoadTramType rtt, DiagDirection side)
{
	const MetroRoadCell *cell = FindMetroRoadCell(tile);
	if (cell == nullptr) return {};
	RoadBits bits = cell->GetBits(rtt);
	if (side != DiagDirection::Invalid && !DiagDirToRoadBits(side).Any(bits)) return {};
	return TrackBitsToTrackdirBits(RoadBitsToRoadTracks(bits));
}

int GetMetroRoadZ(RailLocation location, int x, int y)
{
	if (location.layer == RailLayer::Surface) return GetSlopePixelZ(x, y, true);

	const MetroRoadCell *cell = FindMetroRoadCell(location.tile);
	if (cell == nullptr || cell->downhill == DiagDirection::Invalid) return METRO_RAIL_Z;

	/* As for metro rail: a full tile per height level so the grade meets the next cell exactly. */
	int progress = DiagDirToAxis(cell->downhill) == Axis::X
		? x - static_cast<int>(TileX(location.tile) * TILE_SIZE)
		: y - static_cast<int>(TileY(location.tile) * TILE_SIZE);
	if (cell->downhill == DiagDirection::NE || cell->downhill == DiagDirection::NW) progress = TILE_SIZE - progress;
	return cell->high_z - Clamp(progress, 0, static_cast<int>(TILE_SIZE)) * static_cast<int>(TILE_HEIGHT) / static_cast<int>(TILE_SIZE);
}

bool MetroRoadMaySlope(RailLocation location)
{
	if (location.layer == RailLayer::Surface) return false;
	const MetroRoadCell *cell = FindMetroRoadCell(location.tile);
	return cell != nullptr && cell->downhill != DiagDirection::Invalid;
}

bool IsMetroRoadPortal(TileIndex surface)
{
	return _metro_road_portals.contains(surface);
}

bool IsMetroRoadRampOrPortal(TileIndex tile)
{
	if (_metro_road_portals.empty()) return false;
	if (_metro_road_portals.contains(tile)) return true;
	const MetroRoadCell *cell = FindMetroRoadCell(tile);
	return cell != nullptr && cell->downhill != DiagDirection::Invalid;
}

bool IsMetroRoadFootprint(TileIndex tile)
{
	if (_metro_road_portals.empty()) return false;
	if (_metro_road_portals.contains(tile)) return true;
	const MetroRoadCell *cell = FindMetroRoadCell(tile);
	return cell != nullptr && cell->surface_portal != INVALID_TILE;
}

bool IsMetroRoadRampExposedAt(TileIndex tile, int min_height)
{
	if (_metro_road_portals.empty()) return false;
	const MetroRoadCell *cell = FindMetroRoadCell(tile);
	return cell != nullptr && cell->downhill != DiagDirection::Invalid && min_height * static_cast<int>(TILE_HEIGHT) < cell->high_z;
}

StationID GetMetroRoadStopAt(TileIndex tile)
{
	const MetroRoadCell *cell = FindMetroRoadCell(tile);
	return cell == nullptr ? StationID::Invalid() : cell->station;
}

RoadStopType GetMetroRoadStopType(TileIndex tile)
{
	const MetroRoadCell *cell = FindMetroRoadCell(tile);
	return cell == nullptr ? RoadStopType::End : cell->stop_type;
}

bool CanRoadVehicleUseMetroStop(const RoadVehicle *v, const Station *st)
{
	const RoadStopType wanted = v->IsBus() ? RoadStopType::Bus : RoadStopType::Truck;
	for (TileIndex tile : st->metro_road_stop) {
		const MetroRoadCell *cell = FindMetroRoadCell(tile);
		if (cell == nullptr || cell->station != st->index || cell->stop_type != wanted) continue;
		RoadType type = cell->GetType(GetRoadTramType(v->roadtype));
		if (type != INVALID_ROADTYPE && v->compatible_roadtypes.Test(type)) return true;
	}
	return false;
}

size_t CountMetroRoadCells()
{
	return _metro_road_cells.size();
}

CommandCost CmdBuildMetroRoad(DoCommandFlags flags, TileIndex tile, RoadType roadtype, RoadBits bits)
{
	if (!Company::IsValidID(_current_company) || !ValParamRoadType(roadtype) || bits.None() || (bits & ROAD_ALL) != bits || !IsRoadCoordinate(tile)) return CMD_ERROR;
	if (!IsDryRoadCoordinate(tile)) return CommandCost(STR_ERROR_CAN_T_BUILD_ON_WATER);
	if (IsMetroPortalFootprint(tile) || IsMetroRampOrPortal(tile)) return CommandCost(STR_ERROR_MUST_DEMOLISH_TUNNEL_FIRST);
	if (HasMetroTrack(tile)) return CommandCost(STR_ERROR_MUST_REMOVE_RAILROAD_TRACK);

	const RoadTramType rtt = GetRoadTramType(roadtype);
	const MetroRoadCell *cell = FindMetroRoadCell(tile);
	RoadBits existing{};
	if (cell != nullptr) {
		CommandCost ownership = CheckMetroRoadOwnership(cell->owner);
		if (ownership.Failed()) return ownership;
		existing = cell->GetBits(rtt);
		if (existing.Any() && cell->GetType(rtt) != roadtype) return CommandCost(STR_ERROR_NO_SUITABLE_ROAD);
		if ((existing & bits) == bits) return CommandCost(STR_ERROR_ALREADY_BUILT);
		if (cell->station != StationID::Invalid()) return CommandCost(STR_ERROR_MUST_REMOVE_ROAD_STOP_FIRST);
	}

	RoadBits added = bits;
	added.Reset(existing);
	CommandCost cost(ExpensesType::Construction, (RoadBuildCost(roadtype) + _price[Price::BuildTunnel] / 2) * added.Count());
	if (flags.Test(DoCommandFlag::Execute)) {
		MetroRoadCell &target = _metro_road_cells.try_emplace(tile).first->second;
		if (target.owner == INVALID_OWNER) target.owner = _current_company;
		target.bits[to_underlying(rtt)].Set(added);
		target.types[to_underlying(rtt)] = roadtype;
		AdjustRoadInfrastructure(target.owner, roadtype, added.Count());
		MarkTileDirtyByTile(tile);
	}
	return cost;
}

CommandCost CmdRemoveMetroRoad(DoCommandFlags flags, TileIndex tile, RoadTramType rtt, RoadBits bits)
{
	if (!Company::IsValidID(_current_company) || (rtt != RoadTramType::Road && rtt != RoadTramType::Tram) || bits.None() || !IsRoadCoordinate(tile)) return CMD_ERROR;
	const MetroRoadCell *cell = FindMetroRoadCell(tile);
	if (cell == nullptr || !cell->GetBits(rtt).Any(bits)) return CommandCost(STR_ERROR_THERE_IS_NO_ROAD);
	CommandCost ownership = CheckMetroRoadOwnership(cell->owner);
	if (ownership.Failed()) return ownership;
	if (cell->downhill != DiagDirection::Invalid) return CommandCost(STR_ERROR_MUST_DEMOLISH_TUNNEL_FIRST);
	if (cell->station != StationID::Invalid()) return CommandCost(STR_ERROR_MUST_REMOVE_ROAD_STOP_FIRST);
	if (HasUndergroundRoadVehicle(tile)) return CommandCost(STR_ERROR_ROAD_VEHICLE_IN_THE_WAY);

	RoadBits removed = cell->GetBits(rtt) & bits;
	const RoadType roadtype = cell->GetType(rtt);
	if (flags.Test(DoCommandFlag::Execute)) {
		MetroRoadCell &target = _metro_road_cells.at(tile);
		AdjustRoadInfrastructure(target.owner, roadtype, -static_cast<int>(removed.Count()));
		target.bits[to_underlying(rtt)].Reset(removed);
		if (target.bits[to_underlying(rtt)].None()) target.types[to_underlying(rtt)] = INVALID_ROADTYPE;
		if (target.AllBits().None()) _metro_road_cells.erase(tile);
		MarkTileDirtyByTile(tile);
	}
	return {ExpensesType::Construction, (RoadClearCost(roadtype) + _price[Price::ClearTunnel] / 2) * removed.Count()};
}

/** Whether underground road can join another piece of the given type on the neighbouring cell or portal. */
static bool CanConnectUnderground(TileIndex tile, RoadType roadtype, DiagDirection dir)
{
	RailLocation next = MetroRoadStep({tile, RailLayer::Underground}, dir);
	if (next.tile == INVALID_TILE) return false;
	RoadTramType rtt = GetRoadTramType(roadtype);
	return GetMetroRoadBits(next, rtt).Any(DiagDirToRoadBits(ReverseDiagDir(dir)));
}

/** Build or remove a dragged stretch of underground road, as CmdBuildLongRoad does on the surface. */
static CommandCost MetroRoadHelper(DoCommandFlags flags, TileIndex end_tile, TileIndex start_tile, RoadType roadtype, Axis axis, bool start_half, bool end_half, bool remove)
{
	if (!IsValidTile(start_tile) || !IsValidTile(end_tile) || !ValParamRoadType(roadtype) || !IsValidAxis(axis)) return CMD_ERROR;
	if (axis == Axis::X && TileY(start_tile) != TileY(end_tile)) return CMD_ERROR;
	if (axis == Axis::Y && TileX(start_tile) != TileX(end_tile)) return CMD_ERROR;

	DiagDirection dir = AxisToDiagDir(axis);
	if (start_tile > end_tile || (start_tile == end_tile && start_half)) {
		dir = ReverseDiagDir(dir);
		start_half = !start_half;
		end_half = !end_half;
	}

	CommandCost total(ExpensesType::Construction);
	CommandCost last_error = CMD_ERROR;
	bool had_success = false;
	for (TileIndex tile = start_tile;; tile = AddTileIndexDiffCWrap(tile, TileIndexDiffCByDiagDir(dir))) {
		RoadBits bits = AxisToRoadBits(axis);
		if (!remove && start_tile != end_tile) {
			/* As on the surface, the first and last pieces only reach out if they meet something. */
			if (tile == end_tile && !CanConnectUnderground(tile, roadtype, dir)) {
				bits = DiagDirToRoadBits(ReverseDiagDir(dir));
			} else if (tile == start_tile && !CanConnectUnderground(tile, roadtype, ReverseDiagDir(dir))) {
				bits = DiagDirToRoadBits(dir);
			}
		} else {
			if (tile == end_tile && !end_half) bits &= DiagDirToRoadBits(ReverseDiagDir(dir));
			if (tile == start_tile && start_half) bits &= DiagDirToRoadBits(dir);
		}

		CommandCost ret = remove ? Command<Commands::RemoveMetroRoad>::Do(flags, tile, GetRoadTramType(roadtype), bits) :
				Command<Commands::BuildMetroRoad>::Do(flags, tile, roadtype, bits);
		if (ret.Succeeded()) {
			had_success = true;
			total.AddCost(ret.GetCost());
		} else {
			if (!remove && ret.GetErrorMessage() == STR_ERROR_ALREADY_BUILT) had_success = true;
			last_error = std::move(ret);
			if (last_error.GetErrorMessage() == STR_ERROR_OWNED_BY) break;
		}
		if (tile == end_tile || !IsValidTile(AddTileIndexDiffCWrap(tile, TileIndexDiffCByDiagDir(dir)))) break;
	}
	return had_success ? total : last_error;
}

CommandCost CmdBuildMetroRoadLong(DoCommandFlags flags, TileIndex end_tile, TileIndex start_tile, RoadType roadtype, Axis axis, bool start_half, bool end_half)
{
	return MetroRoadHelper(flags, end_tile, start_tile, roadtype, axis, start_half, end_half, false);
}

CommandCost CmdRemoveMetroRoadLong(DoCommandFlags flags, TileIndex end_tile, TileIndex start_tile, RoadType roadtype, Axis axis, bool start_half, bool end_half)
{
	return MetroRoadHelper(flags, end_tile, start_tile, roadtype, axis, start_half, end_half, true);
}

CommandCost CmdBuildMetroRoadPortal(DoCommandFlags flags, TileIndex tile, DiagDirection direction)
{
	if (!Company::IsValidID(_current_company) || !IsRoadCoordinate(tile) || !IsValidDiagDirection(direction)) return CMD_ERROR;
	if (IsMetroPortalFootprint(tile) || IsMetroRampOrPortal(tile)) return CommandCost(STR_ERROR_MUST_DEMOLISH_TUNNEL_FIRST);
	CommandCost head = CheckPortalHead(tile, direction);
	if (head.Failed()) return head;

	int height;
	if (!IsTileFlat(tile, &height) || IsTunnelInWay(tile, height)) return CommandCost(STR_ERROR_SITE_UNSUITABLE_FOR_TUNNEL);
	if (HasSurfaceRoadVehicle(tile)) return CommandCost(STR_ERROR_ROAD_VEHICLE_IN_THE_WAY);
	if (height + 1 > UINT8_MAX) return CommandCost(STR_ERROR_SITE_UNSUITABLE_FOR_TUNNEL);

	/* Like a metro rail portal: the head is surface road, the next tile is a hillside like an
	 * ordinary tunnel entrance, and the ramp descends one height level per tile under the hill. */
	const uint8_t ramp_length = height + 1;
	std::vector<TileIndex> ramp;
	ramp.reserve(ramp_length);
	TileIndex cursor = tile;
	for (int i = 0; i < ramp_length; i++) {
		cursor = AddTileIndexDiffCWrap(cursor, TileIndexDiffCByDiagDir(direction));
		if (!IsDryRoadCoordinate(cursor) || HasMetroTrack(cursor) || HasMetroRoadCell(cursor)) return CommandCost(STR_ERROR_SITE_UNSUITABLE_FOR_TUNNEL);
		for (int z = 0; z <= height; z++) {
			if (IsTunnelInWay(cursor, z)) return CommandCost(STR_ERROR_ANOTHER_TUNNEL_IN_THE_WAY);
		}
		if (i == 0) {
			auto [slope, z] = GetTileSlopeZ(cursor);
			if (!IsTileType(cursor, TileType::Clear) || GetInclinedSlopeDirection(slope) != direction || z != height || IsBridgeAbove(cursor)) {
				return CommandCost(STR_ERROR_METRO_PORTAL_NEEDS_HILLSIDE);
			}
		} else if (GetTileZ(cursor) < height - i) {
			return CommandCost(STR_ERROR_METRO_PORTAL_GROUND_TOO_LOW);
		}
		ramp.push_back(cursor);
	}

	/* The ramp carries the road and tram types of the head. */
	std::array<RoadType, 2> types{INVALID_ROADTYPE, INVALID_ROADTYPE};
	for (RoadTramType rtt : METRO_ROAD_TRAM_TYPES) {
		if (GetRoadBits(tile, rtt).Any()) types[to_underlying(rtt)] = GetRoadType(tile, rtt);
	}

	CommandCost cost(ExpensesType::Construction, _price[Price::BuildTunnel]);
	for (RoadType rt : types) {
		if (rt != INVALID_ROADTYPE) cost.AddCost((RoadBuildCost(rt) * 2 + _price[Price::BuildTunnel]) * ramp_length);
	}

	/* Complete half a piece on the head first, as an ordinary road command. */
	for (RoadTramType rtt : METRO_ROAD_TRAM_TYPES) {
		if (types[to_underlying(rtt)] == INVALID_ROADTYPE) continue;
		RoadBits missing = PortalBits(direction);
		missing.Reset(GetRoadBits(tile, rtt));
		if (missing.None()) continue;
		CommandCost piece = Command<Commands::BuildRoad>::Do(flags, tile, missing, types[to_underlying(rtt)], DisallowedRoadDirections{}, TownID::Invalid());
		if (piece.Failed()) return piece;
		cost.AddCost(piece.GetCost());
	}

	if (flags.Test(DoCommandFlag::Execute)) {
		int z = height * static_cast<int>(TILE_HEIGHT);
		for (TileIndex ramp_tile : ramp) {
			MetroRoadCell cell;
			cell.owner = _current_company;
			cell.downhill = direction;
			cell.high_z = z;
			for (RoadTramType rtt : METRO_ROAD_TRAM_TYPES) {
				if (types[to_underlying(rtt)] == INVALID_ROADTYPE) continue;
				cell.bits[to_underlying(rtt)] = PortalBits(direction);
				cell.types[to_underlying(rtt)] = types[to_underlying(rtt)];
				AdjustRoadInfrastructure(_current_company, types[to_underlying(rtt)], 2);
			}
			_metro_road_cells.emplace(ramp_tile, cell);
			MarkTileDirtyByTile(ramp_tile);
			z -= static_cast<int>(TILE_HEIGHT);
		}
		_metro_road_cells.at(ramp.front()).surface_portal = tile;
		_metro_road_portals.emplace(tile, MetroPortal{tile, ramp.front(), direction, ramp_length});
		MarkTileDirtyByTile(tile);
	}
	return cost;
}

CommandCost CmdRemoveMetroRoadPortal(DoCommandFlags flags, TileIndex tile)
{
	if (!Company::IsValidID(_current_company) || !IsRoadCoordinate(tile)) return CMD_ERROR;
	auto it = _metro_road_portals.find(tile);
	if (it == _metro_road_portals.end()) return CommandCost(STR_ERROR_THERE_IS_NO_ROAD);
	const MetroPortal portal = it->second;
	Owner owner = _metro_road_cells.at(portal.underground).owner;
	CommandCost ownership = CheckMetroRoadOwnership(owner);
	if (ownership.Failed()) return ownership;

	if (HasSurfaceRoadVehicle(tile)) return CommandCost(STR_ERROR_ROAD_VEHICLE_IN_THE_WAY);
	auto step = TileIndexDiffCByDiagDir(portal.towards_metro);
	TileIndex cursor = portal.underground;
	for (uint8_t i = 0; i < portal.ramp_length; i++, cursor = AddTileIndexDiffCWrap(cursor, step)) {
		if (HasUndergroundRoadVehicle(cursor)) return CommandCost(STR_ERROR_ROAD_VEHICLE_IN_THE_WAY);
	}

	if (flags.Test(DoCommandFlag::Execute)) {
		cursor = portal.underground;
		for (uint8_t i = 0; i < portal.ramp_length; i++, cursor = AddTileIndexDiffCWrap(cursor, step)) {
			const MetroRoadCell &cell = _metro_road_cells.at(cursor);
			for (RoadTramType rtt : METRO_ROAD_TRAM_TYPES) AdjustRoadInfrastructure(owner, cell.GetType(rtt), -static_cast<int>(cell.GetBits(rtt).Count()));
			_metro_road_cells.erase(cursor);
			MarkTileDirtyByTile(cursor);
		}
		_metro_road_portals.erase(it);
		MarkTileDirtyByTile(tile);
	}
	return {ExpensesType::Construction, _price[Price::ClearTunnel] * (portal.ramp_length + 1)};
}

/**
 * Convert the underground road or tramway in an area to another type, as CmdConvertRoad does on the surface.
 * Cells with a road vehicle on them are left alone.
 */
CommandCost CmdConvertMetroRoad(DoCommandFlags flags, TileIndex tile, TileIndex area_start, RoadType totype, bool diagonal)
{
	if (!Company::IsValidID(_current_company) || !ValParamRoadType(totype) || !IsValidTile(tile) || !IsValidTile(area_start)) return CMD_ERROR;

	const RoadTramType rtt = GetRoadTramType(totype);
	CommandCost cost(ExpensesType::Construction);
	CommandCost error(rtt == RoadTramType::Tram ? STR_ERROR_NO_SUITABLE_TRAMWAY : STR_ERROR_NO_SUITABLE_ROAD);
	bool converted = false;
	for (TileIndex cur_tile : CreateOrthoDiagonalArea(tile, area_start, diagonal)) {
		MetroRoadCell *cell = FindMetroRoadCell(cur_tile);
		if (cell == nullptr) continue;
		RoadType from = cell->GetType(rtt);
		if (from == INVALID_ROADTYPE || from == totype) continue;
		if (cell->owner != _current_company && cell->owner != OWNER_NONE) {
			error = CheckOwnership(cell->owner);
			continue;
		}
		if (HasUndergroundRoadVehicle(cur_tile)) {
			error = CommandCost(STR_ERROR_ROAD_VEHICLE_IN_THE_WAY);
			continue;
		}

		converted = true;
		const uint pieces = cell->GetBits(rtt).Count();
		cost.AddCost(RoadConvertCost(from, totype) * pieces);
		if (flags.Test(DoCommandFlag::Execute)) {
			AdjustRoadInfrastructure(cell->owner, from, -static_cast<int>(pieces));
			AdjustRoadInfrastructure(cell->owner, totype, pieces);
			cell->types[to_underlying(rtt)] = totype;
			MarkTileDirtyByTile(cur_tile);
		}
	}
	return converted ? cost : error;
}

CommandCost CheckMetroRoadStopTile(TileIndex tile, RoadType roadtype, Axis axis)
{
	if (!IsDryRoadCoordinate(tile)) return CommandCost(STR_ERROR_SITE_UNSUITABLE);
	if (HasMetroTrack(tile)) return CommandCost(STR_ERROR_MUST_REMOVE_RAILROAD_TRACK);
	/* Nothing underground may be built below a portal head or along a ramp. */
	if (IsMetroPortalFootprint(tile) || IsMetroRampOrPortal(tile)) return CommandCost(STR_ERROR_MUST_DEMOLISH_TUNNEL_FIRST);
	const MetroRoadCell *cell = FindMetroRoadCell(tile);
	const RoadTramType rtt = GetRoadTramType(roadtype);
	if (cell == nullptr) return {ExpensesType::Construction, (RoadBuildCost(roadtype) + _price[Price::BuildTunnel] / 2) * 2};
	/* A stop and the road under it have one owner, so road that belongs to nobody cannot carry one. */
	if (cell->owner == OWNER_NONE) return CommandCost(STR_ERROR_SITE_UNSUITABLE);
	CommandCost ownership = CheckMetroRoadOwnership(cell->owner);
	if (ownership.Failed()) return ownership;
	if (cell->downhill != DiagDirection::Invalid) return CommandCost(STR_ERROR_MUST_DEMOLISH_TUNNEL_FIRST);
	if (cell->station != StationID::Invalid()) return CommandCost(STR_ERROR_MUST_REMOVE_ROAD_STOP_FIRST);
	/* A drive-through stop needs straight road along it, in every road and tram type the cell has. */
	for (RoadTramType other : METRO_ROAD_TRAM_TYPES) {
		if (cell->GetBits(other).Any() && cell->GetBits(other) != AxisToRoadBits(axis)) return CommandCost(STR_ERROR_DRIVE_THROUGH_DIRECTION);
	}
	if (cell->GetBits(rtt).Any() && cell->GetType(rtt) != roadtype) return CommandCost(rtt == RoadTramType::Tram ? STR_ERROR_NO_SUITABLE_TRAMWAY : STR_ERROR_NO_SUITABLE_ROAD);
	if (HasUndergroundRoadVehicle(tile)) return CommandCost(STR_ERROR_ROAD_VEHICLE_IN_THE_WAY);
	if (cell->GetBits(rtt).None()) return {ExpensesType::Construction, (RoadBuildCost(roadtype) + _price[Price::BuildTunnel] / 2) * 2};
	return CommandCost();
}

void SetMetroRoadStopTile(TileIndex tile, StationID station, RoadStopType type)
{
	MetroRoadCell &cell = _metro_road_cells.at(tile);
	cell.station = station;
	cell.stop_type = type;
	MarkTileDirtyByTile(tile);
}

void ChangeMetroRoadOwner(Owner old_owner, Owner new_owner)
{
	std::array<int, ROADTYPE_END> units{};
	bool any = false;
	uint stops = 0;
	for (auto &[tile, cell] : _metro_road_cells) {
		if (cell.owner != old_owner) continue;
		any = true;
		for (RoadTramType rtt : METRO_ROAD_TRAM_TYPES) {
			if (cell.GetType(rtt) != INVALID_ROADTYPE) units[cell.GetType(rtt)] += cell.GetBits(rtt).Count();
		}
		stops += cell.station != StationID::Invalid();
		if (new_owner != INVALID_OWNER) cell.owner = new_owner;
	}
	if (!any) return;

	if (new_owner == INVALID_OWNER) {
		/* As with surface road, the road of a bankrupt company stays for everyone else's vehicles, owned by nobody.
		 * Its stops go with its stations. */
		for (auto &[tile, cell] : _metro_road_cells) {
			if (cell.owner != old_owner) continue;
			cell.owner = OWNER_NONE;
			cell.station = StationID::Invalid();
			cell.stop_type = RoadStopType::Bus;
			MarkTileDirtyByTile(tile);
		}
	} else {
		for (uint rt = 0; rt < ROADTYPE_END; rt++) {
			if (units[rt] != 0) AdjustRoadInfrastructure(new_owner, static_cast<RoadType>(rt), units[rt]);
		}
		Company::Get(new_owner)->infrastructure.station += stops;
	}
	for (uint rt = 0; rt < ROADTYPE_END; rt++) {
		if (units[rt] != 0) AdjustRoadInfrastructure(old_owner, static_cast<RoadType>(rt), -units[rt]);
	}
	Company::Get(old_owner)->infrastructure.station -= stops;
}

void CountCompanyMetroRoadInfrastructure()
{
	for (const auto &[tile, cell] : _metro_road_cells) {
		Company *company = Company::GetIfValid(cell.owner);
		if (company == nullptr) continue;
		for (RoadTramType rtt : METRO_ROAD_TRAM_TYPES) {
			if (cell.GetType(rtt) != INVALID_ROADTYPE) company->infrastructure.road[cell.GetType(rtt)] += cell.GetBits(rtt).Count();
		}
		company->infrastructure.station += cell.station != StationID::Invalid();
	}
}

void ResetMetroRoad()
{
	_metro_road_portals.clear();
	_metro_road_cells.clear();
}

/**
 * Check loaded underground roads for consistency and rebuild the derived station spread.
 * Any inconsistency is reported as a corrupt savegame before the simulation reads the records.
 */
void ValidateMetroRoadAfterLoad()
{
	for (const auto &[tile, cell] : _metro_road_cells) {
		if (!IsRoadCoordinate(tile)) SlErrorCorrupt("Underground road outside the map");
		if (cell.AllBits().None() || (cell.AllBits() & ROAD_ALL) != cell.AllBits()) SlErrorCorrupt("Underground road cell without road");
		if (!Company::IsValidID(cell.owner) && cell.owner != OWNER_NONE) SlErrorCorrupt("Underground road with invalid owner");
		if (HasMetroTrack(tile)) SlErrorCorrupt("Underground road on a metro rail cell");
		for (RoadTramType rtt : METRO_ROAD_TRAM_TYPES) {
			RoadType rt = cell.GetType(rtt);
			if (cell.GetBits(rtt).None() != (rt == INVALID_ROADTYPE)) SlErrorCorrupt("Underground road with invalid road type");
			if (rt != INVALID_ROADTYPE && (rt >= ROADTYPE_END || GetRoadTramType(rt) != rtt)) SlErrorCorrupt("Underground road with invalid road type");
		}
		if (cell.downhill != DiagDirection::Invalid) {
			if (!IsValidDiagDirection(cell.downhill)) SlErrorCorrupt("Underground road ramp with invalid grade");
			for (RoadTramType rtt : METRO_ROAD_TRAM_TYPES) {
				if (cell.GetBits(rtt).Any() && cell.GetBits(rtt) != PortalBits(cell.downhill)) SlErrorCorrupt("Underground road ramp with invalid grade");
			}
		}
		if (cell.surface_portal != INVALID_TILE) {
			const MetroPortal *portal = GetMetroRoadPortalAt(cell.surface_portal);
			if (portal == nullptr || portal->underground != tile) SlErrorCorrupt("Underground road ramp without reciprocal portal");
		}
		if (cell.station != StationID::Invalid()) {
			const Station *station = Station::GetIfValid(cell.station);
			if (station == nullptr || station->owner != cell.owner || !station->metro_road_stop.Contains(tile) || cell.stop_type >= RoadStopType::End) {
				SlErrorCorrupt("Underground road stop with invalid station");
			}
		}
	}

	for (const auto &[surface, portal] : _metro_road_portals) {
		if (portal.surface != surface || !IsValidDiagDirection(portal.towards_metro) || portal.ramp_length < 1) {
			SlErrorCorrupt("Underground road portal with invalid geometry");
		}
		if (!IsNormalRoadTile(surface)) SlErrorCorrupt("Underground road portal without surface road");
		if (AddTileIndexDiffCWrap(surface, TileIndexDiffCByDiagDir(portal.towards_metro)) != portal.underground) SlErrorCorrupt("Underground road portal with detached ramp");
		TileIndex cursor = portal.underground;
		for (uint8_t i = 0; i < portal.ramp_length; i++) {
			const MetroRoadCell *cell = FindMetroRoadCell(cursor);
			if (cell == nullptr || cell->downhill != portal.towards_metro) SlErrorCorrupt("Underground road portal with missing ramp");
			cursor = AddTileIndexDiffCWrap(cursor, TileIndexDiffCByDiagDir(portal.towards_metro));
		}
		if (FindMetroRoadCell(portal.underground)->surface_portal != surface) SlErrorCorrupt("Underground road portal without reciprocal ramp");
	}

	for (Station *station : Station::Iterate()) {
		if (station->metro_road_stop.IsEmpty()) continue;
		/* The bounds may cover tiles of other stations, but not none of the station's own. */
		bool any = false;
		for (TileIndex tile : station->metro_road_stop) {
			const MetroRoadCell *cell = FindMetroRoadCell(tile);
			if (cell != nullptr && cell->station == station->index) any = true;
		}
		if (!any) SlErrorCorrupt("Underground road stop without stop cells");
		station->spread.Add(station->metro_road_stop);
	}

	for (const RoadVehicle *v : RoadVehicle::Iterate()) {
		if (v->road_layer == RailLayer::Surface) continue;
		if (v->road_layer != RailLayer::Underground) SlErrorCorrupt("Road vehicle on invalid layer");
		if (FindMetroRoadCell(v->tile) == nullptr) SlErrorCorrupt("Underground road vehicle without underground road");
	}
}
