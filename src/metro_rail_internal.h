/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_rail_internal.h Sparse underground rail storage, shared with save/load and drawing. */

#ifndef METRO_RAIL_INTERNAL_H
#define METRO_RAIL_INTERNAL_H

#include "metro_rail.h"
#include "vehicle_type.h"
#include "signal_type.h"
#include "core/bitmath_func.hpp"
#include "track_func.h"

/** One occupied underground rail cell. */
struct MetroCell {
	TrackBits tracks;
	Owner owner;
	RailType railtype;
	TrackBits reservation;
	DiagDirection downhill = DiagDirection::Invalid; ///< Direction the ramp descends, or invalid for level track.
	int high_z = METRO_RAIL_Z; ///< Rail height at the uphill edge of a ramp cell.
	TileIndex surface_portal = INVALID_TILE; ///< Only set on the first underground ramp cell.
	TrackdirBits signals{}; ///< Directions with a signal facing the traffic along them.
	TrackdirBits green{}; ///< Signals showing green.
	uint32_t signal_types = 0; ///< SignalType of the signals on each track, three bits per track.
	TrackBits semaphores{}; ///< Tracks whose signals are semaphores.
	StationID station = StationID::Invalid();

	SignalType GetSignalType(Track track) const { return static_cast<SignalType>(GB(this->signal_types, 3 * to_underlying(track), 3)); }
	void SetSignalType(Track track, SignalType type) { SB(this->signal_types, 3 * to_underlying(track), 3, to_underlying(type)); }
	SignalVariant GetSignalVariant(Track track) const { return this->semaphores.Test(track) ? SignalVariant::Semaphore : SignalVariant::Electric; }
	void SetSignalVariant(Track track, SignalVariant variant) { this->semaphores.Set(track, variant == SignalVariant::Semaphore); }
	bool HasSignalOnTrack(Track track) const { return this->signals.Any(TrackToTrackdirBits(track)); }
};

/** A reciprocal connection between a surface rail tile and the first underground ramp cell. */
struct MetroPortal {
	TileIndex surface;
	TileIndex underground;
	DiagDirection towards_metro;
	uint8_t ramp_length;
};

extern std::map<TileIndex, MetroCell> _metro_cells;
extern std::map<TileIndex, MetroPortal> _metro_portals;

const MetroCell *GetMetroCell(TileIndex tile);
const MetroPortal *GetMetroPortalAt(TileIndex surface);

/** A train-owned track hold on either layer, as kept by the layered reservation planner. */
struct LayeredReservationRecord {
	RailLocation location;
	Track track;
	VehicleID owner;
	Trackdir direction;
};

std::vector<LayeredReservationRecord> GetLayeredReservationRecords();
void RestoreLayeredReservation(const LayeredReservationRecord &record);

CommandCost QuoteMetroTrack(TileIndex start, TileIndex end, RailType railtype, Track track, std::vector<TileIndex> &blocked);
void ValidateMetroRailAfterLoad();

#endif /* METRO_RAIL_INTERNAL_H */
