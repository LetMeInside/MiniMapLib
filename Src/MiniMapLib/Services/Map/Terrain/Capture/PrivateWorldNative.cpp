// Owns private-world policy while delegating native observations and traversal to the consumer.
#include "PrivateWorldNative.h"
#include <MiniMapLib/Services/Map/Terrain/Capture/PrivateStreamingDefinition.h>
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
#include <utility>
#endif
#include <exception>
#include <algorithm>
#include <cstddef>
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
