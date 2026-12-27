// Implements shared typed Unreal GPU texture readback operations.
#include <Unreal/GpuReadback/UnrealGpuReadbackAdapter.h>
#include <Unreal/GpuReadback/ReadbackFenceAccessor.h>
#include <MiniMapLib/Services/Log.h>
#include <Stats/Stats.h>
#include <Templates/Function.h>
#include <cstdlib>
#include <exception>
#include <new>
#include <utility>

#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
#include "RenderingThread.h"
#endif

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

#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
    /** Populates ordinary native UBT callbacks and leaves host availability, initialization and command lifetime. */
    void UnrealGpuReadbackAdapter::PopulateNativeUbtBindings(NativeGpuReadbackBindings& bindings, void* context)
    {
        bindings.Context = context;
        bindings.SubmissionContext = &bindings;
        bindings.GetTextureDescription = &GetNativeTextureDescription;
        bindings.ReadbackStorageSize = ReadbackStorageSize();
        bindings.ReadbackStorageAlignment = ReadbackStorageAlignment();
        bindings.Allocate = &AllocateNativeStorage;
        bindings.Free = &FreeNativeStorage;
        bindings.ConstructReadback = &ConstructNativeObject;
        bindings.DestroyReadback = &DestroyNativeObject;
        bindings.TransitionTexture = &TransitionNativeTexture;
        bindings.CopyReadback = &CopyNativeObject;
        bindings.HasReadbackFence = &HasNativeFence;
        bindings.IsReadbackReady = &IsNativeReady;
        bindings.FlushImmediate = &FlushNativeImmediate;
        bindings.WaitForGpuCopy = &WaitNativeCopy;
        bindings.LockReadback = &LockNativeObject;
        bindings.UnlockReadback = &UnlockNativeObject;
        bindings.SubmitRenderCommand = &SubmitNativeRenderCommand;
    }
#endif

    /** Populates every external callback from one stable host-owned fact structure. */
    void UnrealGpuReadbackAdapter::PopulateExternalBindings(NativeGpuReadbackBindings& bindings,
        ExternalBindingFacts& facts)
    {
        bindings.Context = &facts;
        bindings.SubmissionContext = &facts;
        bindings.IsAvailable = &IsExternalAvailable;
        bindings.InitializeNativeCapture = &InitializeExternalCapture;
        bindings.GetTextureDescription = &GetTextureDescription;
        bindings.ReadbackStorageSize = ReadbackStorageSize();
        bindings.ReadbackStorageAlignment = ReadbackStorageAlignment();
        bindings.Allocate = &AllocateExternal;
        bindings.Free = &FreeExternal;
        bindings.ConstructReadback = &ConstructExternalReadback;
        bindings.DestroyReadback = &DestroyExternalReadback;
        bindings.TransitionTexture = &TransitionExternalTexture;
        bindings.CopyReadback = &CopyExternalReadback;
        bindings.HasReadbackFence = &HasReadbackFence;
        bindings.IsReadbackReady = &IsReadbackReady;
        bindings.FlushImmediate = &FlushExternalImmediate;
        bindings.WaitForGpuCopy = &WaitForGpuCopy;
        bindings.LockReadback = &LockExternalReadback;
        bindings.UnlockReadback = &UnlockExternalReadback;
        bindings.SubmitRenderCommand = &SubmitExternalRenderCommand;
    }

    /** Delegates availability to the qualified host gate with its original context. */
    bool UnrealGpuReadbackAdapter::IsExternalAvailable(void* context)
    {
        auto& facts = *static_cast<ExternalBindingFacts*>(context);
        return facts.IsAvailable && facts.IsAvailable(facts.HostContext);
    }

    /** Delegates capture initialization to its host-specific policy. */
    bool UnrealGpuReadbackAdapter::InitializeExternalCapture(void* context)
    {
        auto& facts = *static_cast<ExternalBindingFacts*>(context);
        return facts.InitializeNativeCapture && facts.InitializeNativeCapture(facts.HostContext);
    }

    /** Invokes the qualified external allocator. */
    void* UnrealGpuReadbackAdapter::AllocateExternal(void* context, std::size_t size,
        std::uint32_t alignment)
    {
        return Allocate(static_cast<ExternalBindingFacts*>(context)->Allocate, size, alignment);
    }

    /** Invokes the qualified external allocator release function. */
    void UnrealGpuReadbackAdapter::FreeExternal(void* context, void* allocation)
    {
        Free(static_cast<ExternalBindingFacts*>(context)->Free, allocation);
    }

    /** Invokes the qualified external readback constructor. */
    void* UnrealGpuReadbackAdapter::ConstructExternalReadback(void* context, void* storage)
    {
        return ConstructReadback(static_cast<ExternalBindingFacts*>(context)->ConstructReadback, storage);
    }

    /** Invokes the qualified external readback destructor. */
    void UnrealGpuReadbackAdapter::DestroyExternalReadback(void* context, void* readback)
    {
        DestroyReadback(static_cast<ExternalBindingFacts*>(context)->DestroyReadback, readback);
    }

    /** Invokes the qualified external transition after preserving the neutral transition contract. */
    void UnrealGpuReadbackAdapter::TransitionExternalTexture(void* context, void* commandList,
        void* texture, GpuReadbackTransition transition)
    {
        TransitionTexture(static_cast<ExternalBindingFacts*>(context)->TransitionTexture,
            commandList, texture, transition);
    }

    /** Invokes the qualified external copy with unchanged coordinates and mip selection. */
    void UnrealGpuReadbackAdapter::CopyExternalReadback(void* context, void* readback,
        void* commandList, void* texture, std::int32_t sourceX, std::int32_t sourceY,
        std::int32_t sourceZ, std::uint32_t mipIndex, std::int32_t width,
        std::int32_t height, std::int32_t depth)
    {
        CopyReadback(static_cast<ExternalBindingFacts*>(context)->CopyReadback, readback,
            commandList, texture, sourceX, sourceY, sourceZ, mipIndex, width, height, depth);
    }

    /** Invokes the qualified external immediate flush. */
    bool UnrealGpuReadbackAdapter::FlushExternalImmediate(void* context, void* commandList,
        std::int32_t flushArgument, std::int32_t submitFlagsArgument)
    {
        return FlushImmediate(static_cast<ExternalBindingFacts*>(context)->FlushImmediate,
            commandList, flushArgument, submitFlagsArgument);
    }

    /** Invokes the qualified external readback lock. */
    void* UnrealGpuReadbackAdapter::LockExternalReadback(void* context, void* readback,
        std::int32_t& pitchPixels, std::int32_t* bufferHeight)
    {
        return LockReadback(static_cast<ExternalBindingFacts*>(context)->LockReadback,
            readback, pitchPixels, bufferHeight);
    }

    /** Invokes the qualified external readback unlock. */
    void UnrealGpuReadbackAdapter::UnlockExternalReadback(void* context, void* readback)
    {
        UnlockReadback(static_cast<ExternalBindingFacts*>(context)->UnlockReadback, readback);
    }

    /** Retains the shared owner while invoking the qualified external command submission function. */
    void UnrealGpuReadbackAdapter::SubmitExternalRenderCommand(void* context, const wchar_t* name,
        std::uint32_t& commandSpec, std::shared_ptr<void> owner, RenderCommand command)
    {
        auto& facts = *static_cast<ExternalBindingFacts*>(context);
        SubmitRenderCommand(facts.SubmitRenderCommand, facts.CommandPipe, name, commandSpec,
            std::move(owner), command);
    }

#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
    /** Reads the native texture description only on the rendering thread. */
    bool UnrealGpuReadbackAdapter::GetNativeTextureDescription(void*, void* texture,
        GpuReadbackTextureDescription& description)
    {
        return IsInRenderingThread() && GetTextureDescription(nullptr, texture, description);
    }

    /** Allocates exact native storage using the existing Satisfactory CRT alignment contract. */
    void* UnrealGpuReadbackAdapter::AllocateNativeStorage(void*, std::size_t size,
        std::uint32_t alignment)
    {
        static_assert(alignof(FRHIGPUTextureReadback) <= alignof(std::max_align_t));
        if (size < sizeof(FRHIGPUTextureReadback) || alignment != alignof(FRHIGPUTextureReadback))
        {
            return nullptr;
        }
        void* allocation = std::malloc(size);
        if (!allocation)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "MiniMap GPU readback storage allocation failed, operation = AllocateGpuReadbackStorage, requestedBytes = %zu, requestedAlignment = %u",
                size, alignment);
        }
        return allocation;
    }

    /** Releases native readback storage through its paired CRT allocator. */
    void UnrealGpuReadbackAdapter::FreeNativeStorage(void*, void* allocation)
    {
        std::free(allocation);
    }

    /** Constructs a typed native readback on the render thread. */
    void* UnrealGpuReadbackAdapter::ConstructNativeObject(void*, void* storage)
    {
        if (!IsInRenderingThread() || !storage)
        {
            return nullptr;
        }
        return new (storage) FRHIGPUTextureReadback(FName{});
    }

    /** Destroys one typed native readback on its owning render thread. */
    void UnrealGpuReadbackAdapter::DestroyNativeObject(void*, void* readback)
    {
        if (readback)
        {
            if (!IsInRenderingThread())
            {
                std::terminate();
            }
            static_cast<FRHIGPUTextureReadback*>(readback)->~FRHIGPUTextureReadback();
        }
    }

    /** Transitions the exact native texture between shader-resource and copy-source access. */
    void UnrealGpuReadbackAdapter::TransitionNativeTexture(void*, void* commandList,
        void* texture, GpuReadbackTransition transition)
    {
        auto* nativeCommandList = static_cast<FRHIComputeCommandList*>(commandList);
        auto* nativeTexture = static_cast<FRHITexture*>(texture);
        if (!IsInRenderingThread() || !nativeCommandList || !nativeTexture)
        {
            std::terminate();
        }
        const bool toCopySource = transition == GpuReadbackTransition::ShaderResourceToCopySource;
        nativeCommandList->Transition(FRHITransitionInfo(nativeTexture,
            toCopySource ? ERHIAccess::SRVMask : ERHIAccess::CopySrc,
            toCopySource ? ERHIAccess::CopySrc : ERHIAccess::SRVMask));
    }

    /** Enqueues the supplied typed copy region without changing mip or slice selection. */
    void UnrealGpuReadbackAdapter::CopyNativeObject(void*, void* readback, void* commandList,
        void* texture, std::int32_t sourceX, std::int32_t sourceY, std::int32_t sourceZ,
        std::uint32_t mipIndex, std::int32_t width, std::int32_t height, std::int32_t depth)
    {
        auto* nativeReadback = static_cast<FRHIGPUTextureReadback*>(readback);
        auto* nativeCommandList = static_cast<FRHICommandList*>(commandList);
        auto* nativeTexture = static_cast<FRHITexture*>(texture);
        if (!IsInRenderingThread() || !nativeReadback || !nativeCommandList || !nativeTexture)
        {
            std::terminate();
        }
        nativeReadback->EnqueueCopy(*nativeCommandList, nativeTexture,
            FIntVector(sourceX, sourceY, sourceZ), mipIndex, FIntVector(width, height, depth));
    }

    /** Observes the native readback base fence through the central accessor. */
    bool UnrealGpuReadbackAdapter::HasNativeFence(void*, void* readback)
    {
        return IsInRenderingThread() && HasReadbackFence(nullptr, readback);
    }

    /** Uses Unreal's native nonblocking readiness predicate on the render thread. */
    bool UnrealGpuReadbackAdapter::IsNativeReady(void*, void* readback)
    {
        return IsInRenderingThread() && IsReadbackReady(nullptr, readback);
    }

    /** Waits for the last copy GPU mask and observes native readiness. */
    bool UnrealGpuReadbackAdapter::WaitNativeCopy(void*, void* commandList, void* readback)
    {
        return IsInRenderingThread() && WaitForGpuCopy(nullptr, commandList, readback);
    }

    /** Flushes only the RHI thread using the established native arguments. */
    bool UnrealGpuReadbackAdapter::FlushNativeImmediate(void*, void* commandList,
        std::int32_t flushArgument, std::int32_t submitFlagsArgument)
    {
        auto* nativeCommandList = static_cast<FRHICommandListImmediate*>(commandList);
        if (!IsInRenderingThread() || !nativeCommandList ||
            flushArgument != static_cast<std::int32_t>(EImmediateFlushType::FlushRHIThread) ||
            submitFlagsArgument != static_cast<std::int32_t>(ERHISubmitFlags::None))
        {
            return false;
        }
        nativeCommandList->ImmediateFlush(EImmediateFlushType::FlushRHIThread, ERHISubmitFlags::None);
        return true;
    }

    /** Maps the native staging texture and returns its pitch and optional buffer height. */
    void* UnrealGpuReadbackAdapter::LockNativeObject(void*, void* readback,
        std::int32_t& pitchPixels, std::int32_t* bufferHeight)
    {
        if (!IsInRenderingThread() || !readback)
        {
            return nullptr;
        }
        return static_cast<FRHIGPUTextureReadback*>(readback)->Lock(pitchPixels, bufferHeight);
    }

    /** Unlocks the staging buffer after shared CPU extraction. */
    void UnrealGpuReadbackAdapter::UnlockNativeObject(void*, void* readback)
    {
        if (!IsInRenderingThread() || !readback)
        {
            std::terminate();
        }
        static_cast<FRHIGPUTextureReadback*>(readback)->Unlock();
    }

    /** Retains the stable binding context and submitted readback owner until the native command completes. */
    void UnrealGpuReadbackAdapter::SubmitNativeRenderCommand(void* context, const wchar_t* name,
        std::uint32_t& commandSpec, std::shared_ptr<void> owner, RenderCommand command)
    {
        auto& bindings = *static_cast<NativeGpuReadbackBindings*>(context);
        auto bindingOwner = bindings.SubmissionContextOwner.lock();
        if (!bindingOwner || !owner || !command)
        {
            std::terminate();
        }

        static_cast<void>(name);
        static_cast<void>(commandSpec);
        ENQUEUE_RENDER_COMMAND(MiniMapLibNativeGpuReadback)(
            [bindingOwner = std::move(bindingOwner), owner = std::move(owner), command]
            (FRHICommandListImmediate& commandList)
            {
                static_cast<void>(bindingOwner);
                command(owner, &commandList);
            });
    }
#endif
}
