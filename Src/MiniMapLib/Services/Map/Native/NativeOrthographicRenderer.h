// Defines the opaque Terrain Service contract for a native off-screen orthographic view submission.
#pragma once

#include <cstdint>
#include <cstddef>
#include <MiniMapLib/Services/Map/Native/NativeGpuReadbackBindings.h>

namespace MiniMapLib::Native
{
    /** Describes one native member required by the orthographic renderer contract. */
    struct RendererMemberLayout
    {
        std::uint16_t Offset = 0;
        std::uint16_t Size = 0;
        std::uint16_t Alignment = 0;
    };

    /** Carries binary-validated renderer layout facts from the consumer resolver. */
    struct RendererAbiLayout
    {
        std::uint16_t SceneViewInitOptionsSize = 0;
        std::uint16_t SceneViewInitOptionsAlignment = 0;
        std::uint16_t SceneViewSize = 0;
        std::uint16_t SceneViewAlignment = 0;
        std::uint16_t SceneViewFamilySize = 0;
        std::uint16_t SceneViewFamilyAlignment = 0;
        std::uint16_t SceneViewFamilyContextSize = 0;
        std::uint16_t SceneViewFamilyContextAlignment = 0;
        std::uint16_t ConstructionValuesSize = 0;
        std::uint16_t ConstructionValuesAlignment = 0;
        std::uint16_t EngineShowFlagsSize = 0;
        std::uint16_t EngineShowFlagsAlignment = 0;
        std::uint16_t CanvasSize = 0;
        std::uint16_t CanvasAlignment = 0;
        std::uint16_t ScreenPercentageDriverSize = 0;
        std::uint16_t ScreenPercentageDriverAlignment = 0;
        std::uint16_t ViewExtensionContextSize = 0;
        std::uint16_t ViewExtensionContextAlignment = 0;
        std::uint16_t EngineSize = 0;
        std::uint16_t EngineAlignment = 0;
        RendererMemberLayout OptionsViewFamily;
        RendererMemberLayout OptionsSceneViewState;
        RendererMemberLayout OptionsExposureSceneViewState;
        RendererMemberLayout OptionsBackgroundColor;
        RendererMemberLayout OptionsWorldToMetersScale;
        RendererMemberLayout OptionsViewLocation;
        RendererMemberLayout OptionsViewRotation;
        RendererMemberLayout OptionsLodDistanceFactor;
        RendererMemberLayout OptionsFarClippingDistance;
        RendererMemberLayout OptionsIsSceneCapture;
        RendererMemberLayout OptionsPrimaryResolutionFraction;
        RendererMemberLayout OptionsOverscanResolutionFraction;
        RendererMemberLayout SceneViewOptions;
        RendererMemberLayout MainViewFamilyFlag;
        RendererMemberLayout EngineViewExtensions;
        RendererMemberLayout SharedPointerObject;
        RendererMemberLayout SharedPointerReferenceCount;
        std::uint16_t SharedPointerSize = 0;
        std::uint16_t SharedPointerAlignment = 0;
    };

    /** Provides aligned opaque storage for one consumer-owned render-target texture reference. */
    struct NativeOrthographicTextureStorage final
    {
        alignas(std::max_align_t) std::byte Bytes[16]{};
    };

    using NativeRendererMemoryAllocateFunction = void* (*)(std::size_t, std::uint32_t);

    /** Supplies resolved executable addresses and ABI facts without importing consumer fingerprint types. */
    struct NativeOrthographicRendererBindings final
    {
        using RenderTargetBaseQuery = void* (*)(void* renderTargetResource) noexcept;
        using TextureReferenceConstruct = void (*)(void* storage, void* renderTargetResource) noexcept;
        using TextureReferenceDestroy = void (*)(void* storage) noexcept;
        using TextureReferenceValidityQuery = bool (*)(const void* storage) noexcept;
        using TextureReferenceDescriptionQuery = bool (*)(const void* storage,
            Services::Map::Native::GpuReadbackTextureDescription& description) noexcept;
        using TextureReferencePointerQuery = void* (*)(const void* storage) noexcept;

        std::uintptr_t rendererGetRendererModule = 0;
        std::uintptr_t rendererFamilyValuesConstruct = 0;
        std::uintptr_t rendererFamilyConstruct = 0;
        std::uintptr_t rendererFamilyDestroy = 0;
        std::uintptr_t rendererViewConstruct = 0;
        std::uintptr_t rendererCanvasConstruct = 0;
        std::uintptr_t rendererCanvasDestroy = 0;
        std::uintptr_t rendererFixedScreenPercentageConstruct = 0;
        std::uintptr_t rendererShowFlagOverride = 0;
        std::uintptr_t rendererGatherExtensions = 0;
        std::uintptr_t rendererGetComponentScene = 0;
        std::uintptr_t rendererGetWorldSettings = 0;
        std::uintptr_t rendererStartPostProcess = 0;
        std::uintptr_t rendererEndPostProcess = 0;
        std::uintptr_t rendererEngineGlobal = 0;
        std::uintptr_t rendererAddDrawTexturePass = 0;
        std::uintptr_t rendererCreateRenderTarget = 0;
        std::uintptr_t rendererRegisterExternalTexture = 0;
        std::uintptr_t rendererRegisterGCObject = 0;
        std::uintptr_t rendererUnregisterGCObject = 0;
        std::uintptr_t rendererEngineExitRequested = 0;
        std::uintptr_t rendererViewInitOptionsConstruct = 0;
        std::uintptr_t rendererViewInitOptionsDestroy = 0;
        std::uintptr_t rendererShowFlagsConstruct = 0;
        std::uintptr_t rendererWideNameConstruct = 0;
        RendererAbiLayout rendererAbi{};
        NativeRendererMemoryAllocateFunction memoryMalloc = nullptr;
        RenderTargetBaseQuery getRenderTargetBase = nullptr;
        TextureReferenceConstruct constructTextureReference = nullptr;
        TextureReferenceDestroy destroyTextureReference = nullptr;
        TextureReferenceValidityQuery isTextureReferenceValid = nullptr;
        TextureReferenceDescriptionQuery getTextureReferenceDescription = nullptr;
        TextureReferencePointerQuery getTextureReferencePointer = nullptr;
    };

    /** Carries capture-local camera and output values without exposing Unreal types to service headers. */
    struct NativeOrthographicRenderRequest
    {
        std::uint32_t Width = 0;
        std::uint32_t Height = 0;
        double ViewOrigin[3]{};
        double ViewRotationDegrees[3]{};
        double OrthoProjection[4]{};
        float BackgroundColor[4]{};
        float LodDistanceFactor = 1.0f;
        float FarViewDistance = 0.0f;
        bool EnableEyeAdaptation = false;
        bool OverrideManualExposure = false;
        bool ApplyPhysicalCameraExposure = false;
        float AutoExposureBias = 0.0f;
        void* ViewState = nullptr;
        void* DepthTargetResource = nullptr;
        void* DepthConversionReceipt = nullptr;
    };

    /** Bridges an isolated private scene to the Shipping renderer without exporting UE types. */
    class NativeOrthographicRenderer final
    {
    public:
        /** Resolves typed renderer calls inside the UE-only translation unit from startup bindings. */
        static bool Initialize(const NativeOrthographicRendererBindings& bindings,
            const char** failureReason = nullptr) noexcept;
        /** Reports whether the complete native renderer table is currently published. */
        static bool IsInitialized() noexcept;
        /** Allocates a registered capture-local owner and returns it as an opaque handle. */
        static void* AllocateViewState(void* sceneComponent) noexcept;
        /** Retires the opaque owner after existing submission and readback receipts complete. */
        static void DestroyViewState(void* viewState) noexcept;
        /** Submits one finite normal orthographic view into the retained render target resource. */
        static bool Submit(void* world, void* sceneComponent, void* renderTargetResource,
            const NativeOrthographicRenderRequest& request) noexcept;
        /** Clears callable state when the process native API is shut down. */
        static void Shutdown() noexcept;
    };
}
