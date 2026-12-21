// Implements shared Unreal private-world traversal and streaming query mechanics.
#include <MiniMapLib/Services/Map/Native/ReadbackUEConfiguration.h>
#include <MiniMapLib/Services/Map/Native/UnrealPrivateWorldAdapter.h>
#include <Engine/Level.h>
#include <Engine/World.h>
#include <Engine/EngineTypes.h>
#include <GameFramework/Actor.h>
#include <GameFramework/WorldSettings.h>
#include <Components/ActorComponent.h>
#include <Components/DirectionalLightComponent.h>
#include <Misc/Timeout.h>
#include <WorldPartition/WorldPartitionRuntimeCell.h>
#include <WorldPartition/WorldPartitionRuntimeCellInterface.h>
#include <WorldPartition/WorldPartitionRuntimeHash.h>
#include <WorldPartition/WorldPartitionStreamingSource.h>
#include <Components/WorldPartitionStreamingSourceComponent.h>
#include <WorldPartition/WorldPartitionSubsystem.h>
#include <RenderCommandFence.h>
#include <UObject/UnrealType.h>
#include <Misc/ScopeExit.h>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace MiniMapLib::Services::Map::Native
{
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

    /** Reads the native directional-light atmosphere selector fields without retaining the component. */
    bool UnrealPrivateWorldAdapter::IsAtmosphericSun(Terrain::Native::ObjectHandleBase light)
    {
        const auto* nativeLight = static_cast<const ::UDirectionalLightComponent*>(light.GetOpaque());
        return nativeLight && nativeLight->bAtmosphereSunLight && nativeLight->AtmosphereSunLightIndex == 0;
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
            if (!candidate || !visitor(visitorContext,
                    Terrain::Native::ObjectHandleBase::FromOpaque(
                        const_cast<::IWorldPartitionCell*>(candidate)),
                    streamingContext))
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
