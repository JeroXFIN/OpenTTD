/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 * You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file metro_projection.cpp Offscreen projection checks for the metro rail datum. */

#include "../stdafx.h"

#ifndef DEDICATED

#include "../3rdparty/catch2/catch.hpp"

#include "../blitter/factory.hpp"
#include "../gfx_func.h"
#include "../landscape.h"
#include "../metro_rail.h"
#include "../spritecache.h"
#include "../spritecache_internal.h"
#include "../zoom_func.h"

#include "../safeguards.h"

namespace {

constexpr uint8_t SURFACE_COLOUR = 42;
constexpr uint8_t METRO_COLOUR = 84;

/** Draw two copies of a test sprite through the actual viewport blitter. */
void DrawLayerMarkers(DrawPixelInfo &dpi, Point surface, Point metro)
{
	/* The 8bpp-simple backend stores one palette byte per source pixel. */
	constexpr uint16_t sprite_size = 8;
	constexpr size_t sprite_pixels = sprite_size * sprite_size;
	UniquePtrSpriteAllocator allocator;
	Sprite *sprite = allocator.Allocate<Sprite>(sizeof(Sprite) + sprite_pixels);
	sprite->width = sprite_size;
	sprite->height = sprite_size;
	sprite->x_offs = 0;
	sprite->y_offs = 0;

	Blitter *previous_blitter = BlitterFactory::GetCurrentBlitter();
	const std::string previous_name = previous_blitter == nullptr ? std::string{} : std::string{previous_blitter->GetName()};
	REQUIRE(BlitterFactory::SelectBlitter("8bpp-simple") != nullptr);

	/* An empty sprite cache can still look up sprite zero. Restore any prior entry. */
	constexpr SpriteID sprite_id = 0;
	SpriteCache &cache = *AllocateSpriteCache(sprite_id);
	SpriteCache previous_sprite = std::exchange(cache, SpriteCache{
		.ptr = std::move(allocator.data),
		.length = static_cast<uint32_t>(allocator.size),
		.type = SpriteType::Normal,
	});
	DrawPixelInfo *previous_dpi = std::exchange(_cur_dpi, &dpi);

	std::fill_n(sprite->data, sprite_pixels, std::byte{SURFACE_COLOUR});
	DrawSpriteViewport(sprite_id, PAL_NONE, surface.x, surface.y);
	std::fill_n(sprite->data, sprite_pixels, std::byte{METRO_COLOUR});
	DrawSpriteViewport(sprite_id, PAL_NONE, metro.x, metro.y);

	_cur_dpi = previous_dpi;
	cache = std::move(previous_sprite);
	if (!previous_name.empty()) BlitterFactory::SelectBlitter(previous_name);
}

} // namespace

TEST_CASE("Metro projection draws and picks the underground rail plane at two zoom levels", "[metro]")
{
	constexpr int world_x = 10 * TILE_SIZE + 14;
	constexpr int world_y = 14 * TILE_SIZE + 14;
	constexpr int buffer_size = 64;
	constexpr int metro_height = METRO_RAIL_Z * static_cast<int>(ZOOM_BASE);
	const Point surface = RemapCoords(world_x, world_y, 0);
	const Point metro = RemapCoords(world_x, world_y, METRO_RAIL_Z);
	CHECK(metro.x == surface.x);
	CHECK(metro.y > surface.y);

	for (const ZoomLevel zoom : {ZoomLevel::Normal, ZoomLevel::Out2x}) {
		CAPTURE(zoom);
		std::array<uint8_t, buffer_size * buffer_size> frame{};
		const int virtual_size = ScaleByZoom(buffer_size, zoom);
		const int margin = ScaleByZoom(16, zoom);
		DrawPixelInfo dpi{frame.data(), surface.x - margin, surface.y - margin,
			virtual_size, virtual_size, buffer_size, zoom};
		DrawLayerMarkers(dpi, surface, metro);

		CHECK(frame[16 * buffer_size + 16] == SURFACE_COLOUR);
		const auto metro_pixel = std::ranges::find(frame, METRO_COLOUR);
		REQUIRE(metro_pixel != frame.end());
		const int pixel_offset = static_cast<int>(metro_pixel - frame.begin());
		const int pixel_x = pixel_offset % buffer_size;
		const int pixel_y = pixel_offset / buffer_size;
		CHECK(pixel_x == 16);
		CHECK(pixel_y == 16 + UnScaleByZoom(-metro_height, zoom));

		const int virtual_x = dpi.left + ScaleByZoom(pixel_x, zoom);
		const int virtual_y = dpi.top + ScaleByZoom(pixel_y, zoom);
		const Point metro_pick = InverseRemapCoords(virtual_x, virtual_y + metro_height);
		CHECK(metro_pick.x == world_x);
		CHECK(metro_pick.y == world_y);

		const Point surface_pick = InverseRemapCoords(virtual_x, virtual_y);
		CHECK(surface_pick.x / static_cast<int>(TILE_SIZE) != world_x / static_cast<int>(TILE_SIZE));
		CHECK(surface_pick.y / static_cast<int>(TILE_SIZE) != world_y / static_cast<int>(TILE_SIZE));
	}
}

#endif /* !DEDICATED */
