// Defines typed Unreal texture reference operations shared by capture consumers.
#pragma once

#include <MiniMapLib/Services/Map/Native/NativeGpuReadbackBindings.h>
#include <MiniMapLib/Services/Map/Native/NativeTextureReference.h>

namespace MiniMapLib::Services::Map::Native
{
    /** Owns typed Unreal texture reference operations inside the consuming module. */
    class UnrealTextureReferenceAdapter final
    {
    public:
        /** Adjusts a borrowed render target resource to its FRenderTarget base. */
        static void* GetRenderTargetBase(void* renderTargetResource) noexcept;

        /** Constructs an owning FTextureRHIRef in caller-provided aligned storage. */
        static void ConstructTextureReference(void* storage, void* renderTargetResource) noexcept;

        /** Destroys the FTextureRHIRef previously constructed in storage. */
        static void DestroyTextureReference(void* storage) noexcept;

        /** Reports whether the constructed reference owns a live RHI texture. */
        static bool IsTextureReferenceValid(const void* storage) noexcept;

        /** Translates the referenced texture descriptor into neutral capture facts. */
        static bool GetTextureReferenceDescription(const void* storage,
            GpuReadbackTextureDescription& description) noexcept;

        /** Borrows the native RHI texture pointer from the constructed reference. */
        static void* GetTextureReferencePointer(const void* storage) noexcept;

        /** Copies a texture RHI reference into the existing owner wrapper on the render thread. */
        static bool AcquireRenderThreadTexture(void* context, void* renderTargetResource,
            NativeTextureReference& reference) noexcept;

        /** Releases the existing owner wrapper after GPU use and readback retirement. */
        static void ReleaseRenderThreadTexture(void* context,
            NativeTextureReference& reference) noexcept;

    private:
        /** Keeps one FTextureRHIRef paired with destruction in this consuming module. */
        struct OwnedTextureReference;

        /** The static adapter groups operations and has no instances. */
        UnrealTextureReferenceAdapter() = delete;
    };
}
