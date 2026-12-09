// Acquires the independently owned RHI reference from a borrowed Unreal render-target resource.
#if defined(MODLOADER_CLIENT_BUILD)
#include <MiniMapLib/Services/Map/Native/ReadbackUEConfiguration.h>
#define WITH_MGPU 1
#define WITH_RHI_BREADCRUMBS 0
#include <MiniMapLib/Services/Map/Native/RHITextureAcquisition.h>
#include <RenderResource.h>

namespace Services::Map::Native
{
    /** Copies the resource's retained texture reference from render-thread execution. */
    bool RHITextureAcquisition::Acquire(void* renderTargetResource, FTextureRHIRef& ownedTexture)
    {
        if (!renderTargetResource)
            return false;
        // The established render-target resource to FTexture base chain is a zero-offset conversion.
        auto* texture = reinterpret_cast<FTexture*>(renderTargetResource);
        const FTextureRHIRef& borrowedTexture = texture->GetTextureRHI();
        if (!borrowedTexture)
            return false;
        ownedTexture = borrowedTexture;
        return ownedTexture.GetReference() != nullptr;
    }
}
#endif
