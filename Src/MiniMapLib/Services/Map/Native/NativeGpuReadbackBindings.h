// Defines engine-independent operations for an asynchronous GPU texture readback.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace MiniMapLib::Services::Map::Native
{
    /** Describes the texture facts needed by shared Terrain and Building capture validation. */
    struct GpuReadbackTextureDescription final
    {
        enum class Format : std::uint8_t
        {
            Other,
            Rgba16Float,
            R32Float,
        };

        Format PixelFormat = Format::Other;
        std::int32_t Width = 0;
        std::int32_t Height = 0;
        std::uint32_t SampleCount = 0;
    };

    /** Names the shared copy-source transitions while leaving native transition objects in the host. */
    enum class GpuReadbackTransition : std::uint8_t
    {
        ShaderResourceToCopySource,
        CopySourceToShaderResource,
    };

    /** Supplies opaque Unreal operations while MiniMapLib retains readback sequencing and ownership. */
    struct NativeGpuReadbackBindings final
    {
        using AvailabilityQuery = bool (*)(void* context);
        using InitializeFunction = bool (*)(void* context);
        using TextureDescriptionQuery = bool (*)(void* context, void* texture,
            GpuReadbackTextureDescription& description);
        using AllocateFunction = void* (*)(void* context, std::size_t size, std::uint32_t alignment);
        using FreeFunction = void (*)(void* context, void* allocation);
        using ConstructFunction = void* (*)(void* context, void* storage);
        using DestroyFunction = void (*)(void* context, void* readback);
        using TransitionFunction = void (*)(void* context, void* commandList, void* texture,
            GpuReadbackTransition transition);
        using CopyFunction = void (*)(void* context, void* readback, void* commandList, void* texture,
            std::int32_t sourceX, std::int32_t sourceY, std::int32_t sourceZ,
            std::uint32_t mipIndex, std::int32_t width, std::int32_t height, std::int32_t depth);
        using FenceQuery = bool (*)(void* context, void* readback);
        using ReadyQuery = bool (*)(void* context, void* readback);
        using FlushFunction = bool (*)(void* context, void* commandList,
            std::int32_t flushArgument, std::int32_t submitFlagsArgument);
        using WaitFunction = bool (*)(void* context, void* commandList, void* readback);
        using LockFunction = void* (*)(void* context, void* readback, std::int32_t& pitchPixels,
            std::int32_t* bufferHeight);
        using UnlockFunction = void (*)(void* context, void* readback);
        using RenderCommand = void (*)(const std::shared_ptr<void>& owner, void* commandList);
        using SubmitFunction = void (*)(void* context, const wchar_t* name,
            std::uint32_t& commandSpec, std::shared_ptr<void> owner, RenderCommand command);

        void* Context = nullptr;
        void* SubmissionContext = nullptr;
        std::weak_ptr<void> SubmissionContextOwner;
        AvailabilityQuery IsAvailable = nullptr;
        InitializeFunction InitializeNativeCapture = nullptr;
        TextureDescriptionQuery GetTextureDescription = nullptr;
        std::size_t ReadbackStorageSize = 0;
        std::uint32_t ReadbackStorageAlignment = 0;
        AllocateFunction Allocate = nullptr;
        FreeFunction Free = nullptr;
        ConstructFunction ConstructReadback = nullptr;
        DestroyFunction DestroyReadback = nullptr;
        TransitionFunction TransitionTexture = nullptr;
        CopyFunction CopyReadback = nullptr;
        FenceQuery HasReadbackFence = nullptr;
        ReadyQuery IsReadbackReady = nullptr;
        FlushFunction FlushImmediate = nullptr;
        WaitFunction WaitForGpuCopy = nullptr;
        LockFunction LockReadback = nullptr;
        UnlockFunction UnlockReadback = nullptr;
        SubmitFunction SubmitRenderCommand = nullptr;

        /** Checks the exact primitive operations used by both shared capture state machines. */
        bool IsComplete() const noexcept
        {
            return IsAvailable && IsAvailable(Context) && InitializeNativeCapture && GetTextureDescription &&
                ReadbackStorageSize != 0 && ReadbackStorageAlignment != 0 && Allocate && Free &&
                ConstructReadback && DestroyReadback && TransitionTexture && CopyReadback &&
                HasReadbackFence && IsReadbackReady && FlushImmediate && WaitForGpuCopy &&
                LockReadback && UnlockReadback && SubmitRenderCommand;
        }
    };
}
