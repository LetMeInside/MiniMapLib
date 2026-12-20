// Declares typed Unreal GPU readback operations used by native capture consumers.
#pragma once

#include <MiniMapLib/Services/Map/Native/NativeGpuReadbackBindings.h>
#include <Generated/Unreal/RHIGPUReadbackCompat.h>
#include <Math/IntVector.h>
#include <RHICommandList.h>
#include <RHIResources.h>
#include <RHITransition.h>
#include <Stats/Stats.h>
#include <Templates/Function.h>
#include <UObject/NameTypes.h>

#include <cstddef>
#include <cstdint>
#include <memory>

namespace MiniMapLib::Services::Map::Native
{
    /** Owns typed GPU readback operations while consumers supply admitted native addresses. */
    class UnrealGpuReadbackAdapter final
    {
    public:
        using AllocateFunction = void* (*)(std::size_t, std::uint32_t);
        using FreeFunction = void (*)(void*);
        using ConstructFunction = FRHIGPUTextureReadback* (*)(FRHIGPUTextureReadback*, FName);
        using DestroyFunction = void (*)(FRHIGPUTextureReadback*);
        using TransitionFunction = void (*)(FRHIComputeCommandList*,
            TArrayView<const FRHITransitionInfo, std::int32_t>, ERHITransitionCreateFlags);
        using CopyFunction = void (*)(FRHIGPUTextureReadback*, FRHICommandList&, FRHITexture*,
            const UE::Math::TIntVector3<std::int32_t>&, std::uint32_t,
            const UE::Math::TIntVector3<std::int32_t>&);
        using FlushFunction = void (__cdecl*)(FRHICommandListImmediate*, std::int32_t, std::int32_t);
        using LockFunction = void* (*)(FRHIGPUTextureReadback*, std::int32_t&, std::int32_t*);
        using UnlockFunction = void (*)(FRHIGPUTextureReadback*);
        using RenderCommand = NativeGpuReadbackBindings::RenderCommand;
        using SubmitFunction = void (*)(void*, const wchar_t*, std::uint32_t&, TStatId,
            TUniqueFunction<void(FRHICommandListImmediate&)>&&);

        /** Reports the size required for one native readback object. */
        static std::size_t ReadbackStorageSize();

        /** Reports the alignment required for one native readback object. */
        static std::uint32_t ReadbackStorageAlignment();

        /** Reads the native texture descriptor into the existing neutral description. */
        static bool GetTextureDescription(void* context, void* texture,
            GpuReadbackTextureDescription& description);

        /** Allocates exact readback storage with the admitted engine allocator. */
        static void* Allocate(AllocateFunction allocate, std::size_t size, std::uint32_t alignment);

        /** Frees readback storage with its paired admitted engine allocator. */
        static void Free(FreeFunction free, void* allocation);

        /** Constructs the admitted native readback object with the existing empty name. */
        static void* ConstructReadback(ConstructFunction construct, void* storage);

        /** Destroys the admitted native readback object. */
        static void DestroyReadback(DestroyFunction destroy, void* readback);

        /** Creates and submits the existing typed RHI transition. */
        static void TransitionTexture(TransitionFunction transitionFunction, void* commandList,
            void* texture, GpuReadbackTransition transition);

        /** Converts neutral coordinates and submits the admitted native copy call. */
        static void CopyReadback(CopyFunction copy, void* readback, void* commandList,
            void* texture, std::int32_t sourceX, std::int32_t sourceY, std::int32_t sourceZ,
            std::uint32_t mipIndex, std::int32_t width, std::int32_t height, std::int32_t depth);

        /** Observes the existing readback base fence through the central accessor. */
        static bool HasReadbackFence(void* context, void* readback);

        /** Uses Unreal's existing nonblocking readback readiness predicate. */
        static bool IsReadbackReady(void* context, void* readback);

        /** Flushes the immediate RHI command list using the existing native arguments. */
        static bool FlushImmediate(FlushFunction flush, void* commandList,
            std::int32_t flushArgument, std::int32_t submitFlagsArgument);

        /** Waits for the existing copy fence over its last-copy GPU mask. */
        static bool WaitForGpuCopy(void* context, void* commandList, void* readback);

        /** Maps the native staging buffer and returns its pitch and buffer height. */
        static void* LockReadback(LockFunction lock, void* readback,
            std::int32_t& pitchPixels, std::int32_t* bufferHeight);

        /** Unmaps staging pixels after shared CPU extraction. */
        static void UnlockReadback(UnlockFunction unlock, void* readback);

        /** Builds the existing owner-retaining callable and submits it through the admitted function. */
        static void SubmitRenderCommand(SubmitFunction submit, void* commandPipe,
            const wchar_t* name, std::uint32_t& commandSpec, std::shared_ptr<void> owner,
            RenderCommand command);

    private:
        /** Groups static readback operations and has no instances. */
        UnrealGpuReadbackAdapter() = delete;
    };
}
