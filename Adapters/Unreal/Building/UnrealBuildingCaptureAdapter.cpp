// Implements the UBT callbacks consumed by MiniMapLib's existing Building capture renderer.
#include "UnrealBuildingCaptureAdapter.h"

#include <Unreal/GpuReadback/UnrealGpuReadbackAdapter.h>
#include <Unreal/PrivateWorld/UnrealPrivateWorldAdapter.h>
#include <MiniMapLib/Services/Map/Native/NativeOrthographicRenderer.h>
#include <MiniMapLib/Services/Log.h>
#include <Unreal/TextureReference/UnrealTextureReferenceAdapter.h>
#include <Components/ActorComponent.h>
#include <Components/DirectionalLightComponent.h>
#include <Components/SceneCaptureComponent2D.h>
#include <Components/SceneComponent.h>
#include <Engine/Engine.h>
#include <Engine/TextureRenderTarget2D.h>
#include <Engine/World.h>
#include <GameFramework/Actor.h>
#include <RenderCommandFence.h>
#include <UObject/StrongObjectPtr.h>
#include <UObject/UObjectGlobals.h>
#include <UObject/UnrealType.h>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <new>
#include <utility>

namespace MiniMapLib::Adapters::Unreal::Building
{
    using BuildingBindings = Services::Map::Buildings::Capture::BuildingSpriteRendererBindings;
    using CaptureOffsets = Services::Map::Buildings::Capture::CaptureFieldOffsets;

    /** Owns strong references requested by the shared renderer for its complete callback lifetime. */
    struct UnrealBuildingCaptureAdapter::State final
    {
        TMap<void*, TStrongObjectPtr<UObject>> _retainedObjects;
        HostSpecialization _hostSpecialization{};
    };

    /** Builds a complete shared renderer table only after native fields and UBT rendering initialize. */
    std::unique_ptr<UnrealBuildingCaptureAdapter> UnrealBuildingCaptureAdapter::Create(
        std::string& failureReason, HostSpecialization specialization)
    {
        failureReason = "unavailable";
        try
        {
            const auto reportFailure = [](const char* operation, const std::string& reason)
            {
                Services::Logf( Services::Level::Error,
                    "Building capture adapter initialization failed, operation = %s, reason = %s",
                    operation, reason.c_str());
            };
            if (!IsInGameThread())
            {
                failureReason = "Building capture adapter requires the game thread";
                reportFailure("game thread admission", failureReason);
                return {};
            }
            const char* rendererFailureReason = nullptr;
            if (!Native::NativeOrthographicRenderer::InitializeNativeUbt(&rendererFailureReason))
            {
                failureReason = rendererFailureReason
                    ? rendererFailureReason
                    : "native orthographic renderer initialization rejected";
                reportFailure("native orthographic renderer initialization", failureReason);
                return {};
            }
            auto adapter = std::unique_ptr<UnrealBuildingCaptureAdapter>(
                new UnrealBuildingCaptureAdapter(specialization));
            if (!adapter->ResolveCaptureFieldOffsets(failureReason))
            {
                reportFailure("capture field resolution", failureReason);
                return {};
            }
            if (!adapter->_bindings.IsComplete())
            {
                failureReason = "Building capture bindings incomplete";
                reportFailure("capture binding validation", failureReason);
                return {};
            }
            failureReason.clear();
            return adapter;
        }
        catch (const std::exception& exception)
        {
            Services::Logf( Services::Level::Error,
                "Building capture adapter initialization failed, operation = exception, reason = %s",
                exception.what());
            throw;
        }
        catch (...)
        {
            Services::Logf( Services::Level::Error,
                "Building capture adapter initialization failed, operation = exception, reason = unknown exception");
            throw;
        }
    }

    /** Allocates one stable callback state and fills every existing Building renderer operation. */
    UnrealBuildingCaptureAdapter::UnrealBuildingCaptureAdapter(HostSpecialization specialization)
        : _state(std::make_shared<State>())
    {
        _state->_hostSpecialization = specialization;
        auto& bindings = _bindings;
        bindings.Context = _state.get();
        bindings.IsAvailable = &IsNativeAvailable;
        bindings.IsGameThread = &IsNativeGameThread;
        bindings.FindResidentObject = &FindResidentObject;
        bindings.IsClassChildOf = &IsClassChildOf;
        bindings.CreateWorld = &CreateWorld;
        bindings.InitializeWorld = &InitializeWorld;
        bindings.UpdateWorldComponents = &UpdateWorldComponents;
        bindings.CleanupWorld = &CleanupWorld;
        bindings.SpawnObject = &SpawnObject;
        bindings.SetObjectFlags = &SetObjectFlags;
        bindings.RetainObject = &RetainObject;
        bindings.ReleaseObject = &ReleaseObject;
        bindings.BeginDeferredActorSpawn = &BeginDeferredActorSpawn;
        bindings.FinishActorSpawning = &FinishActorSpawning;
        bindings.GetActorBounds = &GetActorBounds;
        bindings.DestroyActor = &DestroyActor;
        bindings.RegisterComponent = &RegisterComponent;
        bindings.UnregisterComponent = &UnregisterComponent;
        bindings.DestroyComponent = &DestroyComponent;
        bindings.SetWorldLocationAndRotation = &SetWorldLocationAndRotation;
        bindings.SetShowFlagSettings = &SetShowFlagSettings;
        bindings.InitializeRenderTarget = &InitializeRenderTarget;
        bindings.GetRenderTargetResource = &GetRenderTargetResource;
        bindings.CaptureScene = &CaptureScene;
        bindings.ConstructRenderFence = &ConstructRenderFence;
        bindings.BeginRenderFence = &BeginRenderFence;
        bindings.PollRenderFence = &PollRenderFence;
        bindings.WaitRenderFence = &WaitRenderFence;
        bindings.DestroyRenderFence = &DestroyRenderFence;
        auto& readback = bindings.Readback;
        readback.Context = _state.get();
        readback.IsAvailable = &IsNativeAvailable;
        readback.Texture.Context = _state.get();
        readback.Texture.Acquire = &MiniMapLib::Services::Map::Native::UnrealTextureReferenceAdapter::AcquireRenderThreadTexture;
        readback.Texture.Release = &MiniMapLib::Services::Map::Native::UnrealTextureReferenceAdapter::ReleaseRenderThreadTexture;
        MiniMapLib::Services::Map::Native::UnrealGpuReadbackAdapter::PopulateNativeUbtBindings(
            readback.Readback, _state.get());
        readback.Readback.IsAvailable = &IsNativeAvailable;
        readback.Readback.InitializeNativeCapture = &InitializeNativeCapture;
        readback.Readback.SubmissionContextOwner = _state;
    }

    /** Retires the callback context after service-owned renderer operations have drained. */
    UnrealBuildingCaptureAdapter::~UnrealBuildingCaptureAdapter() = default;

    /** Borrows the callback table while this adapter context remains alive. */
    const BuildingBindings& UnrealBuildingCaptureAdapter::GetBindings() const noexcept
    {
        return _bindings;
    }

    /** Borrows resolved offsets for the shared renderer's field access table. */
    const CaptureOffsets& UnrealBuildingCaptureAdapter::GetFieldOffsets() const noexcept
    {
        return _fieldOffsets;
    }

    /** Resolves one declared native property without assuming object layout offsets. */
    bool UnrealBuildingCaptureAdapter::ResolvePropertyOffset(void* classType,
        const wchar_t* propertyName, std::int32_t& output, std::string& failureReason)
    {
        const FString propertyText(propertyName ? propertyName : L"unavailable");
        auto* ownerClass = static_cast<UClass*>(classType);
        if (!classType || !propertyName)
        {
            failureReason = "expected class or property name unavailable";
            return false;
        }
        FProperty* property = FindFProperty<FProperty>(ownerClass, FName(*propertyText));
        const std::string ownerName(TCHAR_TO_UTF8(*ownerClass->GetPathName()));
        const std::string fieldName(TCHAR_TO_UTF8(*propertyText));
        if (!property)
        {
            failureReason = "expected class " + ownerName + ", property " + fieldName + ", failed validation = reflected property missing";
            return false;
        }
        if (property->GetOffset_ForInternal() < 0)
        {
            failureReason = "expected class " + ownerName + ", property " + fieldName + ", failed validation = reflected byte offset negative";
            return false;
        }
        output = property->GetOffset_ForInternal();
        return true;
    }

    /** Resolves one native packed boolean's owning byte and one-bit mask. */
    bool UnrealBuildingCaptureAdapter::ResolveBitField(void* classType, const wchar_t* propertyName,
        CaptureOffsets::ResolvedBitField& output, std::string& failureReason)
    {
        const FString propertyText(propertyName ? propertyName : L"unavailable");
        auto* ownerClass = static_cast<UClass*>(classType);
        if (!classType || !propertyName)
        {
            failureReason = "expected class or property name unavailable";
            return false;
        }
        FBoolProperty* property = FindFProperty<FBoolProperty>(ownerClass, FName(*propertyText));
        const std::string ownerName(TCHAR_TO_UTF8(*ownerClass->GetPathName()));
        const std::string fieldName(TCHAR_TO_UTF8(*propertyText));
        if (!property)
        {
            failureReason = "expected class " + ownerName + ", property " + fieldName + ", failed validation = reflected boolean property missing or has incompatible type";
            return false;
        }
        const std::uint8_t mask = property->GetFieldMask();
        if (mask == 0 || (mask & (mask - 1)) != 0)
        {
            failureReason = "expected class " + ownerName + ", property " + fieldName + ", failed validation = reflected boolean mask is not one bit";
            return false;
        }
        output.Offset = property->GetOffset_ForInternal();
        output.Mask = mask;
        if (output.Offset < 0)
        {
            failureReason = "expected class " + ownerName + ", property " + fieldName + ", failed validation = reflected byte offset negative";
            return false;
        }
        return true;
    }

    /** Resolves the nested actor component tick bit using reflected struct-relative offsets. */
    bool UnrealBuildingCaptureAdapter::ResolveTickCapability(void* classType,
        CaptureOffsets::ResolvedBitField& output, std::string& failureReason)
    {
        auto* actorComponentClass = static_cast<UClass*>(classType);
        FStructProperty* tickProperty = actorComponentClass
            ? FindFProperty<FStructProperty>(actorComponentClass, FName(TEXT("PrimaryComponentTick")))
            : nullptr;
        FBoolProperty* canEverTick = tickProperty
            ? FindFProperty<FBoolProperty>(tickProperty->Struct, FName(TEXT("bCanEverTick")))
            : nullptr;
        if (!tickProperty || !canEverTick)
        {
            failureReason = !tickProperty
                ? "expected class /Script/Engine.ActorComponent, property PrimaryComponentTick, failed validation = reflected struct property missing or has incompatible type"
                : "expected class /Script/Engine.ActorComponent.PrimaryComponentTick, property bCanEverTick, failed validation = reflected boolean property missing or has incompatible type";
            return false;
        }
        output.Offset = tickProperty->GetOffset_ForInternal() + canEverTick->GetOffset_ForInternal();
        output.Mask = canEverTick->GetFieldMask();
        if (output.Offset < 0 || output.Mask == 0 || (output.Mask & (output.Mask - 1)) != 0)
        {
            failureReason = "expected class /Script/Engine.ActorComponent.PrimaryComponentTick, property bCanEverTick, failed validation = nested byte offset or one bit mask invalid";
            return false;
        }
        return true;
    }

    /** Resolves every class field and bitfield required by shared capture setup. */
    bool UnrealBuildingCaptureAdapter::ResolveCaptureFieldOffsets(std::string& failureReason)
    {
        auto* actorComponent = UActorComponent::StaticClass();
        auto* sceneComponent = USceneComponent::StaticClass();
        auto* captureComponent = USceneCaptureComponent::StaticClass();
        auto* captureComponent2D = USceneCaptureComponent2D::StaticClass();
        auto* target = FindObject<UClass>(nullptr, TEXT("/Script/Engine.TextureRenderTarget"));
        auto* target2D = UTextureRenderTarget2D::StaticClass();
        auto* lightBase = FindObject<UClass>(nullptr, TEXT("/Script/Engine.LightComponentBase"));
        auto* directionalLight = UDirectionalLightComponent::StaticClass();
        const std::array<std::pair<UClass*, const char*>, 8> requiredClasses{{
            {actorComponent, "/Script/Engine.ActorComponent"},
            {sceneComponent, "/Script/Engine.SceneComponent"},
            {captureComponent, "/Script/Engine.SceneCaptureComponent"},
            {captureComponent2D, "/Script/Engine.SceneCaptureComponent2D"},
            {target, "/Script/Engine.TextureRenderTarget"},
            {target2D, "/Script/Engine.TextureRenderTarget2D"},
            {lightBase, "/Script/Engine.LightComponentBase"},
            {directionalLight, "/Script/Engine.DirectionalLightComponent"}}};
        for (const auto& requiredClass : requiredClasses)
        {
            if (!requiredClass.first)
            {
                failureReason = std::string("expected class ") + requiredClass.second +
                    ", failed validation = native class unresolved";
                _fieldOffsets.IsValid = false;
                return false;
            }
        }
        auto& propertyOffsets = _fieldOffsets.Properties;
        const bool propertiesResolved = ResolveAllPropertyOffsets(actorComponent, sceneComponent,
            captureComponent, captureComponent2D, target, target2D, lightBase, directionalLight,
            propertyOffsets, failureReason);
        const bool bitsResolved = propertiesResolved && ResolveAllBitFields(actorComponent, captureComponent,
            captureComponent2D, target2D, lightBase, directionalLight, _fieldOffsets.BitFields, failureReason);
        _fieldOffsets.IsValid = propertiesResolved && bitsResolved;
        return _fieldOffsets.IsValid;
    }

    /** Resolves the portable property enumeration in its established offset index order. */
    bool UnrealBuildingCaptureAdapter::ResolveAllPropertyOffsets(void* actorComponentPointer,
        void* sceneComponentPointer, void* captureComponentPointer, void* captureComponent2DPointer,
        void* targetPointer, void* target2DPointer, void* lightBasePointer, void* directionalLightPointer,
        std::array<std::int32_t, CaptureOffsets::PropertyCount>& output, std::string& failureReason)
    {
        auto* actorComponent = static_cast<UClass*>(actorComponentPointer);
        auto* sceneComponent = static_cast<UClass*>(sceneComponentPointer);
        auto* captureComponent = static_cast<UClass*>(captureComponentPointer);
        auto* captureComponent2D = static_cast<UClass*>(captureComponent2DPointer);
        auto* target = static_cast<UClass*>(targetPointer);
        auto* target2D = static_cast<UClass*>(target2DPointer);
        auto* lightBase = static_cast<UClass*>(lightBasePointer);
        auto* directionalLight = static_cast<UClass*>(directionalLightPointer);
        const std::array<std::pair<UClass*, const wchar_t*>, CaptureOffsets::PropertyCount> properties{{
            {actorComponent, L"PrimaryComponentTick"}, {sceneComponent, L"Mobility"},
            {lightBase, L"Intensity"}, {lightBase, L"LightColor"},
            {captureComponent, L"PrimitiveRenderMode"}, {captureComponent, L"CaptureSource"},
            {captureComponent, L"bAlwaysPersistRenderingState"}, {captureComponent, L"bUseRayTracingIfEnabled"},
            {captureComponent2D, L"ProjectionType"}, {captureComponent2D, L"OrthoWidth"},
            {captureComponent2D, L"bAutoCalculateOrthoPlanes"}, {captureComponent2D, L"bUpdateOrthoPlanes"},
            {captureComponent2D, L"bUseCameraHeightAsViewTarget"}, {captureComponent2D, L"TextureTarget"},
            {captureComponent2D, L"CompositeMode"}, {captureComponent2D, L"PostProcessBlendWeight"},
            {captureComponent2D, L"bUseCustomProjectionMatrix"}, {captureComponent2D, L"bEnableOrthographicTiling"},
            {captureComponent2D, L"bEnableClipPlane"}, {captureComponent2D, L"bRenderInMainRenderer"},
            {target, L"TargetGamma"}, {target2D, L"ClearColor"},
            {directionalLight, L"ForwardShadingPriority"}, {directionalLight, L"LightSourceAngle"}}};
        for (std::size_t index = 0; index < properties.size(); ++index)
        {
            if (!ResolvePropertyOffset(properties[index].first, properties[index].second, output[index], failureReason))
            {
                return false;
            }
        }
        return true;
    }

    /** Resolves every packed boolean field through the native reflected property metadata. */
    bool UnrealBuildingCaptureAdapter::ResolveAllBitFields(void* actorComponentPointer,
        void* captureComponentPointer, void* captureComponent2DPointer, void* target2DPointer, void* lightBasePointer,
        void* directionalLightPointer,
        std::array<CaptureOffsets::ResolvedBitField, CaptureOffsets::BitFieldCount>& output,
        std::string& failureReason)
    {
        auto* actorComponent = static_cast<UClass*>(actorComponentPointer);
        auto* captureComponent = static_cast<UClass*>(captureComponentPointer);
        auto* captureComponent2D = static_cast<UClass*>(captureComponent2DPointer);
        auto* target2D = static_cast<UClass*>(target2DPointer);
        auto* lightBase = static_cast<UClass*>(lightBasePointer);
        auto* directionalLight = static_cast<UClass*>(directionalLightPointer);
        const std::array<std::pair<UClass*, const wchar_t*>, CaptureOffsets::BitFieldCount> fields{{
            {actorComponent, L"bCanEverTick"}, {actorComponent, L"bReplicates"},
            {actorComponent, L"bAutoActivate"}, {actorComponent, L"bCanEverAffectNavigation"},
            {directionalLight, L"bUseTemperature"}, {lightBase, L"bAffectsWorld"},
            {lightBase, L"CastShadows"}, {lightBase, L"CastStaticShadows"},
            {lightBase, L"CastDynamicShadows"}, {lightBase, L"bAffectTranslucentLighting"},
            {captureComponent, L"bCaptureEveryFrame"}, {captureComponent, L"bCaptureOnMovement"},
            {captureComponent2D, L"bMainViewFamily"}, {captureComponent2D, L"bMainViewResolution"},
            {captureComponent2D, L"bMainViewCamera"},
            {captureComponent2D, L"bInheritMainViewCameraPostProcessSettings"},
            {target2D, L"bSupportsUAV"}, {target2D, L"bAutoGenerateMips"},
            {directionalLight, L"bAtmosphereSunLight"},
            {directionalLight, L"bPerPixelAtmosphereTransmittance"},
            {directionalLight, L"bCastShadowsOnClouds"},
            {directionalLight, L"bCastShadowsOnAtmosphere"},
            {directionalLight, L"bCastCloudShadows"}}};
        for (std::size_t index = 0; index < fields.size(); ++index)
        {
            if (index == 0)
            {
                if (!ResolveTickCapability(actorComponent, output[index], failureReason))
                {
                    return false;
                }
                continue;
            }
            if (!ResolveBitField(fields[index].first, fields[index].second, output[index], failureReason))
            {
                return false;
            }
        }
        return true;
    }

    /** Reports stable native engine and renderer availability without imposing thread policy. */
    bool UnrealBuildingCaptureAdapter::IsNativeAvailable(void*)
    {
        return GEngine && Native::NativeOrthographicRenderer::IsInitialized();
    }

    /** Reports the supported native UObject access thread. */
    bool UnrealBuildingCaptureAdapter::IsNativeGameThread(void*)
    {
        return IsInGameThread();
    }

    /** Admits native capture setup only while UBT is initialized on the game thread. */
    bool UnrealBuildingCaptureAdapter::InitializeNativeCapture(void*)
    {
        return IsInGameThread() && Native::NativeOrthographicRenderer::IsInitialized();
    }

    /** Resolves resident native objects, including unfiltered class metadata, and checks supplied filters. */
    bool UnrealBuildingCaptureAdapter::FindResidentObject(void*, void* classType,
        const wchar_t* objectPath, bool exact, void** object)
    {
        if (!objectPath || !object || !IsInGameThread())
        {
            return false;
        }
        const FString path(objectPath);
        UClass* requiredType = static_cast<UClass*>(classType);
        UObject* resolved = nullptr;
        if (path == UClass::StaticClass()->GetPathName())
        {
            resolved = UClass::StaticClass();
        }
        else if (requiredType == UClass::StaticClass())
        {
            resolved = FindObject<UClass>(nullptr, *path);
        }
        else
        {
            resolved = FindObject<UObject>(nullptr, *path);
        }
        if (!resolved || (requiredType && !resolved->IsA(requiredType)) ||
            (exact && resolved->GetPathName() != path))
        {
            return false;
        }
        *object = resolved;
        return true;
    }

    /** Applies the native UClass child relationship without loading or changing class state. */
    bool UnrealBuildingCaptureAdapter::IsClassChildOf(void*, void* childClass, void* parentClass)
    {
        auto* child = static_cast<UClass*>(childClass);
        auto* parent = static_cast<UClass*>(parentClass);
        return IsInGameThread() && child && parent && child->IsChildOf(parent);
    }

    /** Creates one private UWorld with mapped initialization and existing ownership policy. */
    void* UnrealBuildingCaptureAdapter::CreateWorld(void*, std::int32_t worldType,
        bool transactional, bool nameIsNone, std::uintptr_t outer, bool shouldHandle,
        std::int32_t worldTypeForInitialization, const Services::Map::Buildings::Capture::BuildingWorldInitialization& values,
        bool createPhysicsScene)
    {
        if (!IsInGameThread() || !nameIsNone)
        {
            return nullptr;
        }
        UWorld::InitializationValues initialization;
        initialization.InitializeScenes((values.Flags & (1u << 0)) != 0)
            .AllowAudioPlayback((values.Flags & (1u << 1)) != 0)
            .RequiresHitProxies((values.Flags & (1u << 2)) != 0)
            .CreatePhysicsScene(createPhysicsScene)
            .CreateNavigation((values.Flags & (1u << 4)) != 0)
            .CreateAISystem((values.Flags & (1u << 5)) != 0)
            .ShouldSimulatePhysics((values.Flags & (1u << 6)) != 0)
            .EnableTraceCollision((values.Flags & (1u << 7)) != 0)
            .ForceUseMovementComponentInNonGameWorld((values.Flags & (1u << 8)) != 0)
            .SetTransactional(transactional)
            .CreateFXSystem((values.Flags & (1u << 10)) != 0)
            .CreateWorldPartition((values.Flags & (1u << 11)) != 0)
            .EnableWorldPartitionStreaming((values.Flags & (1u << 12)) != 0)
            .SetDefaultGameMode(TSubclassOf<AGameModeBase>(reinterpret_cast<UClass*>(values.DefaultGameMode)));
        return UWorld::CreateWorld(static_cast<EWorldType::Type>(worldType), shouldHandle,
            NAME_None, reinterpret_cast<UPackage*>(outer), false,
            static_cast<ERHIFeatureLevel::Type>(worldTypeForInitialization), &initialization, true);
    }

    /** Initializes an existing private world using MiniMapLib's shared native bit mapping. */
    void UnrealBuildingCaptureAdapter::InitializeWorld(void* context, void* world,
        const Services::Map::Buildings::Capture::BuildingWorldInitialization& values)
    {
        auto* state = static_cast<State*>(context);
        auto* nativeWorld = static_cast<UWorld*>(world);
        const auto& specialization = state->_hostSpecialization;
        if (!IsInGameThread() || !nativeWorld ||
            (specialization.BeforeInitializeWorld &&
                !specialization.BeforeInitializeWorld(specialization.Context, world)))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Building private world initialization failed, operation = BeforeInitializeWorld, worldAvailable = %u, gameThread = %u",
                nativeWorld ? 1u : 0u, IsInGameThread() ? 1u : 0u);
            if (specialization.AfterInitializeWorld)
            {
                specialization.AfterInitializeWorld(specialization.Context, world, false);
            }
            return;
        }
        try
        {
            MiniMapLib::Services::Map::Native::UnrealPrivateWorldAdapter::InitializeWorld(state,
                Services::Map::Terrain::Native::WorldHandle::FromOpaque(world), values.Flags);
        }
        catch (...)
        {
            if (specialization.AfterInitializeWorld)
            {
                specialization.AfterInitializeWorld(specialization.Context, world, false);
            }
            throw;
        }
        const bool initialized = nativeWorld->IsInitialized();
        if (specialization.AfterInitializeWorld &&
            !specialization.AfterInitializeWorld(specialization.Context, world, initialized))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Building private world initialization failed, operation = AfterInitializeWorld, world = %s, nativeInitialized = %u",
                TCHAR_TO_UTF8(*nativeWorld->GetPathName()), initialized ? 1u : 0u);
        }
    }

    /** Applies the supplied native component update flags to one private world. */
    void UnrealBuildingCaptureAdapter::UpdateWorldComponents(void*, void* world,
        bool reattach, bool updateCollision, void* contextObject)
    {
        auto* nativeWorld = static_cast<UWorld*>(world);
        if (IsInGameThread() && nativeWorld)
        {
            MiniMapLib::Services::Map::Native::UnrealPrivateWorldAdapter::UpdateWorldComponents(nullptr,
                Services::Map::Terrain::Native::WorldHandle::FromOpaque(world), reattach,
                updateCollision, contextObject);
        }
    }

    /** Cleans up one renderer-owned world while preserving its passed retirement values. */
    void UnrealBuildingCaptureAdapter::CleanupWorld(void* context, void* world, bool sessionEnded,
        bool cleanupResources, std::uintptr_t objectToModify)
    {
        auto* nativeWorld = static_cast<UWorld*>(world);
        if (IsInGameThread() && nativeWorld)
        {
            auto* state = static_cast<State*>(context);
            const auto& specialization = state->_hostSpecialization;
            if (specialization.RetireWorldManagers &&
                !specialization.RetireWorldManagers(specialization.Context, world))
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Building private world cleanup failed, operation = RetireWorldManagers, world = %s",
                    TCHAR_TO_UTF8(*nativeWorld->GetPathName()));
            }
            nativeWorld->CleanupWorld(sessionEnded, cleanupResources,
                reinterpret_cast<UWorld*>(objectToModify));
            MiniMapLib::Services::Map::Native::UnrealPrivateWorldAdapter::RetireWorldContext(nullptr,
                Services::Map::Terrain::Native::WorldHandle::FromOpaque(world));
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Warn,
                "Building private world cleanup completed, world = %s, worldInitialized = %u, contextAvailable = %u",
                TCHAR_TO_UTF8(*nativeWorld->GetPathName()), nativeWorld->IsInitialized() ? 1u : 0u,
                GEngine->GetWorldContextFromWorld(nativeWorld) ? 1u : 0u);
        }
    }

    /** Creates one object inside the supplied native outer without touching gameplay objects. */
    void* UnrealBuildingCaptureAdapter::SpawnObject(void*, void* objectClass, void* outer)
    {
        auto* nativeClass = static_cast<UClass*>(objectClass);
        auto* nativeOuter = static_cast<UObject*>(outer);
        return IsInGameThread() && nativeClass && nativeOuter
            ? NewObject<UObject>(nativeOuter, nativeClass)
            : nullptr;
    }

    /** Applies only the object flags supplied by the shared capture renderer. */
    void UnrealBuildingCaptureAdapter::SetObjectFlags(void*, void* object, std::uint32_t flags)
    {
        auto* nativeObject = static_cast<UObject*>(object);
        if (IsInGameThread() && nativeObject)
        {
            nativeObject->SetFlags(static_cast<EObjectFlags>(flags));
        }
    }

    /** Retains one renderer-created UObject with a strong pointer owned by the callback context. */
    void UnrealBuildingCaptureAdapter::RetainObject(void* context, void* object)
    {
        auto* state = static_cast<State*>(context);
        auto* nativeObject = static_cast<UObject*>(object);
        if (IsInGameThread() && state && nativeObject && !state->_retainedObjects.Contains(object))
        {
            state->_retainedObjects.Add(object, TStrongObjectPtr<UObject>(nativeObject));
        }
    }

    /** Releases one strong UObject pointer after the shared renderer's retirement receipt. */
    void UnrealBuildingCaptureAdapter::ReleaseObject(void* context, void* object)
    {
        auto* state = static_cast<State*>(context);
        if (IsInGameThread() && state && object)
        {
            state->_retainedObjects.Remove(object);
        }
    }

    /** Begins actor spawning in the private world using the shared transform and collision policy. */
    void* UnrealBuildingCaptureAdapter::BeginDeferredActorSpawn(void*, void* world,
        void* actorClass, const Services::Map::Buildings::Capture::BuildingActorSpawnTransform& transform,
        bool alwaysSpawn, bool multiplyWithRoot)
    {
        auto* nativeWorld = static_cast<UWorld*>(world);
        auto* nativeClass = static_cast<UClass*>(actorClass);
        if (!IsInGameThread() || !nativeWorld || !nativeClass)
        {
            return nullptr;
        }
        FActorSpawnParameters parameters;
        parameters.SpawnCollisionHandlingOverride = alwaysSpawn
            ? ESpawnActorCollisionHandlingMethod::AlwaysSpawn
            : ESpawnActorCollisionHandlingMethod::Undefined;
        const FTransform actorTransform(FQuat(transform.RotationQuaternion[3], transform.RotationQuaternion[0],
            transform.RotationQuaternion[1], transform.RotationQuaternion[2]),
            FVector(transform.Location[0], transform.Location[1], transform.Location[2]),
            FVector(transform.Scale[0], transform.Scale[1], transform.Scale[2]));
        return nativeWorld->SpawnActorDeferred<AActor>(nativeClass, actorTransform, nullptr, nullptr,
            parameters.SpawnCollisionHandlingOverride,
            multiplyWithRoot ? ESpawnActorScaleMethod::MultiplyWithRoot : ESpawnActorScaleMethod::OverrideRootScale);
    }

    /** Finishes deferred actor construction at the same transform used to begin spawning. */
    void* UnrealBuildingCaptureAdapter::FinishActorSpawning(void* context, void* actor,
        const Services::Map::Buildings::Capture::BuildingActorSpawnTransform& transform,
        bool multiplyWithRoot)
    {
        auto* nativeActor = static_cast<AActor*>(actor);
        if (!IsInGameThread() || !nativeActor)
        {
            return nullptr;
        }
        const FTransform actorTransform(FQuat(transform.RotationQuaternion[3], transform.RotationQuaternion[0],
            transform.RotationQuaternion[1], transform.RotationQuaternion[2]),
            FVector(transform.Location[0], transform.Location[1], transform.Location[2]),
            FVector(transform.Scale[0], transform.Scale[1], transform.Scale[2]));
        nativeActor->FinishSpawning(actorTransform, false, nullptr,
            multiplyWithRoot ? ESpawnActorScaleMethod::MultiplyWithRoot : ESpawnActorScaleMethod::OverrideRootScale);
        auto* state = static_cast<State*>(context);
        const auto& specialization = state->_hostSpecialization;
        if (specialization.PrepareFinishedActor &&
            !specialization.PrepareFinishedActor(specialization.Context, nativeActor))
        {
            return nullptr;
        }
        return nativeActor;
    }

    /** Copies native actor bounds into caller-owned numeric buffers. */
    bool UnrealBuildingCaptureAdapter::GetActorBounds(void* context, const void* actor,
        double center[3], double extent[3])
    {
        const auto* nativeActor = static_cast<const AActor*>(actor);
        if (!IsInGameThread() || !nativeActor || !center || !extent)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Building sprite visual bounds failed, operation = ResolveBoundsInputs, actorAvailable = %u, centerAvailable = %u, extentAvailable = %u, gameThread = %u",
                nativeActor ? 1u : 0u, center ? 1u : 0u, extent ? 1u : 0u,
                IsInGameThread() ? 1u : 0u);
            return false;
        }
        auto* state = static_cast<State*>(context);
        const auto& specialization = state->_hostSpecialization;
        if (specialization.AcquireActorBounds)
        {
            return specialization.AcquireActorBounds(specialization.Context, actor, center, extent);
        }
        FVector nativeCenter;
        FVector nativeExtent;
        nativeActor->GetActorBounds(false, nativeCenter, nativeExtent, true);
        center[0] = nativeCenter.X;
        center[1] = nativeCenter.Y;
        center[2] = nativeCenter.Z;
        extent[0] = nativeExtent.X;
        extent[1] = nativeExtent.Y;
        extent[2] = nativeExtent.Z;
        return true;
    }

    /** Destroys one renderer-owned actor and forwards both native cleanup choices. */
    bool UnrealBuildingCaptureAdapter::DestroyActor(void* context, void* actor,
        bool netForce, bool shouldModifyLevel)
    {
        auto* nativeActor = static_cast<AActor*>(actor);
        if (!IsInGameThread() || !nativeActor)
        {
            return false;
        }
        auto* state = static_cast<State*>(context);
        const auto& specialization = state->_hostSpecialization;
        if (specialization.BeforeDestroyActor &&
            !specialization.BeforeDestroyActor(specialization.Context, actor))
        {
            return false;
        }
        const bool destroyed = nativeActor->Destroy(netForce, shouldModifyLevel);
        if (specialization.AfterDestroyActor &&
            !specialization.AfterDestroyActor(specialization.Context, actor, destroyed))
        {
            return false;
        }
        return destroyed;
    }

    /** Registers one owned capture component with its private world. */
    void UnrealBuildingCaptureAdapter::RegisterComponent(void*, void* component,
        void* world, void* relativeTransform)
    {
        auto* nativeComponent = static_cast<UActorComponent*>(component);
        auto* nativeWorld = static_cast<UWorld*>(world);
        if (IsInGameThread() && nativeComponent && nativeWorld)
        {
            auto* sceneComponent = Cast<USceneComponent>(nativeComponent);
            auto* requestedTransform = static_cast<FTransform*>(relativeTransform);
            if (sceneComponent && requestedTransform)
            {
                sceneComponent->SetRelativeTransform(*requestedTransform);
            }
            nativeComponent->RegisterComponentWithWorld(nativeWorld);
        }
    }

    /** Unregisters a capture component before releasing its private-world owner. */
    void UnrealBuildingCaptureAdapter::UnregisterComponent(void*, void* component)
    {
        auto* nativeComponent = static_cast<UActorComponent*>(component);
        if (IsInGameThread() && nativeComponent)
        {
            nativeComponent->UnregisterComponent();
        }
    }

    /** Destroys one renderer-owned component with the requested child promotion policy. */
    void UnrealBuildingCaptureAdapter::DestroyComponent(void*, void* component, bool promoteChildren)
    {
        auto* nativeComponent = static_cast<UActorComponent*>(component);
        if (IsInGameThread() && nativeComponent)
        {
            nativeComponent->DestroyComponent(promoteChildren);
        }
    }

    /** Sets one scene component transform using the original location, rotation and sweep values. */
    void UnrealBuildingCaptureAdapter::SetWorldLocationAndRotation(void*, void* sceneComponent,
        const double location[3], const double rotationDegrees[3], bool sweep,
        void* sweepHitResult, bool teleport)
    {
        auto* nativeComponent = static_cast<USceneComponent*>(sceneComponent);
        if (IsInGameThread() && nativeComponent && location && rotationDegrees)
        {
            nativeComponent->SetWorldLocationAndRotation(FVector(location[0], location[1], location[2]),
                FRotator(rotationDegrees[0], rotationDegrees[1], rotationDegrees[2]), sweep,
                static_cast<FHitResult*>(sweepHitResult),
                teleport ? ETeleportType::TeleportPhysics : ETeleportType::None);
        }
    }

    /** Copies the shared renderer's ordered show flags into Unreal's scene capture component. */
    void UnrealBuildingCaptureAdapter::SetShowFlagSettings(void*, void* captureComponent,
        const Services::Map::Buildings::Capture::BuildingShowFlagSetting* settings, std::size_t count)
    {
        auto* nativeCapture = Cast<USceneCaptureComponent2D>(static_cast<UObject*>(captureComponent));
        if (!IsInGameThread() || !nativeCapture || (!settings && count != 0))
        {
            return;
        }
        TArray<FEngineShowFlagsSetting> nativeSettings;
        nativeSettings.Reserve(static_cast<int32>(count));
        for (std::size_t index = 0; index < count; ++index)
        {
            nativeSettings.Add({FString(settings[index].Name), settings[index].Enabled});
        }
        nativeCapture->SetShowFlagSettings(nativeSettings);
    }

    /** Initializes one render target using the native pixel format and gamma policy. */
    void UnrealBuildingCaptureAdapter::InitializeRenderTarget(void*, void* renderTarget,
        std::uint32_t width, std::uint32_t height, std::uint8_t format, bool forceLinearGamma)
    {
        auto* nativeTarget = Cast<UTextureRenderTarget2D>(static_cast<UObject*>(renderTarget));
        if (IsInGameThread() && nativeTarget)
        {
            nativeTarget->InitCustomFormat(width, height,
                static_cast<EPixelFormat>(format), forceLinearGamma);
        }
    }

    /** Returns the current game-thread RHI resource for the native target. */
    void* UnrealBuildingCaptureAdapter::GetRenderTargetResource(void*, void* renderTarget)
    {
        auto* nativeTarget = Cast<UTextureRenderTarget2D>(static_cast<UObject*>(renderTarget));
        return IsInGameThread() && nativeTarget ? nativeTarget->GameThread_GetRenderTargetResource() : nullptr;
    }

    /** Requests one native scene capture on the game thread without waiting for render completion. */
    void UnrealBuildingCaptureAdapter::CaptureScene(void*, void* captureComponent)
    {
        auto* nativeCapture = Cast<USceneCaptureComponent2D>(static_cast<UObject*>(captureComponent));
        if (IsInGameThread() && nativeCapture)
        {
            nativeCapture->CaptureScene();
        }
    }

    /** Constructs one render fence in storage owned by the shared renderer. */
    void UnrealBuildingCaptureAdapter::ConstructRenderFence(void*, void* storage)
    {
        static_assert(sizeof(FRenderCommandFence) <= 32);
        static_assert(alignof(FRenderCommandFence) <= alignof(std::max_align_t));
        new (storage) FRenderCommandFence();
    }

    /** Enqueues a render command fence after the existing capture submissions. */
    void UnrealBuildingCaptureAdapter::BeginRenderFence(void*, void* storage, std::int32_t callsite)
    {
        static_cast<void>(callsite);
        static_cast<FRenderCommandFence*>(storage)->BeginFence();
    }

    /** Polls one renderer fence without blocking the game thread. */
    bool UnrealBuildingCaptureAdapter::PollRenderFence(void*, const void* storage)
    {
        return static_cast<const FRenderCommandFence*>(storage)->IsFenceComplete();
    }

    /** Waits for the renderer fence only at the shared retirement boundary. */
    void UnrealBuildingCaptureAdapter::WaitRenderFence(void*, void* storage, bool processGameThreadTasks)
    {
        static_cast<FRenderCommandFence*>(storage)->Wait(processGameThreadTasks);
    }

    /** Destroys one fence after the shared renderer observes its completion. */
    void UnrealBuildingCaptureAdapter::DestroyRenderFence(void*, void* storage)
    {
        static_cast<FRenderCommandFence*>(storage)->~FRenderCommandFence();
    }

}
