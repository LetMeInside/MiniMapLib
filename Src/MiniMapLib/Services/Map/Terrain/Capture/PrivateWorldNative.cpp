// Owns private-world policy while delegating native observations and traversal to the consumer.
#include "PrivateWorldNative.h"
#include <MiniMapLib/Services/Log.h>
#include <MiniMapLib/Services/Map/Terrain/Capture/PrivateStreamingDefinition.h>
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
#include <utility>
#endif
#include <exception>
#include <algorithm>
#include <cstddef>
#include <cmath>
#include <limits>

namespace MiniMapLib::Services::Map::Terrain::Capture
{
    /** Owns opaque native fence storage and tracks its exact active lifetime. */
    struct PrivateWorldNative::State final
    {
        alignas(std::max_align_t) std::byte Storage[32]{};
        bool Active = false;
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

    /** Advances the validated subsystem through its consumer-provided native operation. */
    void PrivateWorldNative::AdvancePartition(Native::WorldPartitionSubsystemHandle subsystem) const
    {
        _access.AdvancePartition(_access.Context, subsystem);
    }

    /** Advances only level streaming through the consumer's exact native overload. */
    void PrivateWorldNative::AdvanceLevels(Native::WorldHandle world) const
    {
        _access.AdvanceLevels(_access.Context, world);
    }

    /** Requests only native per-world visibility drainage after observed private package requests were waited. */
    void PrivateWorldNative::FlushVisibility(Native::WorldHandle world) const
    {
        _access.FlushVisibility(_access.Context, world);
    }

    /** Visibility is checked together with completed registration, never as a completion-only shortcut. */
    bool PrivateWorldNative::IsLevelReady(Native::ObjectHandleBase level) const
    {
        Native::PrivateWorldAccess::BasicLevelState state;
        return level && _access.ReadBasicLevelState(_access.Context, level, true, false, state) &&
            state.ComponentsRegistered && state.Visible;
    }

    /** Runs unrestricted native actor routing for an eligible level and reads its completion state. */
    bool PrivateWorldNative::RouteActorInitialization(Native::ObjectHandleBase level) const
    {
        if (!level)
            return false;
        Native::PrivateWorldAccess::BasicLevelState state;
        if (!_access.ReadBasicLevelState(_access.Context, level, false, true, state))
            return false;
        if (state.ActorInitializationComplete)
            return true;
        _access.RouteActorInitialization(_access.Context, level);
        return IsActorInitializationComplete(level);
    }

    /** Reads only the borrowed level's actor-routing completion observation. */
    bool PrivateWorldNative::IsActorInitializationComplete(Native::ObjectHandleBase level) const
    {
        Native::PrivateWorldAccess::BasicLevelState state;
        return level && _access.ReadBasicLevelState(_access.Context, level, false, true, state) &&
            state.ActorInitializationComplete;
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Collects initialized-state counts and copied directional-light values without changing components. */
    PrivateWorldNative::ActorInitializationDiagnostics
        PrivateWorldNative::GetActorInitializationDiagnostics(Native::ObjectHandleBase level,
            Native::WorldHandle privateWorld) const
    {
        ActorInitializationDiagnostics diagnostics;
        if (!level)
            return diagnostics;
        const auto directionalLightClass = _access.ResolveDirectionalLightClass(_access.Context);
        diagnostics.DirectionalLightTypeResolved = static_cast<bool>(directionalLightClass);
        DiagnosticTraversalContext context{this, level, privateWorld,
            directionalLightClass, &diagnostics};
        _access.EnumerateLevelActors(_access.Context, level, &VisitDiagnosticActor, &context);
        return diagnostics;
    }

    /** Visits one diagnostic actor while retaining the original count and observation order. */
    bool PrivateWorldNative::VisitDiagnosticActor(void* context, Native::ObjectHandleBase actor)
    {
        auto& traversal = *static_cast<DiagnosticTraversalContext*>(context);
        if (!actor)
            return true;
        ++traversal.Diagnostics->ActorCount;
        if (traversal.Owner->_access.IsActorInitialized(traversal.Owner->_access.Context, actor))
            ++traversal.Diagnostics->InitializedActorCount;
        DiagnosticComponentTraversalContext componentContext{&traversal, actor};
        traversal.Owner->_access.EnumerateActorComponents(traversal.Owner->_access.Context, actor,
            &VisitDiagnosticComponent, &componentContext);
        return true;
    }

    /** Visits one diagnostic component after incrementing its copied counts. */
    bool PrivateWorldNative::VisitDiagnosticComponent(void* context, Native::ObjectHandleBase component)
    {
        auto& componentTraversal = *static_cast<DiagnosticComponentTraversalContext*>(context);
        auto& traversal = *componentTraversal.Parent;
        if (!component)
            return true;
        ++traversal.Diagnostics->ComponentCount;
        if (traversal.Owner->_access.HasComponentBeenInitialized(traversal.Owner->_access.Context, component))
            ++traversal.Diagnostics->InitializedComponentCount;
        if (!traversal.Owner->_access.IsA(traversal.Owner->_access.Context, component,
            traversal.DirectionalLightClass))
            return true;
        const bool exclusivelyPrivate = traversal.Owner->HasExclusivePrivateWorldOwnership(
            traversal.PrivateWorld, traversal.Level, componentTraversal.Actor, component);
        Native::PrivateWorldAccess::BasicComponentState componentState;
        if (!traversal.Owner->_access.ReadBasicComponentState(traversal.Owner->_access.Context,
            component, true, true, componentState))
            return true;
        ActorInitializationDiagnostics::DirectionalLightRecord record;
        if (!traversal.Owner->_access.FormatDirectionalDiagnostic(traversal.Owner->_access.Context,
            traversal.PrivateWorld, traversal.Level, componentTraversal.Actor, component,
            exclusivelyPrivate, componentState.Registered, componentState.RenderStateCreated, record.Detail))
            return true;
        traversal.Diagnostics->DirectionalLights.push_back(std::move(record));
        return true;
    }
#endif

    /** Requires direct ownership by this private world's level and excludes templates and archetypes. */
    bool PrivateWorldNative::HasExclusivePrivateWorldOwnership(Native::WorldHandle privateWorld,
        Native::ObjectHandleBase level, Native::ObjectHandleBase actor,
        Native::ObjectHandleBase component) const
    {
        return privateWorld && level && actor && component &&
            _access.GetLevelOwningWorld(_access.Context, level) == privateWorld &&
            _access.GetOuter(_access.Context, actor) == level &&
            _access.GetComponentOwner(_access.Context, component) == actor &&
            _access.GetOuter(_access.Context, component) == actor &&
            !_access.IsTemplateOrArchetype(_access.Context, actor) &&
            !_access.IsTemplateOrArchetype(_access.Context, component);
    }

    /** Searches ready levels and returns a borrowed candidate only after strict private ownership checks. */
    PrivateWorldNative::AtmosphericSunDiscovery PrivateWorldNative::DiscoverAtmosphericSun(
        Native::WorldHandle privateWorld, const std::vector<Native::ObjectHandleBase>& residentLevels,
        bool requireRenderState) const
    {
        AtmosphericSunDiscovery discovery;
        if (!privateWorld)
            return discovery;
        const auto directionalLightClass = _access.ResolveDirectionalLightClass(_access.Context);
        discovery.DirectionalLightTypeResolved = static_cast<bool>(directionalLightClass);
        if (!discovery.DirectionalLightTypeResolved)
            return discovery;
        for (Native::ObjectHandleBase levelHandle : residentLevels)
        {
            if (!levelHandle || _access.GetLevelOwningWorld(_access.Context, levelHandle) != privateWorld ||
                !IsLevelReady(levelHandle))
                continue;
            AtmosphericSunTraversalContext context{this, privateWorld,
                levelHandle, directionalLightClass, requireRenderState, &discovery};
            _access.EnumerateLevelActors(_access.Context, levelHandle, &VisitAtmosphericSunActor, &context);
        }
        return discovery;
    }

    /** Applies private-level actor selection for atmospheric sun discovery. */
    bool PrivateWorldNative::VisitAtmosphericSunActor(void* context, Native::ObjectHandleBase actor)
    {
        auto& traversal = *static_cast<AtmosphericSunTraversalContext*>(context);
        if (!actor || traversal.Owner->_access.GetOuter(traversal.Owner->_access.Context, actor) !=
            traversal.Level || traversal.Owner->_access.IsTemplateOrArchetype(
                traversal.Owner->_access.Context, actor))
            return true;
        traversal.Actor = actor;
        traversal.Owner->_access.EnumerateActorComponents(traversal.Owner->_access.Context, actor,
            &VisitAtmosphericSunComponent, &traversal);
        return true;
    }

    /** Applies ownership, readiness and uniqueness policy to one atmospheric sun candidate. */
    bool PrivateWorldNative::VisitAtmosphericSunComponent(void* context,
        Native::ObjectHandleBase component)
    {
        auto& traversal = *static_cast<AtmosphericSunTraversalContext*>(context);
        if (!component)
            return true;
        traversal.Owner->CountAtmosphericSunComponent(traversal, traversal.Actor, component);
        return true;
    }

    /** Counts only registered, optionally render-ready index-zero suns owned by the private world. */
    void PrivateWorldNative::CountAtmosphericSunComponent(AtmosphericSunTraversalContext& context,
        Native::ObjectHandleBase actor, Native::ObjectHandleBase component) const
    {
        if (!_access.IsA(_access.Context, component, context.DirectionalLightClass) || !component ||
            !HasExclusivePrivateWorldOwnership(context.PrivateWorld, context.Level, actor, component))
            return;
        Native::PrivateWorldAccess::BasicComponentState componentState;
        if (!_access.ReadBasicComponentState(_access.Context, component, context.RequireRenderState,
            false, componentState) || !componentState.Registered ||
            (context.RequireRenderState && !componentState.RenderStateCreated))
            return;
        if (!_access.IsAtmosphericSun(_access.Context, component))
            return;
        ++context.Discovery->EligibleCandidateCount;
        if (context.Discovery->EligibleCandidateCount == 1)
            context.Discovery->Candidate = component;
    }

    /** Checks the native world state before direct component construction or registration. */
    bool PrivateWorldNative::CanCreateComponentInWorld(Native::WorldHandle world) const
    {
        return world && !_access.IsWorldTearingDown(_access.Context, world);
    }

    /** Reads genuine component registration through the isolated Engine-header boundary. */
    bool PrivateWorldNative::IsComponentRegistered(Native::ObjectHandleBase component) const
    {
        Native::PrivateWorldAccess::BasicComponentState state;
        return component && _access.ReadBasicComponentState(_access.Context, component, false, true, state) &&
            state.Registered;
    }

    /** Requires both registration and actual render-state creation for the configured scene component. */
    bool PrivateWorldNative::IsComponentReady(Native::ObjectHandleBase component) const
    {
        Native::PrivateWorldAccess::BasicComponentState state;
        return component && _access.ReadBasicComponentState(_access.Context, component, true, false, state) &&
            state.Registered && state.RenderStateCreated;
    }

    /** Finds components of the loaded Niagara class in registered private resident levels. */
    std::vector<PrivateWorldNative::NiagaraComponentCandidate>
        PrivateWorldNative::FindResidentNiagaraComponents(Native::WorldHandle world,
            const std::vector<Native::ObjectHandleBase>& residentLevels,
            Native::ObjectHandleBase excludedActor) const
    {
        std::vector<NiagaraComponentCandidate> candidates;
        const Native::ClassHandle niagaraClass = _access.ResolveNiagaraComponentClass(_access.Context);
        if (!world || !niagaraClass)
            return candidates;
        for (const Native::ObjectHandleBase levelHandle : residentLevels)
        {
            if (!levelHandle || _access.GetLevelOwningWorld(_access.Context, levelHandle) != world ||
                !IsLevelReady(levelHandle) || !IsActorInitializationComplete(levelHandle))
                continue;
            NiagaraTraversalContext context{this, levelHandle,
                excludedActor, niagaraClass, &candidates};
            _access.EnumerateLevelActors(_access.Context, levelHandle, &VisitNiagaraActor, &context);
        }
        return candidates;
    }

    /** Applies the original actor outer, exclusion and template filters for Niagara discovery. */
    bool PrivateWorldNative::VisitNiagaraActor(void* context, Native::ObjectHandleBase actor)
    {
        auto& traversal = *static_cast<NiagaraTraversalContext*>(context);
        if (!actor || actor == traversal.ExcludedActor ||
            traversal.Owner->_access.GetOuter(traversal.Owner->_access.Context, actor) !=
                traversal.Level || traversal.Owner->_access.IsTemplateOrArchetype(
                    traversal.Owner->_access.Context, actor))
            return true;
        traversal.Actor = actor;
        traversal.Owner->_access.EnumerateActorComponents(traversal.Owner->_access.Context, actor,
            &VisitNiagaraComponent, &traversal);
        return true;
    }

    /** Applies the original component ownership and class filters for Niagara discovery. */
    bool PrivateWorldNative::VisitNiagaraComponent(void* context,
        Native::ObjectHandleBase component)
    {
        auto& traversal = *static_cast<NiagaraTraversalContext*>(context);
        if (!component || traversal.Owner->_access.GetComponentOwner(
            traversal.Owner->_access.Context, component) != traversal.Actor ||
            traversal.Owner->_access.GetOuter(traversal.Owner->_access.Context, component) !=
                traversal.Actor || traversal.Owner->_access.IsTemplateOrArchetype(
                    traversal.Owner->_access.Context, component) ||
            !traversal.Owner->_access.IsA(traversal.Owner->_access.Context, component,
                traversal.NiagaraClass))
            return true;
        Native::PrivateWorldAccess::BasicComponentState componentState;
        if (!traversal.Owner->_access.ReadBasicComponentState(traversal.Owner->_access.Context,
            component, true, true, componentState))
            return true;
        traversal.Candidates->push_back({component, componentState.Registered,
            componentState.RenderStateCreated});
        return true;
    }

    /** Applies source policy and delegates native-owned grid/shape mutation to the host adapter. */
    bool PrivateWorldNative::ConfigureSource(Native::ObjectHandleBase source,
        const PrivateStreamingDefinition& definition, const char** failureReason) const
    {
        if (failureReason)
            *failureReason = nullptr;
        if (source.GetOpaque() == nullptr)
        {
            if (failureReason)
                *failureReason = "PrivateWorldNative::ConfigureSource received a null source component.";
            return false;
        }
        Native::PrivateWorldAccess::BasicComponentState componentState;
        if (!_access.ReadBasicComponentState(_access.Context, source, false, false, componentState))
            return false;
        if (componentState.Registered)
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
        _access.ReplaceStreamingSourceTargetGrids(_access.Context, source,
            definition.TargetGrids.data(), definition.TargetGrids.size());
        _access.ReplaceStreamingSourceShape(_access.Context, source, false, definition.Radius);
        return true;
    }

    /** Selects neutral inputs and delegates only native query lifetime and candidate visitation. */
    bool PrivateWorldNative::DiscoverRequiredCells(Native::WorldHandle world,
        Native::ObjectHandleBase streamingPolicy, const ITerrainDataProvider::Bounds& bounds,
        const PrivateStreamingDefinition& definition, const std::vector<StreamingName>& effectiveDataLayers,
        StreamingName levelStreamingPropertyName, StreamingName levelStreamingClassName,
        CellDiscoveryResult& result) const
    {
        result = {};
        if (!world || !streamingPolicy || !bounds.IsValid() || definition.TargetGrids.empty())
            return false;
        const auto maximumNativeNameNumber = static_cast<std::uint32_t>(
            (std::numeric_limits<std::int32_t>::max)());
        if (!levelStreamingPropertyName.IsValid() || !levelStreamingClassName.IsValid() ||
            levelStreamingPropertyName.Number > maximumNativeNameNumber ||
            levelStreamingClassName.Number > maximumNativeNameNumber ||
            !_access.QueryRuntimeCellCandidates || !_access.GetRuntimeCellEffectiveState ||
            !_access.IsHlodEnabled || !_access.IsRuntimeCellHlod || !_access.ReadRuntimeCellBounds ||
            !_access.EnumerateRuntimeCellFields || !_access.ReadRuntimeCellPropertyFacts ||
            !_access.GetRuntimeCellPropertyObject || !_access.GetRuntimeCellPackageName ||
            !_access.GetStreamingLevelPackageName || !_access.IsA)
            return false;
        const Native::RuntimeCellQueryDescription query{
            definition.SourcePosition,
            definition.Radius,
            definition.TargetGrids.data(),
            definition.TargetGrids.size(),
            effectiveDataLayers.data(),
            effectiveDataLayers.size()};
        RuntimeCellTraversalContext traversal{this, &bounds, levelStreamingPropertyName,
            levelStreamingClassName, &result};
        return _access.QueryRuntimeCellCandidates(_access.Context, world, streamingPolicy, query,
            &VisitRuntimeCellCandidate, &traversal, result.CandidateCount) && !result.RequiredCells.empty();
    }

    /** Derives operational bounds from native cells intersecting the submitted page or batch footprint. */
    bool PrivateWorldNative::ResolveSpatialConfiguration(Native::ObjectHandleBase runtimeHash,
        const ITerrainDataProvider::Bounds& resolutionFootprintBounds,
        ResolvedSpatialConfiguration& result) const
    {
        result = {};
        if (!runtimeHash || !resolutionFootprintBounds.Minimum.IsFinite() ||
            !resolutionFootprintBounds.Maximum.IsFinite() ||
            resolutionFootprintBounds.Minimum.X >= resolutionFootprintBounds.Maximum.X ||
            resolutionFootprintBounds.Minimum.Y >= resolutionFootprintBounds.Maximum.Y ||
            !_access.EnumerateRuntimeGridCells)
            return false;
        SpatialResolutionTraversalContext traversal{&resolutionFootprintBounds, &result};
        std::size_t nativeCellCount = 0;
        if (!_access.EnumerateRuntimeGridCells(_access.Context, runtimeHash,
                &VisitRuntimeGridCellMetadata, &traversal, nativeCellCount) ||
            !traversal.HasCellBounds || !traversal.HasStreamingBounds || result.TargetGrids.empty() ||
            nativeCellCount == 0)
            return false;
        result.StreamingBounds.Minimum.X = (std::min)(result.StreamingBounds.Minimum.X,
            result.CaptureBounds.Minimum.X);
        result.StreamingBounds.Minimum.Y = (std::min)(result.StreamingBounds.Minimum.Y,
            result.CaptureBounds.Minimum.Y);
        result.StreamingBounds.Minimum.Z = (std::min)(result.StreamingBounds.Minimum.Z,
            result.CaptureBounds.Minimum.Z);
        result.StreamingBounds.Maximum.X = (std::max)(result.StreamingBounds.Maximum.X,
            result.CaptureBounds.Maximum.X);
        result.StreamingBounds.Maximum.Y = (std::max)(result.StreamingBounds.Maximum.Y,
            result.CaptureBounds.Maximum.Y);
        result.StreamingBounds.Maximum.Z = (std::max)(result.StreamingBounds.Maximum.Z,
            result.CaptureBounds.Maximum.Z);
        return result.CaptureBounds.IsValid() && result.StreamingBounds.IsValid();
    }

    /** Derives one page's capture and grid facts from the session's single copied metadata census. */
    bool PrivateWorldNative::ResolvePageSpatialConfiguration(
        const ResolvedSpatialConfiguration& sessionConfiguration,
        const ITerrainDataProvider::Bounds& pageBounds,
        ResolvedSpatialConfiguration& pageConfiguration) const
    {
        pageConfiguration = {};
        if (!pageBounds.Minimum.IsFinite() || !pageBounds.Maximum.IsFinite() ||
            pageBounds.Minimum.X >= pageBounds.Maximum.X || pageBounds.Minimum.Y >= pageBounds.Maximum.Y ||
            sessionConfiguration.IntersectingCells.empty())
            return false;
        SpatialResolutionTraversalContext traversal{&pageBounds, &pageConfiguration};
        for (const auto& metadata : sessionConfiguration.IntersectingCells)
        {
            const ITerrainDataProvider::Bounds cellBounds{
                {metadata.CellBounds.Minimum[0], metadata.CellBounds.Minimum[1], metadata.CellBounds.Minimum[2]},
                {metadata.CellBounds.Maximum[0], metadata.CellBounds.Maximum[1], metadata.CellBounds.Maximum[2]}};
            if (cellBounds.Minimum.X >= pageBounds.Maximum.X || pageBounds.Minimum.X >= cellBounds.Maximum.X ||
                cellBounds.Minimum.Y >= pageBounds.Maximum.Y || pageBounds.Minimum.Y >= cellBounds.Maximum.Y)
                continue;
            const ITerrainDataProvider::Bounds streamingBounds{
                {metadata.StreamingBounds.Minimum[0], metadata.StreamingBounds.Minimum[1],
                    metadata.StreamingBounds.Minimum[2]},
                {metadata.StreamingBounds.Maximum[0], metadata.StreamingBounds.Maximum[1],
                    metadata.StreamingBounds.Maximum[2]}};
            AccumulateRuntimeGridCellMetadata(
                traversal, metadata, pageBounds, cellBounds, streamingBounds);
        }
        if (!traversal.HasCellBounds || !traversal.HasStreamingBounds)
            return false;
        pageConfiguration.StreamingBounds.Minimum.X = (std::min)(pageConfiguration.StreamingBounds.Minimum.X,
            pageConfiguration.CaptureBounds.Minimum.X);
        pageConfiguration.StreamingBounds.Minimum.Y = (std::min)(pageConfiguration.StreamingBounds.Minimum.Y,
            pageConfiguration.CaptureBounds.Minimum.Y);
        pageConfiguration.StreamingBounds.Minimum.Z = (std::min)(pageConfiguration.StreamingBounds.Minimum.Z,
            pageConfiguration.CaptureBounds.Minimum.Z);
        pageConfiguration.StreamingBounds.Maximum.X = (std::max)(pageConfiguration.StreamingBounds.Maximum.X,
            pageConfiguration.CaptureBounds.Maximum.X);
        pageConfiguration.StreamingBounds.Maximum.Y = (std::max)(pageConfiguration.StreamingBounds.Maximum.Y,
            pageConfiguration.CaptureBounds.Maximum.Y);
        pageConfiguration.StreamingBounds.Maximum.Z = (std::max)(pageConfiguration.StreamingBounds.Maximum.Z,
            pageConfiguration.CaptureBounds.Maximum.Z);
        return pageConfiguration.CaptureBounds.IsValid() && pageConfiguration.StreamingBounds.IsValid();
    }

    /** Copies facts only for cells intersecting the submitted page or batch XY envelope. */
    bool PrivateWorldNative::VisitRuntimeGridCellMetadata(void* context,
        const Native::RuntimeGridCellMetadata& metadata)
    {
        auto& traversal = *static_cast<SpatialResolutionTraversalContext*>(context);
        if (!metadata.GridName.IsValid() || !metadata.CellBounds.Valid || !metadata.StreamingBounds.Valid ||
            !std::isfinite(metadata.CellSize) || metadata.CellSize <= 0.0 ||
            !std::isfinite(metadata.LoadingRange) || metadata.LoadingRange < 0.0)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private World Partition grid metadata rejected, operation = ValidateRuntimeGridCellMetadata, gridNameValid = %u, cellBoundsValid = %u, streamingBoundsValid = %u, cellSize = %.17g, loadingRange = %.17g",
                metadata.GridName.IsValid() ? 1u : 0u, metadata.CellBounds.Valid ? 1u : 0u,
                metadata.StreamingBounds.Valid ? 1u : 0u, metadata.CellSize, metadata.LoadingRange);
            return false;
        }
        const ITerrainDataProvider::Bounds cellBounds{
            {metadata.CellBounds.Minimum[0], metadata.CellBounds.Minimum[1], metadata.CellBounds.Minimum[2]},
            {metadata.CellBounds.Maximum[0], metadata.CellBounds.Maximum[1], metadata.CellBounds.Maximum[2]}};
        const ITerrainDataProvider::Bounds streamingBounds{
            {metadata.StreamingBounds.Minimum[0], metadata.StreamingBounds.Minimum[1],
                metadata.StreamingBounds.Minimum[2]},
            {metadata.StreamingBounds.Maximum[0], metadata.StreamingBounds.Maximum[1],
                metadata.StreamingBounds.Maximum[2]}};
        if (!cellBounds.IsValid() || !streamingBounds.IsValid())
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private World Partition grid metadata rejected, operation = ValidateConvertedGridBounds, cellBoundsValid = %u, streamingBoundsValid = %u",
                cellBounds.IsValid() ? 1u : 0u, streamingBounds.IsValid() ? 1u : 0u);
            return false;
        }
        const auto& resolutionFootprintBounds = *traversal.ResolutionFootprintBounds;
        if (cellBounds.Minimum.X >= resolutionFootprintBounds.Maximum.X ||
            resolutionFootprintBounds.Minimum.X >= cellBounds.Maximum.X ||
            cellBounds.Minimum.Y >= resolutionFootprintBounds.Maximum.Y ||
            resolutionFootprintBounds.Minimum.Y >= cellBounds.Maximum.Y)
            return true;
        traversal.Result->IntersectingCells.push_back(metadata);
        AccumulateRuntimeGridCellMetadata(
            traversal, metadata, resolutionFootprintBounds, cellBounds, streamingBounds);
        return true;
    }

    /** Aggregates one validated native cell without retaining its callback lifetime. */
    void PrivateWorldNative::AccumulateRuntimeGridCellMetadata(
        SpatialResolutionTraversalContext& traversal, const Native::RuntimeGridCellMetadata& metadata,
        const ITerrainDataProvider::Bounds& resolutionFootprintBounds,
        const ITerrainDataProvider::Bounds& cellBounds,
        const ITerrainDataProvider::Bounds& streamingBounds)
    {
        auto& result = *traversal.Result;
        ++result.IntersectingCellCount;
        const auto grid = std::find(result.TargetGrids.begin(), result.TargetGrids.end(), metadata.GridName);
        if (grid == result.TargetGrids.end())
            result.TargetGrids.push_back(metadata.GridName);
        if (!traversal.HasCellBounds)
        {
            result.CaptureBounds = {{resolutionFootprintBounds.Minimum.X,
                resolutionFootprintBounds.Minimum.Y, cellBounds.Minimum.Z},
                {resolutionFootprintBounds.Maximum.X,
                    resolutionFootprintBounds.Maximum.Y, cellBounds.Maximum.Z}};
            result.MinimumCellSize = metadata.CellSize;
            traversal.HasCellBounds = true;
        }
        else
        {
            result.CaptureBounds.Minimum.Z = (std::min)(result.CaptureBounds.Minimum.Z, cellBounds.Minimum.Z);
            result.CaptureBounds.Maximum.Z = (std::max)(result.CaptureBounds.Maximum.Z, cellBounds.Maximum.Z);
            result.MinimumCellSize = (std::min)(result.MinimumCellSize, metadata.CellSize);
        }
        result.MaximumLoadingRange = (std::max)(result.MaximumLoadingRange, metadata.LoadingRange);
        if (!traversal.HasStreamingBounds)
        {
            result.StreamingBounds = streamingBounds;
            traversal.HasStreamingBounds = true;
        }
        else
        {
            auto& current = result.StreamingBounds;
            current.Minimum.X = (std::min)(current.Minimum.X, streamingBounds.Minimum.X);
            current.Minimum.Y = (std::min)(current.Minimum.Y, streamingBounds.Minimum.Y);
            current.Minimum.Z = (std::min)(current.Minimum.Z, streamingBounds.Minimum.Z);
            current.Maximum.X = (std::max)(current.Maximum.X, streamingBounds.Maximum.X);
            current.Maximum.Y = (std::max)(current.Maximum.Y, streamingBounds.Maximum.Y);
            current.Maximum.Z = (std::max)(current.Maximum.Z, streamingBounds.Maximum.Z);
        }
    }

    /** Applies library-owned state and HLOD decisions to one synchronously borrowed candidate. */
    bool PrivateWorldNative::VisitRuntimeCellCandidate(void* context,
        Native::ObjectHandleBase candidate, void* streamingContext)
    {
        auto& traversal = *static_cast<RuntimeCellTraversalContext*>(context);
        return traversal.Owner->CopyRequiredCell(streamingContext, candidate, *traversal.Bounds,
            traversal.LevelStreamingPropertyName, traversal.LevelStreamingClassName, *traversal.Result);
    }

    /** Applies effective-state, HLOD, bounds and package-identity policy in the original order. */
    bool PrivateWorldNative::CopyRequiredCell(void* streamingContext,
        Native::ObjectHandleBase candidate, const ITerrainDataProvider::Bounds& bounds,
        StreamingName levelStreamingPropertyName, StreamingName levelStreamingClassName,
        CellDiscoveryResult& result) const
    {
        if (!candidate || !_access.IsHlodEnabled || !_access.GetRuntimeCellEffectiveState ||
            !_access.IsRuntimeCellHlod || !_access.ReadRuntimeCellBounds)
            return false;
        const bool hlodEnabled = _access.IsHlodEnabled(_access.Context);
        const auto wantedState = _access.GetRuntimeCellEffectiveState(
            _access.Context, candidate, streamingContext);
        if (wantedState == Native::RuntimeCellEffectiveState::Invalid)
            return false;
        if (wantedState != Native::RuntimeCellEffectiveState::Activated)
        {
            ++result.DataLayerExcluded;
            return true;
        }
        if (_access.IsRuntimeCellHlod(_access.Context, candidate) && !hlodEnabled)
        {
            ++result.HLODExcluded;
            return true;
        }
        return CopyIntersectingCellIdentity(candidate, bounds, levelStreamingPropertyName,
            levelStreamingClassName, result);
    }

    /** Applies exact inclusive 3D intersection before resolving either native package identity. */
    bool PrivateWorldNative::CopyIntersectingCellIdentity(Native::ObjectHandleBase candidate,
        const ITerrainDataProvider::Bounds& bounds, StreamingName levelStreamingPropertyName,
        StreamingName levelStreamingClassName, CellDiscoveryResult& result) const
    {
        Native::RuntimeCellBounds cellBounds;
        if (!_access.ReadRuntimeCellBounds(_access.Context, candidate, cellBounds) || !cellBounds.Valid)
            return false;
        const bool intersects = cellBounds.Minimum[0] <= bounds.Maximum.X &&
            cellBounds.Maximum[0] >= bounds.Minimum.X && cellBounds.Minimum[1] <= bounds.Maximum.Y &&
            cellBounds.Maximum[1] >= bounds.Minimum.Y && cellBounds.Minimum[2] <= bounds.Maximum.Z &&
            cellBounds.Maximum[2] >= bounds.Minimum.Z;
        if (!intersects)
        {
            ++result.BoundsExcluded;
            return true;
        }
        const auto levelStreaming = ResolveCellLevelStreaming(
            candidate, levelStreamingPropertyName, levelStreamingClassName);
        StreamingName sourcePackage;
        StreamingName privatePackage;
        if (!levelStreaming || !CopyPackageIdentity(
                _access.GetStreamingLevelPackageName(_access.Context, levelStreaming), sourcePackage) ||
            !CopyPackageIdentity(_access.GetRuntimeCellPackageName(_access.Context, candidate), privatePackage) ||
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

    /** Preserves derived-first field order and shared reflection validation for the exact matching property. */
    Native::ObjectHandleBase PrivateWorldNative::ResolveCellLevelStreaming(
        Native::ObjectHandleBase cell, StreamingName propertyName, StreamingName className) const
    {
        RuntimeCellPropertyTraversalContext traversal{this, cell, propertyName, className};
        _access.EnumerateRuntimeCellFields(_access.Context, cell, &VisitRuntimeCellProperty, &traversal);
        return traversal.Accepted ? traversal.LevelStreaming : Native::ObjectHandleBase{};
    }

    /** Validates matching native property facts before retrieving and class-checking the borrowed object. */
    bool PrivateWorldNative::VisitRuntimeCellProperty(void* context,
        Native::NativeNameIdentity fieldName, void* field)
    {
        auto& traversal = *static_cast<RuntimeCellPropertyTraversalContext*>(context);
        if (fieldName != traversal.PropertyName)
            return true;
        Native::RuntimeCellPropertyFacts facts;
        if (!traversal.Owner->_access.ReadRuntimeCellPropertyFacts(
                traversal.Owner->_access.Context, field, facts) ||
            !facts.IsObjectProperty || facts.ArrayDimension != 1 ||
            facts.ElementSize != sizeof(void*) || !facts.PropertyClass ||
            facts.PropertyClassName != traversal.ClassName)
            return false;
        const auto streamingObject = traversal.Owner->_access.GetRuntimeCellPropertyObject(
            traversal.Owner->_access.Context, traversal.Cell, facts.Property);
        if (!streamingObject || !traversal.Owner->_access.IsA(
                traversal.Owner->_access.Context, streamingObject, facts.PropertyClass))
            return false;
        traversal.LevelStreaming = streamingObject;
        traversal.Accepted = true;
        return false;
    }

    /** Preserves the positive comparison-index and nonnegative name-number checks. */
    bool PrivateWorldNative::CopyPackageIdentity(Native::NativeNameIdentity nativeName,
        StreamingName& identity)
    {
        if (!nativeName.IsValid() || nativeName.Number > static_cast<std::uint32_t>(
                (std::numeric_limits<std::int32_t>::max)()))
            return false;
        identity = nativeName;
        return true;
    }

    /** Activates the consumer-owned RHI-depth fence over preceding native cleanup submissions. */
    void PrivateWorldNative::BeginFence()
    {
        if (_state->Active)
            std::terminate();
        _access.ConstructFence(_access.Context, _state->Storage);
        _state->Active = true;
        _access.BeginFence(_access.Context, _state->Storage);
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
