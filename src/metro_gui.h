/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_gui.h Underground view and metro construction. */

#ifndef METRO_GUI_H
#define METRO_GUI_H

#include "tile_type.h"
#include "track_type.h"
#include "rail_type.h"
#include "road_type.h"
#include "station_type.h"
#include "direction_type.h"
#include "vehicle_type.h"
#include "window_type.h"

struct TileInfo;

/**
 * Whether the viewports currently show the underground metro layer.
 * This is local interface state and never affects the simulation.
 */
bool IsMetroViewActive();
void SetMetroView(bool underground);

Axis GetMetroStationAxis(TileIndex start, TileIndex end);
DiagDirection GetMetroPortalDirection(TileIndex tile);
TileIndex GetMetroRampEnd(TileIndex tile, DiagDirection direction);
bool DrawMetroPreview(const TileInfo *ti, Track track);

void DrawMetroViewTile(TileInfo *ti);
void DrawMetroSurfaceTile(const TileInfo *ti);

bool IsVehicleHiddenInCurrentView(const Vehicle *v);

/* Underground construction from the rail toolbar, used while the metro view is active. */
void PlaceMetroTrack(TileIndex start, TileIndex end, RailType railtype, Track track, bool remove);
void PlaceMetroDemolish(TileIndex start, TileIndex end, Track track);
void PlaceMetroPortal(TileIndex tile, bool remove);
void PlaceMetroStation(TileIndex start, TileIndex end, RailType railtype, bool remove);
void PlaceMetroConvertRail(TileIndex start, TileIndex end, RailType railtype, bool diagonal);

/* Underground construction from the road and tram toolbars. */
void PlaceMetroRoad(TileIndex start, TileIndex end, RoadType roadtype, Axis axis, bool start_half, bool end_half, bool remove);
void PlaceMetroRoadDemolish(TileIndex start, TileIndex end);
void PlaceMetroRoadPortal(TileIndex tile, RoadType roadtype, bool remove);
void PlaceMetroRoadStop(TileIndex start, TileIndex end, RoadType roadtype, RoadStopType stop_type, bool remove);
void PlaceMetroConvertRoad(TileIndex start, TileIndex end, RoadType roadtype, bool diagonal);

Window *ShowMetroToolbar();

#endif /* METRO_GUI_H */
