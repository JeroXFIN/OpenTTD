/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_sprites.h Offsets in the metro graphics resource, loaded just before the NewGRF sprites. */

#ifndef METRO_SPRITES_H
#define METRO_SPRITES_H

#include "table/sprites.h"

namespace MetroSprite {
static constexpr SpriteID Badge = SPR_NEWGRFS_BASE; ///< Round metro sign on the underground toolbar buttons.
static constexpr uint Count = 1;
}

#endif /* METRO_SPRITES_H */
