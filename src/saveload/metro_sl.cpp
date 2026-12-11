/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_sl.cpp Code handling saving and loading of the underground rail layer. */

#include "../stdafx.h"

#include "saveload.h"
#include "saveload_error.hpp"

#include "../metro_rail_internal.h"

#include "../safeguards.h"

namespace {

/** A metro cell together with its sparse key. */
struct MetroCellRecord {
	TileIndex tile = INVALID_TILE;
	MetroCell cell{};
	TrackdirBits one_way{}; ///< One-way path signals, as saves before signal types stored them.
	uint32_t signal_types = UINT32_MAX; ///< Left unset by saves from before signal types.
};

/** Pack a cell's signal options into the record. One-way path signals are also written the old way, so earlier builds still read them. */
MetroCellRecord MakeMetroCellRecord(TileIndex tile, const MetroCell &cell)
{
	MetroCellRecord record{tile, cell, {}, cell.signal_types};
	for (Trackdir td : cell.signals) {
		if (cell.GetSignalType(TrackdirToTrack(td)) == SignalType::PathOneWay) record.one_way.Set(td);
	}
	return record;
}

/** Unpack signal options, giving signals from before signal types the path signals they were. */
void ApplyMetroSignalRecord(MetroCellRecord &record)
{
	if (record.signal_types != UINT32_MAX) {
		record.cell.signal_types = record.signal_types;
		return;
	}
	record.cell.signal_types = 0;
	for (Track track : TrackdirBitsToTrackBits(record.cell.signals)) {
		record.cell.SetSignalType(track, record.one_way.Any(TrackToTrackdirBits(track)) ? SignalType::PathOneWay : SignalType::Path);
	}
}

const SaveLoad _metro_cell_desc[] = {
	SaveLoad::Variable<VarFileType::U32>("tile", SLE_OBJECT_ADDRESS(MetroCellRecord, tile)),
	SaveLoad::Variable<VarFileType::U8>("tracks", SLE_OBJECT_ADDRESS(MetroCellRecord, cell.tracks)),
	SaveLoad::Variable<VarFileType::U8>("owner", SLE_OBJECT_ADDRESS(MetroCellRecord, cell.owner)),
	SaveLoad::Variable<VarFileType::U8>("railtype", SLE_OBJECT_ADDRESS(MetroCellRecord, cell.railtype)),
	SaveLoad::Variable<VarFileType::U8>("reservation", SLE_OBJECT_ADDRESS(MetroCellRecord, cell.reservation)),
	SaveLoad::Variable<VarFileType::U8>("downhill", SLE_OBJECT_ADDRESS(MetroCellRecord, cell.downhill)),
	SaveLoad::Variable<VarFileType::I32>("high_z", SLE_OBJECT_ADDRESS(MetroCellRecord, cell.high_z)),
	SaveLoad::Variable<VarFileType::U32>("surface_portal", SLE_OBJECT_ADDRESS(MetroCellRecord, cell.surface_portal)),
	SaveLoad::Variable<VarFileType::U16>("signals", SLE_OBJECT_ADDRESS(MetroCellRecord, cell.signals)),
	SaveLoad::Variable<VarFileType::U16>("one_way", SLE_OBJECT_ADDRESS(MetroCellRecord, one_way)),
	SaveLoad::Variable<VarFileType::U16>("green", SLE_OBJECT_ADDRESS(MetroCellRecord, cell.green)),
	SaveLoad::Variable<VarFileType::U32>("signal_types", SLE_OBJECT_ADDRESS(MetroCellRecord, signal_types)),
	SaveLoad::Variable<VarFileType::U8>("semaphores", SLE_OBJECT_ADDRESS(MetroCellRecord, cell.semaphores)),
	SaveLoad::Variable<VarFileType::U16>("station", SLE_OBJECT_ADDRESS(MetroCellRecord, cell.station)),
};

const SaveLoad _metro_portal_desc[] = {
	SaveLoad::Variable<VarFileType::U32>("surface", SLE_OBJECT_ADDRESS(MetroPortal, surface)),
	SaveLoad::Variable<VarFileType::U32>("underground", SLE_OBJECT_ADDRESS(MetroPortal, underground)),
	SaveLoad::Variable<VarFileType::U8>("towards_metro", SLE_OBJECT_ADDRESS(MetroPortal, towards_metro)),
	SaveLoad::Variable<VarFileType::U8>("ramp_length", SLE_OBJECT_ADDRESS(MetroPortal, ramp_length)),
};

const SaveLoad _metro_reservation_desc[] = {
	SaveLoad::Variable<VarFileType::U32>("tile", SLE_OBJECT_ADDRESS(LayeredReservationRecord, location.tile)),
	SaveLoad::Variable<VarFileType::U8>("layer", SLE_OBJECT_ADDRESS(LayeredReservationRecord, location.layer)),
	SaveLoad::Variable<VarFileType::U8>("track", SLE_OBJECT_ADDRESS(LayeredReservationRecord, track)),
	SaveLoad::Variable<VarFileType::U32>("owner", SLE_OBJECT_ADDRESS(LayeredReservationRecord, owner)),
	SaveLoad::Variable<VarFileType::U8>("direction", SLE_OBJECT_ADDRESS(LayeredReservationRecord, direction)),
};

/** Sparse underground rail cells, in tile order. */
struct MTRCChunkHandler : ChunkHandler {
	MTRCChunkHandler() : ChunkHandler("MTRC", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_metro_cell_desc);

		int index = 0;
		for (const auto &[tile, cell] : _metro_cells) {
			MetroCellRecord record = MakeMetroCellRecord(tile, cell);
			SlSetArrayIndex(index++);
			SlObject(&record, _metro_cell_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_metro_cell_desc);

		_metro_cells.clear();
		while (SlIterateArray() != -1) {
			MetroCellRecord record;
			SlObject(&record, slt);
			ApplyMetroSignalRecord(record);
			if (!_metro_cells.emplace(record.tile, record.cell).second) SlErrorCorrupt("Duplicate metro cell");
		}
	}
};

/** Reciprocal portal links between the surface and the underground layer. */
struct MTRPChunkHandler : ChunkHandler {
	MTRPChunkHandler() : ChunkHandler("MTRP", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_metro_portal_desc);

		int index = 0;
		for (const auto &[surface, portal] : _metro_portals) {
			MetroPortal record = portal;
			SlSetArrayIndex(index++);
			SlObject(&record, _metro_portal_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_metro_portal_desc);

		_metro_portals.clear();
		while (SlIterateArray() != -1) {
			MetroPortal record{};
			SlObject(&record, slt);
			if (!_metro_portals.emplace(record.surface, record).second) SlErrorCorrupt("Duplicate metro portal");
		}
	}
};

/** Train ownership of track holds across both layers. */
struct MTRRChunkHandler : ChunkHandler {
	MTRRChunkHandler() : ChunkHandler("MTRR", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_metro_reservation_desc);

		int index = 0;
		for (LayeredReservationRecord record : GetLayeredReservationRecords()) {
			SlSetArrayIndex(index++);
			SlObject(&record, _metro_reservation_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_metro_reservation_desc);

		while (SlIterateArray() != -1) {
			LayeredReservationRecord record{};
			SlObject(&record, slt);
			RestoreLayeredReservation(record);
		}
	}
};

const MTRCChunkHandler MTRC;
const MTRPChunkHandler MTRP;
const MTRRChunkHandler MTRR;
const ChunkHandlerRef metro_chunk_handlers[] = {
	MTRC,
	MTRP,
	MTRR,
};

} // namespace

extern const ChunkHandlerTable _metro_chunk_handlers(metro_chunk_handlers);
