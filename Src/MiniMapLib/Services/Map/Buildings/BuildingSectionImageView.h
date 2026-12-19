// Defines the borrowed immutable pixel view for one completed Building Section image.
#pragma once

#include <cstdint>
#include <span>

namespace MiniMapLib::Services::Map::Buildings
{
	/** Describes stored straight-alpha sRGB RGBA8 pixels without extending their lifetime.
	 * The owning Section may invalidate the span when its image changes or the Section is
	 * destroyed. Consumers must read synchronously under the service's serialized access rule.
	 */
	struct BuildingSectionImageView
	{
		/** Actual completed image width in pixels; zero when no image is available. */
		std::uint32_t PixelWidth = 0;

		/** Actual completed image height in pixels; zero when no image is available. */
		std::uint32_t PixelHeight = 0;

		/** Borrowed packed row-major RGBA8 bytes; empty when no image is available. */
		std::span<const std::uint8_t> Rgba8Bytes;
	};
}
