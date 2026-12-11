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

/** One occupied underground rail cell. */
struct MetroCell {
	TrackBits tracks;
	Owner owner;
	RailType railtype;
	TrackBits reservation;
	DiagDirection downhill = DiagDirection::Invalid; ///< Direction the ramp descends, or invalid for level track.
	int high_z = METRO_RAIL_Z; ///< Rail height at the uphill edge of a ramp cell.
	TileIndex surface_portal = INVALID_TILE; ///< Only set on the first underground ramp cell.
	TrackdirBits signals{};
	TrackdirBits one_way{};
	TrackdirBits green{};
	StationID station = StationID::Invalid();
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

void ValidateMetroRailAfterLoad();

#endif /* METRO_RAIL_INTERNAL_H */
