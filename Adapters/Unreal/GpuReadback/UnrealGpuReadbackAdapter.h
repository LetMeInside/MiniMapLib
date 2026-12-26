// Declares typed Unreal GPU readback operations used by native capture consumers.
#pragma once

#include <Unreal/Compatibility/UnrealAdapterIntegration.h>
#if defined(MINIMAPLIB_UNREAL_ADAPTER_EXTERNAL)
#include <Unreal/Compatibility/ReadbackUEConfiguration.h>
#include <Generated/Unreal/RHIGPUReadbackCompat.h>
#else
#include <RHIGPUReadback.h>
#endif
#include <MiniMapLib/Services/Map/Native/NativeGpuReadbackBindings.h>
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

        /** Holds qualified external GPU functions and host initialization callbacks for one binding lifetime. */
        struct ExternalBindingFacts final
        {
            void* HostContext = nullptr;
            NativeGpuReadbackBindings::AvailabilityQuery IsAvailable = nullptr;
            NativeGpuReadbackBindings::InitializeFunction InitializeNativeCapture = nullptr;
            AllocateFunction Allocate = nullptr;
            FreeFunction Free = nullptr;
            ConstructFunction ConstructReadback = nullptr;
            DestroyFunction DestroyReadback = nullptr;
            TransitionFunction TransitionTexture = nullptr;
            CopyFunction CopyReadback = nullptr;
            FlushFunction FlushImmediate = nullptr;
            LockFunction LockReadback = nullptr;
            UnlockFunction UnlockReadback = nullptr;
            SubmitFunction SubmitRenderCommand = nullptr;
            void* CommandPipe = nullptr;
        };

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

#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
        /** Populates ordinary native UBT readback operations while retaining host-owned context and submit policy. */
        static void PopulateNativeUbtBindings(NativeGpuReadbackBindings& bindings, void* context);
#endif

        /** Populates reusable external operations from qualified addresses and host-specific initialization facts. */
        static void PopulateExternalBindings(NativeGpuReadbackBindings& bindings,
            ExternalBindingFacts& facts);

        /** Returns the host availability gate carried by an external fact context. */
        static bool IsExternalAvailable(void* context);

        /** Invokes host initialization through the external fact context. */
        static bool InitializeExternalCapture(void* context);

        /** Forwards an external allocator address using the paired native signature. */
        static void* AllocateExternal(void* context, std::size_t size, std::uint32_t alignment);

        /** Forwards the paired external allocator release address. */
        static void FreeExternal(void* context, void* allocation);

        /** Constructs a readback through its qualified external address. */
        static void* ConstructExternalReadback(void* context, void* storage);

        /** Destroys a readback through its qualified external address. */
        static void DestroyExternalReadback(void* context, void* readback);

        /** Converts the neutral transition through the qualified external transition address. */
        static void TransitionExternalTexture(void* context, void* commandList,
            void* texture, GpuReadbackTransition transition);

        /** Submits the existing neutral copy region through the qualified external copy address. */
        static void CopyExternalReadback(void* context, void* readback, void* commandList,
            void* texture, std::int32_t sourceX, std::int32_t sourceY, std::int32_t sourceZ,
            std::uint32_t mipIndex, std::int32_t width, std::int32_t height, std::int32_t depth);

        /** Flushes with the consumer's qualified native function. */
        static bool FlushExternalImmediate(void* context, void* commandList,
            std::int32_t flushArgument, std::int32_t submitFlagsArgument);

        /** Locks through the qualified external readback address. */
        static void* LockExternalReadback(void* context, void* readback,
            std::int32_t& pitchPixels, std::int32_t* bufferHeight);

        /** Unlocks through the qualified external readback address. */
        static void UnlockExternalReadback(void* context, void* readback);

        /** Submits an owner-retaining callable through the qualified command pipe and function. */
        static void SubmitExternalRenderCommand(void* context, const wchar_t* name,
            std::uint32_t& commandSpec, std::shared_ptr<void> owner, RenderCommand command);

    private:
#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
        /** Populates the native UBT texture descriptor callback. */
        static bool GetNativeTextureDescription(void* context, void* texture,
            GpuReadbackTextureDescription& description);

        /** Allocates native readback storage with its exact size and alignment contract. */
        static void* AllocateNativeStorage(void* context, std::size_t size, std::uint32_t alignment);

        /** Releases native readback storage through its paired CRT allocator. */
        static void FreeNativeStorage(void* context, void* allocation);

        /** Constructs the native typed texture readback in caller-owned storage. */
        static void* ConstructNativeObject(void* context, void* storage);

        /** Destroys one native typed texture readback on its render thread. */
        static void DestroyNativeObject(void* context, void* readback);

        /** Submits the canonical copy-source and shader-resource transition. */
        static void TransitionNativeTexture(void* context, void* commandList,
            void* texture, GpuReadbackTransition transition);

        /** Submits a typed GPU texture copy with the supplied neutral coordinates. */
        static void CopyNativeObject(void* context, void* readback, void* commandList,
            void* texture, std::int32_t sourceX, std::int32_t sourceY, std::int32_t sourceZ,
            std::uint32_t mipIndex, std::int32_t width, std::int32_t height, std::int32_t depth);

        /** Observes the native readback fence through the central accessor. */
        static bool HasNativeFence(void* context, void* readback);

        /** Checks the typed native readback readiness predicate. */
        static bool IsNativeReady(void* context, void* readback);

        /** Waits for the last native copy GPU mask and observes readiness. */
        static bool WaitNativeCopy(void* context, void* commandList, void* readback);

        /** Flushes the RHI thread with the existing qualified native arguments. */
        static bool FlushNativeImmediate(void* context, void* commandList,
            std::int32_t flushArgument, std::int32_t submitFlagsArgument);

        /** Maps the native readback staging buffer. */
        static void* LockNativeObject(void* context, void* readback,
            std::int32_t& pitchPixels, std::int32_t* bufferHeight);

        /** Unmaps the native readback staging buffer. */
        static void UnlockNativeObject(void* context, void* readback);

        /** Enqueues a native UBT render command retaining both submitted owners through execution. */
        static void SubmitNativeRenderCommand(void* context, const wchar_t* name,
            std::uint32_t& commandSpec, std::shared_ptr<void> owner, RenderCommand command);
#endif

        /** Groups static readback operations and has no instances. */
        UnrealGpuReadbackAdapter() = delete;
    };
}
