// Acquires a genuine Unreal RHI texture reference from a host-provided render-target resource.
#pragma once

#include <MiniMapLib/Services/Map/Native/NativeTextureReference.h>

namespace MiniMapLib::Services::Map::Native
{
    /** Converts a borrowed render-target resource into an independently owned RHI reference. */
    class RHITextureAcquisition final
    {
    public:
        /** Acquires an opaque consumer-owned reference while the target resource remains rooted. */
        static bool Acquire(void* renderTargetResource, const NativeTextureAccess& access,
            NativeTextureReference& reference) noexcept;

        /** Releases the opaque reference after GPU use and native readback retirement complete. */
        static void Release(const NativeTextureAccess& access,
            NativeTextureReference& reference) noexcept;

    private:
        /** The helper groups one Unreal RHI operation and has no instances. */
        RHITextureAcquisition() = delete;
    };
}
