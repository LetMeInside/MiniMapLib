// Defines the narrow host binding contract for Building sprite GPU readback.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace MiniMapLib::Services::Map::Buildings::Capture
{
	/** Supplies host-resolved native calls while the library owns readback sequencing and lifetime. */
	struct BuildingSpriteReadbackBindings final
	{
		using AvailabilityQuery = bool (*)(void* context);
		using InitializeGpuCountFunction = bool (*)(void* context);
		using AllocateFunction = void* (*)(void* context, std::size_t size, std::uint32_t alignment);
		using FreeFunction = void (*)(void* context, void* allocation);
		using ConstructFunction = void* (*)(void* context, void* storage);
		using DestroyFunction = void (*)(void* context, void* readback);
		using CopyFunction = void (*)(void* context, void* readback, void* commandList, void* texture,
			std::int32_t sourceX, std::int32_t sourceY, std::int32_t sourceZ, std::uint32_t mipIndex,
			std::int32_t width, std::int32_t height, std::int32_t depth);
		using LockFunction = void* (*)(void* context, void* readback, std::int32_t& pitchPixels,
			std::int32_t* bufferHeight);
		using UnlockFunction = void (*)(void* context, void* readback);
		using TransitionFunction = void (*)(void* context, void* commandList,
			const void* transitionInfo, std::int32_t transitionCount);
		using FlushFunction = void (*)(void* context, void* commandList,
			std::int32_t flushArgument, std::int32_t submitFlagsArgument);
		using RenderCommand = void (*)(const std::shared_ptr<void>& owner, void* commandList);
		using SubmitFunction = void (*)(void* context, const wchar_t* name,
			std::uint32_t& commandSpec, std::shared_ptr<void> owner, RenderCommand command);

		void* Context = nullptr;
		AvailabilityQuery IsAvailable = nullptr;
		InitializeGpuCountFunction InitializeGpuCount = nullptr;
		AllocateFunction Allocate = nullptr;
		FreeFunction Free = nullptr;
		ConstructFunction ConstructReadback = nullptr;
		DestroyFunction DestroyReadback = nullptr;
		CopyFunction CopyReadback = nullptr;
		LockFunction LockReadback = nullptr;
		UnlockFunction UnlockReadback = nullptr;
		TransitionFunction TransitionResources = nullptr;
		FlushFunction FlushImmediate = nullptr;
		SubmitFunction SubmitRenderCommand = nullptr;

		/** Reports that the host published every operation this readback path requires. */
		bool IsComplete() const noexcept
		{
			return IsAvailable && IsAvailable(Context) && InitializeGpuCount && Allocate && Free &&
				ConstructReadback && DestroyReadback && CopyReadback && LockReadback && UnlockReadback &&
				TransitionResources && FlushImmediate && SubmitRenderCommand;
		}
	};
}
