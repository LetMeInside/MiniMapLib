// Acquires a genuine Unreal RHI texture reference from a host-provided render-target resource.
#pragma once

#include <RHIResources.h>

namespace MiniMapLib::Services::Map::Native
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
