// Implements shared typed Unreal GPU texture readback operations.
#include <MiniMapLib/Services/Map/Native/ReadbackUEConfiguration.h>

#define WITH_MGPU 1
#define WITH_RHI_BREADCRUMBS 0

#include <MiniMapLib/Services/Map/Native/UnrealGpuReadbackAdapter.h>
#include <MiniMapLib/Services/Map/Native/ReadbackFenceAccessor.h>
#include <Stats/Stats.h>
#include <Templates/Function.h>
#include <utility>

namespace MiniMapLib::Services::Map::Native
{
    /** Returns the native readback object size compiled with the target Unreal headers. */
    std::size_t UnrealGpuReadbackAdapter::ReadbackStorageSize()
    {
        return sizeof(FRHIGPUTextureReadback);
    }

    /** Returns the native readback object alignment compiled with the target Unreal headers. */
    std::uint32_t UnrealGpuReadbackAdapter::ReadbackStorageAlignment()
    {
        return alignof(FRHIGPUTextureReadback);
    }

    /** Extracts format, extent and sample count without exposing an Unreal descriptor. */
    bool UnrealGpuReadbackAdapter::GetTextureDescription(void*, void* texture,
        GpuReadbackTextureDescription& description)
    {
        if (texture == nullptr)
        {
            return false;
        }

        const FRHITextureDesc& nativeDescription = static_cast<FRHITexture*>(texture)->GetDesc();
        if (nativeDescription.Format == PF_FloatRGBA)
        {
            description.PixelFormat = GpuReadbackTextureDescription::Format::Rgba16Float;
        }
        else if (nativeDescription.Format == PF_R32_FLOAT)
        {
            description.PixelFormat = GpuReadbackTextureDescription::Format::R32Float;
        }
        else
        {
            description.PixelFormat = GpuReadbackTextureDescription::Format::Other;
        }

        description.Width = nativeDescription.Extent.X;
        description.Height = nativeDescription.Extent.Y;
        description.SampleCount = nativeDescription.NumSamples;
        return true;
    }

    /** Allocates the exact native storage size and alignment through the admitted allocator. */
    void* UnrealGpuReadbackAdapter::Allocate(AllocateFunction allocate,
        std::size_t size, std::uint32_t alignment)
    {
        return allocate(size, alignment);
    }

    /** Frees readback storage through its paired admitted engine allocator. */
    void UnrealGpuReadbackAdapter::Free(FreeFunction free, void* allocation)
    {
        free(allocation);
    }

    /** Constructs the native object at supplied storage with the existing empty name. */
    void* UnrealGpuReadbackAdapter::ConstructReadback(ConstructFunction construct, void* storage)
    {
        return construct(static_cast<FRHIGPUTextureReadback*>(storage), FName{});
    }

    /** Invokes the admitted native destructor for one constructed readback object. */
    void UnrealGpuReadbackAdapter::DestroyReadback(DestroyFunction destroy, void* readback)
    {
        destroy(static_cast<FRHIGPUTextureReadback*>(readback));
    }

    /** Executes one existing copy-source transition through the admitted native operation. */
    void UnrealGpuReadbackAdapter::TransitionTexture(TransitionFunction transitionFunction,
        void* commandList, void* texture, GpuReadbackTransition transition)
    {
        const ERHIAccess beforeAccess = transition == GpuReadbackTransition::ShaderResourceToCopySource ?
            ERHIAccess::SRVMask : ERHIAccess::CopySrc;
        const ERHIAccess afterAccess = transition == GpuReadbackTransition::ShaderResourceToCopySource ?
            ERHIAccess::CopySrc : ERHIAccess::SRVMask;
        const FRHITransitionInfo info(static_cast<FRHITexture*>(texture), beforeAccess, afterAccess);
        auto* immediateCommandList = static_cast<FRHICommandListImmediate*>(commandList);
        auto* computeCommandList = static_cast<FRHIComputeCommandList*>(immediateCommandList);
        transitionFunction(computeCommandList,
            MakeArrayView(&info, 1), ERHITransitionCreateFlags::None);
    }

    /** Marshals the existing neutral region into the exact admitted readback copy signature. */
    void UnrealGpuReadbackAdapter::CopyReadback(CopyFunction copy, void* readback,
        void* commandList, void* texture, std::int32_t sourceX, std::int32_t sourceY,
        std::int32_t sourceZ, std::uint32_t mipIndex, std::int32_t width,
        std::int32_t height, std::int32_t depth)
    {
        auto* immediateCommandList = static_cast<FRHICommandListImmediate*>(commandList);
        auto* rhiCommandList = static_cast<FRHICommandList*>(immediateCommandList);
        copy(static_cast<FRHIGPUTextureReadback*>(readback), *rhiCommandList,
            static_cast<FRHITexture*>(texture),
            UE::Math::TIntVector3<std::int32_t>(sourceX, sourceY, sourceZ), mipIndex,
            UE::Math::TIntVector3<std::int32_t>(width, height, depth));
    }

    /** Tests the native readback base fence through the existing centralized accessor. */
    bool UnrealGpuReadbackAdapter::HasReadbackFence(void*, void* readback)
    {
        if (readback == nullptr)
        {
            return false;
        }

        auto& memory = *static_cast<FRHIGPUMemoryReadback*>(
            static_cast<FRHIGPUTextureReadback*>(readback));
        return ReadbackFenceAccessor::GetFenceReference(memory).GetReference() != nullptr;
    }

    /** Calls Unreal's existing nonblocking readiness implementation. */
    bool UnrealGpuReadbackAdapter::IsReadbackReady(void*, void* readback)
    {
        return readback != nullptr && static_cast<FRHIGPUTextureReadback*>(readback)->IsReady();
    }

    /** Performs the existing immediate flush with the binding-provided native constants. */
    bool UnrealGpuReadbackAdapter::FlushImmediate(FlushFunction flush, void* commandList,
        std::int32_t flushArgument, std::int32_t submitFlagsArgument)
    {
        flush(static_cast<FRHICommandListImmediate*>(commandList), flushArgument, submitFlagsArgument);
        return true;
    }

    /** Waits for the existing copy fence over its last-copy GPU mask, then checks readiness. */
    bool UnrealGpuReadbackAdapter::WaitForGpuCopy(void*, void* commandList, void* readback)
    {
        if (readback == nullptr)
        {
            return false;
        }

        auto* nativeReadback = static_cast<FRHIGPUTextureReadback*>(readback);
        auto* immediateCommandList = static_cast<FRHICommandListImmediate*>(commandList);
        nativeReadback->Wait(*immediateCommandList, nativeReadback->GetLastCopyGPUMask());
        return nativeReadback->IsReady();
    }

    /** Maps the native staging buffer and returns its native pitch and buffer height. */
    void* UnrealGpuReadbackAdapter::LockReadback(LockFunction lock, void* readback,
        std::int32_t& pitchPixels, std::int32_t* bufferHeight)
    {
        return lock(static_cast<FRHIGPUTextureReadback*>(readback), pitchPixels, bufferHeight);
    }

    /** Unlocks the staging buffer after shared CPU extraction. */
    void UnrealGpuReadbackAdapter::UnlockReadback(UnlockFunction unlock, void* readback)
    {
        unlock(static_cast<FRHIGPUTextureReadback*>(readback));
    }

    /** Moves owner retention into the native callable until callable destruction. */
    void UnrealGpuReadbackAdapter::SubmitRenderCommand(SubmitFunction submit, void* commandPipe,
        const wchar_t* name, std::uint32_t& commandSpec, std::shared_ptr<void> owner,
        RenderCommand command)
    {
        submit(commandPipe, name, commandSpec, TStatId{},
            TUniqueFunction<void(FRHICommandListImmediate&)>(
                [owner = std::move(owner), command](FRHICommandListImmediate& commandList)
                {
                    command(owner, &commandList);
                }));
    }
}
