/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_test_util.h Terrain helpers shared by the metro tests. */

#ifndef METRO_TEST_UTIL_H
#define METRO_TEST_UTIL_H

#include "../direction_type.h"
#include "../map_func.h"
#include "../tile_map.h"

/**
 * Shape the tile beyond a flat portal head into a hillside that rises in the portal direction,
 * like the slope a tunnel entrance needs, by raising its two far corners one level.
 * @param head The flat tile that will hold the portal.
 * @param dir The direction from the head into the hill.
 */
inline void MakeMetroPortalHillside(TileIndex head, DiagDirection dir)
{
	TileIndex hill = TileAddByDiagDir(head, dir);
	uint x = TileX(hill);
	uint y = TileY(hill);
	uint top = TileHeight(head) + 1;
	switch (dir) {
		case DiagDirection::NE: SetTileHeight(TileXY(x, y), top); SetTileHeight(TileXY(x, y + 1), top); break;
		case DiagDirection::SE: SetTileHeight(TileXY(x, y + 1), top); SetTileHeight(TileXY(x + 1, y + 1), top); break;
		case DiagDirection::SW: SetTileHeight(TileXY(x + 1, y), top); SetTileHeight(TileXY(x + 1, y + 1), top); break;
		case DiagDirection::NW: SetTileHeight(TileXY(x, y), top); SetTileHeight(TileXY(x + 1, y), top); break;
		default: NOT_REACHED();
	}
}

#endif /* METRO_TEST_UTIL_H */
