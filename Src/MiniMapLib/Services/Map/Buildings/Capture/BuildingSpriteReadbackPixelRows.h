// Packs validated pitched RGBA16F staging rows into the fixed Building sprite buffer.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace MiniMapLib::Services::Map::Buildings::Capture
{
	/** Owns the pure CPU row-copy operation shared by production readback and standalone tests. */
	class BuildingSpriteReadbackPixelRows final
	{
	public:
		/** Copies 256 RGBA16F pixels per row after validating native pitch and buffer height. */
		static bool CopyPackedRows(std::vector<std::uint16_t>& output, const std::uint8_t* mapped,
			std::int32_t rowPitchPixels, std::int32_t bufferHeight)
		{
			if (rowPitchPixels < 256 || bufferHeight < 256 || rowPitchPixels > 16384 || bufferHeight > 16384)
			{
				return false;
			}
			try
			{
				output.resize(256u * 256u * 4u);
			}
			catch (...)
			{
				return false;
			}
			for (std::size_t row = 0; row < 256; ++row)
			{
				std::memcpy(output.data() + row * 256u * 4u,
					mapped + row * std::size_t(rowPitchPixels) * 8u, 256u * 8u);
			}
			return true;
		}

	private:
		/** This stateless helper has no instances. */
		BuildingSpriteReadbackPixelRows() = delete;
	};
}
