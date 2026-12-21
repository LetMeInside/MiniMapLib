// Implements shared typed Unreal render target and RHI texture ownership operations.
#include <MiniMapLib/Services/Map/Native/ReadbackUEConfiguration.h>

#define WITH_MGPU 1
#define WITH_RHI_BREADCRUMBS 0

#include <MiniMapLib/Services/Map/Native/UnrealTextureReferenceAdapter.h>
#include <RHIResources.h>
#include <RenderResource.h>
#include <TextureResource.h>
#include <new>
#include <utility>

namespace MiniMapLib::Services::Map::Native
{
    /** Holds one native smart reference with its creating module's destructor. */
    struct UnrealTextureReferenceAdapter::OwnedTextureReference final
    {
        FTextureRHIRef Texture;
    };

    /** Copies the existing first-base FTexture RHI reference into its existing owner wrapper. */
    bool UnrealTextureReferenceAdapter::AcquireRenderThreadTexture(void*,
        void* renderTargetResource, NativeTextureReference& reference) noexcept
    {
        if (reference.Owner || reference.Texture || !renderTargetResource)
        {
            return false;
        }

        auto* texture = reinterpret_cast<FTexture*>(renderTargetResource);
        FTextureRHIRef acquiredTexture = texture->GetTextureRHI();
        if (!acquiredTexture)
        {
            return false;
        }

        auto* owner = new (std::nothrow) OwnedTextureReference{std::move(acquiredTexture)};
        if (!owner)
        {
            return false;
        }

        reference.Owner = owner;
        reference.Texture = owner->Texture.GetReference();
        return reference.Texture != nullptr;
    }

    /** Destroys the host-module FTextureRHIRef after the library retires GPU use. */
    void UnrealTextureReferenceAdapter::ReleaseRenderThreadTexture(void*,
        NativeTextureReference& reference) noexcept
    {
        delete static_cast<OwnedTextureReference*>(reference.Owner);
        reference.Owner = nullptr;
        reference.Texture = nullptr;
    }
}
