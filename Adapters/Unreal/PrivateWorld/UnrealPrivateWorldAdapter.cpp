// Implements shared Unreal private-world traversal and streaming query mechanics.
#include <Unreal/PrivateWorld/UnrealPrivateWorldAdapter.h>
#if defined(MINIMAPLIB_UNREAL_ADAPTER_EXTERNAL)
#include <Unreal/Compatibility/ReadbackUEConfiguration.h>
#endif
#include <Engine/Level.h>
#include <Engine/LevelStreaming.h>
#include <Engine/World.h>
#include <Engine/EngineTypes.h>
#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
#include <Engine/Engine.h>
#include <Engine/TextureRenderTarget2D.h>
#include <MiniMapLib/Services/Log.h>
#include <exception>
#endif
#include <GameFramework/Actor.h>
#include <GameFramework/WorldSettings.h>
#include <Components/ActorComponent.h>
#include <Components/DirectionalLightComponent.h>
#include <Misc/Timeout.h>
#include <WorldPartition/WorldPartitionRuntimeCell.h>
#include <WorldPartition/WorldPartitionRuntimeCellInterface.h>
#include <WorldPartition/WorldPartitionRuntimeHash.h>
#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
#include <WorldPartition/WorldPartitionStreamingPolicy.h>
#include <WorldPartition/WorldPartitionRuntimeSpatialHash.h>
#include <WorldPartition/HLOD/HLODRuntimeSubsystem.h>
#include <NiagaraCommon.h>
#include <NiagaraComponent.h>
#include <NiagaraEmitter.h>
#include <NiagaraEmitterHandle.h>
#include <NiagaraSystem.h>
#include <NiagaraTypes.h>
#endif
#include <WorldPartition/WorldPartitionStreamingSource.h>
#include <Components/WorldPartitionStreamingSourceComponent.h>
#include <WorldPartition/WorldPartitionSubsystem.h>
#include <RenderCommandFence.h>
#include <UObject/UnrealType.h>
#include <Misc/ScopeExit.h>
#include <cstddef>
#include <cstdint>
#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
#include <cmath>
#endif
#include <limits>
#include <new>
#include <string>

namespace MiniMapLib::Services::Map::Native
{
    /** Supplies reusable observations while preserving host-owned access context. */
    void UnrealPrivateWorldAdapter::PopulatePrivateWorldOperations(
        Terrain::Native::PrivateWorldAccess& access)
    {
        access.GetOuter = &GetOuterCallback;
#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
        access.ResolveActorClass = &ResolveActorClass;
        access.ResolveSceneComponentClass = &ResolveSceneComponentClass;
        access.ResolveStreamingSourceComponentClass = &ResolveStreamingSourceComponentClass;
        access.ResolveWorldClass = &ResolveWorldClass;
        access.ResolveRenderTargetClass = &ResolveRenderTargetClass;
        access.ResolveNiagaraComponentClass = &ResolveNiagaraComponentClass;
        access.HasClassFullName = &HasClassFullName;
        access.IsA = &IsA;
        access.BeginDeferredActorSpawn = &BeginDeferredActorSpawn;
        access.FinishActorSpawning = &FinishActorSpawning;
        access.SpawnObject = &SpawnObject;
        access.GetActorRootComponent = &GetActorRootComponent;
        access.SetActorRootComponent = &SetActorRootComponent;
        access.SetSceneComponentWorldPosition = &SetSceneComponentWorldPosition;
        access.IsSceneComponentAtWorldPosition = &IsSceneComponentAtWorldPosition;
        access.RegisterComponent = &RegisterComponent;
        access.SetStreamingSourceEnabled = &SetStreamingSourceEnabled;
        access.SetStreamingSourceActivatedTarget = &SetStreamingSourceActivatedTarget;
        access.IsStreamingSourceComplete = &IsStreamingSourceComplete;
        access.SourceConstructionAvailable = &SourceConstructionAvailable;
        access.ReadRuntimeCellBounds = &ReadRuntimeCellBounds;
        access.EnumerateRuntimeGridCells = &EnumerateRuntimeGridCells;
        access.GetRuntimeCellEffectiveState = &GetRuntimeCellEffectiveState;
        access.QueryRuntimeCellCandidates = &QueryRuntimeCellCandidatesNative;
        access.IsHlodEnabled = &IsHlodEnabled;
        access.CaptureBindingsAvailable = &CaptureBindingsAvailable;
        access.SetObjectFlags = &SetObjectFlags;
        access.SetRenderTargetProperties = &SetRenderTargetProperties;
        access.InitializeRenderTarget = &InitializeRenderTarget;
        access.SetCaptureComponentTransform = &SetCaptureComponentTransform;
        access.UnregisterComponent = &UnregisterComponent;
        access.DestroyComponent = &DestroyComponent;
        access.DestroyActor = &DestroyActor;
        access.ConstructFence = &ConstructFence;
        access.DestroyFence = &DestroyFence;
        access.BeginFence = &BeginFence;
        access.PollFence = &PollFence;
        access.WaitFence = &WaitFence;
        access.ResolveDirectionalLightClass = &ResolveDirectionalLightClass;
        access.IsAtmosphericSun = &IsAtmosphericSun;
        access.FormatDirectionalDiagnostic = &FormatDirectionalDiagnostic;
        access.InitializeWorld = &InitializeWorld;
        access.UpdateWorldComponents = &UpdateWorldComponents;
        access.SetDirectionalLightVisibility = &SetDirectionalLightVisibility;
        access.SetDirectionalLightIntensity = &SetDirectionalLightIntensity;
        access.IsNiagaraComponentActive = &IsNiagaraComponentActive;
        access.GetNiagaraComponentAsset = &GetNiagaraComponentAsset;
        access.AdvanceNiagaraComponent = &AdvanceNiagaraComponent;
        access.HasNiagaraSystemScripts = &HasNiagaraSystemScripts;
        access.GetNiagaraEmitterCount = &GetNiagaraEmitterCount;
        access.ReadNiagaraEmitterHandle = &ReadNiagaraEmitterHandle;
        access.GetNiagaraVersionDataCount = &GetNiagaraVersionDataCount;
        access.ReadNiagaraVersionData = &ReadNiagaraVersionData;
        access.ReadNiagaraTickSettings = &ReadNiagaraTickSettings;
#endif
        access.ReadBasicLevelState = &ReadLevelStateCallback;
        access.IsWorldTearingDown = &IsWorldTearingDownCallback;
        access.ReadBasicComponentState = &ReadComponentStateCallback;
        access.GetComponentOwner = &GetComponentOwnerCallback;
        access.IsActorInitialized = &IsActorInitializedCallback;
        access.HasComponentBeenInitialized = &HasComponentBeenInitializedCallback;
        access.IsTemplateOrArchetype = &IsTemplateOrArchetypeCallback;
        access.EnumerateLevelActors = &EnumerateLevelActorsCallback;
        access.EnumerateActorComponents = &EnumerateActorComponentsCallback;
        access.ReplaceStreamingSourceTargetGrids = &ReplaceStreamingSourceTargetGridsCallback;
        access.ReplaceStreamingSourceShape = &ReplaceStreamingSourceShapeCallback;
        access.SetStreamingSourceIncludeBehavior = &SetStreamingSourceIncludeBehaviorCallback;
        access.EnableStreamingSource = &EnableStreamingSourceCallback;
        access.IsStreamingSourceEnabled = &IsStreamingSourceEnabledCallback;
        access.GetDirectionalLightIntensity = &GetDirectionalLightIntensityCallback;
        access.IsDirectionalLightVisible = &IsDirectionalLightVisibleCallback;
        access.IsRuntimeCellHlod = &IsRuntimeCellHlodCallback;
        access.EnumerateRuntimeCellFields = &EnumerateRuntimeCellFieldsCallback;
        access.ReadRuntimeCellPropertyFacts = &ReadRuntimeCellPropertyFactsCallback;
        access.GetRuntimeCellPropertyObject = &GetRuntimeCellPropertyObjectCallback;
        access.GetRuntimeCellPackageName = &GetRuntimeCellPackageNameCallback;
    }

    /** Supplies reusable world queries while preserving host-owned access context. */
    void UnrealPrivateWorldAdapter::PopulateWorldOperations(Terrain::Native::WorldAccess& access)
    {
        access.GetOuter = &GetOuterCallback;
        access.GetPersistentLevel = &GetPersistentLevelCallback;
        access.GetComponentOwner = &GetComponentOwnerCallback;
    }

#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
    /** Resolves Unreal's native actor base used for capture-owned actors. */
    Terrain::Native::ClassHandle UnrealPrivateWorldAdapter::ResolveActorClass(void*)
    {
        return Terrain::Native::ClassHandle::FromOpaque(AActor::StaticClass());
    }

    /** Resolves Unreal's native scene-component base used for capture components. */
    Terrain::Native::ClassHandle UnrealPrivateWorldAdapter::ResolveSceneComponentClass(void*)
    {
        return Terrain::Native::ClassHandle::FromOpaque(USceneComponent::StaticClass());
    }

    /** Resolves the exact native World Partition streaming-source component class. */
    Terrain::Native::ClassHandle UnrealPrivateWorldAdapter::ResolveStreamingSourceComponentClass(void*)
    {
        return Terrain::Native::ClassHandle::FromOpaque(UWorldPartitionStreamingSourceComponent::StaticClass());
    }

    /** Resolves Unreal's native world base for capture-owned world calls. */
    Terrain::Native::ClassHandle UnrealPrivateWorldAdapter::ResolveWorldClass(void*)
    {
        return Terrain::Native::ClassHandle::FromOpaque(UWorld::StaticClass());
    }

    /** Resolves the native two-dimensional texture render-target class. */
    Terrain::Native::ClassHandle UnrealPrivateWorldAdapter::ResolveRenderTargetClass(void*)
    {
        return Terrain::Native::ClassHandle::FromOpaque(UTextureRenderTarget2D::StaticClass());
    }

    /** Resolves Niagara's native particle-system component class. */
    Terrain::Native::ClassHandle UnrealPrivateWorldAdapter::ResolveNiagaraComponentClass(void*)
    {
        return Terrain::Native::ClassHandle::FromOpaque(UNiagaraComponent::StaticClass());
    }

    /** Reports whether one borrowed Niagara component is active. */
    bool UnrealPrivateWorldAdapter::IsNiagaraComponentActive(void*,
        Terrain::Native::ObjectHandleBase component)
    {
        const auto* nativeComponent = static_cast<const UNiagaraComponent*>(component.GetOpaque());
        return nativeComponent && nativeComponent->IsActive();
    }

    /** Returns the component's borrowed Niagara system asset. */
    Terrain::Native::ObjectHandleBase UnrealPrivateWorldAdapter::GetNiagaraComponentAsset(void*,
        Terrain::Native::ObjectHandleBase component)
    {
        const auto* nativeComponent = static_cast<const UNiagaraComponent*>(component.GetOpaque());
        return nativeComponent
            ? Terrain::Native::ObjectHandleBase::FromOpaque(nativeComponent->GetAsset())
            : Terrain::Native::ObjectHandleBase{};
    }

    /** Advances one Niagara component by its requested tick count and delta. */
    void UnrealPrivateWorldAdapter::AdvanceNiagaraComponent(void*,
        Terrain::Native::ObjectHandleBase component, std::int32_t stepCount, float tickDeltaSeconds)
    {
        auto* nativeComponent = static_cast<UNiagaraComponent*>(component.GetOpaque());
        if (nativeComponent)
        {
            nativeComponent->AdvanceSimulation(stepCount, tickDeltaSeconds);
        }
    }

    /** Reports whether the Niagara system has both system scripts. */
    bool UnrealPrivateWorldAdapter::HasNiagaraSystemScripts(void*,
        Terrain::Native::ObjectHandleBase asset)
    {
        const auto* nativeAsset = static_cast<const UNiagaraSystem*>(asset.GetOpaque());
        return nativeAsset && nativeAsset->GetSystemSpawnScript() && nativeAsset->GetSystemUpdateScript();
    }

    /** Returns the Niagara system's emitter-handle count. */
    std::uint32_t UnrealPrivateWorldAdapter::GetNiagaraEmitterCount(void*,
        Terrain::Native::ObjectHandleBase asset)
    {
        const auto* nativeAsset = static_cast<const UNiagaraSystem*>(asset.GetOpaque());
        return nativeAsset ? static_cast<std::uint32_t>(nativeAsset->GetEmitterHandles().Num()) : 0;
    }

    /** Copies one emitter handle's identity, selected version, enabled state and mode. */
    bool UnrealPrivateWorldAdapter::ReadNiagaraEmitterHandle(void*,
        Terrain::Native::ObjectHandleBase asset, std::uint32_t index,
        Terrain::Native::NiagaraEmitterHandleFacts& facts)
    {
        const auto* nativeAsset = static_cast<const UNiagaraSystem*>(asset.GetOpaque());
        if (!nativeAsset || index >= static_cast<std::uint32_t>(nativeAsset->GetEmitterHandles().Num()))
        {
            return false;
        }

        const auto& handle = nativeAsset->GetEmitterHandles()[static_cast<int32>(index)];
        const auto selectedInstance = handle.GetInstance();
        const auto& selectedVersion = selectedInstance.Version;
        facts.Emitter = Terrain::Native::ObjectHandleBase::FromOpaque(selectedInstance.Emitter);
        facts.SelectedVersion = {
            static_cast<std::uint32_t>(selectedVersion.A),
            static_cast<std::uint32_t>(selectedVersion.B),
            static_cast<std::uint32_t>(selectedVersion.C),
            static_cast<std::uint32_t>(selectedVersion.D)};
        facts.Enabled = handle.GetIsEnabled();
        if (handle.GetEmitterMode() == ENiagaraEmitterMode::Standard)
        {
            facts.Mode = Terrain::Native::NiagaraEmitterMode::Standard;
        }
        else if (handle.GetEmitterMode() == ENiagaraEmitterMode::Stateless)
        {
            facts.Mode = Terrain::Native::NiagaraEmitterMode::Stateless;
        }
        else
        {
            facts.Mode = Terrain::Native::NiagaraEmitterMode::Other;
        }
        return true;
    }

    /** Returns the number of authored versions on one borrowed Niagara emitter. */
    std::uint32_t UnrealPrivateWorldAdapter::GetNiagaraVersionDataCount(void*,
        Terrain::Native::ObjectHandleBase emitter)
    {
        const auto* nativeEmitter = static_cast<const UNiagaraEmitter*>(emitter.GetOpaque());
        return nativeEmitter
            ? static_cast<std::uint32_t>(nativeEmitter->GetAllAvailableVersions().Num())
            : 0;
    }

    /** Copies one emitter version's script availability and simulation target. */
    bool UnrealPrivateWorldAdapter::ReadNiagaraVersionData(void*,
        Terrain::Native::ObjectHandleBase emitter, std::uint32_t index,
        Terrain::Native::NiagaraEmitterVersionFacts& facts)
    {
        const auto* nativeEmitter = static_cast<const UNiagaraEmitter*>(emitter.GetOpaque());
        if (!nativeEmitter)
        {
            return false;
        }

        const TArray<FNiagaraAssetVersion> availableVersions = nativeEmitter->GetAllAvailableVersions();
        if (index >= static_cast<std::uint32_t>(availableVersions.Num()))
        {
            return false;
        }

        const FGuid& version = availableVersions[static_cast<int32>(index)].VersionGuid;
        const FVersionedNiagaraEmitterData* data = nativeEmitter->GetEmitterData(version);
        if (!data)
        {
            return false;
        }

        facts.Version = {
            static_cast<std::uint32_t>(version.A),
            static_cast<std::uint32_t>(version.B),
            static_cast<std::uint32_t>(version.C),
            static_cast<std::uint32_t>(version.D)};
        facts.HasSpawnScript = data->SpawnScriptProps.Script != nullptr;
        facts.HasUpdateScript = data->UpdateScriptProps.Script != nullptr;
        if (data->SimTarget == ENiagaraSimTarget::CPUSim)
        {
            facts.Target = Terrain::Native::NiagaraSimulationTarget::Cpu;
        }
        else if (data->SimTarget == ENiagaraSimTarget::GPUComputeSim)
        {
            facts.Target = Terrain::Native::NiagaraSimulationTarget::Gpu;
        }
        else
        {
            facts.Target = Terrain::Native::NiagaraSimulationTarget::Other;
        }
        return true;
    }

    /** Copies the Niagara system's authored fixed-tick settings. */
    void UnrealPrivateWorldAdapter::ReadNiagaraTickSettings(void*,
        Terrain::Native::ObjectHandleBase asset, Terrain::Native::NiagaraTickSettings& settings)
    {
        const auto* nativeAsset = static_cast<const UNiagaraSystem*>(asset.GetOpaque());
        if (nativeAsset)
        {
            settings.UsesFixedTickDelta = nativeAsset->HasFixedTickDelta();
            settings.FixedTickDeltaSeconds = nativeAsset->GetFixedTickDeltaTime();
        }
    }

    /** Checks one exact native class path without global object enumeration. */
    bool UnrealPrivateWorldAdapter::HasClassFullName(void*, Terrain::Native::ClassHandle nativeClass,
        const char* fullName)
    {
        constexpr const TCHAR* sdkClassPrefix = TEXT("Class ");
        const FString requestedName(fullName ? UTF8_TO_TCHAR(fullName) : TEXT(""));
        const FString scriptIdentity = requestedName.RightChop(FCString::Strlen(sdkClassPrefix));
        if (!requestedName.StartsWith(sdkClassPrefix, ESearchCase::CaseSensitive) ||
            !scriptIdentity.Contains(TEXT(".")) || scriptIdentity.Contains(TEXT("/")))
        {
            Logf(Level::Error,
                "Native capture class validation failed, operation = HasClassFullName, requestedClass = %s, route = typed class identity check, reason = unsupported class spelling",
                fullName ? fullName : "");
            return false;
        }

        const FString expectedName = FString(TEXT("Class /Script/")) + scriptIdentity;
        const auto* nativeType = static_cast<const UClass*>(nativeClass.GetOpaque());
        const FString actualName = nativeType ? nativeType->GetFullName() : FString();
        if (!actualName.Equals(expectedName, ESearchCase::CaseSensitive))
        {
            Logf(Level::Error,
                "Native capture class validation failed, operation = HasClassFullName, requestedClass = %s, expectedClass = %s, actualClass = %s, route = typed class identity check, reason = %s",
                fullName, TCHAR_TO_UTF8(*expectedName), TCHAR_TO_UTF8(*actualName),
                nativeType ? "native class identity mismatch" : "native class unavailable");
            return false;
        }
        return true;
    }

    /** Checks a borrowed native object against the exact supplied class identity. */
    bool UnrealPrivateWorldAdapter::IsA(void*, Terrain::Native::ObjectHandleBase object,
        Terrain::Native::ClassHandle baseClass)
    {
        auto* nativeObject = static_cast<UObject*>(object.GetOpaque());
        auto* nativeType = static_cast<UClass*>(baseClass.GetOpaque());
        return nativeObject && nativeType && nativeObject->IsA(nativeType);
    }

    /** Adds the requested native flags to one already owned engine object. */
    void UnrealPrivateWorldAdapter::SetObjectFlags(void*, Terrain::Native::ObjectHandleBase object,
        std::uint32_t flags)
    {
        auto* nativeObject = static_cast<UObject*>(object.GetOpaque());
        if (nativeObject)
        {
            nativeObject->SetFlags(static_cast<EObjectFlags>(flags));
        }
    }

    /** Applies every native render-target property carried by the neutral capture definition. */
    void UnrealPrivateWorldAdapter::SetRenderTargetProperties(void*,
        Terrain::Native::ObjectHandleBase target, bool autoGenerateMips, bool supportsUav,
        float targetGamma, const std::array<float, 4>& clearColor)
    {
        auto* nativeTarget = Cast<UTextureRenderTarget2D>(static_cast<UObject*>(target.GetOpaque()));
        if (!nativeTarget)
        {
            return;
        }
        nativeTarget->bAutoGenerateMips = autoGenerateMips;
        nativeTarget->bSupportsUAV = supportsUav;
        nativeTarget->bCanCreateUAV = supportsUav;
        nativeTarget->TargetGamma = targetGamma;
        nativeTarget->ClearColor = FLinearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
    }

    /** Creates the configured native target resource with the selected floating-point format. */
    void UnrealPrivateWorldAdapter::InitializeRenderTarget(void*,
        Terrain::Native::ObjectHandleBase target, std::uint32_t width, std::uint32_t height,
        Terrain::Native::TerrainRenderTargetFormat format, bool forceLinearGamma)
    {
        auto* nativeTarget = Cast<UTextureRenderTarget2D>(static_cast<UObject*>(target.GetOpaque()));
        if (!nativeTarget || width == 0 || height == 0)
        {
            return;
        }
        const EPixelFormat pixelFormat = format == Terrain::Native::TerrainRenderTargetFormat::R32Float
            ? PF_R32_FLOAT : PF_FloatRGBA;
        nativeTarget->InitCustomFormat(width, height, pixelFormat, forceLinearGamma);
    }

    /** Positions the capture component through Unreal's scene-component transform API. */
    void UnrealPrivateWorldAdapter::SetCaptureComponentTransform(void*,
        Terrain::Native::ObjectHandleBase component, const std::array<double, 3>& position)
    {
        auto* nativeComponent = Cast<USceneComponent>(static_cast<UObject*>(component.GetOpaque()));
        if (nativeComponent)
        {
            nativeComponent->SetWorldLocation(FVector(position[0], position[1], position[2]));
        }
    }

    /** Reports whether both native classes needed for render-target setup are available. */
    bool UnrealPrivateWorldAdapter::CaptureBindingsAvailable(void*)
    {
        return USceneComponent::StaticClass() && UTextureRenderTarget2D::StaticClass();
    }

    /** Unregisters a component through its existing native lifecycle method. */
    void UnrealPrivateWorldAdapter::UnregisterComponent(void*, Terrain::Native::ObjectHandleBase component)
    {
        auto* nativeComponent = Cast<UActorComponent>(static_cast<UObject*>(component.GetOpaque()));
        if (nativeComponent && nativeComponent->IsRegistered())
        {
            nativeComponent->UnregisterComponent();
        }
    }

    /** Destroys one capture-owned component through its actor-component lifecycle method. */
    void UnrealPrivateWorldAdapter::DestroyComponent(void*, Terrain::Native::ObjectHandleBase component,
        bool promoteChildren)
    {
        auto* nativeComponent = Cast<UActorComponent>(static_cast<UObject*>(component.GetOpaque()));
        if (nativeComponent)
        {
            nativeComponent->DestroyComponent(promoteChildren);
        }
    }

    /** Destroys the capture actor through its native world when component destruction is implicit. */
    bool UnrealPrivateWorldAdapter::DestroyActor(void*, Terrain::Native::ObjectHandleBase actor,
        bool shouldModifyLevel, bool shouldDestroyComponents)
    {
        auto* nativeActor = Cast<AActor>(static_cast<UObject*>(actor.GetOpaque()));
        if (!nativeActor || shouldDestroyComponents)
        {
            return false;
        }
        UWorld* nativeWorld = nativeActor->GetWorld();
        return nativeWorld && nativeWorld->DestroyActor(nativeActor, false, shouldModifyLevel);
    }

    /** Creates an actor in the supplied private world without running construction scripts yet. */
    Terrain::Native::ObjectHandleBase UnrealPrivateWorldAdapter::BeginDeferredActorSpawn(void*,
        Terrain::Native::WorldHandle world, Terrain::Native::ClassHandle actorClass)
    {
        auto* nativeWorld = static_cast<UWorld*>(world.GetOpaque());
        auto* nativeClass = static_cast<UClass*>(actorClass.GetOpaque());
        if (!nativeWorld || !nativeClass)
        {
            return {};
        }
        return Terrain::Native::ObjectHandleBase::FromOpaque(
            nativeWorld->SpawnActorDeferred<AActor>(nativeClass, FTransform::Identity));
    }

    /** Finishes construction of the actor created by the deferred spawn operation. */
    Terrain::Native::ObjectHandleBase UnrealPrivateWorldAdapter::FinishActorSpawning(void*,
        Terrain::Native::ObjectHandleBase actor)
    {
        auto* nativeActor = Cast<AActor>(static_cast<UObject*>(actor.GetOpaque()));
        if (!nativeActor)
        {
            return {};
        }
        nativeActor->FinishSpawning(FTransform::Identity);
        return Terrain::Native::ObjectHandleBase::FromOpaque(nativeActor);
    }

    /** Creates one native UObject with the supplied class and outer ownership. */
    Terrain::Native::ObjectHandleBase UnrealPrivateWorldAdapter::SpawnObject(void*,
        Terrain::Native::ClassHandle nativeClass, Terrain::Native::ObjectHandleBase outer)
    {
        auto* nativeType = static_cast<UClass*>(nativeClass.GetOpaque());
        auto* nativeOuter = static_cast<UObject*>(outer.GetOpaque());
        return Terrain::Native::ObjectHandleBase::FromOpaque(
            nativeType && nativeOuter ? NewObject<UObject>(nativeOuter, nativeType) : nullptr);
    }

    /** Reads the native root component from the supplied capture actor. */
    Terrain::Native::ObjectHandleBase UnrealPrivateWorldAdapter::GetActorRootComponent(void*,
        Terrain::Native::ObjectHandleBase actor)
    {
        auto* nativeActor = Cast<AActor>(static_cast<UObject*>(actor.GetOpaque()));
        return Terrain::Native::ObjectHandleBase::FromOpaque(nativeActor ? nativeActor->GetRootComponent() : nullptr);
    }

    /** Assigns the supplied scene component as the capture actor's root. */
    void UnrealPrivateWorldAdapter::SetActorRootComponent(void*, Terrain::Native::ObjectHandleBase actor,
        Terrain::Native::ObjectHandleBase rootComponent)
    {
        auto* nativeActor = Cast<AActor>(static_cast<UObject*>(actor.GetOpaque()));
        auto* nativeRoot = Cast<USceneComponent>(static_cast<UObject*>(rootComponent.GetOpaque()));
        if (nativeActor && nativeRoot)
        {
            nativeActor->SetRootComponent(nativeRoot);
        }
    }

    /** Applies an exact world location to one capture-owned scene component. */
    void UnrealPrivateWorldAdapter::SetSceneComponentWorldPosition(void*,
        Terrain::Native::ObjectHandleBase component, const std::array<double, 3>& position)
    {
        auto* nativeComponent = Cast<USceneComponent>(static_cast<UObject*>(component.GetOpaque()));
        if (nativeComponent)
        {
            nativeComponent->SetWorldLocation(FVector(position[0], position[1], position[2]));
        }
    }

    /** Checks the exact current location after a native component-position update. */
    bool UnrealPrivateWorldAdapter::IsSceneComponentAtWorldPosition(void*,
        Terrain::Native::ObjectHandleBase component, const std::array<double, 3>& position)
    {
        auto* nativeComponent = Cast<USceneComponent>(static_cast<UObject*>(component.GetOpaque()));
        return nativeComponent && nativeComponent->GetComponentLocation() == FVector(position[0], position[1], position[2]);
    }

    /** Registers the component with the exact native world supplied by capture policy. */
    void UnrealPrivateWorldAdapter::RegisterComponent(void*, Terrain::Native::ObjectHandleBase component,
        Terrain::Native::WorldHandle world)
    {
        auto* nativeComponent = Cast<UActorComponent>(static_cast<UObject*>(component.GetOpaque()));
        auto* nativeWorld = static_cast<UWorld*>(world.GetOpaque());
        if (nativeComponent && nativeWorld && !nativeComponent->IsRegistered())
        {
            nativeComponent->RegisterComponentWithWorld(nativeWorld);
        }
    }

    /** Applies the source's native enabled state through its public component API. */
    void UnrealPrivateWorldAdapter::SetStreamingSourceEnabled(void*,
        Terrain::Native::ObjectHandleBase source, bool enabled)
    {
        auto* nativeSource = Cast<UWorldPartitionStreamingSourceComponent>(
            static_cast<UObject*>(source.GetOpaque()));
        if (nativeSource)
        {
            enabled ? nativeSource->EnableStreamingSource() : nativeSource->DisableStreamingSource();
        }
    }

    /** Selects Activated on the exact native TargetState reflected enum property. */
    void UnrealPrivateWorldAdapter::SetStreamingSourceActivatedTarget(void*,
        Terrain::Native::ObjectHandleBase source)
    {
        auto* nativeSource = Cast<UWorldPartitionStreamingSourceComponent>(
            static_cast<UObject*>(source.GetOpaque()));
        auto* property = FindFProperty<FEnumProperty>(UWorldPartitionStreamingSourceComponent::StaticClass(),
            TEXT("TargetState"));
        if (!nativeSource || !property || property->GetOwner<UClass>() != UWorldPartitionStreamingSourceComponent::StaticClass() ||
            !property->GetEnum() || property->GetEnum()->GetPathName() != TEXT("/Script/Engine.EStreamingSourceTargetState"))
        {
            return;
        }
        const int64 activatedValue = property->GetEnum()->GetValueByNameString(TEXT("Activated"));
        if (activatedValue != INDEX_NONE)
        {
            void* valueAddress = property->ContainerPtrToValuePtr<void>(nativeSource);
            property->GetUnderlyingProperty()->SetIntPropertyValue(valueAddress, activatedValue);
        }
    }

    /** Reports completion using the native source component's exported operation. */
    bool UnrealPrivateWorldAdapter::IsStreamingSourceComplete(void*,
        Terrain::Native::ObjectHandleBase source)
    {
        auto* nativeSource = Cast<UWorldPartitionStreamingSourceComponent>(
            static_cast<UObject*>(source.GetOpaque()));
        return nativeSource && nativeSource->IsStreamingCompleted();
    }

    /** Reports the public native classes required to construct the streaming-source actor. */
    bool UnrealPrivateWorldAdapter::SourceConstructionAvailable(void*)
    {
        return AActor::StaticClass() && UWorldPartitionStreamingSourceComponent::StaticClass();
    }

    /** Copies native runtime-cell bounds through the public IWorldPartitionCell contract. */
    bool UnrealPrivateWorldAdapter::ReadRuntimeCellBounds(void*,
        Terrain::Native::ObjectHandleBase cell, Terrain::Native::RuntimeCellBounds& bounds)
    {
        bounds = {};
        const auto* interfaceCell = static_cast<const IWorldPartitionCell*>(cell.GetOpaque());
        const auto* nativeCell = static_cast<const UWorldPartitionRuntimeCell*>(interfaceCell);
        if (!nativeCell || !nativeCell->RuntimeCellData)
            return false;
        const FBox nativeBounds = nativeCell->GetCellBounds();
        bounds.Valid = nativeBounds.IsValid != 0;
        bounds.Minimum = {nativeBounds.Min.X, nativeBounds.Min.Y, nativeBounds.Min.Z};
        bounds.Maximum = {nativeBounds.Max.X, nativeBounds.Max.Y, nativeBounds.Max.Z};
        return bounds.Valid;
    }

    /** Visits copied native spatial metadata synchronously and retains no runtime cell pointers. */
    bool UnrealPrivateWorldAdapter::EnumerateRuntimeGridCells(void*,
        Terrain::Native::ObjectHandleBase runtimeHash,
        Terrain::Native::PrivateWorldAccess::RuntimeGridCellVisitor visitor,
        void* visitorContext, std::size_t& cellCount)
    {
        const auto* nativeHash = static_cast<const ::UWorldPartitionRuntimeSpatialHash*>(runtimeHash.GetOpaque());
        if (!nativeHash || !visitor)
            return false;
        auto* privateWorld = nativeHash->GetTypedOuter<UWorld>();
        if (IsInGameThread() && privateWorld && privateWorld->WorldType == EWorldType::GamePreview)
        {
            const auto* baseHash = static_cast<const UWorldPartitionRuntimeHash*>(nativeHash);
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Warn,
                "Private Terrain native Z culling observed, world = %p, hash = %p, enabled = %s",
                static_cast<void*>(privateWorld), runtimeHash.GetOpaque(),
                baseHash->IsStreaming3D() ? "true" : "false");
        }
        cellCount = 0;
        bool enumerationSucceeded = true;
        nativeHash->ForEachStreamingGrid(
            [&](const ::FSpatialHashStreamingGrid& grid)
        {
            if (!enumerationSucceeded)
                return;
            const std::uint32_t gridComparisonIndex = grid.GridName.GetComparisonIndex().ToUnstableInt();
            const std::int32_t gridNumber = grid.GridName.GetNumber();
            if (gridComparisonIndex == 0 ||
                gridComparisonIndex > static_cast<std::uint32_t>((std::numeric_limits<std::int32_t>::max)()) ||
                gridNumber < 0 || grid.CellSize <= 0)
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Private Terrain grid metadata rejected, hash = %p, gridIndex = %u, gridNumber = %d, cellSize = %d",
                    runtimeHash.GetOpaque(), gridComparisonIndex, gridNumber, grid.CellSize);
                enumerationSucceeded = false;
                return;
            }
            const Terrain::Native::NativeNameIdentity gridName{
                static_cast<std::int32_t>(gridComparisonIndex), static_cast<std::uint32_t>(gridNumber)};
            grid.ForEachRuntimeCell(
                [&](const ::UWorldPartitionRuntimeCell* cell)
                {
                    enumerationSucceeded = CopyRuntimeGridCellMetadata(
                        cell, gridName, static_cast<double>(grid.CellSize),
                        visitor, visitorContext, cellCount);
                    if (!enumerationSucceeded)
                    {
                        const auto* cellData = cell ? cell->RuntimeCellData.Get() : nullptr;
                        const FString gridNameText = grid.GridName.ToString();
                        const FString cellName = cell ? cell->GetName() : FString(TEXT("unavailable"));
                        const FString cellDataClass = cellData ? cellData->GetClass()->GetName() :
                            FString(TEXT("unavailable"));
                        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                            "Private World Partition native cell metadata rejected, operation = CopyRuntimeGridCellMetadata, traversal = %p, runtimeHash = %p, grid = %s, gridComparisonIndex = %d, gridNumber = %u, cell = %s, cellDataClass = %s",
                            visitorContext, runtimeHash.GetOpaque(), TCHAR_TO_UTF8(*gridNameText),
                            gridName.ComparisonIndex, gridName.Number, TCHAR_TO_UTF8(*cellName),
                            TCHAR_TO_UTF8(*cellDataClass));
                    }
                    return enumerationSucceeded;
                });
        });
        return enumerationSucceeded;
    }

    /** Copies one spatially loaded native cell and forwards only portable metadata to shared policy. */
    bool UnrealPrivateWorldAdapter::CopyRuntimeGridCellMetadata(
        const void* cellPointer, Terrain::Native::NativeNameIdentity gridName,
        double cellSize,
        Terrain::Native::PrivateWorldAccess::RuntimeGridCellVisitor visitor,
        void* visitorContext, std::size_t& cellCount)
    {
        const auto* cell = static_cast<const ::UWorldPartitionRuntimeCell*>(cellPointer);
        if (!cell || !visitor)
            return false;
        if (!cell->IsSpatiallyLoaded())
            return true;
        const ::FBox cellBounds = cell->GetCellBounds();
        const ::FBox streamingBounds = cell->GetStreamingBounds();
        if (!cellBounds.IsValid || !streamingBounds.IsValid)
            return false;
        Terrain::Native::RuntimeGridCellMetadata metadata;
        metadata.GridName = gridName;
        metadata.CellSize = cellSize;
        metadata.CellBounds.Valid = true;
        metadata.CellBounds.Minimum = {cellBounds.Min.X, cellBounds.Min.Y, cellBounds.Min.Z};
        metadata.CellBounds.Maximum = {cellBounds.Max.X, cellBounds.Max.Y, cellBounds.Max.Z};
        metadata.StreamingBounds.Valid = true;
        metadata.StreamingBounds.Minimum = {
            streamingBounds.Min.X, streamingBounds.Min.Y, streamingBounds.Min.Z};
        metadata.StreamingBounds.Maximum = {
            streamingBounds.Max.X, streamingBounds.Max.Y, streamingBounds.Max.Z};
        ++cellCount;
        return visitor(visitorContext, metadata);
    }

    /** Reads context-specific desired cell state without substituting current global state. */
    Terrain::Native::RuntimeCellEffectiveState UnrealPrivateWorldAdapter::GetRuntimeCellEffectiveState(
        void*, Terrain::Native::ObjectHandleBase cell, void* streamingContext)
    {
        auto* nativeCellInterface = static_cast<IWorldPartitionCell*>(cell.GetOpaque());
        auto* nativeCell = static_cast<UWorldPartitionRuntimeCell*>(nativeCellInterface);
        auto* nativeContext = static_cast<FWorldPartitionStreamingContext*>(streamingContext);
        if (!nativeCell || !nativeContext)
        {
            return Terrain::Native::RuntimeCellEffectiveState::Invalid;
        }
        const EDataLayerRuntimeState state = nativeCell->GetCellEffectiveWantedState(*nativeContext);
        if (state == EDataLayerRuntimeState::Activated)
        {
            return Terrain::Native::RuntimeCellEffectiveState::Activated;
        }
        return state > EDataLayerRuntimeState::Activated
            ? Terrain::Native::RuntimeCellEffectiveState::Invalid
            : Terrain::Native::RuntimeCellEffectiveState::NotActivated;
    }

    /** Visits only cells returned by Unreal's spatial query and forwards its live streaming context. */
    bool UnrealPrivateWorldAdapter::QueryRuntimeCellCandidatesNative(void*,
        Terrain::Native::WorldHandle world, Terrain::Native::ObjectHandleBase streamingPolicy,
        const Terrain::Native::RuntimeCellQueryDescription& query,
        Terrain::Native::PrivateWorldAccess::RuntimeCellCandidateVisitor visitor,
        void* visitorContext, std::size_t& candidateCount)
    {
        auto* nativeWorld = static_cast<::UWorld*>(world.GetOpaque());
        auto* nativePolicy = static_cast<::UWorldPartitionStreamingPolicy*>(streamingPolicy.GetOpaque());
        if (!nativeWorld || !nativePolicy || !visitor)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private World Partition query failed, operation = ValidateNativeQueryInputs, reason = world, policy or candidate visitor unavailable");
            return false;
        }
        ::FWorldPartitionStreamingContext streamingContext =
            ::FWorldPartitionStreamingContext::Create(nativeWorld);
        if (!streamingContext.IsValid())
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private World Partition query failed, operation = CreateStreamingContext, reason = invalid native context");
            return false;
        }

        TArray<::FWorldPartitionStreamingQuerySource> querySources;
        querySources.AddDefaulted(1);
        ConfigureRuntimeCellQuerySource(&querySources[0], query);

        TArray<const ::IWorldPartitionCell*> candidates;
        if (!nativePolicy->GetIntersectingCells(querySources, candidates))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private World Partition query failed, operation = GetIntersectingCells, reason = native policy returned false");
            return false;
        }

        candidateCount = static_cast<std::size_t>(candidates.Num());
        for (const ::IWorldPartitionCell* candidate : candidates)
        {
            auto* candidateHandle = const_cast<::IWorldPartitionCell*>(candidate);
            const auto observation = DescribeRuntimeCellCandidate(candidate);
            if (!candidate || !visitor(visitorContext, observation, &streamingContext))
            {
                const auto* cell = static_cast<const ::UWorldPartitionRuntimeCell*>(candidate);
                const auto* cellData = cell ? cell->RuntimeCellData.Get() : nullptr;
                const FString cellName = cell ? cell->GetName() : FString(TEXT("unavailable"));
                const FString dataClass = cellData ? cellData->GetClass()->GetName() : FString(TEXT("unavailable"));
                const FString gridName = cellData ? cellData->GridName.ToString() : FString(TEXT("unavailable"));
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Private World Partition query stopped, operation = VisitNativeCellCandidate, cell = %p, cellName = %s, cellDataClass = %s, gridName = %s",
                    static_cast<void*>(candidateHandle), TCHAR_TO_UTF8(*cellName), TCHAR_TO_UTF8(*dataClass),
                    TCHAR_TO_UTF8(*gridName));
                return false;
            }
        }

        return true;
    }

    /** Copies authoritative classification and grid association from the borrowed native cell. */
    Terrain::Native::RuntimeCellCandidate UnrealPrivateWorldAdapter::DescribeRuntimeCellCandidate(
        const void* candidate)
    {
        Terrain::Native::RuntimeCellCandidate observation;
        const auto* interfaceCell = static_cast<const ::IWorldPartitionCell*>(candidate);
        observation.Cell = Terrain::Native::ObjectHandleBase::FromOpaque(
            const_cast<::IWorldPartitionCell*>(interfaceCell));
        if (const auto* cell = static_cast<const ::UWorldPartitionRuntimeCell*>(interfaceCell))
        {
            observation.SpatialClass = cell->IsSpatiallyLoaded()
                ? Terrain::Native::RuntimeCellSpatialClass::Spatial
                : Terrain::Native::RuntimeCellSpatialClass::NonSpatial;
            if (const auto* cellData = cell->RuntimeCellData.Get())
            {
                const auto grid = cellData->GridName;
                const auto index = grid.GetComparisonIndex().ToUnstableInt();
                const auto number = grid.GetNumber();
                if (grid.IsNone())
                    observation.GridObserved = true;
                else if (index > 0 && index <= static_cast<std::uint32_t>((std::numeric_limits<std::int32_t>::max)()) &&
                    number >= 0)
                {
                    observation.GridObserved = true;
                    observation.GridName = {static_cast<std::int32_t>(index), static_cast<std::uint32_t>(number)};
                }
            }
        }
        return observation;
    }

    /** Returns the engine's HLOD enablement state used by shared candidate filtering. */
    bool UnrealPrivateWorldAdapter::IsHlodEnabled(void*)
    {
        return ::UWorldPartitionHLODRuntimeSubsystem::IsHLODEnabled();
    }

    /** Constructs the typed render fence in storage owned by private-world capture policy. */
    void UnrealPrivateWorldAdapter::ConstructFence(void*, void* storage)
    {
        static_assert(sizeof(FRenderCommandFence) <= 32);
        static_assert(alignof(FRenderCommandFence) <= alignof(std::max_align_t));
        new (storage) FRenderCommandFence();
    }

    /** Destroys the typed render fence at its established native retirement point. */
    void UnrealPrivateWorldAdapter::DestroyFence(void*, void* storage)
    {
        static_cast<FRenderCommandFence*>(storage)->~FRenderCommandFence();
    }

    /** Enqueues a render-thread fence after previously submitted cleanup work. */
    void UnrealPrivateWorldAdapter::BeginFence(void*, void* storage)
    {
        static_cast<FRenderCommandFence*>(storage)->BeginFence();
    }

    /** Polls the native render fence without waiting. */
    bool UnrealPrivateWorldAdapter::PollFence(void*, const void* storage)
    {
        return static_cast<const FRenderCommandFence*>(storage)->IsFenceComplete();
    }

    /** Waits for the native fence only when existing shutdown policy requests a flush. */
    void UnrealPrivateWorldAdapter::WaitFence(void*, const void* storage, bool flush)
    {
        static_cast<const FRenderCommandFence*>(storage)->Wait(flush);
    }
#endif

#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
    /** Registers the engine context owned and retired by the streaming integration. */
    void UnrealPrivateWorldAdapter::AssociateStreamingWorldContext(Terrain::Native::WorldHandle world)
    {
        auto* nativeWorld = static_cast<UWorld*>(world.GetOpaque());
        if (nativeWorld->WorldType != EWorldType::GamePreview || !GEngine)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private capture world context failed, operation = create, world = %p, worldType = %s, engineAvailable = %s",
                static_cast<void*>(nativeWorld), nativeWorld->WorldType == EWorldType::GamePreview ? "GamePreview" : "Other",
                GEngine ? "true" : "false");
            std::terminate();
        }
        if (GEngine->GetWorldContextFromWorld(nativeWorld))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private capture world context failed, operation = create, reason = worldAlreadyAssociated, world = %p",
                static_cast<void*>(nativeWorld));
            std::terminate();
        }
        FWorldContext& worldContext = GEngine->CreateNewWorldContext(EWorldType::GamePreview);
        worldContext.SetCurrentWorld(nativeWorld);
        if (GEngine->GetWorldContextFromWorld(nativeWorld) != &worldContext)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private capture world context failed, operation = associate, world = %p",
                static_cast<void*>(nativeWorld));
            std::terminate();
        }
        nativeWorld->SetShouldTick(false);
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Warn,
            "Private capture world context created and associated, world = %p, worldType = GamePreview",
            static_cast<void*>(nativeWorld));
    }

    /** Initializes a borrowed world, registering a context only for the streaming owner. */
    void UnrealPrivateWorldAdapter::InitializeWorld(void* streamingContext,
        Terrain::Native::WorldHandle world, std::uint32_t flags)
    {
        auto* nativeWorld = static_cast<UWorld*>(world.GetOpaque());
        if (!nativeWorld)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private capture world initialization failed, operation = InitWorld, reason = world unavailable");
            std::terminate();
        }
        if (streamingContext)
        {
            AssociateStreamingWorldContext(world);
        }
        FWorldInitializationValues values;
        values.InitializeScenes((flags & (1u << 0)) != 0);
        values.AllowAudioPlayback((flags & (1u << 1)) != 0);
        values.RequiresHitProxies((flags & (1u << 2)) != 0);
        values.CreatePhysicsScene((flags & (1u << 3)) != 0);
        values.CreateNavigation((flags & (1u << 4)) != 0);
        values.CreateAISystem((flags & (1u << 5)) != 0);
        values.ShouldSimulatePhysics((flags & (1u << 6)) != 0);
        values.EnableTraceCollision((flags & (1u << 7)) != 0);
        values.ForceUseMovementComponentInNonGameWorld((flags & (1u << 8)) != 0);
        values.SetTransactional((flags & (1u << 9)) != 0);
        values.CreateFXSystem((flags & (1u << 10)) != 0);
        values.CreateWorldPartition((flags & (1u << 11)) != 0);
        values.EnableWorldPartitionStreaming((flags & (1u << 12)) != 0);
        nativeWorld->InitWorld(values);
    }

    /** Destroys only the registered engine context for the supplied private preview world. */
    void UnrealPrivateWorldAdapter::RetireWorldContext(void*, Terrain::Native::WorldHandle world)
    {
        auto* nativeWorld = static_cast<UWorld*>(world.GetOpaque());
        if (!nativeWorld || nativeWorld->WorldType != EWorldType::GamePreview || !GEngine)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private capture world context retirement failed, operation = validate, world = %p, worldType = %s, engineAvailable = %s",
                static_cast<void*>(nativeWorld),
                nativeWorld && nativeWorld->WorldType == EWorldType::GamePreview ? "GamePreview" : "Other",
                GEngine ? "true" : "false");
            std::terminate();
        }
        if (!GEngine->GetWorldContextFromWorld(nativeWorld))
        {
            return;
        }

        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Warn,
            "Private capture world context retirement initiated, world = %p",
            static_cast<void*>(nativeWorld));
        GEngine->DestroyWorldContext(nativeWorld);
        if (GEngine->GetWorldContextFromWorld(nativeWorld))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private capture world context retirement failed, operation = destroy, world = %p",
                static_cast<void*>(nativeWorld));
            std::terminate();
        }
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Warn,
            "Private capture world context destroyed and retirement acknowledged, world = %p, contextAvailable = false",
            static_cast<void*>(nativeWorld));
    }

    /** Forwards component update flags to the public Unreal world operation. */
    void UnrealPrivateWorldAdapter::UpdateWorldComponents(void*, Terrain::Native::WorldHandle world,
        bool rerunConstructionScripts, bool currentLevelOnly, void* contextObject)
    {
        auto* nativeWorld = static_cast<UWorld*>(world.GetOpaque());
        if (nativeWorld)
        {
            nativeWorld->UpdateWorldComponents(rerunConstructionScripts, currentLevelOnly,
                static_cast<FRegisterComponentContext*>(contextObject));
        }
    }

    /** Reads the authored atmosphere sun flag through Unreal's public directional component API. */
    bool UnrealPrivateWorldAdapter::IsAtmosphericSun(void*, Terrain::Native::ObjectHandleBase light)
    {
        const auto* nativeLight = Cast<UDirectionalLightComponent>(static_cast<const UObject*>(light.GetOpaque()));
        return nativeLight && nativeLight->IsUsedAsAtmosphereSunLight();
    }

    /** Formats the existing development record from native object paths and light state. */
    bool UnrealPrivateWorldAdapter::FormatDirectionalDiagnostic(void*, Terrain::Native::WorldHandle world,
        Terrain::Native::ObjectHandleBase level, Terrain::Native::ObjectHandleBase actor,
        Terrain::Native::ObjectHandleBase component, bool exclusivelyPrivate,
        bool registered, bool renderState, std::string& detail)
    {
        const auto* nativeWorld = static_cast<const UObject*>(world.GetOpaque());
        const auto* nativeLevel = static_cast<const UObject*>(level.GetOpaque());
        const auto* nativeActor = static_cast<const UObject*>(actor.GetOpaque());
        const auto* nativeComponent = Cast<UDirectionalLightComponent>(
            static_cast<const UObject*>(component.GetOpaque()));
        if (!nativeWorld || !nativeLevel || !nativeActor || !nativeComponent)
        {
            return false;
        }

        detail = "world = ";
        detail += TCHAR_TO_UTF8(*nativeWorld->GetPathName());
        detail += ", level = ";
        detail += TCHAR_TO_UTF8(*nativeLevel->GetPathName());
        detail += ", actor = ";
        detail += TCHAR_TO_UTF8(*nativeActor->GetPathName());
        detail += ", component = ";
        detail += TCHAR_TO_UTF8(*nativeComponent->GetPathName());
        detail += ", exclusivelyPrivate = ";
        detail += exclusivelyPrivate ? "true" : "false";
        detail += ", registered = ";
        detail += registered ? "true" : "false";
        detail += ", renderState = ";
        detail += renderState ? "true" : "false";
        detail += ", atmosphereSun = ";
        detail += nativeComponent->IsUsedAsAtmosphereSunLight() ? "true" : "false";
        detail += ", atmosphereSunIndex = ";
        detail += std::to_string(nativeComponent->GetAtmosphereSunLightIndex());
        detail += ", intensity = ";
        detail += std::to_string(nativeComponent->Intensity);
        detail += ", visible = ";
        detail += nativeComponent->GetVisibleFlag() ? "true" : "false";
        return true;
    }

    /** Resolves the native directional-light component class without global object discovery. */
    Terrain::Native::ClassHandle UnrealPrivateWorldAdapter::ResolveDirectionalLightClass(void*)
    {
        return Terrain::Native::ClassHandle::FromOpaque(UDirectionalLightComponent::StaticClass());
    }

    /** Applies visibility through the native scene-component operation. */
    void UnrealPrivateWorldAdapter::SetDirectionalLightVisibility(void*,
        Terrain::Native::ObjectHandleBase light, bool visible, bool propagateToChildren)
    {
        auto* nativeLight = Cast<UDirectionalLightComponent>(static_cast<UObject*>(light.GetOpaque()));
        if (nativeLight)
        {
            nativeLight->SetVisibility(visible, propagateToChildren);
        }
    }

    /** Applies the requested intensity through the native directional-light API. */
    void UnrealPrivateWorldAdapter::SetDirectionalLightIntensity(void*,
        Terrain::Native::ObjectHandleBase light, float intensity)
    {
        auto* nativeLight = Cast<UDirectionalLightComponent>(static_cast<UObject*>(light.GetOpaque()));
        if (nativeLight)
        {
            nativeLight->SetIntensity(intensity);
        }
    }

#endif

    /** Forwards neutral level observations to the existing shared implementation. */
    bool UnrealPrivateWorldAdapter::ReadLevelStateCallback(void*, Terrain::Native::ObjectHandleBase level,
        bool includeReadinessState, bool includeActorInitializationState,
        Terrain::Native::PrivateWorldAccess::BasicLevelState& state)
    {
        return ReadLevelState(level, includeReadinessState, includeActorInitializationState, state);
    }

    /** Forwards world teardown observation to the existing shared implementation. */
    bool UnrealPrivateWorldAdapter::IsWorldTearingDownCallback(void*, Terrain::Native::WorldHandle world)
    {
        return IsWorldTearingDown(world);
    }

    /** Forwards neutral component observations to the existing shared implementation. */
    bool UnrealPrivateWorldAdapter::ReadComponentStateCallback(void*,
        Terrain::Native::ObjectHandleBase component, bool includeRenderState,
        bool renderStateWhenUnregistered, Terrain::Native::PrivateWorldAccess::BasicComponentState& state)
    {
        return ReadComponentState(component, includeRenderState, renderStateWhenUnregistered, state);
    }

    /** Forwards borrowed component owner observation to the existing shared implementation. */
    Terrain::Native::ObjectHandleBase UnrealPrivateWorldAdapter::GetComponentOwnerCallback(
        void*, Terrain::Native::ObjectHandleBase component)
    {
        return GetComponentOwner(component);
    }

    /** Forwards actor initialization observation to the existing shared implementation. */
    bool UnrealPrivateWorldAdapter::IsActorInitializedCallback(void*, Terrain::Native::ObjectHandleBase actor)
    {
        return IsActorInitialized(actor);
    }

    /** Forwards component initialization observation to the existing shared implementation. */
    bool UnrealPrivateWorldAdapter::HasComponentBeenInitializedCallback(
        void*, Terrain::Native::ObjectHandleBase component)
    {
        return HasComponentBeenInitialized(component);
    }

    /** Forwards template and archetype observation to the existing shared implementation. */
    bool UnrealPrivateWorldAdapter::IsTemplateOrArchetypeCallback(
        void*, Terrain::Native::ObjectHandleBase object)
    {
        return IsTemplateOrArchetype(object);
    }

    /** Forwards synchronous borrowed level actor enumeration to the existing shared implementation. */
    bool UnrealPrivateWorldAdapter::EnumerateLevelActorsCallback(void*,
        Terrain::Native::ObjectHandleBase level, Terrain::Native::PrivateWorldAccess::ActorVisitor visitor,
        void* visitorContext)
    {
        return EnumerateLevelActors(level, visitor, visitorContext);
    }

    /** Forwards synchronous borrowed actor component enumeration to the existing shared implementation. */
    bool UnrealPrivateWorldAdapter::EnumerateActorComponentsCallback(void*,
        Terrain::Native::ObjectHandleBase actor, Terrain::Native::PrivateWorldAccess::ComponentVisitor visitor,
        void* visitorContext)
    {
        return EnumerateActorComponents(actor, visitor, visitorContext);
    }

    /** Forwards native target grid replacement to the existing shared implementation. */
    void UnrealPrivateWorldAdapter::ReplaceStreamingSourceTargetGridsCallback(void*,
        Terrain::Native::ObjectHandleBase source, const Terrain::Native::NativeNameIdentity* targetGrids,
        std::size_t targetGridCount)
    {
        ReplaceStreamingSourceTargetGrids(source, targetGrids, targetGridCount);
    }

    /** Forwards native shape replacement to the existing shared implementation. */
    void UnrealPrivateWorldAdapter::ReplaceStreamingSourceShapeCallback(void*,
        Terrain::Native::ObjectHandleBase source, bool useGridLoadingRange, float radius)
    {
        ReplaceStreamingSourceShape(source, useGridLoadingRange, radius);
    }

    /** Forwards native Include behavior selection to the existing shared implementation. */
    void UnrealPrivateWorldAdapter::SetStreamingSourceIncludeBehaviorCallback(
        void*, Terrain::Native::ObjectHandleBase source)
    {
        SetStreamingSourceIncludeBehavior(source);
    }

    /** Forwards native source enablement to the existing shared implementation. */
    void UnrealPrivateWorldAdapter::EnableStreamingSourceCallback(
        void*, Terrain::Native::ObjectHandleBase source)
    {
        EnableStreamingSource(source);
    }

    /** Forwards native source enabled observation to the existing shared implementation. */
    bool UnrealPrivateWorldAdapter::IsStreamingSourceEnabledCallback(
        void*, Terrain::Native::ObjectHandleBase source)
    {
        return IsStreamingSourceEnabled(source);
    }

    /** Forwards directional light intensity observation to the existing shared implementation. */
    float UnrealPrivateWorldAdapter::GetDirectionalLightIntensityCallback(
        void*, Terrain::Native::ObjectHandleBase light)
    {
        return GetDirectionalLightIntensity(light);
    }

    /** Forwards directional light visibility observation to the existing shared implementation. */
    bool UnrealPrivateWorldAdapter::IsDirectionalLightVisibleCallback(
        void*, Terrain::Native::ObjectHandleBase light)
    {
        return IsDirectionalLightVisible(light);
    }

    /** Forwards runtime cell HLOD observation to the existing shared implementation. */
    bool UnrealPrivateWorldAdapter::IsRuntimeCellHlodCallback(
        void*, Terrain::Native::ObjectHandleBase cell)
    {
        return IsRuntimeCellHlod(cell);
    }

    /** Forwards synchronous reflected cell field enumeration to the existing shared implementation. */
    bool UnrealPrivateWorldAdapter::EnumerateRuntimeCellFieldsCallback(void*,
        Terrain::Native::ObjectHandleBase cell,
        Terrain::Native::PrivateWorldAccess::RuntimeCellFieldVisitor visitor, void* visitorContext)
    {
        return EnumerateRuntimeCellFields(cell, visitor, visitorContext);
    }

    /** Forwards reflected property facts observation to the existing shared implementation. */
    bool UnrealPrivateWorldAdapter::ReadRuntimeCellPropertyFactsCallback(
        void*, void* field, Terrain::Native::RuntimeCellPropertyFacts& facts)
    {
        return ReadRuntimeCellPropertyFacts(field, facts);
    }

    /** Forwards accepted reflected property access to the existing shared implementation. */
    Terrain::Native::ObjectHandleBase UnrealPrivateWorldAdapter::GetRuntimeCellPropertyObjectCallback(
        void*, Terrain::Native::ObjectHandleBase cell, void* property)
    {
        return GetRuntimeCellPropertyObject(cell, property);
    }

    /** Forwards runtime cell package name observation to the existing shared implementation. */
    Terrain::Native::NativeNameIdentity UnrealPrivateWorldAdapter::GetRuntimeCellPackageNameCallback(
        void*, Terrain::Native::ObjectHandleBase cell)
    {
        return GetRuntimeCellPackageName(cell);
    }

    /** Forwards borrowed persistent level observation to the existing shared implementation. */
    Terrain::Native::ObjectHandleBase UnrealPrivateWorldAdapter::GetPersistentLevelCallback(
        void*, Terrain::Native::WorldHandle world)
    {
        return GetPersistentLevel(world);
    }

    /** Forwards borrowed outer observation to the existing shared implementation. */
    Terrain::Native::ObjectHandleBase UnrealPrivateWorldAdapter::GetOuterCallback(
        void*, Terrain::Native::ObjectHandleBase object)
    {
        return GetOuter(object);
    }

    /** Advances the validated subsystem through its existing native secondary interface. */
    void UnrealPrivateWorldAdapter::AdvancePartition(void* nativeFunction,
        Terrain::Native::WorldPartitionSubsystemHandle subsystem)
    {
        auto* nativeSubsystem = static_cast<::UWorldPartitionSubsystem*>(subsystem.GetOpaque());
        auto* streamingInterface = static_cast<::IStreamingWorldSubsystemInterface*>(nativeSubsystem);
        using UpdatePartition = void(__fastcall*)(::IStreamingWorldSubsystemInterface*);
        reinterpret_cast<UpdatePartition>(nativeFunction)(streamingInterface);
    }

    /** Constructs the genuine unset timeout and calls the native UWorld overload. */
    void UnrealPrivateWorldAdapter::AdvanceLevels(void* nativeFunction, Terrain::Native::WorldHandle world)
    {
        static_assert(sizeof(TOptional<const UE::FTimeout>) == 24);
        using UpdateLevels = void(::UWorld*, const TOptional<const UE::FTimeout>&);
        const TOptional<const UE::FTimeout> timeout;
        reinterpret_cast<UpdateLevels*>(nativeFunction)(static_cast<::UWorld*>(world.GetOpaque()), timeout);
    }

    /** Translates the visibility request to the established native enum overload. */
    void UnrealPrivateWorldAdapter::FlushVisibility(void* nativeFunction, Terrain::Native::WorldHandle world)
    {
        using Flush = void(::UWorld*, EFlushLevelStreamingType);
        reinterpret_cast<Flush*>(nativeFunction)(static_cast<::UWorld*>(world.GetOpaque()),
            EFlushLevelStreamingType::Visibility);
    }

    /** Copies only the native observations requested by the caller. */
    bool UnrealPrivateWorldAdapter::ReadLevelState(Terrain::Native::ObjectHandleBase level,
        bool includeReadinessState, bool includeActorInitializationState,
        Terrain::Native::PrivateWorldAccess::BasicLevelState& state)
    {
        const auto* nativeLevel = static_cast<const ::ULevel*>(level.GetOpaque());
        if (!nativeLevel)
        {
            return false;
        }

        if (includeReadinessState)
        {
            state.ComponentsRegistered = nativeLevel->bAreComponentsCurrentlyRegistered != 0;
            state.Visible = nativeLevel->bIsVisible != 0;
        }

        if (includeActorInitializationState)
        {
            state.ActorInitializationComplete = nativeLevel->IsFinishedRouteActorInitialization();
        }

        return true;
    }

    /** Invokes unrestricted native actor routing with the established zero actor limit. */
    void UnrealPrivateWorldAdapter::RouteActorInitialization(void* nativeFunction,
        Terrain::Native::ObjectHandleBase level)
    {
        using RouteActors = void(::ULevel*, std::int32_t);
        reinterpret_cast<RouteActors*>(nativeFunction)(static_cast<::ULevel*>(level.GetOpaque()), 0);
    }

    /** Reads the native teardown state used to gate component creation. */
    bool UnrealPrivateWorldAdapter::IsWorldTearingDown(Terrain::Native::WorldHandle world)
    {
        const auto* nativeWorld = static_cast<const ::UWorld*>(world.GetOpaque());
        return !nativeWorld || nativeWorld->bIsTearingDown != 0;
    }

    /** Returns the world persistent level without extending its native lifetime. */
    Terrain::Native::ObjectHandleBase UnrealPrivateWorldAdapter::GetPersistentLevel(
        Terrain::Native::WorldHandle world)
    {
        const auto* nativeWorld = static_cast<const ::UWorld*>(world.GetOpaque());
        return Terrain::Native::ObjectHandleBase::FromOpaque(nativeWorld->PersistentLevel);
    }

    /** Copies native component registration and render-state predicates. */
    bool UnrealPrivateWorldAdapter::ReadComponentState(Terrain::Native::ObjectHandleBase component,
        bool includeRenderState, bool renderStateWhenUnregistered,
        Terrain::Native::PrivateWorldAccess::BasicComponentState& state)
    {
        const auto* nativeComponent = static_cast<const ::UActorComponent*>(component.GetOpaque());
        if (!nativeComponent)
        {
            return false;
        }

        state.Registered = nativeComponent->IsRegistered();
        if (includeRenderState && (renderStateWhenUnregistered || state.Registered))
        {
            state.RenderStateCreated = nativeComponent->IsRenderStateCreated();
        }

        return true;
    }

    /** Returns the native actor component's borrowed owner identity. */
    Terrain::Native::ObjectHandleBase UnrealPrivateWorldAdapter::GetComponentOwner(
        Terrain::Native::ObjectHandleBase component)
    {
        const auto* nativeComponent = static_cast<const ::UActorComponent*>(component.GetOpaque());
        return Terrain::Native::ObjectHandleBase::FromOpaque(nativeComponent->GetOwner());
    }

    /** Reads the original native actor initialization predicate. */
    bool UnrealPrivateWorldAdapter::IsActorInitialized(Terrain::Native::ObjectHandleBase actor)
    {
        const auto* nativeActor = static_cast<const ::AActor*>(actor.GetOpaque());
        return nativeActor->IsActorInitialized();
    }

    /** Reads the original native component initialization predicate. */
    bool UnrealPrivateWorldAdapter::HasComponentBeenInitialized(Terrain::Native::ObjectHandleBase component)
    {
        const auto* nativeComponent = static_cast<const ::UActorComponent*>(component.GetOpaque());
        return nativeComponent->HasBeenInitialized();
    }

    /** Reads the native directional-light intensity value. */
    float UnrealPrivateWorldAdapter::GetDirectionalLightIntensity(Terrain::Native::ObjectHandleBase light)
    {
        return static_cast<::UDirectionalLightComponent*>(light.GetOpaque())->Intensity;
    }

    /** Reads the existing native visibility field. */
    bool UnrealPrivateWorldAdapter::IsDirectionalLightVisible(Terrain::Native::ObjectHandleBase light)
    {
        return static_cast<::UDirectionalLightComponent*>(light.GetOpaque())->GetVisibleFlag();
    }

    /** Returns the native object's immediate borrowed outer identity. */
    Terrain::Native::ObjectHandleBase UnrealPrivateWorldAdapter::GetOuter(
        Terrain::Native::ObjectHandleBase object)
    {
        const auto* nativeObject = static_cast<const ::UObject*>(object.GetOpaque());
        return Terrain::Native::ObjectHandleBase::FromOpaque(nativeObject->GetOuter());
    }

    /** Checks the original class-default-object and archetype flag combination. */
    bool UnrealPrivateWorldAdapter::IsTemplateOrArchetype(Terrain::Native::ObjectHandleBase object)
    {
        const auto* nativeObject = static_cast<const ::UObject*>(object.GetOpaque());
        return nativeObject->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject);
    }

    /** Visits actors in native level-array order and stops at the first rejected visitor call. */
    bool UnrealPrivateWorldAdapter::EnumerateLevelActors(Terrain::Native::ObjectHandleBase level,
        Terrain::Native::PrivateWorldAccess::ActorVisitor visitor, void* visitorContext)
    {
        const auto* nativeLevel = static_cast<const ::ULevel*>(level.GetOpaque());
        if (!nativeLevel || !visitor)
        {
            return false;
        }

        for (const auto& actorReference : nativeLevel->Actors)
        {
            const auto* nativeActor = actorReference.Get();
            if (!visitor(visitorContext, Terrain::Native::ObjectHandleBase::FromOpaque(
                const_cast<::AActor*>(nativeActor))))
            {
                return false;
            }
        }

        return true;
    }

    /** Visits components in the native actor component set's existing iteration order. */
    bool UnrealPrivateWorldAdapter::EnumerateActorComponents(Terrain::Native::ObjectHandleBase actor,
        Terrain::Native::PrivateWorldAccess::ComponentVisitor visitor, void* visitorContext)
    {
        const auto* nativeActor = static_cast<const ::AActor*>(actor.GetOpaque());
        if (!nativeActor || !visitor)
        {
            return false;
        }

        for (::UActorComponent* nativeComponent : const_cast<::AActor*>(nativeActor)->GetComponents())
        {
            if (!visitor(visitorContext, Terrain::Native::ObjectHandleBase::FromOpaque(nativeComponent)))
            {
                return false;
            }
        }

        return true;
    }

    /** Replaces native target grids using the exact neutral FName identities and order. */
    void UnrealPrivateWorldAdapter::ReplaceStreamingSourceTargetGrids(
        Terrain::Native::ObjectHandleBase source,
        const Terrain::Native::NativeNameIdentity* targetGrids, std::size_t targetGridCount)
    {
        auto* nativeSource = static_cast<::UWorldPartitionStreamingSourceComponent*>(source.GetOpaque());
        nativeSource->TargetGrids.Reset();
        for (std::size_t index = 0; index < targetGridCount; ++index)
        {
            const auto& grid = targetGrids[index];
            nativeSource->TargetGrids.Add(::FName::CreateFromDisplayId(
                ::FNameEntryId::FromUnstableInt(grid.ComparisonIndex), grid.Number));
        }
    }

    /** Resets native shapes and appends one default-constructed shape with the supplied settings. */
    void UnrealPrivateWorldAdapter::ReplaceStreamingSourceShape(Terrain::Native::ObjectHandleBase source,
        bool useGridLoadingRange, float radius)
    {
        auto* nativeSource = static_cast<::UWorldPartitionStreamingSourceComponent*>(source.GetOpaque());
        nativeSource->Shapes.Reset();
        ::FStreamingSourceShape shape;
        shape.bUseGridLoadingRange = useGridLoadingRange;
        shape.Radius = radius;
        nativeSource->Shapes.Add(shape);
    }

    /** Writes the existing Include source target behavior. */
    void UnrealPrivateWorldAdapter::SetStreamingSourceIncludeBehavior(Terrain::Native::ObjectHandleBase source)
    {
        auto* nativeSource = static_cast<::UWorldPartitionStreamingSourceComponent*>(source.GetOpaque());
        nativeSource->TargetBehavior = ::EStreamingSourceTargetBehavior::Include;
    }

    /** Invokes the existing native streaming-source enable operation. */
    void UnrealPrivateWorldAdapter::EnableStreamingSource(Terrain::Native::ObjectHandleBase source)
    {
        static_cast<::UWorldPartitionStreamingSourceComponent*>(source.GetOpaque())->EnableStreamingSource();
    }

    /** Reads the native streaming-source enabled predicate. */
    bool UnrealPrivateWorldAdapter::IsStreamingSourceEnabled(Terrain::Native::ObjectHandleBase source)
    {
        return static_cast<::UWorldPartitionStreamingSourceComponent*>(source.GetOpaque())->IsStreamingSourceEnabled();
    }

    /** Constructs the native fence in the storage owned by PrivateWorldNative. */
    void UnrealPrivateWorldAdapter::ConstructRenderFence(void* nativeFunction, void* storage)
    {
        static_assert(sizeof(::FRenderCommandFence) == 8 && alignof(::FRenderCommandFence) == 8);
        static_assert(sizeof(::FRenderCommandFence) <= 32);
        static_assert(alignof(::FRenderCommandFence) <= alignof(std::max_align_t));
        using ConstructFence = void(void*);
        reinterpret_cast<ConstructFence*>(nativeFunction)(storage);
    }

    /** Destroys the native fence at the established retirement point. */
    void UnrealPrivateWorldAdapter::DestroyRenderFence(void* nativeFunction, void* storage)
    {
        using DestroyFence = void(void*);
        reinterpret_cast<DestroyFence*>(nativeFunction)(storage);
    }

    /** Begins the fence after the existing cleanup submissions. */
    void UnrealPrivateWorldAdapter::BeginRenderFence(void* nativeFunction, void* storage, std::int32_t syncDepth)
    {
        using BeginFence = void(void*, std::int32_t);
        reinterpret_cast<BeginFence*>(nativeFunction)(storage, syncDepth);
    }

    /** Polls the native fence without introducing a wait. */
    bool UnrealPrivateWorldAdapter::PollRenderFence(void* nativeFunction, const void* storage)
    {
        using PollFence = bool(const void*);
        return reinterpret_cast<PollFence*>(nativeFunction)(storage);
    }

    /** Performs the existing explicit shutdown wait. */
    void UnrealPrivateWorldAdapter::WaitRenderFence(void* nativeFunction, const void* storage, bool flush)
    {
        using WaitFence = void(const void*, bool);
        reinterpret_cast<WaitFence*>(nativeFunction)(storage, flush);
    }

    /** Constructs query context and TArray storage, calls the native array-reference ABI, and visits results. */
    bool UnrealPrivateWorldAdapter::QueryRuntimeCellCandidates(void* queryFunctionAddress,
        void* querySourceConstructorAddress, void* querySourceDestructorAddress,
        void* createStreamingContextAddress, Terrain::Native::WorldHandle world,
        Terrain::Native::ObjectHandleBase streamingPolicy,
        const Terrain::Native::RuntimeCellQueryDescription& query,
        Terrain::Native::PrivateWorldAccess::RuntimeCellCandidateVisitor visitor,
        void* visitorContext, std::size_t& candidateCount)
    {
        using CreateContext = ::FWorldPartitionStreamingContext*(__fastcall*)(
            ::FWorldPartitionStreamingContext*, const ::UWorld*);
        alignas(::FWorldPartitionStreamingContext) std::byte contextStorage[sizeof(::FWorldPartitionStreamingContext)]{};
        const auto createContext = reinterpret_cast<CreateContext>(createStreamingContextAddress);
        auto* streamingContext = createContext(
            reinterpret_cast<::FWorldPartitionStreamingContext*>(contextStorage),
            static_cast<const ::UWorld*>(world.GetOpaque()));
        if (!streamingContext || !streamingContext->IsValid())
        {
            return false;
        }

        return RunRuntimeCellQuery(queryFunctionAddress, querySourceConstructorAddress,
            querySourceDestructorAddress, streamingPolicy, query, streamingContext,
            visitor, visitorContext, candidateCount);
    }

    /** Owns the query-source constructor/destructor pair during native candidate visitation. */
    bool UnrealPrivateWorldAdapter::RunRuntimeCellQuery(void* queryFunctionAddress,
        void* querySourceConstructorAddress, void* querySourceDestructorAddress,
        Terrain::Native::ObjectHandleBase streamingPolicy,
        const Terrain::Native::RuntimeCellQueryDescription& query,
        void* streamingContext,
        Terrain::Native::PrivateWorldAccess::RuntimeCellCandidateVisitor visitor,
        void* visitorContext, std::size_t& candidateCount)
    {
        TArray<::FWorldPartitionStreamingQuerySource> querySources;
        const int32 querySourceIndex = querySources.AddUninitialized(1);
        auto* querySource = &querySources[querySourceIndex];
        using QuerySourceConstructor = void*(void*);
        using QuerySourceDestructor = void(void*);
        const auto constructQuerySource = reinterpret_cast<QuerySourceConstructor*>(querySourceConstructorAddress);
        const auto destroyQuerySource = reinterpret_cast<QuerySourceDestructor*>(querySourceDestructorAddress);
        void* constructedQuerySource = constructQuerySource(querySource);
        ON_SCOPE_EXIT
        {
            destroyQuerySource(querySource);
            querySources.SetNumUnsafeInternal(0);
        };

        if (constructedQuerySource != querySource)
        {
            return false;
        }

        ConfigureRuntimeCellQuerySource(querySource, query);
        using Query = bool(__fastcall*)(const ::UWorldPartitionStreamingPolicy*,
            const TArray<::FWorldPartitionStreamingQuerySource>&, TArray<const ::IWorldPartitionCell*>&);
        const auto queryFunction = reinterpret_cast<Query>(queryFunctionAddress);
        TArray<const ::IWorldPartitionCell*> candidates;
        if (!queryFunction(static_cast<const ::UWorldPartitionStreamingPolicy*>(streamingPolicy.GetOpaque()),
                querySources, candidates))
        {
            return false;
        }

        candidateCount = static_cast<std::size_t>(candidates.Num());
        for (const ::IWorldPartitionCell* candidate : candidates)
        {
            Terrain::Native::RuntimeCellCandidate observation;
            observation.Cell = Terrain::Native::ObjectHandleBase::FromOpaque(
                const_cast<::IWorldPartitionCell*>(candidate));
            if (!candidate || !visitor(visitorContext, observation, streamingContext))
            {
                return false;
            }
        }

        return true;
    }

    /** Configures the native query source without applying candidate eligibility policy. */
    void UnrealPrivateWorldAdapter::ConfigureRuntimeCellQuerySource(void* querySource,
        const Terrain::Native::RuntimeCellQueryDescription& query)
    {
        auto& nativeQuery = *static_cast<::FWorldPartitionStreamingQuerySource*>(querySource);
        nativeQuery.Location = FVector(query.SourcePosition[0], query.SourcePosition[1], query.SourcePosition[2]);
        nativeQuery.Radius = query.Radius;
        nativeQuery.bUseGridLoadingRange = false;
        nativeQuery.bDataLayersOnly = false;
        nativeQuery.bSpatialQuery = true;
        nativeQuery.TargetBehavior = ::EStreamingSourceTargetBehavior::Include;
        for (std::size_t index = 0; index < query.TargetGridCount; ++index)
        {
            const auto& grid = query.TargetGrids[index];
            nativeQuery.TargetGrids.Add(::FName::CreateFromDisplayId(
                ::FNameEntryId::FromUnstableInt(grid.ComparisonIndex), grid.Number));
        }

        for (std::size_t index = 0; index < query.DataLayerCount; ++index)
        {
            const auto& layer = query.DataLayers[index];
            nativeQuery.DataLayers.Add(::FName::CreateFromDisplayId(
                ::FNameEntryId::FromUnstableInt(layer.ComparisonIndex), layer.Number));
        }

        ::FStreamingSourceShape shape;
        shape.bUseGridLoadingRange = false;
        shape.Radius = query.Radius;
        nativeQuery.Shapes.Add(shape);
    }

    /** Reads the runtime cell's source-declared HLOD flag through its UE interface. */
    bool UnrealPrivateWorldAdapter::IsRuntimeCellHlod(Terrain::Native::ObjectHandleBase cell)
    {
        const auto* interfaceCell = static_cast<const ::IWorldPartitionCell*>(cell.GetOpaque());
        const auto* nativeCell = static_cast<const ::UWorldPartitionRuntimeCell*>(interfaceCell);
        return nativeCell->GetIsHLOD();
    }

    /** Copies actual streaming bounds while keeping the admitted field displacement caller-owned. */
    bool UnrealPrivateWorldAdapter::ReadRuntimeCellBounds(std::size_t dataOffset,
        Terrain::Native::ObjectHandleBase cell, Terrain::Native::RuntimeCellBounds& bounds)
    {
        bounds = {};
        if (!dataOffset || !cell)
        {
            return false;
        }

        const auto* interfaceCell = static_cast<const ::IWorldPartitionCell*>(cell.GetOpaque());
        const auto* nativeCell = static_cast<const ::UWorldPartitionRuntimeCell*>(interfaceCell);
        const auto* dataField = reinterpret_cast<const TObjectPtr<::UWorldPartitionRuntimeCellData>*>(
            reinterpret_cast<const std::byte*>(nativeCell) + dataOffset);
        const auto* cellData = dataField->Get();
        if (!cellData)
        {
            return false;
        }

        const ::FBox nativeBounds = cellData->GetStreamingBounds();
        bounds.Valid = nativeBounds.IsValid != 0;
        bounds.Minimum = {nativeBounds.Min.X, nativeBounds.Min.Y, nativeBounds.Min.Z};
        bounds.Maximum = {nativeBounds.Max.X, nativeBounds.Max.Y, nativeBounds.Max.Z};
        return true;
    }

    /** Visits native fields in class and linked-property order, copying only field name identity. */
    bool UnrealPrivateWorldAdapter::EnumerateRuntimeCellFields(Terrain::Native::ObjectHandleBase cell,
        Terrain::Native::PrivateWorldAccess::RuntimeCellFieldVisitor visitor, void* visitorContext)
    {
        if (!cell || !visitor)
        {
            return false;
        }

        const auto* interfaceCell = static_cast<const ::IWorldPartitionCell*>(cell.GetOpaque());
        const auto* nativeCell = static_cast<const ::UWorldPartitionRuntimeCell*>(interfaceCell);
        for (const ::UStruct* currentType = nativeCell->GetClass(); currentType;
            currentType = currentType->GetSuperStruct())
        {
            for (::FField* field = currentType->ChildProperties; field; field = field->Next)
            {
                const ::FName fieldName = field->NamePrivate;
                const auto comparisonIndex = fieldName.GetComparisonIndex().ToUnstableInt();
                const auto number = fieldName.GetNumber();
                Terrain::Native::NativeNameIdentity name;
                if (comparisonIndex <= static_cast<std::uint32_t>((std::numeric_limits<std::int32_t>::max)()) &&
                    number >= 0)
                {
                    name = {static_cast<std::int32_t>(comparisonIndex), static_cast<std::uint32_t>(number)};
                }

                if (!visitor(visitorContext, name, field))
                {
                    return false;
                }
            }
        }

        return true;
    }

    /** Copies object-property ABI and type facts without applying shared acceptance rules. */
    bool UnrealPrivateWorldAdapter::ReadRuntimeCellPropertyFacts(void* field,
        Terrain::Native::RuntimeCellPropertyFacts& facts)
    {
        facts = {};
        if (!field)
        {
            return false;
        }

        auto* objectProperty = ::CastField<::FObjectPropertyBase>(static_cast<::FField*>(field));
        if (!objectProperty)
        {
            return true;
        }

        facts.IsObjectProperty = true;
        facts.ArrayDimension = objectProperty->ArrayDim;
        facts.ElementSize = static_cast<std::size_t>(objectProperty->GetElementSize());
        facts.Property = objectProperty;
        if (!objectProperty->PropertyClass)
        {
            return true;
        }

        facts.PropertyClass = Terrain::Native::ClassHandle::FromOpaque(objectProperty->PropertyClass);
        const ::FName propertyClassName = objectProperty->PropertyClass->GetFName();
        const auto comparisonIndex = propertyClassName.GetComparisonIndex().ToUnstableInt();
        const auto number = propertyClassName.GetNumber();
        if (comparisonIndex <= static_cast<std::uint32_t>((std::numeric_limits<std::int32_t>::max)()) && number >= 0)
        {
            facts.PropertyClassName = {static_cast<std::int32_t>(comparisonIndex),
                static_cast<std::uint32_t>(number)};
        }

        return true;
    }

    /** Reads one property value after MiniMapLib has accepted the native property facts. */
    Terrain::Native::ObjectHandleBase UnrealPrivateWorldAdapter::GetRuntimeCellPropertyObject(
        Terrain::Native::ObjectHandleBase cell, void* property)
    {
        const auto* interfaceCell = static_cast<const ::IWorldPartitionCell*>(cell.GetOpaque());
        const auto* nativeCell = static_cast<const ::UWorldPartitionRuntimeCell*>(interfaceCell);
        const auto* objectProperty = static_cast<const ::FObjectPropertyBase*>(property);
        return Terrain::Native::ObjectHandleBase::FromOpaque(objectProperty->GetObjectPropertyValue_InContainer(nativeCell));
    }

    /** Copies the native cell package name while preserving signed-index rejection. */
    Terrain::Native::NativeNameIdentity UnrealPrivateWorldAdapter::GetRuntimeCellPackageName(
        Terrain::Native::ObjectHandleBase cell)
    {
        const auto* nativeCell = static_cast<const ::IWorldPartitionCell*>(cell.GetOpaque());
        const ::FName packageName = nativeCell->GetLevelPackageName();
        const auto comparisonIndex = packageName.GetComparisonIndex().ToUnstableInt();
        const auto number = packageName.GetNumber();
        if (comparisonIndex > static_cast<std::uint32_t>((std::numeric_limits<std::int32_t>::max)()) || number < 0)
        {
            return {};
        }

        return {static_cast<std::int32_t>(comparisonIndex), static_cast<std::uint32_t>(number)};
    }

}
