/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_sprites.h Offsets in the indexed metro graphics resource. */

#ifndef METRO_SPRITES_H
#define METRO_SPRITES_H

#include "table/sprites.h"

namespace MetroSprite {
static constexpr SpriteID Ground = SPR_NEWGRFS_BASE;
static constexpr SpriteID Water = Ground + 1;
static constexpr SpriteID Block = Ground + 2; ///< Three footprint variants.
static constexpr SpriteID Street = Ground + 5; ///< Indexed by RoadBits.
static constexpr SpriteID SurfaceRail = Ground + 21;
static constexpr SpriteID Bed = Ground + 27;
static constexpr SpriteID Rails = Ground + 33;
static constexpr SpriteID Reserved = Ground + 39;
static constexpr SpriteID Overview = Ground + 45;
static constexpr SpriteID Preview = Ground + 51;
static constexpr SpriteID Platform = Ground + 57;
static constexpr SpriteID Ramp = Ground + 59;
static constexpr SpriteID Entrance = Ground + 63;
static constexpr SpriteID Icon = Ground + 64;
static constexpr SpriteID Socket = Ground + 65;
static constexpr SpriteID Signal = Ground + 69;
static constexpr SpriteID PortalIcon = Ground + 71;
static constexpr SpriteID Furniture = Ground + 72;
static constexpr SpriteID Collar = Ground + 74;
static constexpr SpriteID Stop = Ground + 78;
static constexpr SpriteID Badge = Ground + 80;
static constexpr SpriteID Plain = Ground + 81;
static constexpr uint Count = 82;
}

#endif /* METRO_SPRITES_H */
