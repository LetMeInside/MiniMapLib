// Acquires a genuine Unreal RHI texture reference from a host-provided render-target resource.
#pragma once

#if defined(MODLOADER_CLIENT_BUILD)
#include <RHIResources.h>

namespace Services::Map::Native
{
    /** Converts a borrowed render-target resource into an independently owned RHI reference. */
    class RHITextureAcquisition final
    {
    public:
        /** Copies the resource's RHI reference without retaining the SDK render-target type. */
        static bool Acquire(void* renderTargetResource, FTextureRHIRef& ownedTexture);

    private:
        /** The helper groups one Unreal RHI operation and has no instances. */
        RHITextureAcquisition() = delete;
    };
}
#endif
