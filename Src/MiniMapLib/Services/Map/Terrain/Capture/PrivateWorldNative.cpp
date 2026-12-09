// Bridges private streaming, actor routing, diagnostics and render-fence ownership through genuine UE types.
#if defined(MODLOADER_CLIENT_BUILD)
#include <MiniMapLib/Services/Map/Native/PrivateStreamingUEConfiguration.h>
#include "CoreMinimal.h"
#include "Engine/Level.h"
#include "Engine/LevelStreaming.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Components/ActorComponent.h"
#include "Components/WorldPartitionStreamingSourceComponent.h"
#include "WorldPartition/WorldPartitionSubsystem.h"
#include "WorldPartition/WorldPartition.h"
#include "WorldPartition/WorldPartitionStreamingSource.h"
#include "WorldPartition/WorldPartitionRuntimeCell.h"
#include "WorldPartition/WorldPartitionRuntimeCellInterface.h"
#include "WorldPartition/WorldPartitionRuntimeHash.h"
#include "WorldPartition/DataLayer/DataLayerInstance.h"
#include "WorldPartition/HLOD/HLODRuntimeSubsystem.h"
#include "UObject/UnrealType.h"
#include "Misc/Timeout.h"
#include "Misc/ScopeExit.h"
#include "RenderCommandFence.h"
#include "PrivateWorldNative.h"
#include <MiniMapLib/Services/Map/Terrain/Capture/PrivateStreamingDefinition.h>
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
#include <utility>
#endif
#include <exception>
#include <algorithm>
#include <cstddef>
#include <chrono>
#include <cmath>
#include <limits>

namespace Services::Map::Terrain::Capture
{
    /** Uses actual constructor/destructor bindings on storage for the genuine FRenderCommandFence type. */
    struct PrivateWorldNative::State final
    {
        alignas(FRenderCommandFence) std::byte Storage[sizeof(FRenderCommandFence)]{};
        bool Active = false;
        static_assert(sizeof(FRenderCommandFence) == 8 && alignof(FRenderCommandFence) == 8);
        static_assert(sizeof(ULevel) == 1008 && offsetof(ULevel, OwningWorld) == 192);
        static_assert(offsetof(ULevel, Actors) == 160 && sizeof(UActorComponent) == 184);
        static_assert(sizeof(TOptional<const UE::FTimeout>) == 24);
        static_assert(UE_WITH_REMOTE_OBJECT_HANDLE == 0 && UE_ENABLE_ARRAY_SLACK_TRACKING == 0);
    };

    /** Does not construct a native fence until submissions actually exist. */
    PrivateWorldNative::PrivateWorldNative(Native::PrivateWorldAccess access)
        : _access(access), _state(std::make_unique<State>())
    {
    }

    /** Stores the existing host binding group without touching active native work. */
    void PrivateWorldNative::SetAccess(Native::PrivateWorldAccess access) noexcept
    {
        _access = access;
    }

    /** Prevents silent release of an unretired native task/fence reference. */
    PrivateWorldNative::~PrivateWorldNative()
    {
        if (_state->Active)
            std::terminate();
    }

    /** Converts the validated complete subsystem to the receiver expected by the resolved virtual entry. */
    void PrivateWorldNative::AdvancePartition(Native::WorldPartitionSubsystemHandle subsystem) const
    {
        auto* nativeSubsystem = static_cast<::UWorldPartitionSubsystem*>(subsystem.GetOpaque());
        auto* streamingInterface = static_cast<::IStreamingWorldSubsystemInterface*>(nativeSubsystem);
        using UpdatePartition = void(::IStreamingWorldSubsystemInterface*);
        reinterpret_cast<UpdatePartition*>(_access.UpdatePartition)(streamingInterface);
    }

    /** Restores the exact native overload at the isolated ABI boundary. */
    void PrivateWorldNative::AdvanceLevels(Native::WorldHandle world) const
    {
        using Update = void(::UWorld*, const TOptional<const UE::FTimeout>&);
        const TOptional<const UE::FTimeout> timeout;
        reinterpret_cast<Update*>(_access.UpdateLevels)(
            static_cast<::UWorld*>(world.GetOpaque()), timeout);
    }

    /** Requests only native per-world visibility drainage after observed private package requests were waited. */
    void PrivateWorldNative::FlushVisibility(Native::WorldHandle world) const
    {
        using Flush = void(::UWorld*, EFlushLevelStreamingType);
        reinterpret_cast<Flush*>(_access.FlushVisibility)(
            static_cast<::UWorld*>(world.GetOpaque()), EFlushLevelStreamingType::Visibility);
    }

    /** Visibility is checked together with completed registration, never as a completion-only shortcut. */
    bool PrivateWorldNative::IsLevelReady(Native::ObjectHandleBase level) const
    {
        const auto* nativeLevel = static_cast<const ULevel*>(level.GetOpaque());
        // Native AddToWorld destroys its async registration context before completing visibility.
        return nativeLevel && nativeLevel->bAreComponentsCurrentlyRegistered && nativeLevel->bIsVisible;
    }

    /** Runs unrestricted native actor routing for an eligible level and reads its completion state. */
    bool PrivateWorldNative::RouteActorInitialization(Native::ObjectHandleBase level) const
    {
        auto* nativeLevel = static_cast<ULevel*>(level.GetOpaque());
        if (!nativeLevel)
            return false;
        if (nativeLevel->IsFinishedRouteActorInitialization())
            return true;
        using Route = void(::ULevel*, std::int32_t);
        const auto route = reinterpret_cast<Route*>(_access.RouteActorInitialize);
        // UE treats a nonpositive count as full processing. BeginPlay remains gated by the owning world.
        route(nativeLevel, 0);
        return nativeLevel->IsFinishedRouteActorInitialization();
    }

    /** Reads only ULevel's native routing completion state. */
    bool PrivateWorldNative::IsActorInitializationComplete(Native::ObjectHandleBase level) const
    {
        const auto* nativeLevel = static_cast<const ULevel*>(level.GetOpaque());
        return nativeLevel && nativeLevel->IsFinishedRouteActorInitialization();
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Collects initialized-state counts and copied directional-light values without changing components. */
    PrivateWorldNative::ActorInitializationDiagnostics
        PrivateWorldNative::GetActorInitializationDiagnostics(Native::ObjectHandleBase level,
            Native::WorldHandle privateWorld) const
    {
        ActorInitializationDiagnostics diagnostics;
        const auto* nativeLevel = static_cast<const ULevel*>(level.GetOpaque());
        if (!nativeLevel)
            return diagnostics;
        const auto* nativePrivateWorld = static_cast<const UWorld*>(privateWorld.GetOpaque());
        const auto directionalLightClass = _access.ResolveDirectionalLightClass(_access.Context);
        diagnostics.DirectionalLightTypeResolved = static_cast<bool>(directionalLightClass);
        std::vector<Native::ObjectHandleBase> ownedComponents;
        for (const auto& actorReference : nativeLevel->Actors)
        {
            const AActor* nativeActor = actorReference.Get();
            if (!nativeActor)
                continue;
            ++diagnostics.ActorCount;
            if (nativeActor->IsActorInitialized())
                ++diagnostics.InitializedActorCount;
            ownedComponents.clear();
            AppendOwnedComponents(nativeActor, ownedComponents);
            for (const auto component : ownedComponents)
            {
                if (!component)
                    continue;
                ++diagnostics.ComponentCount;
                const auto* nativeComponent = static_cast<const UActorComponent*>(component.GetOpaque());
                if (nativeComponent->HasBeenInitialized())
                    ++diagnostics.InitializedComponentCount;
                if (!_access.IsA(_access.Context, component, directionalLightClass))
                    continue;
                const bool exclusivelyPrivate = HasExclusivePrivateWorldOwnership(nativePrivateWorld, nativeLevel,
                    nativeActor, nativeComponent);
                ActorInitializationDiagnostics::DirectionalLightRecord record;
                if (!_access.FormatDirectionalDiagnostic(_access.Context,
                    Native::WorldHandle::FromOpaque(const_cast<UWorld*>(nativePrivateWorld)),
                    Native::ObjectHandleBase::FromOpaque(const_cast<ULevel*>(nativeLevel)),
                    Native::ObjectHandleBase::FromOpaque(const_cast<AActor*>(nativeActor)), component,
                    exclusivelyPrivate, nativeComponent->IsRegistered(),
                    nativeComponent->IsRenderStateCreated(), record.Detail))
                    continue;
                diagnostics.DirectionalLights.push_back(std::move(record));
            }
        }
        return diagnostics;
    }
#endif

    /** Requires direct ownership by this private world's level and excludes templates and archetypes. */
    bool PrivateWorldNative::HasExclusivePrivateWorldOwnership(const UWorld* privateWorld, const ULevel* level,
        const AActor* actor, const UActorComponent* component)
    {
        return privateWorld && level && actor && component && level->OwningWorld == privateWorld &&
            actor->GetOuter() == level && component->GetOwner() == actor && component->GetOuter() == actor &&
            !actor->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject) &&
            !component->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject);
    }

    /** Searches ready levels and returns a borrowed candidate only after strict private ownership checks. */
    PrivateWorldNative::AtmosphericSunDiscovery PrivateWorldNative::DiscoverAtmosphericSun(
        Native::WorldHandle privateWorld, const std::vector<Native::ObjectHandleBase>& residentLevels,
        bool requireRenderState) const
    {
        AtmosphericSunDiscovery discovery;
        auto* nativeWorld = static_cast<UWorld*>(privateWorld.GetOpaque());
        if (!nativeWorld)
            return discovery;
        const auto directionalLightClass = _access.ResolveDirectionalLightClass(_access.Context);
        discovery.DirectionalLightTypeResolved = static_cast<bool>(directionalLightClass);
        if (!discovery.DirectionalLightTypeResolved)
            return discovery;
        std::vector<Native::ObjectHandleBase> ownedComponents;
        for (Native::ObjectHandleBase levelHandle : residentLevels)
        {
            auto* nativeLevel = static_cast<ULevel*>(levelHandle.GetOpaque());
            if (!nativeLevel || nativeLevel->OwningWorld != nativeWorld ||
                !IsLevelReady(levelHandle))
                continue;
            for (const auto& actorReference : nativeLevel->Actors)
            {
                const AActor* nativeActor = actorReference.Get();
                if (!nativeActor || nativeActor->GetOuter() != nativeLevel ||
                    nativeActor->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
                    continue;
                ownedComponents.clear();
                AppendOwnedComponents(nativeActor, ownedComponents);
                CountAtmosphericSunComponents(nativeWorld, nativeLevel, nativeActor, directionalLightClass,
                    ownedComponents, requireRenderState, discovery);
            }
        }
        return discovery;
    }

    /** Counts only registered, render-ready index-zero atmospheric suns owned by this private world. */
    void PrivateWorldNative::CountAtmosphericSunComponents(const UWorld* privateWorld, const ULevel* level,
        const AActor* actor, Native::ClassHandle directionalLightClass,
        const std::vector<Native::ObjectHandleBase>& components, bool requireRenderState,
        AtmosphericSunDiscovery& discovery) const
    {
        for (const auto component : components)
        {
            const auto* nativeComponent = static_cast<const UActorComponent*>(component.GetOpaque());
            if (!_access.IsA(_access.Context, component, directionalLightClass) || !nativeComponent ||
                !HasExclusivePrivateWorldOwnership(privateWorld, level, actor, nativeComponent) ||
                !nativeComponent->IsRegistered() ||
                (requireRenderState && !nativeComponent->IsRenderStateCreated()))
                continue;
            if (!_access.IsAtmosphericSun(_access.Context, component))
                continue;
            ++discovery.EligibleCandidateCount;
            if (discovery.EligibleCandidateCount == 1)
                discovery.Candidate = component;
        }
    }

    /** Checks the native world state before direct component construction or registration. */
    bool PrivateWorldNative::CanCreateComponentInWorld(Native::WorldHandle world) const
    {
        const auto* nativeWorld = static_cast<const UWorld*>(world.GetOpaque());
        return nativeWorld && !nativeWorld->bIsTearingDown;
    }

    /** Reads genuine component registration through the isolated Engine-header boundary. */
    bool PrivateWorldNative::IsComponentRegistered(Native::ObjectHandleBase component) const
    {
        const auto* nativeComponent = static_cast<const UActorComponent*>(component.GetOpaque());
        return nativeComponent && nativeComponent->IsRegistered();
    }

    /** Requires both registration and actual render-state creation for the configured scene component. */
    bool PrivateWorldNative::IsComponentReady(Native::ObjectHandleBase component) const
    {
        const auto* nativeComponent = static_cast<const UActorComponent*>(component.GetOpaque());
        return nativeComponent && nativeComponent->IsRegistered() && nativeComponent->IsRenderStateCreated();
    }

    /** Finds components of the loaded Niagara class in registered private resident levels. */
    std::vector<PrivateWorldNative::NiagaraComponentCandidate>
        PrivateWorldNative::FindResidentNiagaraComponents(Native::WorldHandle world,
            const std::vector<Native::ObjectHandleBase>& residentLevels,
            Native::ObjectHandleBase excludedActor) const
    {
        std::vector<NiagaraComponentCandidate> candidates;
        const auto* nativeWorld = static_cast<const UWorld*>(world.GetOpaque());
        const auto* nativeExcludedActor = static_cast<const AActor*>(excludedActor.GetOpaque());
        const Native::ClassHandle niagaraClass = _access.ResolveNiagaraComponentClass(_access.Context);
        if (!nativeWorld || !niagaraClass)
            return candidates;
        std::vector<Native::ObjectHandleBase> ownedComponents;
        for (const Native::ObjectHandleBase levelHandle : residentLevels)
        {
            const ULevel* level = static_cast<const ULevel*>(levelHandle.GetOpaque());
            if (!level || level->OwningWorld != nativeWorld ||
                !IsLevelReady(levelHandle) || !IsActorInitializationComplete(levelHandle))
                continue;
            AppendNiagaraComponentsFromLevel(level, nativeExcludedActor, niagaraClass,
                ownedComponents, candidates);
        }
        return candidates;
    }

    /** Adds one private level's matching component candidates using native actor-owned enumeration. */
    void PrivateWorldNative::AppendNiagaraComponentsFromLevel(const ULevel* level,
        const AActor* excludedActor, Native::ClassHandle niagaraClass,
        std::vector<Native::ObjectHandleBase>& ownedComponents,
        std::vector<NiagaraComponentCandidate>& candidates) const
    {
        for (const auto& actorReference : level->Actors)
        {
            const AActor* actor = actorReference.Get();
            if (!actor || actor == excludedActor || actor->GetOuter() != level ||
                actor->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
                continue;
            ownedComponents.clear();
            AppendOwnedComponents(actor, ownedComponents);
            for (const auto sdkComponent : ownedComponents)
            {
                const auto* component = static_cast<const UActorComponent*>(sdkComponent.GetOpaque());
                if (!component || component->GetOwner() != actor || component->GetOuter() != actor ||
                    component->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject) ||
                    !_access.IsA(_access.Context, sdkComponent, niagaraClass))
                    continue;
                candidates.push_back({sdkComponent,
                    component->IsRegistered(), component->IsRenderStateCreated()});
            }
        }
    }

    /** Reuses the native actor-owned component set and exposes only opaque SDK identities. */
    void PrivateWorldNative::AppendOwnedComponents(const AActor* actor,
        std::vector<Native::ObjectHandleBase>& components) const
    {
        if (!actor)
            return;
        for (UActorComponent* component : const_cast<AActor*>(actor)->GetComponents())
        {
            if (component)
                components.push_back(Native::ObjectHandleBase::FromOpaque(component));
        }
    }

    /** Allocates native-owned grid/shape arrays with the engine allocator, never an SDK container allocator. */
    bool PrivateWorldNative::ConfigureSource(Native::ObjectHandleBase source,
        const PrivateStreamingDefinition& definition, const char** failureReason) const
    {
        static_assert(sizeof(UWorldPartitionStreamingSourceComponent) == 280);
        static_assert(offsetof(UWorldPartitionStreamingSourceComponent, TargetGrids) == 200);
        static_assert(offsetof(UWorldPartitionStreamingSourceComponent, Shapes) == 256);
        static_assert(sizeof(FStreamingSourceShape) == 72);
        if (failureReason)
            *failureReason = nullptr;
        auto* nativeSource = static_cast<UWorldPartitionStreamingSourceComponent*>(source.GetOpaque());
        if (!nativeSource)
        {
            if (failureReason)
                *failureReason = "PrivateWorldNative::ConfigureSource received a null source component.";
            return false;
        }
        if (nativeSource->IsRegistered())
        {
            if (failureReason)
                *failureReason = "PrivateWorldNative::ConfigureSource requires the source component to be unregistered.";
            return false;
        }
        if (definition.TargetGrids.empty())
        {
            if (failureReason)
                *failureReason = "PrivateWorldNative::ConfigureSource received no target grids.";
            return false;
        }
        nativeSource->TargetGrids.Reset();
        for (const auto& grid : definition.TargetGrids)
            nativeSource->TargetGrids.Add(FName::CreateFromDisplayId(
                FNameEntryId::FromUnstableInt(grid.ComparisonIndex), grid.Number));
        nativeSource->Shapes.Reset();
        FStreamingSourceShape shape;
        shape.bUseGridLoadingRange = false;
        shape.Radius = definition.Radius;
        nativeSource->Shapes.Add(shape);
        return true;
    }

    /** Copies native runtime-hash query results after enforcing the provider's exact 3D bounds. */
    bool PrivateWorldNative::DiscoverRequiredCells(Native::WorldHandle world,
        Native::WorldPartitionHandle partition,
        const ITerrainDataProvider::Bounds& bounds, const PrivateStreamingDefinition& definition,
        const std::vector<StreamingName>& effectiveDataLayers, StreamingName levelStreamingPropertyName,
        StreamingName levelStreamingClassName, CellDiscoveryResult& result) const
    {
        result = {};
        if (!world || !partition || !bounds.IsValid() || definition.TargetGrids.empty())
            return false;
        const auto maximumNativeNameNumber = static_cast<std::uint32_t>(
            (std::numeric_limits<int32>::max)());
        if (!levelStreamingPropertyName.IsValid() || !levelStreamingClassName.IsValid() ||
            levelStreamingPropertyName.Number > maximumNativeNameNumber ||
            levelStreamingClassName.Number > maximumNativeNameNumber)
            return false;
        if (!_access.WorldPartitionQuery || !_access.StreamingPolicyOffset ||
            !_access.QuerySourceConstructor || !_access.QuerySourceDestructor ||
            !_access.IsHLODEnabled || !_access.CreateStreamingContext || !_access.EffectiveCellState)
            return false;
        const auto policy = ResolveStreamingPolicy(partition);
        if (!policy)
            return false;
        static_assert(sizeof(FWorldPartitionStreamingContext) == 24);
        static_assert(alignof(FWorldPartitionStreamingContext) == 8);
        alignas(FWorldPartitionStreamingContext) std::byte contextStorage[sizeof(FWorldPartitionStreamingContext)]{};
        using CreateContext = FWorldPartitionStreamingContext*(__fastcall*)(
            FWorldPartitionStreamingContext*, const UWorld*);
        const auto createContext = reinterpret_cast<CreateContext>(_access.CreateStreamingContext);
        const auto* context = createContext(reinterpret_cast<FWorldPartitionStreamingContext*>(contextStorage),
            static_cast<const UWorld*>(world.GetOpaque()));
        if (!context || !context->IsValid())
            return false;
        TArray<FWorldPartitionStreamingQuerySource> querySources;
        const int32 querySourceIndex = querySources.AddUninitialized(1);
        FWorldPartitionStreamingQuerySource* querySource = &querySources[querySourceIndex];
        using QuerySourceConstructor = void*(void*);
        using QuerySourceDestructor = void(void*);
        const auto constructQuerySource =
            reinterpret_cast<QuerySourceConstructor*>(_access.QuerySourceConstructor);
        const auto destroyQuerySource =
            reinterpret_cast<QuerySourceDestructor*>(_access.QuerySourceDestructor);
        void* constructedQuerySource = constructQuerySource(querySource);
        ON_SCOPE_EXIT
        {
            destroyQuerySource(querySource);
            querySources.SetNumUnsafeInternal(0);
        };
        if (constructedQuerySource != querySource)
            return false;
        ConfigureCellQuery(querySource, definition, effectiveDataLayers);
        TArray<const IWorldPartitionCell*> candidates;
        if (!QueryRuntimeHash(policy.GetOpaque(), &querySources, &candidates))
            return false;
        result.CandidateCount = static_cast<std::size_t>(candidates.Num());
        const FName propertyName = FName::CreateFromDisplayId(
            FNameEntryId::FromUnstableInt(levelStreamingPropertyName.ComparisonIndex),
            static_cast<int32>(levelStreamingPropertyName.Number));
        const FName className = FName::CreateFromDisplayId(
            FNameEntryId::FromUnstableInt(levelStreamingClassName.ComparisonIndex),
            static_cast<int32>(levelStreamingClassName.Number));
        return CopyRequiredCells(context, &candidates, bounds, propertyName, className, result);
    }

    /** Loads the partition policy using the instruction-decoded Shipping member displacement. */
    Native::ObjectHandleBase PrivateWorldNative::ResolveStreamingPolicy(
        Native::WorldPartitionHandle partition) const
    {
        static_assert(sizeof(TObjectPtr<UWorldPartitionStreamingPolicy>) == 8);
        static_assert(UE_WITH_REMOTE_OBJECT_HANDLE == 0);
        if (!partition || !_access.StreamingPolicyOffset)
            return {};
        const auto* policyField = reinterpret_cast<const TObjectPtr<UWorldPartitionStreamingPolicy>*>(
            static_cast<const std::byte*>(partition.GetOpaque()) + _access.StreamingPolicyOffset);
        return Native::ObjectHandleBase::FromOpaque(policyField->Get());
    }

    /** Supplies all private runtime layer names; the native wanted-state check narrows them to activated cells. */
    void PrivateWorldNative::ConfigureCellQuery(void* querySource,
        const PrivateStreamingDefinition& definition, const std::vector<StreamingName>& effectiveDataLayers) const
    {
        static_assert(sizeof(FWorldPartitionStreamingQuerySource) == 0x108);
        FWorldPartitionStreamingQuerySource& query = *static_cast<FWorldPartitionStreamingQuerySource*>(querySource);
        query.Location = FVector(definition.SourcePosition[0], definition.SourcePosition[1],
            definition.SourcePosition[2]);
        query.Radius = definition.Radius;
        query.bUseGridLoadingRange = false;
        query.bDataLayersOnly = false;
        query.bSpatialQuery = true;
        query.TargetBehavior = EStreamingSourceTargetBehavior::Include;
        for (const auto& grid : definition.TargetGrids)
            query.TargetGrids.Add(FName::CreateFromDisplayId(
                FNameEntryId::FromUnstableInt(grid.ComparisonIndex), grid.Number));
        for (const auto& layer : effectiveDataLayers)
            query.DataLayers.Add(FName::CreateFromDisplayId(
                FNameEntryId::FromUnstableInt(layer.ComparisonIndex), layer.Number));
        FStreamingSourceShape shape;
        shape.bUseGridLoadingRange = false;
        shape.Radius = definition.Radius;
        query.Shapes.Add(shape);
    }

    /** Uses the required mandatory binding while keeping Unreal's array ABI in this native-only translation unit. */
    bool PrivateWorldNative::QueryRuntimeHash(const void* policy, const void* querySources, void* candidates) const
    {
        using Query = bool(__fastcall*)(const UWorldPartitionStreamingPolicy*,
            const TArray<FWorldPartitionStreamingQuerySource>&, TArray<const IWorldPartitionCell*>&);
        if (!_access.WorldPartitionQuery)
            return false;
        const auto queryFunction = reinterpret_cast<Query>(_access.WorldPartitionQuery);
        return queryFunction(static_cast<const UWorldPartitionStreamingPolicy*>(policy),
            *static_cast<const TArray<FWorldPartitionStreamingQuerySource>*>(querySources),
            *static_cast<TArray<const IWorldPartitionCell*>*>(candidates));
    }

    /** Filters transient native candidates and copies only fully eligible package identity pairs. */
    bool PrivateWorldNative::CopyRequiredCells(const void* context, const void* candidates,
        const ITerrainDataProvider::Bounds& bounds, const FName& levelStreamingPropertyName,
        const FName& levelStreamingClassName, CellDiscoveryResult& result) const
    {
        if (!_access.IsHLODEnabled || !_access.EffectiveCellState)
            return false;
        const auto& nativeCandidates = *static_cast<const TArray<const IWorldPartitionCell*>*>(candidates);
        for (const IWorldPartitionCell* candidate : nativeCandidates)
        {
            if (!candidate || !CopyRequiredCell(context, candidate, bounds, levelStreamingPropertyName,
                levelStreamingClassName, result))
                return false;
        }
        return !result.RequiredCells.empty();
    }

    /** Applies native activation, HLOD and exact bounds rules before copying one identity pair. */
    bool PrivateWorldNative::CopyRequiredCell(const void* context, const IWorldPartitionCell* candidate,
        const ITerrainDataProvider::Bounds& bounds, const FName& levelStreamingPropertyName,
        const FName& levelStreamingClassName, CellDiscoveryResult& result) const
    {
        if (!candidate || !_access.IsHLODEnabled || !_access.EffectiveCellState ||
            !_access.RuntimeCellDataOffset)
            return false;
        static_assert(sizeof(UObject) == 0x28 && alignof(UObject) == 8);
        static_assert(sizeof(IWorldPartitionCell) == 8 && alignof(IWorldPartitionCell) == 8);
        static_assert(sizeof(IWorldPartitionCookPackageObject) == 8 &&
            alignof(IWorldPartitionCookPackageObject) == 8);
        static_assert(sizeof(TObjectPtr<UWorldPartitionRuntimeCellData>) == 8 &&
            alignof(TObjectPtr<UWorldPartitionRuntimeCellData>) == 8);
        static_assert(UE_WITH_REMOTE_OBJECT_HANDLE == 0);
        static_assert(sizeof(FName) == 8);
        static_assert(sizeof(EDataLayerRuntimeState) == sizeof(std::uint8_t));
        using HLODEnabled = bool();
        const bool hlodEnabled = reinterpret_cast<HLODEnabled*>(_access.IsHLODEnabled)();
        using EffectiveState = EDataLayerRuntimeState(__fastcall*)(
            const UWorldPartitionRuntimeCell*, const FWorldPartitionStreamingContext&);
        const auto effectiveState = reinterpret_cast<EffectiveState>(_access.EffectiveCellState);
        const auto* cell = static_cast<const UWorldPartitionRuntimeCell*>(candidate);
        const auto& nativeContext = *static_cast<const FWorldPartitionStreamingContext*>(context);
        const EDataLayerRuntimeState wantedState = effectiveState(cell, nativeContext);
        if (wantedState > EDataLayerRuntimeState::Activated)
            return false;
        if (wantedState != EDataLayerRuntimeState::Activated)
        {
            ++result.DataLayerExcluded;
            return true;
        }
        if (cell->GetIsHLOD() && !hlodEnabled)
        {
            ++result.HLODExcluded;
            return true;
        }
        return CopyIntersectingCellIdentity(candidate, cell, bounds, levelStreamingPropertyName,
            levelStreamingClassName, result);
    }

    /** Copies identities only after the actual runtime cell data bounds intersect the provider's 3D box. */
    bool PrivateWorldNative::CopyIntersectingCellIdentity(const IWorldPartitionCell* candidate,
        const UWorldPartitionRuntimeCell* cell, const ITerrainDataProvider::Bounds& bounds,
        const FName& levelStreamingPropertyName, const FName& levelStreamingClassName,
        CellDiscoveryResult& result) const
    {
        if (!_access.RuntimeCellDataOffset)
            return false;
        const auto* dataField = reinterpret_cast<const TObjectPtr<UWorldPartitionRuntimeCellData>*>(
            reinterpret_cast<const std::byte*>(cell) + _access.RuntimeCellDataOffset);
        const UWorldPartitionRuntimeCellData* cellData = dataField->Get();
        if (!cellData)
            return false;
        const FBox cellBounds = cellData->GetStreamingBounds();
        if (!cellBounds.IsValid)
            return false;
        const bool intersects = cellBounds.Min.X <= bounds.Maximum.X &&
            cellBounds.Max.X >= bounds.Minimum.X && cellBounds.Min.Y <= bounds.Maximum.Y &&
            cellBounds.Max.Y >= bounds.Minimum.Y && cellBounds.Min.Z <= bounds.Maximum.Z &&
            cellBounds.Max.Z >= bounds.Minimum.Z;
        if (!intersects)
        {
            ++result.BoundsExcluded;
            return true;
        }
        const ULevelStreaming* levelStreaming = ResolveCellLevelStreaming(
            cell, levelStreamingPropertyName, levelStreamingClassName);
        StreamingName sourcePackage;
        StreamingName privatePackage;
        if (!levelStreaming || !CopyPackageIdentity(levelStreaming->PackageNameToLoad, sourcePackage) ||
            !CopyPackageIdentity(candidate->GetLevelPackageName(), privatePackage) ||
            sourcePackage == privatePackage)
            return false;
        const auto existing = std::find_if(result.RequiredCells.begin(), result.RequiredCells.end(),
            [&sourcePackage, &privatePackage](const RequiredStreamingCell& requiredCell)
            {
                return requiredCell.SourcePackage == sourcePackage && requiredCell.PrivatePackage == privatePackage;
            });
        if (existing == result.RequiredCells.end())
            result.RequiredCells.push_back({sourcePackage, privatePackage});
        return true;
    }

    /** Finds the native reflected LevelStreaming object property across the runtime cell's class hierarchy. */
    ULevelStreaming* PrivateWorldNative::ResolveCellLevelStreaming(const UWorldPartitionRuntimeCell* cell,
        const FName& propertyName, const FName& className)
    {
        if (!cell || propertyName.IsNone())
            return nullptr;
        const UStruct* cellType = cell->GetClass();
        for (const UStruct* currentType = cellType; currentType; currentType = currentType->GetSuperStruct())
        {
            for (FField* field = currentType->ChildProperties; field; field = field->Next)
            {
                if (field->NamePrivate != propertyName)
                    continue;
                FObjectPropertyBase* objectProperty = CastField<FObjectPropertyBase>(field);
                if (!objectProperty || objectProperty->ArrayDim != 1 ||
                    objectProperty->GetElementSize() != static_cast<int32>(sizeof(UObject*)) ||
                    !objectProperty->PropertyClass ||
                    objectProperty->PropertyClass->GetFName() != className)
                    return nullptr;
                UObject* streamingObject = objectProperty->GetObjectPropertyValue_InContainer(cell);
                if (!streamingObject || !streamingObject->GetClass() ||
                    !streamingObject->GetClass()->IsChildOf(objectProperty->PropertyClass))
                    return nullptr;
                return static_cast<ULevelStreaming*>(streamingObject);
            }
        }
        return nullptr;
    }

    /** Copies both FName components and rejects None or an unsigned index outside StreamingName's range. */
    bool PrivateWorldNative::CopyPackageIdentity(const FName& nativeName, StreamingName& identity)
    {
        const std::uint32_t comparisonIndex = nativeName.GetComparisonIndex().ToUnstableInt();
        const int32 number = nativeName.GetNumber();
        if (comparisonIndex == 0 || comparisonIndex > static_cast<std::uint32_t>(
            (std::numeric_limits<std::int32_t>::max)()) || number < 0)
            return false;
        identity = {static_cast<std::int32_t>(comparisonIndex), static_cast<std::uint32_t>(number)};
        return identity.IsValid();
    }

    /** Reuses the existing native fence bindings and the genuine enum value for RHI submission retirement. */
    void PrivateWorldNative::BeginFence()
    {
        if (_state->Active)
            std::terminate();
        _access.ConstructFence(_access.Context, _state->Storage);
        _state->Active = true;
        _access.BeginFence(_access.Context, _state->Storage,
            static_cast<int32>(FRenderCommandFence::ESyncDepth::RHIThread));
    }

    /** Destroys the fence only following its real native completion acknowledgement. */
    bool PrivateWorldNative::PollFence()
    {
        if (!_state->Active)
            return true;
        if (!_access.PollFence(_access.Context, _state->Storage))
            return false;
        _access.DestroyFence(_access.Context, _state->Storage);
        _state->Active = false;
        return true;
    }

    /** Uses the engine's actual scoped fence wait rather than a fixed delay or polling loop. */
    bool PrivateWorldNative::WaitFence()
    {
        if (_state->Active)
            _access.WaitFence(_access.Context, _state->Storage, false);
        return PollFence();
    }

    /** Keeps native fence ownership separate from logical request state. */
    bool PrivateWorldNative::HasFence() const noexcept { return _state->Active; }
}
#endif
