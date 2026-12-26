// Defines typed Unreal texture reference operations shared by capture consumers.
#pragma once

#include <Unreal/Compatibility/UnrealAdapterIntegration.h>
#include <MiniMapLib/Services/Map/Native/NativeTextureReference.h>

namespace MiniMapLib::Services::Map::Native
{
    /** Owns typed Unreal texture reference operations inside the consuming module. */
    class UnrealTextureReferenceAdapter final
    {
    public:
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
