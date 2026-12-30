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
    bool PrivateWorldNative::IsLevelReady(Native::ObjectHandleBase level, const char** blocker) const
    {
        const char* reason = nullptr;
        Native::PrivateWorldAccess::BasicLevelState state;
        if (!level)
            reason = "loaded level handle unavailable";
        else if (!_access.ReadBasicLevelState(_access.Context, level, true, false, state))
        {
            reason = "native level state unavailable";
            Logf(Level::Error,
                "Private Terrain level state read failed, operation = ReadBasicLevelState, level = %p",
                level.GetOpaque());
        }
        else if (!state.ComponentsRegistered)
            reason = "level components are not registered";
        else if (!state.Visible)
            reason = "native level is not visible";
        if (blocker)
            *blocker = reason;
        return reason == nullptr;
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
        CellDiscoveryResult& result, bool imageDerived) const
    {
        result = {};
        if (!world || !streamingPolicy || !bounds.IsValid() || definition.TargetGrids.empty())
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming cell discovery failed, operation = ValidateCellQueryInputs, worldAvailable = %u, policyAvailable = %u, regionVolumeValid = %u, targetGridCount = %zu",
                world ? 1u : 0u, streamingPolicy ? 1u : 0u, bounds.IsValid() ? 1u : 0u,
                definition.TargetGrids.size());
            return false;
        }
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
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming cell discovery failed, operation = ValidateCellQueryContract, reason = required property identity or discovery callback unavailable");
            return false;
        }
        const Native::RuntimeCellQueryDescription query{
            definition.SourcePosition,
            definition.Radius,
            definition.TargetGrids.data(),
            definition.TargetGrids.size(),
            effectiveDataLayers.data(),
            effectiveDataLayers.size()};
        RuntimeCellTraversalContext traversal{this, &bounds, levelStreamingPropertyName,
            levelStreamingClassName, &result, imageDerived};
        const bool traversalCompleted = _access.QueryRuntimeCellCandidates(_access.Context, world,
            streamingPolicy, query, &VisitRuntimeCellCandidate, &traversal, result.CandidateCount);
        if (!traversalCompleted || (!imageDerived && result.RequiredCells.empty()))
        {
            ReportCellDiscoveryFailure(traversalCompleted, query, bounds, result);
            return false;
        }
        return true;
    }

    /** Reports exclusions, retained candidates and the exact batch region after failed discovery. */
    void PrivateWorldNative::ReportCellDiscoveryFailure(bool traversalCompleted,
        const Native::RuntimeCellQueryDescription& query, const ITerrainDataProvider::Bounds& bounds,
        const CellDiscoveryResult& result)
    {
        const char* reason = !traversalCompleted ? "native candidate traversal failed or stopped" :
            result.CandidateCount == 0 ? "native query returned no candidates" :
            "no candidate satisfied exact residency selection";

        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
            "Private streaming cell discovery failed, operation = ResolveRequiredCellSet, reason = %s, enumerated = %zu, visited = %zu, validBounds = %zu, invalidState = %zu, unavailableBounds = %zu, malformedBounds = %zu, dataLayerExcluded = %zu, hlodExcluded = %zu, boundsExcluded = %zu, identityRejected = %zu, duplicate = %zu, retained = %zu, targetGrids = %zu, queryDataLayers = %zu, sourceCenter = (%.17g, %.17g, %.17g), sourceRadius = %.9g, regionMinimum = (%.17g, %.17g, %.17g), regionMaximum = (%.17g, %.17g, %.17g)",
            reason, result.CandidateCount, result.VisitedCount, result.ValidBoundsCount, result.InvalidStateCount,
            result.UnavailableBoundsCount, result.MalformedBoundsCount, result.DataLayerExcluded, result.HLODExcluded,
            result.BoundsExcluded, result.IdentityRejectedCount, result.DuplicateCount, result.RequiredCells.size(),
            query.TargetGridCount, query.DataLayerCount, query.SourcePosition[0], query.SourcePosition[1],
            query.SourcePosition[2], static_cast<double>(query.Radius), bounds.Minimum.X, bounds.Minimum.Y,
            bounds.Minimum.Z, bounds.Maximum.X, bounds.Maximum.Y, bounds.Maximum.Z);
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
                &VisitRuntimeGridCellMetadata, &traversal, nativeCellCount))
            return false;
        if (!traversal.HasCellBounds)
        {
            Logf(Level::Error,
                "Private Terrain capture bounds unavailable, operation = ResolveSpatialConfiguration, hash = %p, nativeSpatialCells = %zu, reason = no spatial cell coverage for requested image",
                runtimeHash.GetOpaque(), nativeCellCount);
            return false;
        }
        result.StreamingBounds = result.CaptureBounds;
        if (!result.CaptureBounds.IsValid() || !result.StreamingBounds.IsValid())
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private World Partition spatial resolution failed, operation = ValidateResolvedBatchVolume, captureZ = (%.17g, %.17g), streamingZ = (%.17g, %.17g), requiredBounds = positive volume",
                result.CaptureBounds.Minimum.Z, result.CaptureBounds.Maximum.Z,
                result.StreamingBounds.Minimum.Z, result.StreamingBounds.Maximum.Z);
            return false;
        }
        return true;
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
            AccumulateRuntimeGridCellMetadata(traversal, metadata, pageBounds, cellBounds);
        }
        if (!traversal.HasCellBounds)
            return false;
        pageConfiguration.StreamingBounds = pageConfiguration.CaptureBounds;
        if (!pageConfiguration.CaptureBounds.IsValid() || !pageConfiguration.StreamingBounds.IsValid())
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private World Partition spatial resolution failed, operation = ValidateResolvedPageVolume, captureZ = (%.17g, %.17g), streamingZ = (%.17g, %.17g), requiredBounds = positive volume",
                pageConfiguration.CaptureBounds.Minimum.Z, pageConfiguration.CaptureBounds.Maximum.Z,
                pageConfiguration.StreamingBounds.Minimum.Z, pageConfiguration.StreamingBounds.Maximum.Z);
            return false;
        }
        return true;
    }

    /** Reports one rejected native box and its numerical relation to the submitted XY footprint. */
    void PrivateWorldNative::ReportRejectedGridBox(const void* traversal, const char* boxName,
        const Native::RuntimeCellBounds& bounds, const ITerrainDataProvider::Bounds& footprint)
    {
        unsigned finiteMinimum[3]{};
        unsigned finiteMaximum[3]{};
        const char* axisOrder[3]{};
        unsigned positiveExtent[3]{};
        double span[3]{};
        bool canCompareXY = true;
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const double minimum = bounds.Minimum[axis];
            const double maximum = bounds.Maximum[axis];
            finiteMinimum[axis] = std::isfinite(minimum);
            finiteMaximum[axis] = std::isfinite(maximum);
            const bool finite = finiteMinimum[axis] && finiteMaximum[axis];
            axisOrder[axis] = !finite ? "indeterminate" :
                minimum < maximum ? "increasing" : minimum == maximum ? "equal" : "inverted";
            positiveExtent[axis] = finite && minimum < maximum;
            span[axis] = finite ? maximum - minimum : std::numeric_limits<double>::quiet_NaN();
            if (axis < 2)
                canCompareXY &= finite && minimum <= maximum;
        }

        const char* footprintIntersection = "indeterminate";
        if (canCompareXY)
        {
            const bool intersects = bounds.Minimum[0] < footprint.Maximum.X &&
                footprint.Minimum.X < bounds.Maximum[0] &&
                bounds.Minimum[1] < footprint.Maximum.Y && footprint.Minimum.Y < bounds.Maximum[1];
            footprintIntersection = intersects ? "intersects" : "disjoint";
        }

        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
            "Private World Partition rejected bounds detail, operation = ValidateConvertedGridBounds, traversal = %p, box = %s, nativeValid = %u, minimum = (%.17g, %.17g, %.17g), maximum = (%.17g, %.17g, %.17g), span = (%.17g, %.17g, %.17g), finiteMinimum = (%u, %u, %u), finiteMaximum = (%u, %u, %u), axisOrder = (%s, %s, %s), positiveExtent = (%u, %u, %u), footprintIntersectionXY = %s",
            traversal, boxName, static_cast<unsigned>(bounds.Valid),
            bounds.Minimum[0], bounds.Minimum[1], bounds.Minimum[2],
            bounds.Maximum[0], bounds.Maximum[1], bounds.Maximum[2], span[0], span[1], span[2],
            finiteMinimum[0], finiteMinimum[1], finiteMinimum[2],
            finiteMaximum[0], finiteMaximum[1], finiteMaximum[2],
            axisOrder[0], axisOrder[1], axisOrder[2],
            positiveExtent[0], positiveExtent[1], positiveExtent[2], footprintIntersection);
    }

    /** Tests whether native census bounds can contribute horizontal coverage and an ordered height range. */
    bool PrivateWorldNative::HasUsableGridBounds(const ITerrainDataProvider::Bounds& bounds)
    {
        return bounds.Minimum.IsFinite() && bounds.Maximum.IsFinite() &&
            bounds.Minimum.X < bounds.Maximum.X && bounds.Minimum.Y < bounds.Maximum.Y &&
            bounds.Minimum.Z <= bounds.Maximum.Z;
    }

    /** Copies facts only for cells intersecting the submitted page or batch XY envelope. */
    bool PrivateWorldNative::VisitRuntimeGridCellMetadata(void* context,
        const Native::RuntimeGridCellMetadata& metadata)
    {
        auto& traversal = *static_cast<SpatialResolutionTraversalContext*>(context);
        if (!metadata.GridName.IsValid() || !metadata.CellBounds.Valid || !metadata.StreamingBounds.Valid ||
            !std::isfinite(metadata.CellSize) || metadata.CellSize <= 0.0)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private World Partition grid metadata rejected, operation = ValidateRuntimeGridCellMetadata, gridNameValid = %u, cellBoundsValid = %u, streamingBoundsValid = %u, cellSize = %.17g",
                metadata.GridName.IsValid() ? 1u : 0u, metadata.CellBounds.Valid ? 1u : 0u,
                metadata.StreamingBounds.Valid ? 1u : 0u, metadata.CellSize);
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
        const bool cellBoundsValid = HasUsableGridBounds(cellBounds);
        const bool streamingBoundsValid = HasUsableGridBounds(streamingBounds);
        if (!cellBoundsValid || !streamingBoundsValid)
        {
            const auto& footprint = *traversal.ResolutionFootprintBounds;
            const bool identicalCoordinates = metadata.CellBounds.Minimum == metadata.StreamingBounds.Minimum &&
                metadata.CellBounds.Maximum == metadata.StreamingBounds.Maximum;
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private World Partition grid metadata rejected, operation = ValidateConvertedGridBounds, traversal = %p, gridComparisonIndex = %d, gridNumber = %u, cellBoundsValid = %u, streamingBoundsValid = %u, identicalCoordinates = %u, footprintMinimum = (%.17g, %.17g, %.17g), footprintMaximum = (%.17g, %.17g, %.17g), requiredBounds = finite with positive horizontal area and ordered Z",
                static_cast<const void*>(context), metadata.GridName.ComparisonIndex, metadata.GridName.Number,
                cellBoundsValid ? 1u : 0u, streamingBoundsValid ? 1u : 0u,
                static_cast<unsigned>(identicalCoordinates), footprint.Minimum.X, footprint.Minimum.Y,
                footprint.Minimum.Z, footprint.Maximum.X, footprint.Maximum.Y, footprint.Maximum.Z);
            ReportRejectedGridBox(context, "cell", metadata.CellBounds, footprint);
            ReportRejectedGridBox(context, "streaming", metadata.StreamingBounds, footprint);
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
            traversal, metadata, resolutionFootprintBounds, cellBounds);
        return true;
    }

    /** Aggregates one validated native cell without retaining its callback lifetime. */
    void PrivateWorldNative::AccumulateRuntimeGridCellMetadata(
        SpatialResolutionTraversalContext& traversal, const Native::RuntimeGridCellMetadata& metadata,
        const ITerrainDataProvider::Bounds& resolutionFootprintBounds,
        const ITerrainDataProvider::Bounds& cellBounds)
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
    }

    /** Visits a borrowed candidate using one authoritative classification and identity. */
    bool PrivateWorldNative::VisitRuntimeCellCandidate(void* context,
        const Native::RuntimeCellCandidate& candidate, void* streamingContext)
    {
        const auto& traversal = *static_cast<RuntimeCellTraversalContext*>(context);
        ++traversal.Result->VisitedCount;
        if (!candidate.Cell)
        {
            Logf(Level::Error, "Private Terrain discovery failed, operation = VisitNativeCellCandidate, reason = missing native cell");
            return false;
        }
        GridDiscoveryCounts* grid = nullptr;
        if (traversal.ImageDerived)
        {
            if (candidate.SpatialClass == Native::RuntimeCellSpatialClass::Unavailable ||
                !candidate.GridObserved ||
                (candidate.SpatialClass == Native::RuntimeCellSpatialClass::Spatial && !candidate.GridName.IsValid()))
            {
                Logf(Level::Error,
                    "Private Terrain discovery failed, operation = ValidateCandidateMetadata, cell = %p, gridIndex = %d, gridNumber = %u, gridObserved = %u, spatialClass = %u",
                    candidate.Cell.GetOpaque(), candidate.GridName.ComparisonIndex, candidate.GridName.Number,
                    candidate.GridObserved ? 1u : 0u, static_cast<unsigned int>(candidate.SpatialClass));
                return false;
            }
            grid = &CountGridCandidate(candidate, *traversal.Result);
        }
        return traversal.Owner->CopyRequiredCell(streamingContext, candidate, traversal, grid);
    }

    /** Counts the borrowed native grid fact without assigning cells by matching bounds. */
    PrivateWorldNative::GridDiscoveryCounts& PrivateWorldNative::CountGridCandidate(
        const Native::RuntimeCellCandidate& candidate, CellDiscoveryResult& result)
    {
        auto existing = std::find_if(result.Grids.begin(), result.Grids.end(),
            [&candidate](const GridDiscoveryCounts& grid) { return grid.Grid == candidate.GridName; });
        if (existing == result.Grids.end() && result.Grids.size() < 16)
        {
            result.Grids.push_back({candidate.GridName});
            existing = result.Grids.end() - 1;
        }
        auto& counts = existing == result.Grids.end() ? result.OtherGrids : *existing;
        ++counts.Candidates;
        if (candidate.SpatialClass == Native::RuntimeCellSpatialClass::Spatial)
            ++counts.Spatial;
        else
            ++counts.NonSpatial;
        return counts;
    }

    /** Applies native effective-state and HLOD policy before bounds and package resolution. */
    bool PrivateWorldNative::CopyRequiredCell(void* streamingContext,
        const Native::RuntimeCellCandidate& candidate, const RuntimeCellTraversalContext& traversal,
        GridDiscoveryCounts* grid) const
    {
        auto& result = *traversal.Result;
        const bool hlodEnabled = _access.IsHlodEnabled(_access.Context);
        const auto wantedState = _access.GetRuntimeCellEffectiveState(
            _access.Context, candidate.Cell, streamingContext);
        if (wantedState == Native::RuntimeCellEffectiveState::Invalid)
        {
            ++result.InvalidStateCount;
            Logf(Level::Error,
                "Private streaming candidate rejected, operation = GetRuntimeCellEffectiveState, cell = %p, reason = invalid native wanted state",
                candidate.Cell.GetOpaque());
            return false;
        }
        const bool hlod = (grid || wantedState == Native::RuntimeCellEffectiveState::Activated) &&
            _access.IsRuntimeCellHlod(_access.Context, candidate.Cell);
        if (grid && hlod)
            ++grid->Hlod;
        if (wantedState != Native::RuntimeCellEffectiveState::Activated)
        {
            ++result.DataLayerExcluded;
            if (grid)
                ++grid->DataLayerExcluded;
            return true;
        }
        if (hlod && !hlodEnabled)
        {
            ++result.HLODExcluded;
            if (grid)
                ++grid->HlodExcluded;
            return true;
        }
        return CopyIntersectingCellIdentity(candidate, traversal, grid);
    }

    /** Keeps native dependencies separate from the spatial footprint and Z calculation. */
    bool PrivateWorldNative::CopyIntersectingCellIdentity(const Native::RuntimeCellCandidate& candidate,
        const RuntimeCellTraversalContext& traversal, GridDiscoveryCounts* grid) const
    {
        auto& result = *traversal.Result;
        const auto& bounds = *traversal.Bounds;
        const bool spatial = candidate.SpatialClass == Native::RuntimeCellSpatialClass::Spatial;
        Native::RuntimeCellBounds cellBounds;
        if (!traversal.ImageDerived || spatial)
        {
            if (!ReadOrderedCandidateBounds(candidate.Cell, cellBounds, result))
                return false;
            const bool intersects = traversal.ImageDerived
                ? cellBounds.Minimum[0] < bounds.Maximum.X && cellBounds.Maximum[0] > bounds.Minimum.X &&
                    cellBounds.Minimum[1] < bounds.Maximum.Y && cellBounds.Maximum[1] > bounds.Minimum.Y
                : cellBounds.Minimum[0] <= bounds.Maximum.X && cellBounds.Maximum[0] >= bounds.Minimum.X &&
                    cellBounds.Minimum[1] <= bounds.Maximum.Y && cellBounds.Maximum[1] >= bounds.Minimum.Y &&
                    cellBounds.Minimum[2] <= bounds.Maximum.Z && cellBounds.Maximum[2] >= bounds.Minimum.Z;
            if (!intersects)
            {
                ++result.BoundsExcluded;
                if (grid)
                    ++grid->BoundsExcluded;
                return true;
            }
        }
        const auto stream = ResolveCellLevelStreaming(candidate.Cell, traversal.LevelStreamingPropertyName,
            traversal.LevelStreamingClassName);
        RequiredStreamingCell pair;
        if (!stream || !ResolveRequiredPackagePair(candidate.Cell, stream, pair.SourcePackage, pair.PrivatePackage))
        {
            ++result.IdentityRejectedCount;
            return false;
        }
        if (traversal.ImageDerived && spatial)
            AccumulateRequiredElevation(cellBounds, pair.SourcePackage, result);
        if (std::find(result.RequiredCells.begin(), result.RequiredCells.end(), pair) != result.RequiredCells.end())
        {
            ++result.DuplicateCount;
            if (grid)
                ++grid->Duplicates;
            return true;
        }
        result.RequiredCells.push_back(pair);
        if (grid)
        {
            ++grid->Required;
            if (!spatial)
                ++result.NonSpatialCells;
        }
        return true;
    }

    /** Accumulates the two limiting endpoints and their validated source package identities. */
    void PrivateWorldNative::AccumulateRequiredElevation(const Native::RuntimeCellBounds& bounds,
        StreamingName package, CellDiscoveryResult& result)
    {
        if (result.SpatialCells == 0 || bounds.Minimum[2] > result.HighestMinimumZ)
        {
            result.HighestMinimumZ = bounds.Minimum[2];
            result.HighestMinimumPackage = package;
        }
        if (result.SpatialCells == 0 || bounds.Maximum[2] < result.LowestMaximumZ)
        {
            result.LowestMaximumZ = bounds.Maximum[2];
            result.LowestMaximumPackage = package;
        }
        ++result.SpatialCells;
    }

    /** Reads one native spatial box, admitting closed planar geometry but rejecting malformed values. */
    bool PrivateWorldNative::ReadOrderedCandidateBounds(Native::ObjectHandleBase candidate,
        Native::RuntimeCellBounds& cellBounds, CellDiscoveryResult& result) const
    {
        const bool boundsRead = _access.ReadRuntimeCellBounds(_access.Context, candidate, cellBounds);
        const bool orderedBounds = std::isfinite(cellBounds.Minimum[0]) && std::isfinite(cellBounds.Maximum[0]) &&
            std::isfinite(cellBounds.Minimum[1]) && std::isfinite(cellBounds.Maximum[1]) &&
            std::isfinite(cellBounds.Minimum[2]) && std::isfinite(cellBounds.Maximum[2]) &&
            cellBounds.Minimum[0] <= cellBounds.Maximum[0] && cellBounds.Minimum[1] <= cellBounds.Maximum[1] &&
            cellBounds.Minimum[2] <= cellBounds.Maximum[2];
        if (boundsRead && cellBounds.Valid && orderedBounds)
        {
            ++result.ValidBoundsCount;
            return true;
        }
        if (boundsRead && cellBounds.Valid)
            ++result.MalformedBoundsCount;
        else
            ++result.UnavailableBoundsCount;
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
            "Private streaming candidate rejected, operation = ValidateRuntimeCellBounds, cell = %p, boundsRead = %u, nativeValid = %u, minimum = (%.17g, %.17g, %.17g), maximum = (%.17g, %.17g, %.17g), requirement = finite ordered axes",
            candidate.GetOpaque(), boundsRead ? 1u : 0u, cellBounds.Valid ? 1u : 0u,
            cellBounds.Minimum[0], cellBounds.Minimum[1], cellBounds.Minimum[2],
            cellBounds.Maximum[0], cellBounds.Maximum[1], cellBounds.Maximum[2]);
        return false;
    }

    /** Resolves distinct on-disk and instanced identities from existing native observations. */
    bool PrivateWorldNative::ResolveRequiredPackagePair(Native::ObjectHandleBase cell,
        Native::ObjectHandleBase stream, StreamingName& sourcePackage, StreamingName& privatePackage) const
    {
        const auto source = _access.GetStreamingLevelPackageName(_access.Context, stream);
        const auto destination = _access.GetRuntimeCellPackageName(_access.Context, cell);
        const bool sourceValid = CopyPackageIdentity(source, sourcePackage);
        const bool destinationValid = CopyPackageIdentity(destination, privatePackage);
        if (sourceValid && destinationValid && sourcePackage != privatePackage)
            return true;
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
            "Private streaming candidate rejected, operation = ValidateRequiredPackagePair, cell = %p, stream = %p, sourceIndex = %d, sourceNumber = %u, destinationIndex = %d, destinationNumber = %u, sourceValid = %u, destinationValid = %u, reason = distinct source and private package identities required",
            cell.GetOpaque(), stream.GetOpaque(), source.ComparisonIndex, source.Number,
            destination.ComparisonIndex, destination.Number, sourceValid ? 1u : 0u,
            destinationValid ? 1u : 0u);
        return false;
    }

    /** Preserves derived-first field order and shared reflection validation for the exact matching property. */
    Native::ObjectHandleBase PrivateWorldNative::ResolveCellLevelStreaming(
        Native::ObjectHandleBase cell, StreamingName propertyName, StreamingName className) const
    {
        RuntimeCellPropertyTraversalContext traversal{this, cell, propertyName, className};
        const bool visitedAll = _access.EnumerateRuntimeCellFields(
            _access.Context, cell, &VisitRuntimeCellProperty, &traversal);
        if (!traversal.Accepted && !traversal.MatchedField)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming candidate rejected, operation = ResolveCellLevelStreaming, cell = %p, visitedAllFields = %u, reason = matching LevelStreaming field not observed",
                cell.GetOpaque(), visitedAll ? 1u : 0u);
        }
        return traversal.Accepted ? traversal.LevelStreaming : Native::ObjectHandleBase{};
    }

    /** Validates matching native property facts before retrieving and class-checking the borrowed object. */
    bool PrivateWorldNative::VisitRuntimeCellProperty(void* context,
        Native::NativeNameIdentity fieldName, void* field)
    {
        auto& traversal = *static_cast<RuntimeCellPropertyTraversalContext*>(context);
        if (fieldName != traversal.PropertyName)
            return true;
        traversal.MatchedField = true;
        Native::RuntimeCellPropertyFacts facts;
        const bool factsRead = traversal.Owner->_access.ReadRuntimeCellPropertyFacts(
            traversal.Owner->_access.Context, field, facts);
        if (!factsRead || !facts.IsObjectProperty || facts.ArrayDimension != 1 ||
            facts.ElementSize != sizeof(void*) || !facts.PropertyClass ||
            facts.PropertyClassName != traversal.ClassName)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming candidate rejected, operation = ValidateCellStreamingProperty, cell = %p, factsRead = %u, objectProperty = %u, arrayDimension = %d, elementSize = %zu, actualClassIndex = %d, actualClassNumber = %u, expectedClassIndex = %d, expectedClassNumber = %u",
                traversal.Cell.GetOpaque(), factsRead ? 1u : 0u, facts.IsObjectProperty ? 1u : 0u,
                facts.ArrayDimension, facts.ElementSize, facts.PropertyClassName.ComparisonIndex,
                facts.PropertyClassName.Number, traversal.ClassName.ComparisonIndex, traversal.ClassName.Number);
            return false;
        }
        const auto streamingObject = traversal.Owner->_access.GetRuntimeCellPropertyObject(
            traversal.Owner->_access.Context, traversal.Cell, facts.Property);
        if (!streamingObject || !traversal.Owner->_access.IsA(
                traversal.Owner->_access.Context, streamingObject, facts.PropertyClass))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming candidate rejected, operation = ValidateCellStreamingObject, cell = %p, stream = %p, reason = LevelStreaming value is unavailable or has the wrong native class",
                traversal.Cell.GetOpaque(), streamingObject.GetOpaque());
            return false;
        }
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
