// Defines Building's target handoff and common opaque GPU readback contract.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <MiniMapLib/Services/Map/Native/NativeGpuReadbackBindings.h>
#include <MiniMapLib/Services/Map/Native/NativeTextureReference.h>

namespace MiniMapLib::Services::Map::Buildings::Capture
{
	/** Supplies host-resolved native calls while the library owns readback sequencing and lifetime. */
	struct BuildingSpriteReadbackBindings final
	{
		using AvailabilityQuery = bool (*)(void* context);

		void* Context = nullptr;
		AvailabilityQuery IsAvailable = nullptr;
		MiniMapLib::Services::Map::Native::NativeTextureAccess Texture{};
		MiniMapLib::Services::Map::Native::NativeGpuReadbackBindings Readback{};

		/** Reports that the host published every operation this readback path requires. */
		bool IsComplete() const noexcept
		{
			return IsAvailable && IsAvailable(Context) && Texture.IsComplete() && Readback.IsComplete();
		}
	};
}
