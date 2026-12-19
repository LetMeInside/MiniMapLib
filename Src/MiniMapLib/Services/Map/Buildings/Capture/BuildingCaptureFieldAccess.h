// Provides byte-offset access to metadata validated and published by the host.
#pragma once

#include <cstddef>
#include <cstdint>

namespace MiniMapLib::Services::Map::Buildings::Capture
{
	/** Reads or updates fields using host-validated offsets without describing Unreal object layouts. */
	class BuildingCaptureFieldAccess final
	{
	public:
		/** Returns a field address for a non-null object and nonnegative metadata offset. */
		template<class T>
		static T* Field(void* object, std::int32_t offset) noexcept
		{
			return offset < 0 || object == nullptr
				? nullptr
				: reinterpret_cast<T*>(static_cast<std::uint8_t*>(object) + offset);
		}

		/** Returns a const field address while preserving object constness. */
		template<class T>
		static const T* Field(const void* object, std::int32_t offset) noexcept
		{
			return offset < 0 || object == nullptr
				? nullptr
				: reinterpret_cast<const T*>(static_cast<const std::uint8_t*>(object) + offset);
		}

		/** Updates one validated packed bit while preserving all neighboring bits. */
		static bool SetBit(void* object, std::int32_t offset, std::uint8_t mask, bool value) noexcept
		{
			if (offset < 0 || object == nullptr || mask == 0)
			{
				return false;
			}

			std::uint8_t& byte = static_cast<std::uint8_t*>(object)[offset];
			byte = value
				? static_cast<std::uint8_t>(byte | mask)
				: static_cast<std::uint8_t>(byte & ~mask);
			return true;
		}
	};
}
