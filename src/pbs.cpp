/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file pbs.cpp PBS support routines. */

#include "stdafx.h"
#include "metro_rail.h"
#include "metro_rail_internal.h"
#include "saveload/saveload_error.hpp"
#include "viewport_func.h"
#include "vehicle_func.h"
#include "newgrf_station.h"
#include "pathfinder/follow_track.hpp"
#include "pathfinder/yapf/yapf.h"

#include "safeguards.h"

/**
 * Get the reserved trackbits for any tile, regardless of type.
 * @param t the tile
 * @return the reserved trackbits, or empty on nothing reserved or
 *     a tile without rail.
 */
TrackBits GetReservedTrackbits(TileIndex t)
{
	switch (GetTileType(t)) {
		case TileType::Railway:
			if (IsRailDepot(t)) return GetDepotReservationTrackBits(t);
			if (IsPlainRail(t)) return GetRailReservationTrackBits(t);
			break;

		case TileType::Road:
			if (IsLevelCrossing(t)) return GetCrossingReservationTrackBits(t);
			break;

		case TileType::Station:
			if (HasStationRail(t)) return GetStationReservationTrackBits(t);
			break;

		case TileType::TunnelBridge:
			if (GetTunnelBridgeTransportType(t) == TransportType::Rail) return GetTunnelBridgeReservationTrackBits(t);
			break;

		default:
			break;
	}
	return {};
}

/** Get the reservation on the specified railway layer. */
TrackBits GetReservedTrackbits(RailLocation location)
{
	if (!IsValidTile(location.tile)) return {};
	if (location.layer == RailLayer::Surface) return GetReservedTrackbits(location.tile);
	return GetMetroTrackReservation(location.tile);
}

/**
 * Set the reservation for a complete station platform.
 * @pre IsRailStationTile(start)
 * @param start starting tile of the platform
 * @param dir the direction in which to follow the platform
 * @param b the state the reservation should be set to
 */
void SetRailStationPlatformReservation(TileIndex start, DiagDirection dir, bool b)
{
	TileIndex     tile = start;
	TileIndexDiff diff = TileOffsByDiagDir(dir);

	assert(IsRailStationTile(start));
	assert(GetRailStationAxis(start) == DiagDirToAxis(dir));

	do {
		SetRailStationReservation(tile, b);
		MarkTileDirtyByTile(tile);
		tile = TileAdd(tile, diff);
	} while (IsCompatibleTrainStationTile(tile, start));
}

/**
 * Try to reserve a specific track on a tile
 * @param tile the tile
 * @param t the track
 * @param trigger_stations whether to call station randomisation trigger
 * @return \c true if reservation was successful, i.e. the track was
 *     free and didn't cross any other reserved tracks.
 */
bool TryReserveRailTrack(TileIndex tile, Track t, bool trigger_stations)
{
	assert(TrackdirBitsToTrackBits(GetTileTrackStatus(tile, TransportType::Rail, RoadTramType::Invalid).trackdirs).Test(t));

	if (_settings_client.gui.show_track_reservation) {
		/* show the reserved rail if needed */
		if (IsBridgeTile(tile)) {
			MarkBridgeDirty(tile);
		} else {
			MarkTileDirtyByTile(tile);
		}
	}

	switch (GetTileType(tile)) {
		case TileType::Railway:
			if (IsPlainRail(tile)) return TryReserveTrack(tile, t);
			if (IsRailDepot(tile)) {
				if (!HasDepotReservation(tile)) {
					SetDepotReservation(tile, true);
					MarkTileDirtyByTile(tile); // some GRFs change their appearance when tile is reserved
					return true;
				}
			}
			break;

		case TileType::Road:
			if (IsLevelCrossing(tile) && !HasCrossingReservation(tile)) {
				SetCrossingReservation(tile, true);
				UpdateLevelCrossing(tile, false);
				return true;
			}
			break;

		case TileType::Station:
			if (HasStationRail(tile) && !HasStationReservation(tile)) {
				SetRailStationReservation(tile, true);
				if (trigger_stations) {
					auto *st = BaseStation::GetByTile(tile);
					TriggerStationRandomisation(st, tile, StationRandomTrigger::PathReservation);
					TriggerStationAnimation(st, tile, StationAnimationTrigger::PathReservation);
				}
				MarkTileDirtyByTile(tile); // some GRFs need redraw after reserving track
				return true;
			}
			break;

		case TileType::TunnelBridge:
			if (GetTunnelBridgeTransportType(tile) == TransportType::Rail && GetTunnelBridgeReservationTrackBits(tile).None()) {
				SetTunnelBridgeReservation(tile, true);
				return true;
			}
			break;

		default:
			break;
	}
	return false;
}

/**
 * Lift the reservation of a specific track on a tile
 * @param tile the tile
 * @param t the track
 */
void UnreserveRailTrack(TileIndex tile, Track t)
{
	assert(TrackdirBitsToTrackBits(GetTileTrackStatus(tile, TransportType::Rail, RoadTramType::Invalid).trackdirs).Test(t));

	if (_settings_client.gui.show_track_reservation) {
		if (IsBridgeTile(tile)) {
			MarkBridgeDirty(tile);
		} else {
			MarkTileDirtyByTile(tile);
		}
	}

	switch (GetTileType(tile)) {
		case TileType::Railway:
			if (IsRailDepot(tile)) {
				SetDepotReservation(tile, false);
				MarkTileDirtyByTile(tile);
				break;
			}
			if (IsPlainRail(tile)) UnreserveTrack(tile, t);
			break;

		case TileType::Road:
			if (IsLevelCrossing(tile)) {
				SetCrossingReservation(tile, false);
				UpdateLevelCrossing(tile);
			}
			break;

		case TileType::Station:
			if (HasStationRail(tile)) {
				SetRailStationReservation(tile, false);
				MarkTileDirtyByTile(tile);
			}
			break;

		case TileType::TunnelBridge:
			if (GetTunnelBridgeTransportType(tile) == TransportType::Rail) SetTunnelBridgeReservation(tile, false);
			break;

		default:
			break;
	}
}

/** Reserve one track with the normal overlap rules on the specified railway layer. */
bool TryReserveRailTrack(RailLocation location, Track track, bool trigger_stations)
{
	if (!IsValidTrack(track) || !GetMetroTrackBits(location).Test(track)) return false;
	if (location.layer == RailLayer::Surface) return TryReserveRailTrack(location.tile, track, trigger_stations);

	TrackBits reserved = GetMetroTrackReservation(location.tile);
	if (TrackOverlapsTracks(reserved, track)) return false;

	reserved.Set(track);
	SetMetroTrackReservation(location.tile, reserved);
	return true;
}

/** Release a track on the specified railway layer. */
void UnreserveRailTrack(RailLocation location, Track track)
{
	if (!IsValidTrack(track) || !GetMetroTrackBits(location).Test(track)) return;
	if (location.layer == RailLayer::Surface) {
		UnreserveRailTrack(location.tile, track);
		return;
	}

	TrackBits reserved = GetMetroTrackReservation(location.tile);
	reserved.Reset(track);
	SetMetroTrackReservation(location.tile, reserved);
}

namespace {

using ReservationKey = std::pair<RailLocation, Track>;

struct LayeredReservation {
	VehicleID owner;
	Trackdir direction;
};

std::map<ReservationKey, LayeredReservation> _layered_reservations;
std::map<VehicleID, size_t> _layered_train_reservations;

bool TrackOccupiedBy(RailLocation location, Track track, const Train *owner, bool same_train, const Train *leaving = nullptr)
{
	return HasVehicleOnTile(location.tile, [&](const Vehicle *vehicle) {
		if (vehicle == leaving || vehicle->type != VehicleType::Train || (vehicle->First() == owner) != same_train) return false;
		const Train *part = Train::From(vehicle);
		if (part->rail_layer != location.layer || part->track == Track::Depot) return false;
		if (part->track == Track::Wormhole) return location.layer == RailLayer::Surface;
		return TrackOverlapsTracks(part->track, track);
	});
}

auto FirstLayeredReservation(RailLocation location)
{
	return _layered_reservations.lower_bound({location, Track::Begin});
}

void DropLayeredReservation(std::map<ReservationKey, LayeredReservation>::iterator entry)
{
	const auto &[location, track] = entry->first;
	const auto [owner, direction] = entry->second;
	if (HasRailPathSignal(location, direction)) SetRailPathSignalGreen(location, direction, false);
	UnreserveRailTrack(location, track);
	_layered_reservations.erase(entry);
	auto count = _layered_train_reservations.find(owner);
	if (--count->second == 0) _layered_train_reservations.erase(count);
}

bool IsLayeredDepot(RailLocation location)
{
	return location.layer == RailLayer::Surface && IsRailDepotTile(location.tile);
}

bool IsLayeredCrossing(RailLocation location)
{
	return location.layer == RailLayer::Surface && IsLevelCrossingTile(location.tile);
}

/** Stage crossing bits without changing the barriers until the transaction commits. */
bool AcquireLayeredTrack(RailLocation location, Track track)
{
	if (!IsLayeredCrossing(location)) return TryReserveRailTrack(location, track, false);
	if (HasCrossingReservation(location.tile)) return false;
	SetCrossingReservation(location.tile, true);
	return true;
}

void RollBackLayeredTrack(RailLocation location, Track track)
{
	if (IsLayeredCrossing(location)) {
		SetCrossingReservation(location.tile, false);
	} else {
		UnreserveRailTrack(location, track);
	}
}

} // namespace

VehicleID GetLayeredReservationOwner(RailLocation location, Track track)
{
	auto entry = _layered_reservations.find({location, track});
	return entry == _layered_reservations.end() ? VehicleID::Invalid() : entry->second.owner;
}

bool HasLayeredReservation(RailLocation location)
{
	if (_layered_reservations.empty()) return false;
	auto entry = FirstLayeredReservation(location);
	return entry != _layered_reservations.end() && entry->first.first == location;
}

bool HasLayeredTrainReservation(const Train *train)
{
	return _layered_train_reservations.contains(train->index);
}

Track GetLayeredReservedTrack(const Train *train, RailLocation location, TrackBits tracks)
{
	if (!HasLayeredTrainReservation(train)) return Track::Invalid;
	for (Track track : tracks) {
		if (GetLayeredReservationOwner(location, track) == train->index) return track;
	}
	return Track::Invalid;
}

bool CanEnterLayeredReservedTrack(const Train *train, RailLocation location, Track track)
{
	if (_layered_reservations.empty()) return true;
	for (auto entry = FirstLayeredReservation(location); entry != _layered_reservations.end() && entry->first.first == location; ++entry) {
		if (entry->second.owner != train->index && TrackOverlapsTracks(TrackBits{entry->first.second}, track)) return false;
	}
	return true;
}

std::optional<bool> TryReserveLayeredSignal(const Train *train, RailLocation origin, Trackdir origin_direction,
		RailLocation entry, Trackdir entry_direction)
{
	if (!HasRailPathSignal(entry, entry_direction)) return std::nullopt;
	auto held_entry = _layered_reservations.find({entry, TrackdirToTrack(entry_direction)});
	if (held_entry != _layered_reservations.end() && held_entry->second.owner == train->index &&
			held_entry->second.direction == entry_direction) return true;
	if (entry.layer == RailLayer::Surface && !HasMetroRail()) return std::nullopt;

	auto path = YapfFindLayeredSignalPath(train, origin, origin_direction);
	bool layered = origin.layer == RailLayer::Underground || entry.layer == RailLayer::Underground ||
			std::ranges::any_of(path, [](const LayeredRailTrack &step) { return step.location.layer == RailLayer::Underground; });
	if (!layered) return std::nullopt;
	if (path.empty() || path.front().location != entry || path.front().direction != entry_direction) return false;

	/* The station goal is the first matching tile. A platform remains a sequence
	 * of normal rail locations, so acquire every cell through its far end. */
	const auto [goal, goal_direction] = path.back();
	const StationID platform = goal.layer == RailLayer::Underground ? GetRailStationAt(goal) : StationID::Invalid();
	const DiagDirection platform_direction = TrackdirToExitdir(goal_direction);
	int platform_overrun = 0;
	if (platform != StationID::Invalid()) {
		int length = GetRailPlatformLength(goal) * TILE_SIZE;
		platform_overrun = length - GetTrainPlatformStopOffset(platform, length, train);
		for (RailLocation next = MetroStep(goal, platform_direction);
				next.layer == RailLayer::Underground && GetRailStationAt(next) == platform;
				next = MetroStep(next, platform_direction)) {
			path.push_back({next, goal_direction});
		}
	}

	/* Leave room for the whole train past the last junction or connector before
	 * treating another signal or an end of line as a safe waiting point. */
	uint room = 0;
	RailLocation previous = origin;
	Trackdir previous_direction = origin_direction;
	for (size_t i = 0; i < path.size(); ++i) {
		const auto &[location, direction] = path[i];
		if (MetroStep(previous, TrackdirToExitdir(previous_direction)) != location) return false;
		previous = location;
		previous_direction = direction;
		if (IsLayeredDepot(location)) {
			path.resize(i + 1);
			break;
		}
		if (GetMetroTrackBits(location).Count() != 1 || IsMetroPortalFootprint(location.tile) ||
				IsLayeredCrossing(location)) {
			room = 0;
		} else {
			room += IsDiagonalTrackdir(direction) ? TILE_SIZE : TILE_SIZE / 2;
		}
		const bool safe = room >= train->gcache.cached_total_length + TILE_SIZE;
		if (i + 1 == path.size()) {
			if (platform != StationID::Invalid()) {
				/* The tail must clear the last junction or ramp at the actual stop,
				 * including a vehicle centre's distance from its nose. */
				if (static_cast<int>(room) - platform_overrun + train->GetMovingFront()->gcache.cached_veh_length / 2 <
						train->gcache.cached_total_length) return false;
			} else if (!safe) {
				return false;
			}
			break;
		}
		if (safe && HasRailSignal(path[i + 1].location, path[i + 1].direction)) {
			path.resize(i + 1);
			break;
		}
	}

	std::vector<ReservationKey> acquired;
	for (const auto &[location, direction] : path) {
		Track track = TrackdirToTrack(direction);
		if (GetLayeredReservationOwner(location, track) == train->index) continue;
		if (GetLayeredReservationOwner(location, track) == VehicleID::Invalid() &&
				GetReservedTrackbits(location).Test(track) && TrackOccupiedBy(location, track, train, true)) continue;
		if (TrackOccupiedBy(location, track, train, false) ||
				(HasRailSignal(location, direction) && !HasRailPathSignal(location, direction) && !IsRailSignalGreen(location, direction)) ||
				!AcquireLayeredTrack(location, track)) {
			for (auto key = acquired.rbegin(); key != acquired.rend(); ++key) RollBackLayeredTrack(key->first, key->second);
			return false;
		}
		acquired.emplace_back(location, track);
	}
	/* Signal aspects and owner records are published only after every hold succeeded. */
	for (const auto &[location, direction] : path) {
		auto [held, inserted] = _layered_reservations.emplace(ReservationKey{location, TrackdirToTrack(direction)}, LayeredReservation{train->index, direction});
		if (inserted) {
			++_layered_train_reservations[train->index];
		} else if (held->second.direction != direction) {
			if (HasRailPathSignal(location, held->second.direction)) SetRailPathSignalGreen(location, held->second.direction, false);
			held->second.direction = direction;
		}
		if (HasRailPathSignal(location, direction)) SetRailPathSignalGreen(location, direction, true);
	}
	for (const auto &[location, track] : acquired) {
		if (IsLayeredCrossing(location)) UpdateLevelCrossing(location.tile, false);
	}
	return true;
}

bool ReleaseLayeredTrack(const Train *train, RailLocation location, Track track, const Train *leaving)
{
	auto entry = _layered_reservations.find({location, track});
	if (entry == _layered_reservations.end()) return false;
	if (entry->second.owner == train->index && !TrackOccupiedBy(location, track, train, true, leaving)) DropLayeredReservation(entry);
	return true;
}

void ReleaseLayeredTrainReservation(const Train *train, bool remove_occupied)
{
	if (!HasLayeredTrainReservation(train)) return;
	for (auto entry = _layered_reservations.begin(); entry != _layered_reservations.end();) {
		auto current = entry++;
		if (current->second.owner != train->index) continue;
		const auto &[location, track] = current->first;
		if (remove_occupied || !TrackOccupiedBy(location, track, train, true)) DropLayeredReservation(current);
	}
}

void ResetLayeredReservations()
{
	_layered_reservations.clear();
	_layered_train_reservations.clear();
}

/** Export the layered reservation holds in their stable map order for saving. */
std::vector<LayeredReservationRecord> GetLayeredReservationRecords()
{
	std::vector<LayeredReservationRecord> records;
	records.reserve(_layered_reservations.size());
	for (const auto &[key, reservation] : _layered_reservations) {
		records.push_back({key.first, key.second, reservation.owner, reservation.direction});
	}
	return records;
}

/**
 * Restore a saved layered reservation hold. The track reservation bits are saved with the
 * map or metro cells themselves, so only the planner's ownership records are rebuilt here.
 */
void RestoreLayeredReservation(const LayeredReservationRecord &record)
{
	if (!IsValidTrack(record.track) || !IsValidTrackdir(record.direction) || TrackdirToTrack(record.direction) != record.track) SlErrorCorrupt("Invalid layered reservation");
	if (record.location.layer != RailLayer::Surface && record.location.layer != RailLayer::Underground) SlErrorCorrupt("Invalid layered reservation layer");
	if (!IsValidTile(record.location.tile)) SlErrorCorrupt("Invalid layered reservation tile");
	if (!_layered_reservations.emplace(ReservationKey{record.location, record.track}, LayeredReservation{record.owner, record.direction}).second) {
		SlErrorCorrupt("Duplicate layered reservation");
	}
	++_layered_train_reservations[record.owner];
}


/**
 * Follow a reservation starting from a specific tile to the end.
 * @param o The owner of the track to follow; tracks of other owners are excluded.
 * @param rts The rail types to follow the reservation for; rail types not in the mask are excluded.
 * @param tile The start tile.
 * @param trackdir The start trackdir on the tile.
 * @param ignore_oneway Whether one way signals are to be ignored.
 * @return The end of the path.
 */
static PBSTileInfo FollowReservation(Owner o, RailTypes rts, TileIndex tile, Trackdir trackdir, bool ignore_oneway = false)
{
	TileIndex start_tile = tile;
	Trackdir  start_trackdir = trackdir;
	bool      first_loop = true;

	/* Start track not reserved? This can happen if two trains
	 * are on the same tile. The reservation on the next tile
	 * is not ours in this case, so exit. */
	if (!HasReservedTracks(tile, TrackdirToTrack(trackdir))) return PBSTileInfo(tile, trackdir, false);

	/* Do not disallow 90 deg turns as the setting might have changed between reserving and now. */
	CFollowTrackRail ft(o, rts);
	while (ft.Follow(tile, trackdir)) {
		TrackdirBits reserved = ft.new_td_bits & TrackBitsToTrackdirBits(GetReservedTrackbits(ft.new_tile));

		/* No reservation --> path end found */
		if (reserved.None()) {
			if (ft.is_station) {
				/* Check skipped station tiles as well, maybe our reservation ends inside the station. */
				TileIndexDiff diff = TileOffsByDiagDir(ft.exitdir);
				while (ft.tiles_skipped-- > 0) {
					ft.new_tile -= diff;
					if (HasStationReservation(ft.new_tile)) {
						tile = ft.new_tile;
						trackdir = DiagDirToDiagTrackdir(ft.exitdir);
						break;
					}
				}
			}
			break;
		}

		/* Can't have more than one reserved trackdir */
		Trackdir new_trackdir = FindFirstTrackdir(reserved);

		/* One-way signal against us. The reservation can't be ours as it is not
		 * a safe position from our direction and we can never pass the signal. */
		if (!ignore_oneway && HasOnewaySignalBlockingTrackdir(ft.new_tile, new_trackdir)) break;

		tile = ft.new_tile;
		trackdir = new_trackdir;

		if (first_loop) {
			/* Update the start tile after we followed the track the first
			 * time. This is necessary because the track follower can skip
			 * tiles (in stations for example) which means that we might
			 * never visit our original starting tile again. */
			start_tile = tile;
			start_trackdir = trackdir;
			first_loop = false;
		} else {
			/* Loop encountered? */
			if (tile == start_tile && trackdir == start_trackdir) break;
		}
		/* Depot tile? Can't continue. */
		if (IsRailDepotTile(tile)) break;
		/* Non-pbs signal? Reservation can't continue. */
		if (HasBlockSignalOnTrackdir(tile, trackdir)) break;
	}

	return PBSTileInfo(tile, trackdir, false);
}

/**
 * Helper struct for finding the best matching vehicle on a specific track.
 */
struct FindTrainOnTrackInfo {
	PBSTileInfo res; ///< Information about the track.
	Train *best;     ///< The currently "best" vehicle we have found.

	/** Init the best location to nullptr always! */
	FindTrainOnTrackInfo() : best(nullptr) {}
};

/**
 * Find the best matching vehicle on a tile.
 * @param[in,out] info State of the finding a vehicle on a reservation.
 * @param tile The tile to search for.
 */
static void CheckTrainsOnTrack(FindTrainOnTrackInfo &info, TileIndex tile)
{
	for (Vehicle *v : VehiclesOnTile(tile)) {
		if (v->type != VehicleType::Train || v->vehstatus.Test(VehState::Crashed)) continue;

		Train *t = Train::From(v);
		if (t->rail_layer == RailLayer::Underground) continue;
		if (t->track == Track::Wormhole || t->track.Test(TrackdirToTrack(info.res.trackdir))) {
			t = t->First();

			/* ALWAYS return the lowest ID (anti-desync!) */
			if (info.best == nullptr || t->index < info.best->index) info.best = t;
		}
	}
}

/**
 * Follow a train reservation to the last tile.
 *
 * @param consist the vehicle
 * @param train_on_res Is set to a train we might encounter
 * @returns The last tile of the reservation or the current train tile if no reservation present.
 */
PBSTileInfo FollowTrainReservation(const Train *consist, Vehicle **train_on_res)
{
	assert(consist->type == VehicleType::Train);

	const Train *moving_front = consist->GetMovingFront();

	TileIndex tile = moving_front->tile;
	Trackdir trackdir = moving_front->GetVehicleTrackdir();

	if (IsRailDepotTile(tile) && GetDepotReservationTrackBits(tile).None()) return PBSTileInfo(tile, trackdir, false);

	FindTrainOnTrackInfo ftoti;
	ftoti.res = FollowReservation(consist->owner, GetAllCompatibleRailTypes(consist->railtypes), tile, trackdir);
	ftoti.res.okay = IsSafeWaitingPosition(consist, ftoti.res.tile, ftoti.res.trackdir, true, _settings_game.pf.forbid_90_deg);
	if (train_on_res != nullptr) {
		CheckTrainsOnTrack(ftoti, ftoti.res.tile);
		if (ftoti.best != nullptr) *train_on_res = ftoti.best->First();
		if (*train_on_res == nullptr && IsRailStationTile(ftoti.res.tile)) {
			/* The target tile is a rail station. The track follower
			 * has stopped on the last platform tile where we haven't
			 * found a train. Also check all previous platform tiles
			 * for a possible train. */
			TileIndexDiff diff = TileOffsByDiagDir(TrackdirToExitdir(ReverseTrackdir(ftoti.res.trackdir)));
			for (TileIndex st_tile = ftoti.res.tile + diff; *train_on_res == nullptr && IsCompatibleTrainStationTile(st_tile, ftoti.res.tile); st_tile += diff) {
				CheckTrainsOnTrack(ftoti, st_tile);
				if (ftoti.best != nullptr) *train_on_res = ftoti.best->First();
			}
		}
		if (*train_on_res == nullptr && IsTileType(ftoti.res.tile, TileType::TunnelBridge)) {
			/* The target tile is a bridge/tunnel, also check the other end tile. */
			CheckTrainsOnTrack(ftoti, GetOtherTunnelBridgeEnd(ftoti.res.tile));
			if (ftoti.best != nullptr) *train_on_res = ftoti.best->First();
		}
	}
	return ftoti.res;
}

/**
 * Find the train which has reserved a specific path.
 *
 * @param tile A tile on the path.
 * @param track A reserved track on the tile.
 * @return The vehicle holding the reservation or nullptr if the path is stray.
 */
Train *GetTrainForReservation(TileIndex tile, Track track)
{
	assert(HasReservedTracks(tile, track));
	VehicleID layered_owner = GetLayeredReservationOwner({tile}, track);
	if (layered_owner != VehicleID::Invalid()) return Train::GetIfValid(layered_owner);
	Trackdir  trackdir = TrackToTrackdir(track);

	RailTypes rts = GetRailTypeInfo(GetTileRailType(tile))->compatible_railtypes;

	/* Follow the path from tile to both ends, one of the end tiles should
	 * have a train on it. We need FollowReservation to ignore one-way signals
	 * here, as one of the two search directions will be the "wrong" way. */
	for (int i = 0; i < 2; ++i, trackdir = ReverseTrackdir(trackdir)) {
		/* If the tile has a one-way block signal in the current trackdir, skip the
		 * search in this direction as the reservation can't come from this side.*/
		if (HasOnewaySignalBlockingTrackdir(tile, ReverseTrackdir(trackdir)) && !HasPbsSignalOnTrackdir(tile, trackdir)) continue;

		FindTrainOnTrackInfo ftoti;
		ftoti.res = FollowReservation(GetTileOwner(tile), rts, tile, trackdir, true);

		CheckTrainsOnTrack(ftoti, ftoti.res.tile);
		if (ftoti.best != nullptr) return ftoti.best;

		/* Special case for stations: check the whole platform for a vehicle. */
		if (IsRailStationTile(ftoti.res.tile)) {
			TileIndexDiff diff = TileOffsByDiagDir(TrackdirToExitdir(ReverseTrackdir(ftoti.res.trackdir)));
			for (TileIndex st_tile = ftoti.res.tile + diff; IsCompatibleTrainStationTile(st_tile, ftoti.res.tile); st_tile += diff) {
				CheckTrainsOnTrack(ftoti, st_tile);
				if (ftoti.best != nullptr) return ftoti.best;
			}
		}

		/* Special case for bridges/tunnels: check the other end as well. */
		if (IsTileType(ftoti.res.tile, TileType::TunnelBridge)) {
			CheckTrainsOnTrack(ftoti, GetOtherTunnelBridgeEnd(ftoti.res.tile));
			if (ftoti.best != nullptr) return ftoti.best;
		}
	}

	return nullptr;
}

/**
 * Determine whether a certain track on a tile is a safe position to end a path.
 *
 * @param v the vehicle to test for
 * @param tile The tile
 * @param trackdir The trackdir to test
 * @param include_line_end Should end-of-line tiles be considered safe?
 * @param forbid_90deg Don't allow trains to make 90 degree turns
 * @return True if it is a safe position
 */
bool IsSafeWaitingPosition(const Train *v, TileIndex tile, Trackdir trackdir, bool include_line_end, bool forbid_90deg)
{
	if (IsRailDepotTile(tile)) return true;

	/* For non-pbs signals, stop on the signal tile. */
	if (HasBlockSignalOnTrackdir(tile, trackdir)) return true;

	/* Check next tile. For performance reasons, we check for 90 degree turns ourself. */
	CFollowTrackRail ft(v, GetAllCompatibleRailTypes(v->railtypes));

	/* End of track? */
	if (!ft.Follow(tile, trackdir)) {
		/* Last tile of a terminus station is a safe position. */
		if (include_line_end) return true;
	}

	/* Check for reachable tracks. */
	ft.new_td_bits &= DiagdirReachesTrackdirs(ft.exitdir);
	if (Rail90DegTurnDisallowed(GetTileRailType(ft.old_tile), GetTileRailType(ft.new_tile), forbid_90deg)) ft.new_td_bits.Reset(TrackdirCrossesTrackdirs(trackdir));
	if (ft.new_td_bits.None()) return include_line_end;

	if (ft.new_td_bits.Count() == 1) {
		Trackdir td = FindFirstTrackdir(ft.new_td_bits);
		/* PBS signal on next trackdir? Safe position. */
		if (HasPbsSignalOnTrackdir(ft.new_tile, td)) return true;
		/* One-way PBS signal against us? Safe if end-of-line is allowed. */
		if (IsTileType(ft.new_tile, TileType::Railway) && HasSignalOnTrackdir(ft.new_tile, ReverseTrackdir(td)) &&
				GetSignalType(ft.new_tile, TrackdirToTrack(td)) == SignalType::PathOneWay) {
			return include_line_end;
		}
	}

	return false;
}

/**
 * Check if a safe position is free.
 *
 * @param v the vehicle to test for
 * @param tile The tile
 * @param trackdir The trackdir to test
 * @param forbid_90deg Don't allow trains to make 90 degree turns
 * @return True if the position is free
 */
bool IsWaitingPositionFree(const Train *v, TileIndex tile, Trackdir trackdir, bool forbid_90deg)
{
	Track     track = TrackdirToTrack(trackdir);
	TrackBits reserved = GetReservedTrackbits(tile);

	/* Tile reserved? Can never be a free waiting position. */
	if (TrackOverlapsTracks(reserved, track)) return false;

	/* Not reserved and depot or not a pbs signal -> free. */
	if (IsRailDepotTile(tile)) return true;
	if (HasBlockSignalOnTrackdir(tile, trackdir)) return true;

	/* Check the next tile, it has to be free as well. Do not filter for compatible railtypes
	 * to make sure we never accidentally join up reservations. */
	CFollowTrackRail ft(v, RailTypes{});

	if (!ft.Follow(tile, trackdir)) return true;

	/* Check for reachable tracks. */
	ft.new_td_bits &= DiagdirReachesTrackdirs(ft.exitdir);
	if (Rail90DegTurnDisallowed(GetTileRailType(ft.old_tile), GetTileRailType(ft.new_tile), forbid_90deg)) ft.new_td_bits.Reset(TrackdirCrossesTrackdirs(trackdir));

	return !HasReservedTracks(ft.new_tile, TrackdirBitsToTrackBits(ft.new_td_bits));
}
