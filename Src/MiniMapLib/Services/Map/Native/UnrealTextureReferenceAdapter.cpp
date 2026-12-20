// Implements shared typed Unreal render target and RHI texture ownership operations.
#include <MiniMapLib/Services/Map/Native/ReadbackUEConfiguration.h>

#define WITH_MGPU 1
#define WITH_RHI_BREADCRUMBS 0

#include <MiniMapLib/Services/Map/Native/UnrealTextureReferenceAdapter.h>
#include <MiniMapLib/Services/Map/Native/NativeOrthographicRenderer.h>
#include <RHIResources.h>
#include <RenderResource.h>
#include <TextureResource.h>
#include <new>
#include <utility>

static_assert(sizeof(FTextureRHIRef) <=
    sizeof(MiniMapLib::Native::NativeOrthographicTextureStorage));
static_assert(alignof(FTextureRHIRef) <=
    alignof(MiniMapLib::Native::NativeOrthographicTextureStorage));

namespace MiniMapLib::Services::Map::Native
{
    /** Holds one native smart reference with its creating module's destructor. */
    struct UnrealTextureReferenceAdapter::OwnedTextureReference final
    {
        FTextureRHIRef Texture;
    };

    /** Adjusts the borrowed concrete target resource to the base consumed by view-family APIs. */
    void* UnrealTextureReferenceAdapter::GetRenderTargetBase(void* renderTargetResource) noexcept
    {
        if (!renderTargetResource)
        {
            return nullptr;
        }

        auto* textureResource = static_cast<FTextureRenderTargetResource*>(renderTargetResource);
        return static_cast<FRenderTarget*>(textureResource);
    }

    /** Constructs the copied target RHI reference in caller-provided aligned storage. */
    void UnrealTextureReferenceAdapter::ConstructTextureReference(
        void* storage, void* renderTargetResource) noexcept
    {
        auto* textureResource = static_cast<FTextureRenderTargetResource*>(renderTargetResource);
        new (storage) FTextureRHIRef(textureResource->GetRenderTargetTexture());
    }

    /** Destroys the in-place reference at its existing final release point. */
    void UnrealTextureReferenceAdapter::DestroyTextureReference(void* storage) noexcept
    {
        static_cast<FTextureRHIRef*>(storage)->~FTextureRHIRef();
    }

    /** Reads whether the in-place native reference has a live RHI texture. */
    bool UnrealTextureReferenceAdapter::IsTextureReferenceValid(const void* storage) noexcept
    {
        return static_cast<const FTextureRHIRef*>(storage)->IsValid();
    }

    /** Translates the native descriptor while the owning reference remains live. */
    bool UnrealTextureReferenceAdapter::GetTextureReferenceDescription(
        const void* storage, GpuReadbackTextureDescription& description) noexcept
    {
        const auto* textureReference = static_cast<const FTextureRHIRef*>(storage);
        const FRHITextureDesc& nativeDescription = (*textureReference)->GetDesc();
        description.PixelFormat = nativeDescription.Format == PF_R32_FLOAT ?
            GpuReadbackTextureDescription::Format::R32Float :
            GpuReadbackTextureDescription::Format::Other;
        description.Width = nativeDescription.Extent.X;
        description.Height = nativeDescription.Extent.Y;
        description.SampleCount = nativeDescription.NumSamples;
        return true;
    }

    /** Borrows the native texture pointer from the previously constructed reference. */
    void* UnrealTextureReferenceAdapter::GetTextureReferencePointer(const void* storage) noexcept
    {
        return static_cast<const FTextureRHIRef*>(storage)->GetReference();
    }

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
