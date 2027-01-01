// Orchestrates one retained private region using neutral native handles and isolated host SDK bridges.
// Submission is internal and explicit; this file adds no automatic request, scheduler or capture work.
#include "PrivateStreamingSession.h"
#include <MiniMapLib/Services/Map/Terrain/Native/RetainedPackageObjectAdopter.h>
#include <MiniMapLib/Services/Map/Terrain/Capture/WorldPartitionAdmissionScope.h>
#include <MiniMapLib/Services/Map/Terrain/Capture/WorldPartitionUnregistration.h>
#include <MiniMapLib/Services/Log.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainProfile.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

namespace MiniMapLib::Services::Map::Terrain::Capture
{

    /** Keeps construction free of native operations. */
    PrivateStreamingSession::PrivateStreamingSession()
    {
    }

    /** Never converts failure to successful retirement by dropping pointers. */
    PrivateStreamingSession::~PrivateStreamingSession()
    {
        if ((status_ != Status::Inactive && status_ != Status::Retired) || admissionNeedsRetirement_)
            std::terminate();
    }

    /** Writes a stable rejection code without allocating and returns false to the calling gate. */
    bool PrivateStreamingSession::RejectAdmission(const char** rejectionReason, const char* reason) noexcept
    {
        if (rejectionReason)
            *rejectionReason = reason;
        return false;
    }

    /** Defers only transient native GC/purge guards; missing bindings and identity failures stay terminal. */
    bool PrivateStreamingSession::IsTemporaryAdmissionBlock(const char* reason) noexcept
    {
        return reason && (std::strcmp(reason, "garbage-collection-locking-active") == 0 ||
            std::strcmp(reason, "incremental-purge-pending") == 0 ||
            std::strcmp(reason, "incremental-reachability-pending") == 0);
    }

    /** Requires game-thread ownership and complete native dependencies outside collection/purge work. */
    bool PrivateStreamingSession::CanAdvance(const Native::RuntimeStateAccess& runtime,
        const char** rejectionReason) const
    {
        if (rejectionReason)
            *rejectionReason = nullptr;
        if (!runtime.GetNativeDependencyBlocker)
        {
            MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Error,
                "Private Terrain streaming admission failed, operation = RuntimeStateAccess.GetNativeDependencyBlocker, reason = callback is not populated");
            return RejectAdmission(rejectionReason, "native-api-unavailable");
        }
        if (const auto* blocker = runtime.GetNativeDependencyBlocker(runtime.Context))
        {
            MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Error,
                "Private Terrain streaming admission failed, operation = RuntimeStateAccess.GetNativeDependencyBlocker, reason = %s",
                blocker);
            return RejectAdmission(rejectionReason, blocker);
        }
        if (!runtime.IsGameThread(runtime.Context))
            return RejectAdmission(rejectionReason, "not-on-native-game-thread");
        const auto exitPurgeState = runtime.GetExitPurgeState(runtime.Context);
        if (exitPurgeState == Native::RuntimeStateAccess::ExitPurgeState::BindingUnavailable)
            return RejectAdmission(rejectionReason, "exit-purge-binding-unavailable");
        if (exitPurgeState == Native::RuntimeStateAccess::ExitPurgeState::Active)
            return RejectAdmission(rejectionReason, "exit-purge-active");
        if (runtime.IsGarbageCollectingAndLocking(runtime.Context))
            return RejectAdmission(rejectionReason, "garbage-collection-locking-active");
        if (runtime.IsIncrementalPurgePending(runtime.Context))
            return RejectAdmission(rejectionReason, "incremental-purge-pending");
        if (runtime.IsIncrementalReachabilityPending(runtime.Context))
            return RejectAdmission(rejectionReason, "incremental-reachability-pending");
        return true;
    }

    /** Rejects vacuous evidence, reused private package identities and invalid regional requirements. */
    bool PrivateStreamingSession::IsDefinitionValid(const PrivateStreamingDefinition& definition,
        bool allowUnresolvedSpatial)
    {
        if (!definition.SourcePackage.IsValid() || !definition.DestinationPackage.IsValid() ||
            definition.SourcePackage == definition.DestinationPackage ||
            (allowUnresolvedSpatial && !definition.RequiresSpatialResolution) ||
            (!allowUnresolvedSpatial && (definition.RequiresSpatialResolution || definition.TargetGrids.empty() ||
                !std::isfinite(definition.Radius) || definition.Radius <= 0)))
            return false;
        if (!allowUnresolvedSpatial)
        {
            for (double position : definition.SourcePosition)
            {
                if (!std::isfinite(position))
                    return false;
            }
            for (const auto& grid : definition.TargetGrids)
            {
                if (!grid.IsValid())
                    return false;
            }
        }
        for (std::size_t index = 0; index < definition.DataLayers.size(); ++index)
        {
            const auto& layer = definition.DataLayers[index];
            if (!layer.AssetPackage.IsValid() || !layer.AssetName.IsValid() || layer.State > 2)
                return false;
            for (std::size_t previous = 0; previous < index; ++previous)
            {
                if (definition.DataLayers[previous].AssetPackage == layer.AssetPackage &&
                    definition.DataLayers[previous].AssetName == layer.AssetName)
                    return false;
            }
        }
        for (std::size_t index = 0; index < definition.RequiredCells.size(); ++index)
        {
            const auto& cell = definition.RequiredCells[index];
            if (!cell.SourcePackage.IsValid() || !cell.PrivatePackage.IsValid() ||
                cell.SourcePackage == cell.PrivatePackage)
                return false;
            for (std::size_t previous = 0; previous < index; ++previous)
            {
                const auto& existing = definition.RequiredCells[previous];
                if (existing.SourcePackage == cell.SourcePackage &&
                    existing.PrivatePackage == cell.PrivatePackage)
                    return false;
                if (existing.PrivatePackage == cell.PrivatePackage &&
                    existing.SourcePackage != cell.SourcePackage)
                    return false;
            }
        }
        return true;
    }

    /** Publishes one opaque object reference through the current host ownership binding. */
    void PrivateStreamingSession::Retain(Native::ObjectHandleBase object)
    {
        if (object && std::find(owners_.begin(), owners_.end(), object) == owners_.end())
        {
            owners_.push_back(object);
            _bindings.Objects.Retain(_bindings.Objects.Context, object);
        }
    }
    /** Keeps SDK world pointers at the MiniMap boundary while the library observes opaque identities. */
    bool PrivateStreamingSession::ObservePrivateStreamingLevels()
    {
        return levels_.Observe(_bindings.Objects,
            world_, owners_,
            _bindings.WorldStreaming, _bindings.LevelStreaming);
    }

    /** Checks admission invariants, prepares host interception and submits the asynchronous root request. */
    bool PrivateStreamingSession::Submit(PrivateStreamingDefinition definition, Native::WorldHandle gameplayWorldHandle,
        std::uint64_t generation, const ITerrainDataProvider::CaptureDefinition& residencyDefinition,
        Native::TerrainBindings bindings, const char** rejectionReason)
    {
        const auto gameplayWorld = gameplayWorldHandle;
        if (rejectionReason)
            *rejectionReason = nullptr;
        if (status_ != Status::Inactive)
            return RejectAdmission(rejectionReason, "private-session-not-inactive");
        if (!bindings.Runtime.IsGameThread || !bindings.Runtime.GetExitPurgeState ||
            !bindings.Runtime.IsGarbageCollectingAndLocking || !bindings.Runtime.IsIncrementalPurgePending ||
            !bindings.Runtime.IsIncrementalReachabilityPending)
            return RejectAdmission(rejectionReason, "runtime-state-binding-unavailable");
        if (!CanAdvance(bindings.Runtime, rejectionReason))
            return false;
        if (!gameplayWorld)
            return RejectAdmission(rejectionReason, "gameplay-world-unavailable");
        if (!bindings.CreatePackageLoadRequest)
            return RejectAdmission(rejectionReason, "package-load-binding-unavailable");
        if (!bindings.WorldPartitions.Enumerate || !bindings.WorldPartitions.IsInitialized ||
            !bindings.WorldPartitions.Uninitialize || !bindings.WorldPartitions.CanStream ||
            !bindings.WorldPartitions.EnableServerStreaming ||
            !bindings.WorldPartitions.EnableServerStreamingOut ||
            !bindings.WorldPartitions.IsServerStreamingEnabled ||
            !bindings.WorldPartitions.IsServerStreamingOutEnabled ||
            !bindings.WorldPartitions.GetStreamingPolicy || !bindings.WorldPartitions.GetDataLayerManager ||
            !bindings.WorldPartitions.EnumerateDataLayers || !bindings.WorldPartitions.ResolveDataLayer ||
            !bindings.WorldPartitions.IsDataLayerInstanceManaged ||
            !bindings.WorldPartitions.IsPrivateRuntimeDataLayer ||
            !bindings.WorldPartitions.SetDataLayerRuntimeState ||
            !bindings.WorldPartitions.GetDataLayerEffectiveRuntimeState ||
            !bindings.WorldPartitions.GetExternalDataLayerManager || !bindings.WorldPartitions.GetRuntimeHash ||
            !bindings.WorldPartitions.DisableStreamingSource ||
            !bindings.WorldPartitions.UnregisterStreamingSource)
            return RejectAdmission(rejectionReason, "world-partition-binding-unavailable");
        if (!bindings.Objects.Retain || !bindings.Objects.Release)
            return RejectAdmission(rejectionReason, "object-ownership-binding-unavailable");
        if (!bindings.Worlds.IsGameWorld || !bindings.Worlds.IsPreviewWorld ||
            !bindings.Worlds.FindWorldInPackage || !bindings.Worlds.GetPackageName || !bindings.Worlds.IsVisibilityPending ||
            !bindings.Worlds.HasEndOfFrameUpdates || !bindings.Worlds.ForceUnload ||
            !bindings.Worlds.SendEndOfFrame || !bindings.Worlds.GetOuter ||
            !bindings.Worlds.HasNetworkDriver || !bindings.Worlds.HasDemoNetworkDriver ||
            !bindings.Worlds.HasOwningGameInstance || !bindings.Worlds.GetPersistentLevel ||
            !bindings.Worlds.GetLevelOwningWorld || !bindings.Worlds.GetWorldSettings ||
            !bindings.Worlds.GetWorldPartition || !bindings.Worlds.GetWorldSubsystem ||
            !bindings.Worlds.GetStreamingLevelCount || !bindings.Worlds.GetConsiderationLevelCount ||
            !bindings.Worlds.EnumerateLevels || !bindings.Worlds.CleanupWorld ||
            !bindings.Worlds.GetComponentOwner)
            return RejectAdmission(rejectionReason, "world-access-binding-unavailable");
        if (!bindings.Admission.Prepare || !bindings.Admission.Retire ||
            !bindings.Admission.IsCurrent || !bindings.Admission.IsCurrentAndComplete ||
            !bindings.Admission.WorldPartitionSubsystemClass ||
            !bindings.Admission.WorldPartitionHlodRuntimeSubsystemClass ||
            !bindings.Admission.WorldSubsystemClass || !bindings.Admission.GetClass ||
            !bindings.Admission.GetClassDefaultObject || !bindings.Admission.IsClassDefaultObject ||
            !bindings.Admission.IsA)
            return RejectAdmission(rejectionReason, "world-partition-admission-binding-unavailable");
        if (!bindings.WorldStreaming.CanObserve || !bindings.WorldStreaming.Enumerate ||
            !bindings.LevelStreaming.Observe ||
            !bindings.LevelStreaming.GetOuterWorld || !bindings.LevelStreaming.GetLoadedLevel ||
            !bindings.LevelStreaming.GetPendingUnloadLevel || !bindings.LevelStreaming.GetLevelOwningWorld ||
            !bindings.LevelStreaming.GetPackageNameToLoad || !bindings.LevelStreaming.IsLoaded ||
            !bindings.LevelStreaming.IsVisible || !bindings.LevelStreaming.IsStreamingStatePending ||
            !bindings.LevelStreaming.RequestUnload || !bindings.LevelStreaming.BeginRequestWait ||
            !bindings.LevelStreaming.CanFlushRequests ||
            !bindings.LevelStreaming.FlushRequest)
            return RejectAdmission(rejectionReason, "level-streaming-binding-unavailable");
        const auto& privateWorld = bindings.PrivateWorld;
        bool initializationBindingsComplete = true;
        const auto checkInitializationBinding = [&](const char* operation, bool available)
        {
            if (!available)
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Private streaming admission failed, operation = %s, generation = %llu, bindingPresent = 0, expectedBindingPresent = 1",
                    operation, static_cast<unsigned long long>(generation));
                initializationBindingsComplete = false;
            }
        };
        checkInitializationBinding("GetNativeContext", privateWorld.GetNativeContext != nullptr);
        checkInitializationBinding("InitializeWorld", privateWorld.InitializeWorld != nullptr);
        checkInitializationBinding("UpdateWorldComponents", privateWorld.UpdateWorldComponents != nullptr);
        if (!initializationBindingsComplete)
            return RejectAdmission(rejectionReason, "private-world-initialization-binding-unavailable");
        if (!privateWorld.ResolveActorClass || !privateWorld.ResolveSceneComponentClass ||
            !privateWorld.ResolveStreamingSourceComponentClass || !privateWorld.ResolveWorldClass ||
            !privateWorld.ResolveWorldPartitionHlodRuntimeSubsystemClass || !privateWorld.HasClassFullName ||
            !privateWorld.BeginDeferredActorSpawn || !privateWorld.FinishActorSpawning ||
            !privateWorld.SpawnObject || !privateWorld.GetActorRootComponent ||
            !privateWorld.SetActorRootComponent || !privateWorld.SetSceneComponentWorldPosition ||
            !privateWorld.IsSceneComponentAtWorldPosition || !privateWorld.RegisterComponent ||
            !privateWorld.SetStreamingSourceEnabled || !privateWorld.SetStreamingSourceActivatedTarget ||
            !privateWorld.SetStreamingSourceIncludeBehavior || !privateWorld.ReplaceStreamingSourceTargetGrids ||
            !privateWorld.ReplaceStreamingSourceShape || !privateWorld.EnableStreamingSource ||
            !privateWorld.IsStreamingSourceEnabled || !privateWorld.IsStreamingSourceComplete ||
            !privateWorld.SourceConstructionAvailable || !privateWorld.GetDirectionalLightIntensity ||
            !privateWorld.IsDirectionalLightVisible || !privateWorld.SetDirectionalLightVisibility ||
            !privateWorld.SetDirectionalLightIntensity || !privateWorld.ResolveNiagaraComponentClass ||
            !privateWorld.ResolveDirectionalLightClass || !privateWorld.IsA ||
            !privateWorld.IsAtmosphericSun || !privateWorld.FormatDirectionalDiagnostic ||
            !privateWorld.AdvancePartition || !privateWorld.AdvanceLevels ||
            !privateWorld.FlushVisibility || !privateWorld.ReadBasicLevelState ||
            !privateWorld.RouteActorInitialization || !privateWorld.IsWorldTearingDown ||
            !privateWorld.ReadBasicComponentState || !privateWorld.GetOuter ||
            !privateWorld.GetComponentOwner || !privateWorld.GetLevelOwningWorld ||
            !privateWorld.IsTemplateOrArchetype || !privateWorld.EnumerateLevelActors ||
            !privateWorld.EnumerateActorComponents || !privateWorld.QueryRuntimeCellCandidates ||
            !privateWorld.GetRuntimeCellEffectiveState || !privateWorld.IsHlodEnabled ||
            !privateWorld.IsRuntimeCellHlod || !privateWorld.ReadRuntimeCellBounds ||
            !privateWorld.EnumerateRuntimeCellFields || !privateWorld.ReadRuntimeCellPropertyFacts ||
            !privateWorld.GetRuntimeCellPropertyObject || !privateWorld.GetRuntimeCellPackageName ||
            !privateWorld.GetStreamingLevelPackageName ||
            !privateWorld.IsNiagaraComponentActive || !privateWorld.GetNiagaraComponentAsset ||
            !privateWorld.AdvanceNiagaraComponent || !privateWorld.HasNiagaraSystemScripts ||
            !privateWorld.GetNiagaraEmitterCount || !privateWorld.ReadNiagaraEmitterHandle ||
            !privateWorld.GetNiagaraVersionDataCount || !privateWorld.ReadNiagaraVersionData ||
            !privateWorld.ReadNiagaraTickSettings ||
            !privateWorld.ConstructFence || !privateWorld.DestroyFence ||
            !privateWorld.BeginFence || !privateWorld.PollFence || !privateWorld.WaitFence)
            return RejectAdmission(rejectionReason, "private-world-binding-unavailable");
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (!privateWorld.IsActorInitialized || !privateWorld.HasComponentBeenInitialized)
            return RejectAdmission(rejectionReason, "private-world-binding-unavailable");
#endif
        if (!generation)
            return RejectAdmission(rejectionReason, "gameplay-generation-invalid");
        const float atmosphericSunlightIntensityMultiplier =
            residencyDefinition.AtmosphericSunlightIntensityMultiplier;
        if (!std::isfinite(atmosphericSunlightIntensityMultiplier) || atmosphericSunlightIntensityMultiplier < 0.0f)
            return RejectAdmission(rejectionReason, "private-atmospheric-sunlight-multiplier-invalid");
        if (definition.RequiresSpatialResolution && !privateWorld.EnumerateRuntimeGridCells)
            return RejectAdmission(rejectionReason, "runtime-grid-metadata-binding-unavailable");
        if (!IsDefinitionValid(definition, definition.RequiresSpatialResolution))
            return RejectAdmission(rejectionReason, "converted-streaming-definition-invalid");
        CaptureResidency residency(residencyDefinition);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto admissionSetupStart = std::chrono::steady_clock::now();
#endif
        _bindings = bindings;
        admissionNeedsRetirement_ = true;
        const bool prepared = bindings.Admission.Prepare(bindings.Admission.Context,
            bindings.Runtime, bindings.Admission, rejectionReason);
        const bool admissionReady = prepared && bindings.Admission.IsCurrentAndComplete(
            bindings.Admission.Context);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const double admissionSetupMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - admissionSetupStart).count();
#endif
        if (!admissionReady)
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Warn,
                "MiniMap: private streaming admission setupMs=%.2f accepted=0 rejection=%s",
                admissionSetupMs, rejectionReason && *rejectionReason ? *rejectionReason : "unknown");
#endif
            return false;
        }
        native_.SetAccess(_bindings.PrivateWorld);
        niagara_.SetAccess({
            _bindings.PrivateWorld.Context,
            _bindings.PrivateWorld.IsNiagaraComponentActive,
            _bindings.PrivateWorld.GetNiagaraComponentAsset,
            _bindings.PrivateWorld.AdvanceNiagaraComponent,
            _bindings.PrivateWorld.HasNiagaraSystemScripts,
            _bindings.PrivateWorld.GetNiagaraEmitterCount,
            _bindings.PrivateWorld.ReadNiagaraEmitterHandle,
            _bindings.PrivateWorld.GetNiagaraVersionDataCount,
            _bindings.PrivateWorld.ReadNiagaraVersionData,
            _bindings.PrivateWorld.ReadNiagaraTickSettings});
        definition_ = std::move(definition);
        residency_ = std::move(residency);
        _inputResidency = CaptureResidency(residencyDefinition);
        _resolutionFootprintBounds = residencyDefinition.CaptureBounds;
        _residencyPage = residencyDefinition.Page;
        _resolvedSpatialConfiguration = {};
        _atmosphericSunlightIntensityMultiplier = atmosphericSunlightIntensityMultiplier;
        _atmosphericSunlightConfigured = _atmosphericSunlightIntensityMultiplier == 1.0f;
        gameplayWorld_ = gameplayWorld;
        generation_ = generation;
        status_ = Status::LoadingRoot;
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Debug,
            "Private Terrain capture admitted, sessionGeneration = %llu, pageIdentity = %s, pageX = %d, pageY = %d, pagePixels = %u x %u, captureBoundsMin = (%.0f, %.0f, %.0f), captureBoundsMax = (%.0f, %.0f, %.0f)",
            static_cast<unsigned long long>(generation_), residencyDefinition.Page.CollectionKey.c_str(),
            static_cast<int>(residencyDefinition.Page.X), static_cast<int>(residencyDefinition.Page.Y),
            static_cast<unsigned int>(residencyDefinition.CaptureWidthPixels),
            static_cast<unsigned int>(residencyDefinition.CaptureHeightPixels),
            residencyDefinition.CaptureBounds.Minimum.X, residencyDefinition.CaptureBounds.Minimum.Y,
            residencyDefinition.CaptureBounds.Minimum.Z, residencyDefinition.CaptureBounds.Maximum.X,
            residencyDefinition.CaptureBounds.Maximum.Y, residencyDefinition.CaptureBounds.Maximum.Z);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        ReportProgress("loading_root_package");
#endif
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto rootSubmitStart = std::chrono::steady_clock::now();
#endif
        const bool accepted = SubmitRoot();
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const double rootSubmitCallMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - rootSubmitStart).count();
        MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Debug,
            "MiniMap: private streaming root submission admissionSetupMs=%.2f rootSubmitCallMs=%.2f accepted=%u",
            admissionSetupMs, rootSubmitCallMs, accepted ? 1u : 0u);
#endif
        if (!accepted && rejectionReason && !*rejectionReason)
            *rejectionReason = "root-package-submission-not-accepted";
        return accepted;
    }

    /** Compares exact stable residency metadata while ignoring output and generated private identities. */
    bool PrivateStreamingSession::HasCompatibleResidency(
        const ITerrainDataProvider::CaptureDefinition& definition) const noexcept
    {
        return _inputResidency.Matches(definition);
    }

    /** Requires current ready residency and a debt-free slot before creating a fresh native capture owner. */
    bool PrivateStreamingSession::RequestCapture(
        const ITerrainDataProvider::CaptureDefinition& definition, std::uint64_t generation,
        const char** rejectionReason, bool* deferred)
    {
        if (rejectionReason)
            *rejectionReason = nullptr;
        if (deferred)
            *deferred = false;
        if (!CheckCaptureRequest(definition, generation, rejectionReason, deferred))
            return false;
        auto resolvedDefinition = definition;
        if (!ApplyResolvedSpatialConfiguration(resolvedDefinition))
            return RejectAdmission(rejectionReason, "runtime-spatial-configuration-unavailable");
        return SubmitCapture(resolvedDefinition, rejectionReason, deferred);
    }

    /** Applies page-derived capture Z while retaining shared batch residency requirements. */
    bool PrivateStreamingSession::ApplyResolvedSpatialConfiguration(
        ITerrainDataProvider::CaptureDefinition& definition) const
    {
        if (definition.SpatialResolution !=
            ITerrainDataProvider::CaptureDefinition::SpatialResolutionMode::IntersectingCaptureFootprint)
            return true;
        if (_resolvedSpatialConfiguration.TargetGrids.empty() || !residency_.StreamingBounds.IsValid())
            return false;
        PrivateWorldNative::ResolvedSpatialConfiguration pageConfiguration;
        if (!native_.ResolvePageSpatialConfiguration(_resolvedSpatialConfiguration,
                definition.CaptureBounds, pageConfiguration))
            return false;
        definition.TargetGrids.clear();
        for (const auto grid : pageConfiguration.TargetGrids)
        {
            const auto gridName = PrivateStreamingDefinition::ResolvePackagePath(grid, _bindings.Names);
            if (!gridName)
                return false;
            definition.TargetGrids.push_back(*gridName);
        }
        definition.CaptureBounds.Minimum.Z = pageConfiguration.CaptureBounds.Minimum.Z;
        definition.CaptureBounds.Maximum.Z = pageConfiguration.CaptureBounds.Maximum.Z;
        definition.StreamingBounds = pageConfiguration.StreamingBounds;
        return true;
    }

    /** Reports the first stable identity mismatch or temporary guard without creating native ownership. */
    bool PrivateStreamingSession::CheckCaptureRequest(
        const ITerrainDataProvider::CaptureDefinition& definition, std::uint64_t generation,
        const char** rejectionReason, bool* deferred)
    {
        if (advancing_)
            return RejectAdmission(rejectionReason, "capture-session-advancement-active");
        if (retirementRequested_)
            return RejectAdmission(rejectionReason, "private-session-retirement-requested");
        if (generation != generation_)
            return RejectAdmission(rejectionReason, "capture-gameplay-generation-mismatch");
        if (status_ != Status::Ready && status_ != Status::PreparationReady)
            return RejectAdmission(rejectionReason, "private-residency-not-ready");
        if (capture_ || completedImage_)
            return RejectAdmission(rejectionReason, "capture-slot-not-retired");

        const char* admissionBlock = nullptr;
        if (!CanAdvance(_bindings.Runtime, &admissionBlock))
        {
            if (rejectionReason)
                *rejectionReason = admissionBlock;
            if (deferred)
                *deferred = IsTemporaryAdmissionBlock(admissionBlock);
            return false;
        }
        if (!HasCompatibleResidency(definition))
            return RejectAdmission(rejectionReason, "capture-residency-definition-mismatch");
        if (!HasRequiredCells())
            return RejectAdmission(rejectionReason, "required-private-cells-no-longer-ready");
        if (!IsAtmosphericSunlightCurrent())
        {
            Fail("Configured private atmospheric sunlight changed before capture submission.");
            return RejectAdmission(rejectionReason, "private-atmospheric-sunlight-changed");
        }
        return true;
    }

    /** Transfers a fresh capture into the session and classifies failures before/after native ownership. */
    bool PrivateStreamingSession::SubmitCapture(
        const ITerrainDataProvider::CaptureDefinition& definition, const char** rejectionReason, bool* deferred)
    {
        const char* captureRejection = nullptr;
        captureResultReason_.clear();
        capture_ = std::make_unique<TerrainImageCapture>(_bindings);
        advancing_ = true;
        bool accepted = false;
        try
        {
            accepted = capture_->Submit(world_, definition, &captureRejection);
        }
        catch (...)
        {
            advancing_ = false;
            if (capture_->GetStatus() == TerrainImageCapture::Status::Inactive)
                capture_.reset();
            throw;
        }
        advancing_ = false;
        if (!accepted && capture_->GetStatus() == TerrainImageCapture::Status::Inactive)
        {
            capture_.reset();
            if (rejectionReason)
                *rejectionReason = captureRejection;
            if (deferred)
                *deferred = IsTemporaryAdmissionBlock(captureRejection);
            if (captureRejection && !IsTemporaryAdmissionBlock(captureRejection))
            {
                captureResultStatus_ = CaptureResultStatus::Failed;
                captureResultReason_ = captureRejection;
            }
        }
        else if (!accepted)
        {
            captureResultStatus_ = CaptureResultStatus::Failed;
            captureResultReason_ = capture_->GetReason();
            if (captureResultReason_.empty())
                captureResultReason_ = "Capture submission failed after creating native retirement debt.";
            capture_->RequestRetirement();
        }
        if (accepted)
        {
            captureResultStatus_ = CaptureResultStatus::Pending;
            captureResultReason_.clear();
            if (status_ == Status::PreparationReady && niagara_.HasPendingGpuSteps())
                status_ = Status::PreparingNiagaraRendering;
        }
        return accepted;
    }

    /** Transfers immutable output only before session retirement closes image issuance. */
    std::shared_ptr<const TerrainImage> PrivateStreamingSession::TakeCompletedImage()
    {
        if (retirementRequested_)
            return nullptr;
        auto image = std::exchange(completedImage_, nullptr);
        if (image)
            captureResultStatus_ = CaptureResultStatus::Completed;
        return image;
    }

    /** Moves retired RGBA16F pixels out of the capture shell without copying their storage. */
    std::unique_ptr<std::uint16_t[]> PrivateStreamingSession::TakeProcessingPixels(std::size_t& elementCount) noexcept
    {
        elementCount = 0;
        if (captureResultStatus_ != CaptureResultStatus::Processing)
            return nullptr;
        elementCount = std::exchange(processingPixelCount_, 0);
        return std::exchange(processingPixels_, nullptr);
    }

    /** Moves paired scene-depth samples only after the capture owner transferred its complete result. */
    std::unique_ptr<float[]> PrivateStreamingSession::TakeProcessingDepthPixels(
        std::size_t& pixelCount) noexcept
    {
        pixelCount = 0;
        if (captureResultStatus_ != CaptureResultStatus::Processing)
            return nullptr;
        pixelCount = std::exchange(processingDepthPixelCount_, 0);
        return std::exchange(processingDepthPixels_, nullptr);
    }

    /** Delivers only a still-eligible worker result into the existing capture-result state. */
    bool PrivateStreamingSession::CompleteImageProcessing(
        std::shared_ptr<const TerrainImage> image, std::string failureReason)
    {
        if (retirementRequested_ || captureResultStatus_ != CaptureResultStatus::Processing)
            return false;
        if (!image)
        {
            captureResultReason_ = failureReason.empty()
                ? "Terrain CPU image processing failed."
                : std::move(failureReason);
            captureResultStatus_ = CaptureResultStatus::Failed;
            return true;
        }
        completedImage_ = std::move(image);
        captureResultStatus_ = CaptureResultStatus::ImageAvailable;
        captureResultReason_.clear();
        return true;
    }

    bool PrivateStreamingSession::CompleteIntermediatePass() noexcept
    {
        if (retirementRequested_ || captureResultStatus_ != CaptureResultStatus::Processing)
            return false;
        captureResultStatus_ = CaptureResultStatus::Completed;
        return true;
    }

    /** Advances the borrowed capture only after its existing deferred-work gates have completed. */
    void PrivateStreamingSession::AdvanceCapture()
    {
        if (!capture_)
            return;
        if (status_ == Status::SubmittingDeferredWork)
        {
            AdvanceDeferredWorldWork();
            return;
        }
        if (status_ == Status::PreparingNiagaraRendering)
        {
            AdvanceGpuNiagaraPreparation();
            return;
        }
        if (!retirementRequested_ && capture_->IsFinalSubmissionPending() && !IsAtmosphericSunlightCurrent())
            Fail("Configured private atmospheric sunlight changed before final renderer submission.");
        if (retirementRequested_)
            capture_->RequestRetirement();
        capture_->Advance();
        if (!retirementRequested_ && capture_->GetStatus() == TerrainImageCapture::Status::Processing)
        {
            const bool requiresDepthIsolation = capture_->RequiresDepthIsolation();
            processingPixels_ = capture_->TakeProcessingPixels(processingPixelCount_);
            if (requiresDepthIsolation)
                processingDepthPixels_ = capture_->TakeProcessingDepthPixels(processingDepthPixelCount_);
            if (!processingPixels_ || !processingPixelCount_ ||
                (requiresDepthIsolation && (!processingDepthPixels_ || !processingDepthPixelCount_)))
            {
                captureResultStatus_ = CaptureResultStatus::Failed;
                captureResultReason_ = requiresDepthIsolation
                    ? "Completed terrain color/depth readbacks did not transfer both owned CPU buffers."
                    : "Completed terrain readback did not transfer owned CPU pixels.";
            }
            else
            {
                captureResultStatus_ = CaptureResultStatus::Processing;
            }
            capture_->RequestRetirement();
        }
        if (capture_->GetStatus() == TerrainImageCapture::Status::Retired)
        {
            if (captureResultStatus_ == CaptureResultStatus::Pending)
            {
                captureResultStatus_ = CaptureResultStatus::Failed;
                captureResultReason_ = capture_->GetReason().empty()
                    ? "Capture retired before producing an image."
                    : capture_->GetReason();
            }
            capture_.reset();
        }
    }

    /** Requests asynchronous capture retirement and reports whether the operation released all native debt. */
    bool PrivateStreamingSession::RetireCapture()
    {
        if (!capture_)
            return true;
        capture_->RequestRetirement();
        if (capture_->GetStatus() != TerrainImageCapture::Status::Retired)
            return false;
        if (captureResultStatus_ == CaptureResultStatus::Pending)
        {
            captureResultStatus_ = CaptureResultStatus::Failed;
            captureResultReason_ = capture_->GetReason().empty()
                ? "Capture retired before producing an image."
                : capture_->GetReason();
        }
        capture_.reset();
        return true;
    }

    /** Uses the existing synchronous retirement only at safe lifecycle or explicit shutdown boundaries. */
    bool PrivateStreamingSession::RetireCaptureSynchronously()
    {
        if (!capture_)
            return true;
        if (advancing_ || !CanAdvance(_bindings.Runtime))
            return false;
        capture_->RequestRetirement();
        advancing_ = true;
        bool retired = false;
        try
        {
            retired = capture_->RetireSynchronously();
        }
        catch (...)
        {
            advancing_ = false;
            throw;
        }
        advancing_ = false;
        if (!retired)
        {
            reason_ = "Synchronous terrain capture retirement failed; capture ownership remains retained.";
            return false;
        }
        if (captureResultStatus_ == CaptureResultStatus::Pending)
        {
            captureResultStatus_ = CaptureResultStatus::Failed;
            captureResultReason_ = capture_->GetReason().empty()
                ? "Capture retired before producing an image."
                : capture_->GetReason();
        }
        capture_.reset();
        return true;
    }

    /** Defers logical cancellation through a synchronous loader reentry without changing native queues. */
    bool PrivateStreamingSession::SubmitRoot()
    {
        advancing_ = true;
        bool accepted = false;
        try
        {
            rootLoad_ = _bindings.CreatePackageLoadRequest();
            if (!rootLoad_)
            {
                advancing_ = false;
                Fail("CreatePackageLoadRequest returned no private root request carrier.");
                return false;
            }
            accepted = rootLoad_->Submit(definition_.SourcePackage.ComparisonIndex, definition_.SourcePackage.Number,
                definition_.DestinationPackage.ComparisonIndex, definition_.DestinationPackage.Number);
        }
        catch (...)
        {
            advancing_ = false;
            Fail("Native root submission threw; ownership remains retained.");
            throw;
        }
        advancing_ = false;
        if (!accepted)
        {
            Fail("Native root-package submission rejected; native ownership still requires retirement.");
            return false;
        }
        if (status_ == Status::Retiring)
            rootLoad_->Cancel();
        return status_ != Status::Retiring;
    }

    /** Checks retained package identity and resolves the root independently before any transfer. */
    bool PrivateStreamingSession::InspectRootObjects(RootObjects& objects) const
    {
        const auto& worlds = _bindings.Worlds;
        objects.Package = rootLoad_->GetRetainedPackage();
        const auto retainedWorld = rootLoad_->GetRetainedWorld();
        const bool hasPackage = CheckRootObject("GetRetainedPackage", objects.Package.GetOpaque(), nullptr, true);
        const bool hasWorld = CheckRootObject("GetRetainedWorld", retainedWorld.GetOpaque(), nullptr, true);
        if (!hasPackage)
            return false;
        const auto packageName = worlds.GetPackageName(worlds.Context, objects.Package);
        const auto& expected = definition_.DestinationPackage;
        const bool packageMatches = packageName.ComparisonIndex == expected.ComparisonIndex &&
            packageName.Number == expected.Number;
        if (!packageMatches)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private root validation failed, operation = ValidateDestinationPackageName, generation = %llu, package = %p, observedNameIndex = %d, observedNameNumber = %u, expectedNameIndex = %d, expectedNameNumber = %u",
                static_cast<unsigned long long>(generation_), objects.Package.GetOpaque(),
                static_cast<int>(packageName.ComparisonIndex), static_cast<unsigned>(packageName.Number),
                static_cast<int>(expected.ComparisonIndex), static_cast<unsigned>(expected.Number));
        }
        objects.World = worlds.FindWorldInPackage(worlds.Context, objects.Package);
        const bool resolved = CheckRootObject("FindWorldInPackage", objects.World.GetOpaque(), nullptr, true);
        if (!resolved)
            return false;

        bool valid = packageMatches && hasWorld;
        if (hasWorld)
            valid &= CheckRootObject("MatchRetainedWorld", objects.World.GetOpaque(), retainedWorld.GetOpaque());
        const bool privateWorld = CheckRootFlag("IsGameplayWorld", objects.World == gameplayWorld_, false);
        valid &= privateWorld;
        if (privateWorld)
        {
            valid &= InspectRootWorld(objects.World, objects.Package);
            valid &= InspectRootLevel(objects);
        }
        return valid;
    }

    /** Checks each world-level condition without short-circuiting the remaining observations. */
    bool PrivateStreamingSession::InspectRootWorld(Native::WorldHandle world, Native::PackageHandle package) const
    {
        const auto& worlds = _bindings.Worlds;
        const auto worldObject = Native::ObjectHandleBase::FromOpaque(world.GetOpaque());
        bool valid = CheckRootObject("GetWorldOuter", worlds.GetOuter(worlds.Context, worldObject).GetOpaque(),
            package.GetOpaque());
        valid &= CheckRootFlag("IsGameWorld", worlds.IsGameWorld(worlds.Context, world), true);
        valid &= CheckRootFlag("IsPreviewWorld", worlds.IsPreviewWorld(worlds.Context, world), true);
        valid &= CheckRootFlag("HasNetworkDriver", worlds.HasNetworkDriver(worlds.Context, world), false);
        valid &= CheckRootFlag("HasDemoNetworkDriver", worlds.HasDemoNetworkDriver(worlds.Context, world), false);
        valid &= CheckRootFlag("HasOwningGameInstance", worlds.HasOwningGameInstance(worlds.Context, world), false);
        return valid;
    }

    /** Checks dependent graph nodes only after the parent needed for each native call is present. */
    bool PrivateStreamingSession::InspectRootLevel(RootObjects& objects) const
    {
        const auto& worlds = _bindings.Worlds;
        const auto& partitions = _bindings.WorldPartitions;
        objects.Level = worlds.GetPersistentLevel(worlds.Context, objects.World);
        if (!CheckRootObject("GetPersistentLevel", objects.Level.GetOpaque(), nullptr, true))
            return false;
        bool valid = CheckRootObject("GetPersistentLevelOuter",
            worlds.GetOuter(worlds.Context, objects.Level).GetOpaque(), objects.World.GetOpaque());
        valid &= CheckRootObject("GetLevelOwningWorld",
            worlds.GetLevelOwningWorld(worlds.Context, objects.Level).GetOpaque(), objects.World.GetOpaque());
        objects.Settings = worlds.GetWorldSettings(worlds.Context, objects.Level);
        if (!CheckRootObject("GetWorldSettings", objects.Settings.GetOpaque(), nullptr, true))
            return false;
        valid &= CheckRootObject("GetWorldSettingsOuter",
            worlds.GetOuter(worlds.Context, objects.Settings).GetOpaque(), objects.Level.GetOpaque());
        objects.Partition = worlds.GetWorldPartition(worlds.Context, objects.Settings);
        if (!CheckRootObject("GetWorldPartition", objects.Partition.GetOpaque(), nullptr, true))
            return false;
        const auto partitionObject = Native::ObjectHandleBase::FromOpaque(objects.Partition.GetOpaque());
        valid &= CheckRootObject("GetWorldPartitionOuter",
            worlds.GetOuter(worlds.Context, partitionObject).GetOpaque(), objects.Settings.GetOpaque());
        valid &= CheckRootFlag("IsWorldPartitionInitialized",
            partitions.IsInitialized(partitions.Context, objects.Partition), false);
        objects.RuntimeHash = partitions.GetRuntimeHash(partitions.Context, objects.Partition);
        if (!CheckRootObject("GetRuntimeHash", objects.RuntimeHash.GetOpaque(), nullptr, true))
            return false;
        valid &= CheckRootObject("GetRuntimeHashOuter",
            worlds.GetOuter(worlds.Context, objects.RuntimeHash).GetOpaque(), objects.Partition.GetOpaque());
        return valid;
    }

    /** Logs an exact handle mismatch or a required missing root object. */
    bool PrivateStreamingSession::CheckRootObject(
        const char* operation, void* observed, void* expected, bool mustExist) const
    {
        if (mustExist ? observed != nullptr : observed == expected)
            return true;
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
            "Private root validation failed, operation = %s, generation = %llu, observed = %p, expected = %p, requiredNonNull = %u",
            operation, static_cast<unsigned long long>(generation_), observed, expected, static_cast<unsigned>(mustExist));
        return false;
    }

    /** Logs an exact classification or lifecycle mismatch. */
    bool PrivateStreamingSession::CheckRootFlag(const char* operation, bool observed, bool expected) const
    {
        if (observed == expected)
            return true;
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
            "Private root validation failed, operation = %s, generation = %llu, observed = %u, expected = %u",
            operation, static_cast<unsigned long long>(generation_),
            static_cast<unsigned>(observed), static_cast<unsigned>(expected));
        return false;
    }

    /** Transfers callback ownership only after the retained graph passes every original identity check. */
    bool PrivateStreamingSession::AdoptRoot()
    {
        RootObjects rootObjects{};
        if (!InspectRootObjects(rootObjects))
            return false;
        owners_.reserve(owners_.size() + 7);
        Native::RetainedPackageObjects transferred{};
        if (!rootLoad_->TransferRetainedObjects(transferred, _bindings.Objects))
            return false;
        Native::RetainedPackageObjectAdopter::Adopt(transferred, _bindings.Objects, owners_);
        const bool packageMatches = CheckRootObject("TransferRetainedPackage", transferred.Package.GetOpaque(),
            rootObjects.Package.GetOpaque());
        const bool worldMatches = CheckRootObject("TransferRetainedWorld", transferred.World.GetOpaque(),
            rootObjects.World.GetOpaque());
        if (!packageMatches || !worldMatches)
            return false;
        package_ = transferred.Package;
        world_ = rootObjects.World;
        partition_ = rootObjects.Partition;
        Retain(rootObjects.Level);
        Retain(rootObjects.Settings);
        Retain(Native::ObjectHandleBase::FromOpaque(rootObjects.Partition.GetOpaque()));
        Retain(rootObjects.RuntimeHash);
        return true;
    }
    /** Applies private per-partition modes before native caches are populated; initializes the cooked graph once. */
    bool PrivateStreamingSession::InitializeWorld()
    {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope initializationTiming(
            MiniMapLib::TerrainProfile::CaptureAdvancement,
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::WorldInitialization);
#endif
        auto* nativeContext = _bindings.PrivateWorld.GetNativeContext(
            _bindings.PrivateWorld.Context);
        if (!CheckRootObject("GetNativeContext", nativeContext, nullptr, true))
            return false;
        _bindings.WorldPartitions.EnableServerStreaming(
            _bindings.WorldPartitions.Context, partition_);
        _bindings.WorldPartitions.EnableServerStreamingOut(
            _bindings.WorldPartitions.Context, partition_);
        {
            WorldPartitionAdmissionScope scope(world_, package_, generation_, gameplayWorld_,
                residency_.AdditionalPrivateWorldSubsystemClasses, _bindings.Objects, _bindings.Worlds,
                _bindings.Admission, _bindings.Runtime);
            if (!scope.IsOpen())
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Private streaming initialization failed, operation = OpenWorldPartitionAdmissionScope, generation = %llu",
                    static_cast<unsigned long long>(generation_));
                return false;
            }
            initialized_ = true;
            unregistered_ = false;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope nativeInitializationTiming(
                MiniMapLib::TerrainProfile::CaptureAdvancement,
                MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::NativeWorldInit);
#endif
            _bindings.PrivateWorld.InitializeWorld(nativeContext, world_, 1u | (1u << 10));
        }
        if (!ObservePrivateStreamingLevels())
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming initialization failed, operation = ObservePrivateStreamingLevels, generation = %llu",
                static_cast<unsigned long long>(generation_));
            return false;
        }
        if (!ValidateInitializedWorldGraph())
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming initialization failed, operation = ValidateInitializedWorldGraph, generation = %llu",
                static_cast<unsigned long long>(generation_));
            return false;
        }
        if (!ResolveAndRetainWorldPartitionSubsystem())
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming initialization failed, operation = ResolveAndRetainWorldPartitionSubsystem, generation = %llu",
                static_cast<unsigned long long>(generation_));
            return false;
        }
        if (!ResolveAndRetainStreamingPolicy())
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming initialization failed, operation = ResolveAndRetainStreamingPolicy, generation = %llu",
                static_cast<unsigned long long>(generation_));
            return false;
        }
        if (!_bindings.WorldPartitions.IsServerStreamingEnabled(
                _bindings.WorldPartitions.Context, partition_) ||
            !_bindings.WorldPartitions.IsServerStreamingOutEnabled(
                _bindings.WorldPartitions.Context, partition_))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming initialization failed, operation = ValidateServerStreamingModes, generation = %llu",
                static_cast<unsigned long long>(generation_));
            return false;
        }
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope componentUpdateTiming(
                MiniMapLib::TerrainProfile::CaptureAdvancement,
                MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::WorldComponentUpdate);
#endif
            _bindings.PrivateWorld.UpdateWorldComponents(nativeContext, world_, false, false, nullptr);
        }
        return ConfigureDataLayers();
    }

    /** Resolves private runtime grid facts before cell discovery and streaming-source creation. */
    bool PrivateStreamingSession::ResolveSpatialConfiguration()
    {
        if (!definition_.RequiresSpatialResolution)
            return true;
        const auto runtimeHash = _bindings.WorldPartitions.GetRuntimeHash(
            _bindings.WorldPartitions.Context, partition_);
        const auto partitionObject = Native::ObjectHandleBase::FromOpaque(partition_.GetOpaque());
        if (!runtimeHash || _bindings.Worlds.GetOuter(_bindings.Worlds.Context, runtimeHash) != partitionObject)
            return false;
        Retain(runtimeHash);
        PrivateWorldNative::ResolvedSpatialConfiguration resolved;
        if (!native_.ResolveSpatialConfiguration(runtimeHash, _resolutionFootprintBounds, resolved))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private World Partition spatial resolution failed, operation = ResolveSpatialConfiguration, generation = %llu, runtimeHash = %p, reason = runtime grid metadata did not resolve a valid residency region",
                static_cast<unsigned long long>(generation_), runtimeHash.GetOpaque());
            return false;
        }
        std::vector<std::string> targetGridNames;
        targetGridNames.reserve(resolved.TargetGrids.size());
        for (const auto grid : resolved.TargetGrids)
        {
            const auto gridName = PrivateStreamingDefinition::ResolvePackagePath(grid, _bindings.Names);
            if (!gridName)
                return false;
            targetGridNames.push_back(*gridName);
        }
        definition_.TargetGrids = resolved.TargetGrids;
        definition_.RequiresSpatialResolution = false;
        if (!definition_.SetStreamingRegion(resolved.CaptureBounds) ||
            !IsDefinitionValid(definition_))
            return false;
        residency_.TargetGrids = std::move(targetGridNames);
        residency_.StreamingBounds = resolved.StreamingBounds;
        _resolvedSpatialConfiguration = std::move(resolved);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        LogSpatialResolution(_resolvedSpatialConfiguration);
#endif
        return true;
    }

    /** Rechecks the same private world and its level/partition identities after native initialization. */
    bool PrivateStreamingSession::ValidateInitializedWorldGraph() const
    {
        const auto& worlds = _bindings.Worlds;
        bool valid = InspectRootWorld(world_, package_);
        const auto level = worlds.GetPersistentLevel(worlds.Context, world_);
        if (!CheckRootObject("GetInitializedPersistentLevel", level.GetOpaque(), nullptr, true))
            return false;
        valid &= CheckRootObject("GetInitializedLevelOwningWorld",
            worlds.GetLevelOwningWorld(worlds.Context, level).GetOpaque(), world_.GetOpaque());
        const auto settings = worlds.GetWorldSettings(worlds.Context, level);
        if (!CheckRootObject("GetInitializedWorldSettings", settings.GetOpaque(), nullptr, true))
            return false;
        valid &= CheckRootObject("GetInitializedWorldPartition",
            worlds.GetWorldPartition(worlds.Context, settings).GetOpaque(), partition_.GetOpaque());
        return valid;
    }

    /** Resolves the initialized subsystem, then preserves its exact class, owner and partition readiness checks. */
    bool PrivateStreamingSession::ResolveAndRetainWorldPartitionSubsystem()
    {
        const auto subsystemObject = _bindings.Worlds.GetWorldSubsystem(
            _bindings.Worlds.Context, world_, _bindings.Admission.WorldPartitionSubsystemClass);
        subsystem_ = Native::WorldPartitionSubsystemHandle::FromOpaque(subsystemObject.GetOpaque());
        Retain(subsystemObject);
        const auto worldObject = Native::ObjectHandleBase::FromOpaque(world_.GetOpaque());
        return subsystem_ &&
            _bindings.Admission.GetClass(_bindings.Admission.Context, subsystemObject) ==
                _bindings.Admission.WorldPartitionSubsystemClass &&
            _bindings.Worlds.GetOuter(_bindings.Worlds.Context, subsystemObject) == worldObject &&
            _bindings.WorldPartitions.IsInitialized(_bindings.WorldPartitions.Context, partition_) &&
            _bindings.WorldPartitions.CanStream(_bindings.WorldPartitions.Context, partition_);
    }

    /** Resolves the native streaming policy, verifies partition ownership, and retains it for session lifetime. */
    bool PrivateStreamingSession::ResolveAndRetainStreamingPolicy()
    {
        const auto streamingPolicy = _bindings.WorldPartitions.GetStreamingPolicy(
            _bindings.WorldPartitions.Context, partition_);
        const auto partitionObject = Native::ObjectHandleBase::FromOpaque(partition_.GetOpaque());
        if (!streamingPolicy || _bindings.Worlds.GetOuter(
                _bindings.Worlds.Context, streamingPolicy) != partitionObject)
            return false;
        Retain(streamingPolicy);
        return true;
    }

    /** Copies private runtime layer names, queries the initialized hash and owns eligible package identities. */
    bool PrivateStreamingSession::DiscoverRequiredCells()
    {
        const auto discoveryStart = std::chrono::steady_clock::now();
        const auto manager = _bindings.WorldPartitions.GetDataLayerManager(
            _bindings.WorldPartitions.Context, partition_);
        const auto partitionObject = Native::ObjectHandleBase::FromOpaque(partition_.GetOpaque());
        const auto managerOuter = manager ? _bindings.Worlds.GetOuter(_bindings.Worlds.Context, manager) :
            Native::ObjectHandleBase{};
        if (!manager || managerOuter != partitionObject)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming cell discovery failed, operation = ValidateDataLayerManager, managerAvailable = %u",
                manager ? 1u : 0u);
            return false;
        }
        std::vector<Native::NativeDataLayerIdentity> dataLayers;
        if (!_bindings.WorldPartitions.EnumerateDataLayers(
                _bindings.WorldPartitions.Context, manager, dataLayers))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming cell discovery failed, operation = EnumerateDataLayers");
            return false;
        }
        std::vector<StreamingName> effectiveDataLayers;
        for (const auto& layer : dataLayers)
        {
            if (!layer.Runtime)
                continue;
            if (layer.Name.ComparisonIndex <= 0)
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Private streaming cell discovery failed, operation = ValidateRuntimeDataLayerName, comparisonIndex = %d, nameNumber = %u",
                    layer.Name.ComparisonIndex, layer.Name.Number);
                return false;
            }
            effectiveDataLayers.push_back({layer.Name.ComparisonIndex, layer.Name.Number});
        }
        const auto levelStreamingPropertyName = PrivateStreamingDefinition::ResolveName(
            "LevelStreaming", _bindings.Names);
        const auto levelStreamingClassName = PrivateStreamingDefinition::ResolveName(
            "WorldPartitionLevelStreamingDynamic", _bindings.Names);
        if (!levelStreamingPropertyName || !levelStreamingClassName)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming cell discovery failed, operation = ResolveStreamingNames, propertyNameAvailable = %u, classNameAvailable = %u",
                levelStreamingPropertyName ? 1u : 0u, levelStreamingClassName ? 1u : 0u);
            return false;
        }
        const auto streamingPolicy = _bindings.WorldPartitions.GetStreamingPolicy(
            _bindings.WorldPartitions.Context, partition_);
        if (!streamingPolicy)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming cell discovery failed, operation = GetStreamingPolicy");
            return false;
        }
        const bool imageDerived = !_resolvedSpatialConfiguration.TargetGrids.empty();
        const auto discover = [&](PrivateWorldNative::CellDiscoveryResult& result)
        {
            return native_.DiscoverRequiredCells(world_, streamingPolicy, residency_.StreamingBounds, definition_,
                effectiveDataLayers, *levelStreamingPropertyName, *levelStreamingClassName, result, imageDerived);
        };
        PrivateWorldNative::CellDiscoveryResult result;
        if (!discover(result))
            return false;
        double horizontalRadius = 0;
        double verticalRadius = 0;
        std::size_t finalCandidates = result.CandidateCount;
        if (imageDerived)
        {
            if (!FinalizeImageSource(result, horizontalRadius, verticalRadius))
                return false;
            PrivateWorldNative::CellDiscoveryResult verified;
            if (!discover(verified) || !VerifyImageSourceInventory(result, verified))
                return false;
            finalCandidates = verified.CandidateCount;
        }
        for (const auto& cell : result.RequiredCells)
        {
            if (!definition_.AddRequiredCellIdentity(cell.SourcePackage, cell.PrivatePackage))
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Private streaming cell discovery failed, operation = RetainRequiredCellIdentity, requiredCellCount = %llu",
                    static_cast<unsigned long long>(result.RequiredCells.size()));
                return false;
            }
        }
        if (definition_.RequiredCells.empty())
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming cell discovery failed, operation = ValidateRequiredCellSet, candidateCount = %llu, requiredCellCount = 0",
                static_cast<unsigned long long>(result.CandidateCount));
            return false;
        }
        LogCellDiscovery(result, finalCandidates, horizontalRadius, verticalRadius,
            std::chrono::steady_clock::now() - discoveryStart);
        return true;
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Logs only copied grid facts and derived bounds after native resolution succeeds. */
    void PrivateStreamingSession::LogSpatialResolution(
        const PrivateWorldNative::ResolvedSpatialConfiguration& result) const
    {
        MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Debug,
            "MiniMap: native spatial configuration resolved gridCount = %zu, intersectingCellCount = %zu, "
            "minimumCellSizeCm = %.0f, "
            "captureZMinimumCm = %.0f, captureZMaximumCm = %.0f, "
            "streamingZMinimumCm = %.0f, streamingZMaximumCm = %.0f",
            result.TargetGrids.size(), result.IntersectingCellCount,
            result.MinimumCellSize,
            result.CaptureBounds.Minimum.Z, result.CaptureBounds.Maximum.Z,
            result.StreamingBounds.Minimum.Z, result.StreamingBounds.Maximum.Z);
    }

#endif

    /** Rejects an unqualified empty image inventory before replacing the discovery shape. */
    bool PrivateStreamingSession::FinalizeImageSource(const PrivateWorldNative::CellDiscoveryResult& result,
        double& horizontalRadius, double& verticalRadius)
    {
        if (result.SpatialCells == 0)
        {
            Logf(Level::Error,
                "Private Terrain source geometry unavailable, operation = FinalizeImageSource, world = %p, reason = no eligible spatial cells, nativeCandidates = %zu, nonSpatialDependencies = %zu",
                world_.GetOpaque(), result.CandidateCount, result.NonSpatialCells);
            return false;
        }
        if (!definition_.SetImageStreamingRegion(_resolutionFootprintBounds, result.HighestMinimumZ,
                result.LowestMaximumZ, horizontalRadius, verticalRadius))
        {
            Logf(Level::Error,
                "Private Terrain source geometry failed, operation = SetImageStreamingRegion, world = %p, highestMinimumZ = %.17g, lowestMaximumZ = %.17g, reason = unrepresentable or insufficient source shape",
                world_.GetOpaque(), result.HighestMinimumZ, result.LowestMaximumZ);
            return false;
        }
        return true;
    }

    /** Confirms the same exact residency pairs through the final unregistered query shape. */
    bool PrivateStreamingSession::VerifyImageSourceInventory(
        const PrivateWorldNative::CellDiscoveryResult& expected,
        const PrivateWorldNative::CellDiscoveryResult& verified) const
    {
        for (const auto& cell : expected.RequiredCells)
        {
            if (std::find(verified.RequiredCells.begin(), verified.RequiredCells.end(), cell) ==
                verified.RequiredCells.end())
            {
                Logf(Level::Error,
                    "Private Terrain source verification failed, world = %p, reason = required package absent from final native query, sourceIndex = %d, sourceNumber = %u, privateIndex = %d, privateNumber = %u",
                    world_.GetOpaque(), cell.SourcePackage.ComparisonIndex, cell.SourcePackage.Number,
                    cell.PrivatePackage.ComparisonIndex, cell.PrivatePackage.Number);
                return false;
            }
        }
        if (expected.RequiredCells.size() != verified.RequiredCells.size() ||
            expected.SpatialCells != verified.SpatialCells ||
            expected.NonSpatialCells != verified.NonSpatialCells ||
            expected.HighestMinimumZ != verified.HighestMinimumZ ||
            expected.LowestMaximumZ != verified.LowestMaximumZ)
        {
            Logf(Level::Error,
                "Private Terrain source verification failed, world = %p, reason = final native required inventory changed, expected = %zu, actual = %zu, expectedSpatial = %zu, actualSpatial = %zu, expectedNonSpatial = %zu, actualNonSpatial = %zu, expectedL = %.17g, actualL = %.17g, expectedU = %.17g, actualU = %.17g",
                world_.GetOpaque(), expected.RequiredCells.size(), verified.RequiredCells.size(),
                expected.SpatialCells, verified.SpatialCells, expected.NonSpatialCells, verified.NonSpatialCells,
                expected.HighestMinimumZ, verified.HighestMinimumZ, expected.LowestMaximumZ, verified.LowestMaximumZ);
            return false;
        }
        return true;
    }

    /** Emits the exact geometry and residency workload before the native source is registered. */
    void PrivateStreamingSession::LogCellDiscovery(const PrivateWorldNative::CellDiscoveryResult& result,
        std::size_t finalCandidates, double horizontalRadius, double verticalRadius, std::chrono::steady_clock::duration duration) const
    {
        const bool imageDerived = !_resolvedSpatialConfiguration.TargetGrids.empty();
        const auto& bounds = residency_.StreamingBounds;
        Logf(Level::Debug,
            "Private Terrain residency workload resolved, sessionGeneration = %llu, world = %p, pageIdentity = %s, pageX = %d, pageY = %d, imageDerived = %s, footprintMin = (%.9f, %.9f), footprintMax = (%.9f, %.9f), residencyMin = (%.9f, %.9f, %.9f), residencyMax = (%.9f, %.9f, %.9f), sourceCenter = (%.9f, %.9f, %.9f), sourceRadius = %.9g, nativeCandidates = %zu, finalNativeCandidates = %zu, requiredCells = %zu, dataLayerExcluded = %zu, boundsExcluded = %zu, hlodExcluded = %zu, discoveryMs = %.2f",
            static_cast<unsigned long long>(generation_), world_.GetOpaque(),
            _residencyPage.CollectionKey.c_str(), static_cast<int>(_residencyPage.X), static_cast<int>(_residencyPage.Y),
            imageDerived ? "true" : "false", _resolutionFootprintBounds.Minimum.X,
            _resolutionFootprintBounds.Minimum.Y, _resolutionFootprintBounds.Maximum.X,
            _resolutionFootprintBounds.Maximum.Y, bounds.Minimum.X, bounds.Minimum.Y, bounds.Minimum.Z,
            bounds.Maximum.X, bounds.Maximum.Y, bounds.Maximum.Z, definition_.SourcePosition[0],
            definition_.SourcePosition[1], definition_.SourcePosition[2], static_cast<double>(definition_.Radius),
            result.CandidateCount, finalCandidates, definition_.RequiredCells.size(), result.DataLayerExcluded,
            result.BoundsExcluded, result.HLODExcluded, std::chrono::duration<double, std::milli>(duration).count());
        if (!imageDerived)
            return;
        const auto highPackage = PrivateStreamingDefinition::ResolvePackagePath(result.HighestMinimumPackage, _bindings.Names);
        const auto lowPackage = PrivateStreamingDefinition::ResolvePackagePath(result.LowestMaximumPackage, _bindings.Names);
        Logf(Level::Debug,
            "Private Terrain image source geometry resolved, generation = %llu, world = %p, captureMinZ = %.9f, captureMaxZ = %.9f, spatialCells = %zu, nonSpatialDependencies = %zu, highestMinimumZ = %.9f, lowestMaximumZ = %.9f, highestMinimumPackage = %s, lowestMaximumPackage = %s, horizontalRadius = %.9g, verticalOverlapRadius = %.9g",
            static_cast<unsigned long long>(generation_), world_.GetOpaque(),
            _resolvedSpatialConfiguration.CaptureBounds.Minimum.Z, _resolvedSpatialConfiguration.CaptureBounds.Maximum.Z,
            result.SpatialCells, result.NonSpatialCells, result.HighestMinimumZ, result.LowestMaximumZ,
            highPackage ? highPackage->c_str() : "unavailable", lowPackage ? lowPackage->c_str() : "unavailable",
            horizontalRadius, verticalRadius);
        for (const auto& grid : result.Grids)
        {
            const auto name = PrivateStreamingDefinition::ResolvePackagePath(grid.Grid, _bindings.Names);
            LogGridDiscovery(grid.Grid.IsValid() ? (name ? name->c_str() : "native grid name unavailable")
                : "no grid association", grid);
        }
        if (result.OtherGrids.Candidates)
            LogGridDiscovery("additional grids", result.OtherGrids);
    }

    /** Reports bounded per-grid attribution from the original metadata visitor. */
    void PrivateStreamingSession::LogGridDiscovery(const char* label,
        const PrivateWorldNative::GridDiscoveryCounts& counts) const
    {
        Logf(Level::Debug,
            "Private Terrain grid discovery, generation = %llu, world = %p, grid = %s, gridIndex = %d, gridNumber = %u, candidates = %zu, required = %zu, spatial = %zu, nonSpatial = %zu, hlod = %zu, dataLayerExcluded = %zu, hlodExcluded = %zu, boundsExcluded = %zu, duplicates = %zu",
            static_cast<unsigned long long>(generation_), world_.GetOpaque(), label,
            counts.Grid.ComparisonIndex, counts.Grid.Number, counts.Candidates, counts.Required,
            counts.Spatial, counts.NonSpatial, counts.Hlod, counts.DataLayerExcluded,
            counts.HlodExcluded, counts.BoundsExcluded, counts.Duplicates);
    }

    /** Keeps content-specific names external and observes the effective state after normal native state changes. */
    bool PrivateStreamingSession::ConfigureDataLayers()
    {
        const auto manager = _bindings.WorldPartitions.GetDataLayerManager(
            _bindings.WorldPartitions.Context, partition_);
        const auto partitionObject = Native::ObjectHandleBase::FromOpaque(partition_.GetOpaque());
        const auto managerOuter = manager ? _bindings.Worlds.GetOuter(_bindings.Worlds.Context, manager) :
            Native::ObjectHandleBase{};
        if (!manager || managerOuter != partitionObject)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming Data Layer configuration failed, operation = ValidateDataLayerManager, managerAvailable = %u, partitionAvailable = %u, managerOuterMatchesPartition = %u",
                manager ? 1u : 0u, partitionObject ? 1u : 0u,
                manager && managerOuter == partitionObject ? 1u : 0u);
            return false;
        }
        Retain(manager);
        for (const auto& requirement : definition_.DataLayers)
        {
            const auto layer = ResolveDataLayer(requirement);
            if (!layer)
                return false;
            if (!_bindings.WorldPartitions.IsPrivateRuntimeDataLayer(
                    _bindings.WorldPartitions.Context, layer, world_))
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Private streaming Data Layer configuration failed, operation = ValidatePrivateRuntimeDataLayer, assetPackageComparisonIndex = %d, assetPackageNumber = %u, assetNameComparisonIndex = %d, assetNameNumber = %u, expectedState = %u",
                    requirement.AssetPackage.ComparisonIndex, requirement.AssetPackage.Number,
                    requirement.AssetName.ComparisonIndex, requirement.AssetName.Number,
                    static_cast<unsigned>(requirement.State));
                return false;
            }
            Retain(layer);
            dataLayers_.push_back(layer);
            _bindings.WorldPartitions.SetDataLayerRuntimeState(_bindings.WorldPartitions.Context,
                manager, layer, requirement.State, false);
            const std::uint8_t observedState = _bindings.WorldPartitions.GetDataLayerEffectiveRuntimeState(
                _bindings.WorldPartitions.Context, manager, layer);
            if (observedState != requirement.State)
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Private streaming Data Layer configuration failed, operation = ValidateEffectiveRuntimeState, assetPackageComparisonIndex = %d, assetPackageNumber = %u, assetNameComparisonIndex = %d, assetNameNumber = %u, observedState = %u, expectedState = %u",
                    requirement.AssetPackage.ComparisonIndex, requirement.AssetPackage.Number,
                    requirement.AssetName.ComparisonIndex, requirement.AssetName.Number,
                    static_cast<unsigned>(observedState), static_cast<unsigned>(requirement.State));
                return false;
            }
        }
        return true;
    }

    /** Matches original package/object asset identity through the private manager's SDK adapter. */
    Native::ObjectHandleBase PrivateStreamingSession::ResolveDataLayer(
        const StreamingDataLayer& requirement) const
    {
        const auto manager = _bindings.WorldPartitions.GetDataLayerManager(
            _bindings.WorldPartitions.Context, partition_);
        if (!manager)
            return {};
        const Native::NativeNameIdentity assetPackage{
            requirement.AssetPackage.ComparisonIndex, requirement.AssetPackage.Number};
        const Native::NativeNameIdentity assetName{
            requirement.AssetName.ComparisonIndex, requirement.AssetName.Number};
        return _bindings.WorldPartitions.ResolveDataLayer(
            _bindings.WorldPartitions.Context, manager, assetPackage, assetName);
    }



    /** Creates the private actor, finishes its deferred spawn, then creates its root and source component. */
    bool PrivateStreamingSession::CreateSource()
    {
        if (!_bindings.PrivateWorld.SourceConstructionAvailable(_bindings.PrivateWorld.Context))
        {
            Fail("Required native construction, retention or registration bindings are unavailable for the private streaming source.");
            return false;
        }
        const auto actorClass = _bindings.PrivateWorld.ResolveActorClass(
            _bindings.PrivateWorld.Context);
        const auto actor = _bindings.PrivateWorld.BeginDeferredActorSpawn(
            _bindings.PrivateWorld.Context, world_, actorClass);
        if (!actor)
        {
            Fail("BeginDeferredActorSpawnFromClass returned null for the private streaming actor.");
            return false;
        }
        Retain(actor);
        if (_bindings.PrivateWorld.FinishActorSpawning(
                _bindings.PrivateWorld.Context, actor) != actor)
        {
            Fail("FinishSpawningActor did not return the private streaming actor.");
            return false;
        }
        return CreateSourceRoot(actor) && ConfigureSource(actor);
    }

    /** Creates, retains, assigns, registers and positions the private actor root in the original order. */
    bool PrivateStreamingSession::CreateSourceRoot(Native::ObjectHandleBase actor)
    {
        if (_bindings.PrivateWorld.GetActorRootComponent(
                _bindings.PrivateWorld.Context, actor))
        {
            Fail("The private streaming actor does not have an empty root in the live private persistent level.");
            return false;
        }
        const auto persistentLevel = _bindings.Worlds.GetPersistentLevel(
            _bindings.Worlds.Context, world_);
        if (!persistentLevel || _bindings.Worlds.GetOuter(
                _bindings.Worlds.Context, actor) != persistentLevel ||
            _bindings.Worlds.GetLevelOwningWorld(
                _bindings.Worlds.Context, persistentLevel) != world_ ||
            !native_.CanCreateComponentInWorld(world_))
        {
            Fail("The private streaming actor does not have an empty root in the live private persistent level.");
            return false;
        }
        const auto rootClass = _bindings.PrivateWorld.ResolveSceneComponentClass(
            _bindings.PrivateWorld.Context);
        if (!rootClass)
        {
            Fail("ResolveSceneComponentClass returned no class for the private streaming actor, expectedClass = /Script/Engine.SceneComponent.");
            return false;
        }
        if (!_bindings.PrivateWorld.HasClassFullName(
                _bindings.PrivateWorld.Context, rootClass, "Class Engine.SceneComponent"))
        {
            Fail("The resolved class did not match Class Engine.SceneComponent for the private streaming actor.");
            return false;
        }
        const auto root = _bindings.PrivateWorld.SpawnObject(
            _bindings.PrivateWorld.Context, rootClass, actor);
        Retain(root);
        if (!root)
        {
            Fail("Native object construction returned null for the private streaming actor root.");
            return false;
        }
        if (_bindings.Worlds.GetComponentOwner(_bindings.Worlds.Context, root) != actor)
        {
            Fail("The new root component is not owned by the private streaming actor.");
            return false;
        }
        _bindings.PrivateWorld.SetActorRootComponent(
            _bindings.PrivateWorld.Context, actor, root);
        _bindings.PrivateWorld.RegisterComponent(
            _bindings.PrivateWorld.Context, root, world_);
        if (_bindings.PrivateWorld.GetActorRootComponent(
                _bindings.PrivateWorld.Context, actor) != root ||
            !native_.IsComponentRegistered(root))
        {
            Fail("The private streaming actor root was not assigned and registered.");
            return false;
        }
        _bindings.PrivateWorld.SetSceneComponentWorldPosition(
            _bindings.PrivateWorld.Context, root, definition_.SourcePosition);
        if (!_bindings.PrivateWorld.IsSceneComponentAtWorldPosition(
                _bindings.PrivateWorld.Context, root, definition_.SourcePosition))
        {
            Fail("The registered root did not reach the private streaming source position.");
            return false;
        }
        return true;
    }

    /** Constructs and configures the actor-owned streaming source before registering and enabling it. */
    bool PrivateStreamingSession::ConfigureSource(Native::ObjectHandleBase actor)
    {
        const auto persistentLevel = _bindings.Worlds.GetPersistentLevel(
            _bindings.Worlds.Context, world_);
        if (!persistentLevel || _bindings.Worlds.GetOuter(
                _bindings.Worlds.Context, actor) != persistentLevel ||
            _bindings.Worlds.GetLevelOwningWorld(
                _bindings.Worlds.Context, persistentLevel) != world_ ||
            !native_.CanCreateComponentInWorld(world_))
        {
            Fail("The private streaming actor is not in the live private world's PersistentLevel.");
            return false;
        }
        const auto sourceClass = _bindings.PrivateWorld.ResolveStreamingSourceComponentClass(
            _bindings.PrivateWorld.Context);
        if (!sourceClass)
        {
            Fail("ResolveStreamingSourceComponentClass returned no class, expectedClass = /Script/Engine.WorldPartitionStreamingSourceComponent.");
            return false;
        }
        if (!_bindings.PrivateWorld.HasClassFullName(
                _bindings.PrivateWorld.Context, sourceClass,
                "Class Engine.WorldPartitionStreamingSourceComponent"))
        {
            Fail("The resolved class did not match Class Engine.WorldPartitionStreamingSourceComponent.");
            return false;
        }
        const auto source = _bindings.PrivateWorld.SpawnObject(
            _bindings.PrivateWorld.Context, sourceClass, actor);
        Retain(source);
        if (!source)
        {
            Fail("Native object construction returned null for the private streaming source component.");
            return false;
        }
        if (_bindings.Worlds.GetOuter(_bindings.Worlds.Context, source) != actor ||
            _bindings.Worlds.GetComponentOwner(_bindings.Worlds.Context, source) != actor)
        {
            Fail("The streaming source component is not owned by its private actor.");
            return false;
        }
        source_ = source;
        _bindings.PrivateWorld.SetStreamingSourceEnabled(
            _bindings.PrivateWorld.Context, source_, false);
        _bindings.PrivateWorld.SetStreamingSourceActivatedTarget(
            _bindings.PrivateWorld.Context, source_);
        _bindings.PrivateWorld.SetStreamingSourceIncludeBehavior(
            _bindings.PrivateWorld.Context, source_);
        const char* configurationFailure = nullptr;
        if (!native_.ConfigureSource(source_, definition_, &configurationFailure))
        {
            Fail(configurationFailure ? configurationFailure :
                "PrivateWorldNative::ConfigureSource failed without a detailed reason.");
            return false;
        }
        _bindings.PrivateWorld.RegisterComponent(
            _bindings.PrivateWorld.Context, source_, world_);
        if (!native_.IsComponentRegistered(source_))
        {
            Fail("Native registration did not register the private streaming source component.");
            return false;
        }
        _bindings.PrivateWorld.EnableStreamingSource(
            _bindings.PrivateWorld.Context, source_);
        if (_bindings.PrivateWorld.IsStreamingSourceEnabled(
                _bindings.PrivateWorld.Context, source_))
            return true;
        Fail("EnableStreamingSource returned without enabling the private source.");
        return false;
    }

    /** Preserves asynchronous acquisition; only a later observed callback-destruction boundary permits adoption. */
    void PrivateStreamingSession::AdvanceRoot()
    {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope rootTiming(
            MiniMapLib::TerrainProfile::CaptureAdvancement,
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::RootRequest);
#endif
        if (!rootLoad_->PollNativeRetirement())
            return;
        const auto result = rootLoad_->GetResult();
        if (result == Native::PackageLoadResult::Cancelled)
        {
            RequestRetirement();
            return;
        }
        if (result != Native::PackageLoadResult::Succeeded)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private root completion failed, operation = GetResult, generation = %llu, observedResult = %u, expectedResult = %u",
                static_cast<unsigned long long>(generation_), static_cast<unsigned>(result),
                static_cast<unsigned>(Native::PackageLoadResult::Succeeded));
            Fail("Native root package load failed.");
            return;
        }
        if (!AdoptRoot())
        {
            Fail("Independent private root adoption failed.");
            return;
        }
        if (status_ == Status::Retiring)
            return;
        const auto initializationStart = std::chrono::steady_clock::now();
        const bool initialized = InitializeWorld();
        if (status_ == Status::Retiring)
            return;
        if (!initialized)
        {
            Fail("Private initialization, effective modes or Data Layer validation failed.");
            return;
        }
        const auto spatialStart = std::chrono::steady_clock::now();
        if (!ResolveSpatialConfiguration())
        {
            Fail("Native runtime grid metadata did not resolve a valid page residency region.");
            return;
        }
        const auto spatialEnd = std::chrono::steady_clock::now();
        const auto hlodClass = _bindings.PrivateWorld.ResolveWorldPartitionHlodRuntimeSubsystemClass(
            _bindings.PrivateWorld.Context);
        const auto hlodSubsystem = hlodClass ? _bindings.Worlds.GetWorldSubsystem(
            _bindings.Worlds.Context, world_, hlodClass) : Native::ObjectHandleBase{};
        const auto worldObject = Native::ObjectHandleBase::FromOpaque(world_.GetOpaque());
        if (!hlodSubsystem || _bindings.Admission.GetClass(
                _bindings.Admission.Context, hlodSubsystem) != hlodClass ||
            _bindings.Worlds.GetOuter(_bindings.Worlds.Context, hlodSubsystem) != worldObject)
        {
            Fail("The private world did not initialize its World Partition HLOD runtime subsystem.");
            return;
        }
        Retain(hlodSubsystem);
        if (!DiscoverRequiredCells())
        {
            Fail("Native runtime cell discovery produced no valid exact-bounds residency set.");
            return;
        }
        const auto sourceSetupStart = std::chrono::steady_clock::now();
        bool sourceCreated = false;
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope sourceTiming(
                MiniMapLib::TerrainProfile::CaptureAdvancement,
                MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::SourceSetup);
#endif
            sourceCreated = CreateSource();
        }
        if (!sourceCreated)
            return;
        if (status_ != Status::Retiring)
        {
            status_ = Status::Streaming;
            const auto sourceSetupEnd = std::chrono::steady_clock::now();
            using Milliseconds = std::chrono::duration<double, std::milli>;
            Logf(Level::Info,
                "Private Terrain streaming source registered, generation = %llu, worldInitializationMs = %.2f, spatialResolutionMs = %.2f, sourceSetupMs = %.2f",
                static_cast<unsigned long long>(generation_),
                Milliseconds(spatialStart - initializationStart).count(),
                Milliseconds(spatialEnd - spatialStart).count(),
                Milliseconds(sourceSetupEnd - sourceSetupStart).count());
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            cellStreamingStart_ = sourceSetupEnd;
            ReportProgress("streaming_private_levels");
#endif
        }
    }

    /** Returns the first failed level, package or world predicate, or null when all pass. */
    const char* PrivateStreamingSession::ReadCellEvidenceBlocker(const RequiredStreamingCell& cell,
        Native::ObjectHandleBase level) const
    {
        if (!level)
            return "loaded level handle unavailable";
        if (_bindings.LevelStreaming.GetLevelOwningWorld(_bindings.LevelStreaming.Context, level) != world_)
            return "loaded level owning world does not match private capture world";
        const char* levelBlocker = nullptr;
        if (!native_.IsLevelReady(level, &levelBlocker))
            return levelBlocker;
        const auto levelOuter = _bindings.Worlds.GetOuter(_bindings.Worlds.Context, level);
        if (!levelOuter)
            return "loaded level outer unavailable";
        const auto worldClass = _bindings.PrivateWorld.ResolveWorldClass(_bindings.PrivateWorld.Context);
        if (!_bindings.Admission.IsA(_bindings.Admission.Context, levelOuter, worldClass))
            return "loaded level outer is not a world";
        const auto cellWorld = Native::WorldHandle::FromOpaque(levelOuter.GetOpaque());
        if (cellWorld == world_)
            return "loaded cell outer is the private root world";
        const auto cellPackageObject = _bindings.Worlds.GetOuter(_bindings.Worlds.Context, levelOuter);
        if (!cellPackageObject)
            return "loaded cell outer world has no package";
        const auto package = Native::PackageHandle::FromOpaque(cellPackageObject.GetOpaque());
        if (_bindings.Worlds.GetPackageName(_bindings.Worlds.Context, package) != cell.PrivatePackage)
            return "actual loaded package differs from expected private package";
        if (_bindings.Worlds.GetPersistentLevel(_bindings.Worlds.Context, cellWorld) != level)
            return "loaded level is not the package world persistent level";
        if (!_bindings.Worlds.IsPreviewWorld(_bindings.Worlds.Context, cellWorld))
            return "loaded cell package world is not GamePreview";
        if (_bindings.Worlds.FindWorldInPackage(_bindings.Worlds.Context, package) != cellWorld)
            return "package world lookup did not return the loaded level outer";
        return nullptr;
    }

    /** Checks every configured layer against its retained private-manager instance and effective state. */
    bool PrivateStreamingSession::AreDataLayersReady() const
    {
        if (dataLayers_.size() != definition_.DataLayers.size())
            return false;
        if (dataLayers_.empty())
            return true;
        const auto manager = _bindings.WorldPartitions.GetDataLayerManager(
            _bindings.WorldPartitions.Context, partition_);
        if (!manager)
            return false;
        for (std::size_t index = 0; index < dataLayers_.size(); ++index)
        {
            const auto layer = dataLayers_[index];
            if (!layer || !_bindings.WorldPartitions.IsDataLayerInstanceManaged(
                    _bindings.WorldPartitions.Context, manager, layer) ||
                _bindings.WorldPartitions.GetDataLayerEffectiveRuntimeState(
                    _bindings.WorldPartitions.Context, manager, layer) != definition_.DataLayers[index].State)
                return false;
        }
        return true;
    }



    /** Checks all streams sharing one source identity and requires the paired private destination to be ready. */
    bool PrivateStreamingSession::ObserveRequiredCell(const RequiredStreamingCell& cell,
        ResidencyDiagnostics& diagnostics) const
    {
        RequiredCellObservation observation;
        observation.Session = this;
        observation.Cell = &cell;
        observation.Diagnostics = &diagnostics;
        const bool enumerationSucceeded = _bindings.WorldStreaming.Enumerate(
            _bindings.WorldStreaming.Context, world_, false, &ObserveRequiredStream, &observation);
        if (!enumerationSucceeded && !observation.Ready)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private Terrain residency observation failed, operation = EnumerateWorldStreamingLevels, world = %p, sourceIndex = %d, sourceNumber = %u",
                world_.GetOpaque(), cell.SourcePackage.ComparisonIndex, cell.SourcePackage.Number);
            if (!diagnostics.FirstIncompleteCellReason)
            {
                diagnostics.FirstIncompleteCell = cell;
                diagnostics.FirstIncompleteCellReason = "stream enumeration failed";
            }
            return false;
        }
        if (!observation.Ready && !diagnostics.FirstIncompleteCellReason)
            RecordIncompleteCell(observation, diagnostics);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (!observation.SourceMatched && diagnostics.IdentitySampleCount < diagnostics.IdentitySamples.size())
            AddResidencyIdentitySample(cell, {}, {}, diagnostics);
#endif
        if (observation.SourceMatched)
            ++diagnostics.MatchedCells;
        else
            ++diagnostics.MissingSourceIdentities;
        if (observation.Loaded)
            ++diagnostics.LoadedCells;
        if (observation.Visible)
            ++diagnostics.VisibleCells;
        if (observation.Pending)
            ++diagnostics.PendingTransitions;
        if (observation.PrivateMismatch && !observation.Ready)
            ++diagnostics.PrivateIdentityMismatches;
        if (observation.Ready)
            ++diagnostics.ReadyCells;
        return observation.Ready;
    }

    /** Copies the first observed package pair and its most direct failing readiness condition. */
    void PrivateStreamingSession::RecordIncompleteCell(const RequiredCellObservation& observation,
        ResidencyDiagnostics& diagnostics)
    {
        diagnostics.FirstIncompleteCell = *observation.Cell;
        diagnostics.FirstObservedPrivatePackage = observation.ObservedPrivatePackage;
        diagnostics.FirstSourceMatched = observation.SourceMatched;
        if (observation.EvidenceBlocker)
            diagnostics.FirstIncompleteCellReason = observation.EvidenceBlocker;
        else if (!observation.SourceMatched)
            diagnostics.FirstIncompleteCellReason = "source package not matched";
        else if (!observation.Loaded)
            diagnostics.FirstIncompleteCellReason = "required stream not loaded";
        else if (observation.PrivateMismatch)
            diagnostics.FirstIncompleteCellReason = "private package not matched";
        else if (!observation.Visible)
            diagnostics.FirstIncompleteCellReason = "required stream not visible";
        else if (observation.Pending)
            diagnostics.FirstIncompleteCellReason = "required stream transition pending";
    }

    /** Visits source streams until one exact private destination has completed residency. */
    bool PrivateStreamingSession::ObserveRequiredStream(void* context, Native::ObjectHandleBase stream)
    {
        auto& observation = *static_cast<RequiredCellObservation*>(context);
        const auto& session = *observation.Session;
        if (!stream || session._bindings.LevelStreaming.GetOuterWorld(
                session._bindings.LevelStreaming.Context, stream) != session.world_)
            return true;
        const auto sourceName = session._bindings.LevelStreaming.GetPackageNameToLoad(
            session._bindings.LevelStreaming.Context, stream);
        if (sourceName.ComparisonIndex != observation.Cell->SourcePackage.ComparisonIndex ||
            sourceName.Number != observation.Cell->SourcePackage.Number)
            return true;
        observation.SourceMatched = true;
        observation.Ready = session.ObserveRequiredStreamingObject(stream, observation);
        return !observation.Ready;
    }

    /** Checks one source-matched stream and copies mismatched package evidence without retaining it. */
    bool PrivateStreamingSession::ObserveRequiredStreamingObject(Native::ObjectHandleBase stream,
        RequiredCellObservation& observation) const
    {
        const auto& cell = *observation.Cell;
        const bool streamLoaded = _bindings.LevelStreaming.IsLoaded(
            _bindings.LevelStreaming.Context, stream);
        observation.Loaded = observation.Loaded || streamLoaded;
        const bool streamVisible = streamLoaded && _bindings.LevelStreaming.IsVisible(
            _bindings.LevelStreaming.Context, stream);
        observation.Visible = observation.Visible || streamVisible;
        const bool transitionPending = _bindings.LevelStreaming.IsStreamingStatePending(
            _bindings.LevelStreaming.Context, stream);
        observation.Pending = observation.Pending || transitionPending;
        const auto level = _bindings.LevelStreaming.GetLoadedLevel(
            _bindings.LevelStreaming.Context, stream);
        bool destinationMatches = false;
        StreamingName actualPackage;
        const auto levelOuter = level
            ? _bindings.Worlds.GetOuter(_bindings.Worlds.Context, level) : Native::ObjectHandleBase{};
        if (levelOuter && _bindings.Admission.IsA(_bindings.Admission.Context, levelOuter,
                _bindings.PrivateWorld.ResolveWorldClass(_bindings.PrivateWorld.Context)))
        {
            const auto cellPackageObject = _bindings.Worlds.GetOuter(_bindings.Worlds.Context, levelOuter);
            if (Native::WorldHandle::FromOpaque(levelOuter.GetOpaque()) != world_ && cellPackageObject)
            {
                actualPackage = _bindings.Worlds.GetPackageName(_bindings.Worlds.Context,
                    Native::PackageHandle::FromOpaque(cellPackageObject.GetOpaque()));
                destinationMatches = actualPackage == cell.PrivatePackage;
            }
        }
        const bool streamPrivateMismatch = streamLoaded && !destinationMatches;
        observation.PrivateMismatch = observation.PrivateMismatch || streamPrivateMismatch;
        if (!observation.ObservedPrivatePackage.IsValid())
            observation.ObservedPrivatePackage = actualPackage;
        if (streamLoaded && streamVisible && !transitionPending)
        {
            const char* blocker = ReadCellEvidenceBlocker(cell, level);
            if (!blocker)
                return true;
            if (!observation.EvidenceBlocker)
            {
                observation.EvidenceBlocker = blocker;
                observation.ObservedPrivatePackage = actualPackage;
            }
        }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        auto& diagnostics = *observation.Diagnostics;
        if (streamPrivateMismatch && diagnostics.IdentitySampleCount < diagnostics.IdentitySamples.size())
            AddResidencyIdentitySample(cell, stream, level, diagnostics);
#endif
        return false;
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Chooses a stable reason for an incomplete required-cell observation. */
    const char* PrivateStreamingSession::GetResidencyCellBlocker(
        const ResidencyDiagnostics& diagnostics) noexcept
    {
        if (diagnostics.MissingSourceIdentities != 0)
            return "source_package_identity_missing";
        if (diagnostics.PrivateIdentityMismatches != 0)
            return "private_destination_identity_mismatch";
        if (diagnostics.ReadyCells != diagnostics.RequiredCells)
        {
            if (diagnostics.LoadedCells != diagnostics.RequiredCells)
                return "required_level_not_loaded";
            if (diagnostics.VisibleCells != diagnostics.RequiredCells)
                return "required_level_not_visible";
            if (diagnostics.PendingTransitions != 0)
                return "level_visibility_transition_pending";
            return "required_cell_registration_or_ownership_incomplete";
        }
        return "none";
    }
#endif

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Copies a small expected/observed FName pair without retaining either native UObject. */
    void PrivateStreamingSession::AddResidencyIdentitySample(const RequiredStreamingCell& expected,
        Native::ObjectHandleBase stream, Native::ObjectHandleBase level,
        ResidencyDiagnostics& diagnostics) const
    {
        if (diagnostics.IdentitySampleCount >= diagnostics.IdentitySamples.size())
            return;
        ResidencyIdentitySample& sample = diagnostics.IdentitySamples[diagnostics.IdentitySampleCount++];
        sample.Expected = expected;
        if (stream)
        {
            const auto sourceName = _bindings.LevelStreaming.GetPackageNameToLoad(
                _bindings.LevelStreaming.Context, stream);
            if (sourceName.ComparisonIndex > 0)
                sample.ObservedSource = {sourceName.ComparisonIndex, sourceName.Number};
        }
        if (level)
        {
            const auto levelOuter = _bindings.Worlds.GetOuter(_bindings.Worlds.Context, level);
            if (levelOuter)
            {
                const auto worldClass = _bindings.PrivateWorld.ResolveWorldClass(
                    _bindings.PrivateWorld.Context);
                if (_bindings.Admission.IsA(
                        _bindings.Admission.Context, levelOuter, worldClass))
                {
                    const auto packageObject = _bindings.Worlds.GetOuter(
                        _bindings.Worlds.Context, levelOuter);
                    if (packageObject)
                    {
                        const auto packageName = _bindings.Worlds.GetPackageName(
                            _bindings.Worlds.Context,
                            Native::PackageHandle::FromOpaque(packageObject.GetOpaque()));
                        if (packageName.ComparisonIndex > 0)
                        {
                            sample.ObservedPrivate = {packageName.ComparisonIndex, packageName.Number};
                            sample.HasObservedPrivate = true;
                        }
                    }
                }
            }
        }
    }

    /** Converts one identity only when a changed diagnostic is about to be written. */
    std::string PrivateStreamingSession::FormatResidencyIdentity(StreamingName identity) const
    {
        const auto path = PrivateStreamingDefinition::ResolvePackagePath(identity, _bindings.Names);
        if (!path)
            return "<unavailable>";
        constexpr std::size_t maximumPathLength = 128;
        if (path->size() <= maximumPathLength)
            return *path;
        return path->substr(0, maximumPathLength) + "...";
    }

    /** Emits one bounded identity sample so package paths cannot truncate the aggregate readiness line. */
    void PrivateStreamingSession::LogResidencyIdentitySample(const ResidencyIdentitySample& sample,
        std::size_t sampleIndex) const
    {
        const std::string expectedSource = FormatResidencyIdentity(sample.Expected.SourcePackage);
        const std::string expectedPrivate = FormatResidencyIdentity(sample.Expected.PrivatePackage);
        const std::string observedSource = sample.ObservedSource.IsValid()
            ? FormatResidencyIdentity(sample.ObservedSource) : "<none>";
        const std::string observedPrivate = sample.HasObservedPrivate && sample.ObservedPrivate.IsValid()
            ? FormatResidencyIdentity(sample.ObservedPrivate) : "<unavailable>";
        MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Debug,
            "MiniMap: private terrain residency identity sample=%zu expected_source=%s expected_private=%s observed_source=%s observed_private=%s",
            sampleIndex + 1, expectedSource.c_str(), expectedPrivate.c_str(), observedSource.c_str(),
            observedPrivate.c_str());
    }

    /** Logs readiness only when its gates, cell counts or bounded identity evidence change. */
    void PrivateStreamingSession::ReportResidencyDiagnostics(const ResidencyDiagnostics& diagnostics)
    {
        if (hasResidencyDiagnostics_ && diagnostics == lastResidencyDiagnostics_)
            return;
        lastResidencyDiagnostics_ = diagnostics;
        hasResidencyDiagnostics_ = true;
        const char* deferredState = !diagnostics.DeferredWorkChecked ? "unchecked" :
            diagnostics.DeferredWorkReady ? "ready" : "pending";
        MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Debug,
            "MiniMap: private terrain residency source=%u source_complete=%u level_requests=%zu data_layers_checked=%u data_layers_ready=%u cells_evaluated=%u required=%zu matched=%zu loaded=%zu visible=%zu ready=%zu missing_source=%zu private_identity_mismatch=%zu pending_transitions=%zu deferred=%s blocker=%s",
            diagnostics.SourceAvailable ? 1u : 0u, diagnostics.SourceComplete ? 1u : 0u,
            diagnostics.OutstandingLevelRequests, diagnostics.DataLayersChecked ? 1u : 0u,
            diagnostics.DataLayersReady ? 1u : 0u,
            diagnostics.CellsEvaluated ? 1u : 0u, diagnostics.RequiredCells, diagnostics.MatchedCells,
            diagnostics.LoadedCells, diagnostics.VisibleCells, diagnostics.ReadyCells,
            diagnostics.MissingSourceIdentities, diagnostics.PrivateIdentityMismatches,
            diagnostics.PendingTransitions, deferredState, diagnostics.BlockingPredicate);
        for (std::size_t index = 0; index < diagnostics.IdentitySampleCount; ++index)
            LogResidencyIdentitySample(diagnostics.IdentitySamples[index], index);
    }
#endif

    /** Checks actual private cell residency without treating deferred render work as missing cells. */
    bool PrivateStreamingSession::HasRequiredCellResidency(ResidencyDiagnostics* receipt)
    {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope residencyTiming(
            MiniMapLib::TerrainProfile::CaptureAdvancement,
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::ResidencyCheck);
#endif
        ResidencyDiagnostics diagnostics;
        bool requiredCellResidencyReady = false;
        diagnostics.RequiredCells = definition_.RequiredCells.size();
        diagnostics.SourceAvailable = static_cast<bool>(source_);
        diagnostics.SourceComplete = diagnostics.SourceAvailable &&
            _bindings.PrivateWorld.IsStreamingSourceComplete(
                _bindings.PrivateWorld.Context, source_);
        diagnostics.OutstandingLevelRequests = levels_.GetRequestIds(_bindings.LevelStreaming).size();
        _progressionDiagnostics.SourceObserved = true;
        _progressionDiagnostics.SourceAvailable = diagnostics.SourceAvailable;
        _progressionDiagnostics.SourceComplete = diagnostics.SourceComplete;
        _progressionDiagnostics.LastSourceObservation = std::chrono::steady_clock::now();
        _progressionDiagnostics.PendingPackageRequests = diagnostics.OutstandingLevelRequests;
        _progressionDiagnostics.PendingPackageRequestsObserved = true;
        diagnostics.DataLayersChecked = true;
        diagnostics.DataLayersReady = AreDataLayersReady();
        if (diagnostics.RequiredCells == 0)
            diagnostics.BlockingPredicate = "empty_required_inventory";
        else if (!diagnostics.SourceAvailable)
            diagnostics.BlockingPredicate = "streaming_source_unavailable";
        else if (!diagnostics.SourceComplete)
            diagnostics.BlockingPredicate = "native_streaming_source_incomplete";
        else if (diagnostics.OutstandingLevelRequests != 0)
            diagnostics.BlockingPredicate = "level_requests_pending";
        else if (!diagnostics.DataLayersReady)
            diagnostics.BlockingPredicate = "data_layer_state_not_ready";
        else
        {
            diagnostics.CellsEvaluated = true;
            for (const auto& cell : definition_.RequiredCells)
                ObserveRequiredCell(cell, diagnostics);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            diagnostics.BlockingPredicate = GetResidencyCellBlocker(diagnostics);
#else
            diagnostics.BlockingPredicate = diagnostics.ReadyCells == diagnostics.RequiredCells
                ? "none" : "required_cell_residency_incomplete";
#endif
            requiredCellResidencyReady = std::string_view(diagnostics.BlockingPredicate) == "none";
        }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const bool visibilityPending = _bindings.Worlds.IsVisibilityPending(_bindings.Worlds.Context,
            world_);
        diagnostics.DeferredWorkChecked = true;
        diagnostics.DeferredWorkReady = !visibilityPending && !_bindings.Worlds.HasEndOfFrameUpdates(
            _bindings.Worlds.Context,
            world_);
        if (!diagnostics.DeferredWorkReady && std::string_view(diagnostics.BlockingPredicate) == "none")
            diagnostics.BlockingPredicate = visibilityPending
                ? "world_partition_visibility_pending" : "end_of_frame_render_work_pending";
        ReportResidencyDiagnostics(diagnostics);
#endif
        _progressionDiagnostics.LastBlocker = diagnostics.BlockingPredicate
            ? diagnostics.BlockingPredicate : "none";
        if (receipt)
            *receipt = diagnostics;
        return requiredCellResidencyReady;
    }

    /** Reports changes in streaming readiness using the observations from the existing evaluation. */
    void PrivateStreamingSession::ReportStreamingBlocker(const char* reason, RequiredStreamingCell cell,
        StreamingName observed, bool sourceMatched)
    {
        if (_lastStreamingBlocker == reason && _lastStreamingBlockerCell == cell &&
            _lastObservedPrivatePackage == observed && _lastBlockerSourceMatched == sourceMatched)
            return;
        _lastStreamingBlocker = reason;
        _lastStreamingBlockerCell = cell;
        _lastObservedPrivatePackage = observed;
        _lastBlockerSourceMatched = sourceMatched;
        if (!reason)
            return;
        const auto source = PrivateStreamingDefinition::ResolvePackagePath(cell.SourcePackage, _bindings.Names);
        const auto expected = PrivateStreamingDefinition::ResolvePackagePath(cell.PrivatePackage, _bindings.Names);
        const auto actual = PrivateStreamingDefinition::ResolvePackagePath(observed, _bindings.Names);
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Debug,
            "Private Terrain streaming readiness pending, generation = %llu, world = %p, reason = %s, sourceMatched = %s, sourceIndex = %d, sourceNumber = %u, privateIndex = %d, privateNumber = %u, actualIndex = %d, actualNumber = %u, sourcePackage = %s, expectedPrivatePackage = %s, actualPrivatePackage = %s",
            static_cast<unsigned long long>(generation_), world_.GetOpaque(), reason,
            cell.SourcePackage.IsValid() ? (sourceMatched ? "true" : "false") : "unavailable",
            cell.SourcePackage.ComparisonIndex, cell.SourcePackage.Number,
            cell.PrivatePackage.ComparisonIndex, cell.PrivatePackage.Number,
            observed.ComparisonIndex, observed.Number, source ? source->c_str() : "unavailable",
            expected ? expected->c_str() : "unavailable", actual ? actual->c_str() : "unavailable");
    }

    /** Requires actual residency and an empty native deferred-work state before capture. */
    bool PrivateStreamingSession::HasRequiredCells()
    {
        return HasRequiredCellResidency() && !HasPendingDeferredWorldWork();
    }

    /** Observes the two native work queues serviced by the private-world end-of-frame boundary. */
    bool PrivateStreamingSession::HasPendingDeferredWorldWork()
    {
        const bool visibilityPending = _bindings.Worlds.IsVisibilityPending(_bindings.Worlds.Context,
            world_);
        const bool deferredReady = !visibilityPending && !_bindings.Worlds.HasEndOfFrameUpdates(
            _bindings.Worlds.Context,
            world_);
        if (status_ == Status::SubmittingDeferredWork)
        {
            auto& diagnostics = _progressionDiagnostics;
            diagnostics.DeferredVisibilityObserved = true;
            diagnostics.DeferredVisibilityPending = visibilityPending;
            diagnostics.DeferredEndOfFrameObserved = !visibilityPending;
            diagnostics.DeferredEndOfFramePending = !visibilityPending && !deferredReady;
            const auto state = visibilityPending ? DeferredWorkObservationState::NotEvaluated :
                !world_ || !_bindings.Worlds.HasEndOfFrameUpdates
                ? DeferredWorkObservationState::Unavailable
                : deferredReady ? DeferredWorkObservationState::Clear : DeferredWorkObservationState::Pending;
            RecordDeferredWorkObservation(DeferredWorkObservationPoint::FinalReadiness, state);
        }
        if (status_ == Status::Streaming)
        {
            const char* reason = visibilityPending
                ? "private visibility pending" : "private end of frame work pending";
            ReportStreamingBlocker(deferredReady ? nullptr : reason, {});
        }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (hasResidencyDiagnostics_)
        {
            ResidencyDiagnostics diagnostics = lastResidencyDiagnostics_;
            diagnostics.DeferredWorkChecked = true;
            diagnostics.DeferredWorkReady = deferredReady;
            if (!deferredReady && std::string_view(diagnostics.BlockingPredicate) == "none")
                diagnostics.BlockingPredicate = visibilityPending
                    ? "world_partition_visibility_pending" : "end_of_frame_render_work_pending";
            else if (deferredReady && (std::string_view(diagnostics.BlockingPredicate) ==
                "world_partition_visibility_pending" || std::string_view(diagnostics.BlockingPredicate) ==
                "end_of_frame_render_work_pending"))
                diagnostics.BlockingPredicate = "none";
            ReportResidencyDiagnostics(diagnostics);
        }
#endif
        return !deferredReady;
    }

    /** Separates world-partition visibility transitions from queued component render updates. */
    bool PrivateStreamingSession::HasPendingWorldPartitionVisibility() const
    {
        return _bindings.Worlds.IsVisibilityPending(_bindings.Worlds.Context,
            world_);
    }

    /** Routes actors in the activated levels of the private world after streaming has settled. */
    bool PrivateStreamingSession::AdvanceResidentLevelActorInitialization()
    {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (!actorInitializationStartedValid_)
        {
            actorInitializationStarted_ = std::chrono::steady_clock::now();
            actorInitializationStartedValid_ = true;
            MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Debug,
                "MiniMap: private terrain cell timing generation=%llu cellLoadAndActivationMs=%.2f",
                static_cast<unsigned long long>(generation_),
                std::chrono::duration<double, std::milli>(
                    actorInitializationStarted_ - cellStreamingStart_).count());
        }
#endif
        const auto residentLevels = GetResidentLevels();
        for (const auto level : residentLevels)
        {
            if (_bindings.Worlds.GetLevelOwningWorld(_bindings.Worlds.Context, level) != world_ ||
                !native_.IsLevelReady(level))
                continue;
            if (!AdvanceLevelActorInitialization(level))
                return false;
        }
        return true;
    }

    /** Copies every current private-world level pointer without retaining the borrowed inventory. */
    std::vector<Native::ObjectHandleBase> PrivateStreamingSession::GetResidentLevels() const
    {
        std::vector<Native::ObjectHandleBase> residentLevels;
        if (!world_)
            return residentLevels;
        _bindings.Worlds.EnumerateLevels(_bindings.Worlds.Context, world_,
            &AppendResidentLevel, &residentLevels);
        return residentLevels;
    }

    /** Appends one non-null borrowed level without retaining it. */
    bool PrivateStreamingSession::AppendResidentLevel(void* context, Native::ObjectHandleBase level)
    {
        if (level)
            static_cast<std::vector<Native::ObjectHandleBase>*>(context)->push_back(level);
        return true;
    }

    /** Skips native-complete levels and times actual calls for the activated level. */
    bool PrivateStreamingSession::AdvanceLevelActorInitialization(Native::ObjectHandleBase level)
    {
        if (native_.IsActorInitializationComplete(level))
            return status_ != Status::Retiring;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        ++actorRoutingCalls_;
        const auto routingStarted = std::chrono::steady_clock::now();
#endif
        bool complete = false;
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope actorRoutingTiming(
                MiniMapLib::TerrainProfile::CaptureAdvancement,
                MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::ActorRouting);
#endif
            complete = native_.RouteActorInitialization(level);
        }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        actorRoutingDuration_ += std::chrono::steady_clock::now() - routingStarted;
        if (status_ != Status::Retiring)
            ReportProgress("native_actor_routing");
#endif
        return complete && status_ != Status::Retiring;
    }

    /** Applies the configured multiplier once to the uniquely validated private-world atmospheric sun. */
    bool PrivateStreamingSession::ConfigureAtmosphericSunlight()
    {
        const float notAvailable = (std::numeric_limits<float>::quiet_NaN)();
        const auto residentLevels = GetResidentLevels();
        const auto discovery = native_.DiscoverAtmosphericSun(
            world_, residentLevels, true);
        float originalIntensity = notAvailable;
        float requestedIntensity = notAvailable;
        float observedIntensity = notAvailable;
        const auto light = discovery.Candidate;
        bool visible = light && _bindings.PrivateWorld.IsDirectionalLightVisible(
            _bindings.PrivateWorld.Context, light);
        const char* result = "candidate_missing_or_ambiguous";
        if (discovery.DirectionalLightTypeResolved && discovery.EligibleCandidateCount == 1 && light)
        {
            originalIntensity = _bindings.PrivateWorld.GetDirectionalLightIntensity(
                _bindings.PrivateWorld.Context, light);
            const double requested = static_cast<double>(originalIntensity) *
                static_cast<double>(_atmosphericSunlightIntensityMultiplier);
            if (!std::isfinite(originalIntensity) || originalIntensity < 0.0f || !std::isfinite(requested) ||
                requested < 0.0 || requested > static_cast<double>((std::numeric_limits<float>::max)()))
                result = "intensity_out_of_range";
            else
            {
                requestedIntensity = static_cast<float>(requested);
                if (_atmosphericSunlightIntensityMultiplier > 0.0f && !visible)
                    _bindings.PrivateWorld.SetDirectionalLightVisibility(
                        _bindings.PrivateWorld.Context, light, true, false);
                _bindings.PrivateWorld.SetDirectionalLightIntensity(
                    _bindings.PrivateWorld.Context, light, requestedIntensity);
                observedIntensity = _bindings.PrivateWorld.GetDirectionalLightIntensity(
                    _bindings.PrivateWorld.Context, light);
                visible = _bindings.PrivateWorld.IsDirectionalLightVisible(
                    _bindings.PrivateWorld.Context, light);
                const bool visibilityAccepted = _atmosphericSunlightIntensityMultiplier == 0.0f || visible;
                if (observedIntensity == requestedIntensity && visibilityAccepted)
                {
                    _originalAtmosphericSunlightIntensity = originalIntensity;
                    _configuredAtmosphericSunlightIntensity = requestedIntensity;
                    _atmosphericSunlightConfigured = true;
                    result = "configured";
                }
                else
                    result = "setter_result_not_accepted";
            }
        }
        LogAtmosphericSunlightConfiguration(discovery.EligibleCandidateCount, originalIntensity,
            requestedIntensity, observedIntensity, visible, result);
        return _atmosphericSunlightConfigured;
    }

    /** Rechecks candidate uniqueness, private ownership, intensity and positive-multiplier visibility. */
    bool PrivateStreamingSession::IsAtmosphericSunlightCurrent()
    {
        if (_atmosphericSunlightIntensityMultiplier == 1.0f)
            return true;
        const float notAvailable = (std::numeric_limits<float>::quiet_NaN)();
        const auto residentLevels = GetResidentLevels();
        const auto discovery = native_.DiscoverAtmosphericSun(
            world_, residentLevels,
            _configuredAtmosphericSunlightIntensity != 0.0f);
        const auto light = discovery.Candidate;
        const float observedIntensity = light
            ? _bindings.PrivateWorld.GetDirectionalLightIntensity(_bindings.PrivateWorld.Context, light)
            : notAvailable;
        const bool visible = light && _bindings.PrivateWorld.IsDirectionalLightVisible(
            _bindings.PrivateWorld.Context, light);
        const bool current = _atmosphericSunlightConfigured && discovery.DirectionalLightTypeResolved &&
            discovery.EligibleCandidateCount == 1 && light &&
            observedIntensity == _configuredAtmosphericSunlightIntensity &&
            (_atmosphericSunlightIntensityMultiplier == 0.0f || visible);
        if (!current)
            LogAtmosphericSunlightConfiguration(discovery.EligibleCandidateCount,
                _originalAtmosphericSunlightIntensity, _configuredAtmosphericSunlightIntensity,
                observedIntensity, visible, "configured_intensity_changed");
        return current;
    }

    /** Reports one compact initial result or the first unexpected pre-render change. */
    void PrivateStreamingSession::LogAtmosphericSunlightConfiguration(std::size_t candidateCount,
        float originalIntensity, float requestedIntensity, float observedIntensity, bool visible,
        const char* result) const
    {
        MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Debug,
            "MiniMap: private atmospheric sunlight candidates=%llu originalLux=%.6g multiplier=%.6g "
            "requestedLux=%.6g observedLux=%.6g visible=%u result=%s",
            static_cast<unsigned long long>(candidateCount), originalIntensity,
            _atmosphericSunlightIntensityMultiplier, requestedIntensity, observedIntensity,
            visible ? 1u : 0u, result);
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Emits counts at phase changes and at most once per second while the same phase persists. */
    void PrivateStreamingSession::ReportProgress(std::string_view phase)
    {
        const auto now = std::chrono::steady_clock::now();
        if (phase == lastProgressPhase_ && now - lastProgressReport_ < std::chrono::seconds(1))
            return;
        lastProgressPhase_ = phase;
        lastProgressReport_ = now;
        const double elapsedMs = actorInitializationStartedValid_
            ? std::chrono::duration<double, std::milli>(now - actorInitializationStarted_).count() : 0.0;
        MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Debug,
            "MiniMap: private terrain progress generation=%llu phase=%.*s routeCalls=%llu nativeRoutingMs=%.2f elapsedSinceRoutingCheckMs=%.2f",
            static_cast<unsigned long long>(generation_), static_cast<int>(phase.size()), phase.data(),
            static_cast<unsigned long long>(actorRoutingCalls_),
            std::chrono::duration<double, std::milli>(actorRoutingDuration_).count(), elapsedMs);
    }

    /** Adds actor, component and directional-light observations for one retained private level. */
    void PrivateStreamingSession::AccumulateActorInitializationDiagnostics(Native::ObjectHandleBase level,
        Native::WorldHandle privateWorld,
        PrivateWorldNative::ActorInitializationDiagnostics& totals) const
    {
        const auto values = native_.GetActorInitializationDiagnostics(level, privateWorld);
        totals.ActorCount += values.ActorCount;
        totals.InitializedActorCount += values.InitializedActorCount;
        totals.ComponentCount += values.ComponentCount;
        totals.InitializedComponentCount += values.InitializedComponentCount;
        totals.DirectionalLightTypeResolved = values.DirectionalLightTypeResolved;
        totals.DirectionalLights.insert(totals.DirectionalLights.end(), values.DirectionalLights.begin(),
            values.DirectionalLights.end());
    }

    /** Emits one summary and all copied directional-light records after routing completes. */
    void PrivateStreamingSession::LogActorInitializationDiagnostics() const
    {
        PrivateWorldNative::ActorInitializationDiagnostics totals;
        const auto residentLevels = GetResidentLevels();
        for (const auto level : residentLevels)
        {
            if (_bindings.Worlds.GetLevelOwningWorld(_bindings.Worlds.Context, level) == world_ &&
                native_.IsLevelReady(level))
                AccumulateActorInitializationDiagnostics(level, world_, totals);
        }
        const auto elapsed = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - actorInitializationStarted_).count();
        MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Info,
            "MiniMap: native level initialization complete generation=%llu actors=%u/%u components=%u/%u "
            "directionalLights=%u directionalTypeResolved=%u routeCalls=%llu nativeRoutingMs=%.2f elapsedMs=%.2f",
            static_cast<unsigned long long>(generation_), totals.InitializedActorCount, totals.ActorCount,
            totals.InitializedComponentCount, totals.ComponentCount,
            static_cast<unsigned>(totals.DirectionalLights.size()),
            static_cast<unsigned>(totals.DirectionalLightTypeResolved),
            static_cast<unsigned long long>(actorRoutingCalls_),
            std::chrono::duration<double, std::milli>(actorRoutingDuration_).count(), elapsed);
        for (const auto& directionalLight : totals.DirectionalLights)
            MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Debug, "%s",
                directionalLight.Detail.c_str());
    }

    /** Logs one copied per-session summary without component-level Niagara records. */
    void PrivateStreamingSession::LogNiagaraPreparationSummary() const
    {
        const auto& summary = niagara_.GetSummary();
        MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Info,
                "MiniMap: private terrain Niagara preparation complete discovered=%u registered=%u active=%u "
                "scriptReady=%u classified[cpu=%u gpu=%u mixed=%u] "
                "eligible[cpu=%u gpu=%u mixed=%u] "
                "plannedSteps[cpu=%u gpu=%u mixed=%u] requestedSteps[cpu=%u gpu=%u mixed=%u] "
                "advanceCalls[cpu=%u gpu=%u mixed=%u] progressionRounds=%u nativePreparationViews=%u "
                "skipped[inactive=%u unregistered=%u "
                "componentNotReady=%u asset=%u missingScriptData=%u stateless=%u unsupported=%u noTimebase=%u] "
                "preparationMs=%.2f advancementMs=%.2f orderingWaitMs=%.2f",
                summary.Discovered, summary.Registered, summary.Active, summary.ScriptReady,
                summary.Cpu, summary.Gpu, summary.Mixed,
                summary.EligibleCpuSystems, summary.EligibleGpuSystems, summary.EligibleMixedSystems,
                summary.PlannedCpuSteps, summary.PlannedGpuSteps, summary.PlannedMixedSteps,
                summary.RequestedCpuSteps, summary.RequestedGpuSteps, summary.RequestedMixedSteps,
                summary.CpuAdvanceCalls, summary.GpuAdvanceCalls, summary.MixedAdvanceCalls,
                summary.ProgressionRounds, summary.ProgressionRounds,
                summary.SkippedInactive, summary.SkippedUnregistered, summary.SkippedComponentNotReady,
                summary.SkippedAsset, summary.SkippedMissingScriptData, summary.SkippedStateless,
                summary.SkippedUnsupported, summary.SkippedNoTimebase,
                summary.PreparationMilliseconds, summary.AdvancementMilliseconds,
                summary.AsynchronousOrderingWaitMilliseconds);
    }

    /** Logs one concise census summary when the session enters Niagara preparation. */
    void PrivateStreamingSession::LogNiagaraPreparationStart() const
    {
        const auto& summary = niagara_.GetSummary();
        MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Info,
                "MiniMap: private terrain Niagara preparation started generation=%llu discovered=%u "
                "registered=%u active=%u classified[cpu=%u gpu=%u mixed=%u]",
                static_cast<unsigned long long>(generation_), summary.Discovered, summary.Registered,
                summary.Active, summary.Cpu, summary.Gpu, summary.Mixed);
    }

    /** Logs one aggregate cancellation record without per-system or per-round detail. */
    void PrivateStreamingSession::LogNiagaraPreparationCancellation(const char* reason) const
    {
        const auto& summary = niagara_.GetSummary();
        MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Warn,
                "MiniMap: private terrain Niagara preparation cancelled generation=%llu reason=%s "
                "requestedSteps[cpu=%u gpu=%u mixed=%u] advanceCalls[cpu=%u gpu=%u mixed=%u] "
                "progressionRounds=%u nativePreparationViews=%u",
                static_cast<unsigned long long>(generation_), reason,
                summary.RequestedCpuSteps, summary.RequestedGpuSteps, summary.RequestedMixedSteps,
                summary.CpuAdvanceCalls, summary.GpuAdvanceCalls, summary.MixedAdvanceCalls,
                summary.ProgressionRounds, summary.ProgressionRounds);
    }

    /** Identifies an actual residency loss that returns a prepared phase to streaming. */
    void PrivateStreamingSession::LogNiagaraPhaseFallback(const char* phase, const char* reason)
    {
        if (std::string_view(phase) == lastNiagaraFallbackPhase_ &&
            std::string_view(reason) == lastNiagaraFallbackReason_)
            return;
        lastNiagaraFallbackPhase_ = phase;
        lastNiagaraFallbackReason_ = reason;
        MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Warn,
                "MiniMap: private terrain phase fallback generation=%llu phase=%s reason=%s",
                static_cast<unsigned long long>(generation_), phase, reason);
    }
#endif

    /** Advances private streaming and actor routing, then submits a fence for a positively ready candidate. */
    void PrivateStreamingSession::AdvanceStreaming()
    {
        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        ++_progressionDiagnostics.StreamingCalls;
        _progressionDiagnostics.LastStreamingCall = start;
        if (_streamingTiming.Advances == 0)
            _streamingTiming.WindowStart = start;
        if (AdvanceStreamingLevels())
        {

            // Service the private world's deferred components before testing render readiness.
            const auto endOfFrameStart = Clock::now();
            _bindings.Worlds.SendEndOfFrame(_bindings.Worlds.Context, world_);
            const auto readinessStart = Clock::now();
            _streamingTiming.EndOfFrame += readinessStart - endOfFrameStart;
            if (status_ != Status::Retiring)
                AdvanceResidencyReadiness();
            _streamingTiming.Readiness += Clock::now() - readinessStart;
        }
        const auto end = Clock::now();
        _streamingTiming.Total += end - start;
        _streamingTiming.Maximum = (std::max)(_streamingTiming.Maximum, end - start);
        ++_streamingTiming.Advances;
        if (end - _streamingTiming.WindowStart >= std::chrono::seconds(5))
            LogStreamingTiming();
    }

    /** Updates policy and levels in order, preserving ownership observations around both calls. */
    bool PrivateStreamingSession::AdvanceStreamingLevels()
    {
        using Clock = std::chrono::steady_clock;
        if (!ObservePrivateStreamingLevels())
        {
            Fail("Foreign private streaming-level ownership observed.");
            return false;
        }
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope partitionTiming(
                MiniMapLib::TerrainProfile::CaptureAdvancement,
                MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::PartitionUpdate);
#endif
            const auto phaseStart = Clock::now();
            ++_progressionDiagnostics.PartitionCalls;
            native_.AdvancePartition(
                subsystem_);
            const auto elapsed = Clock::now() - phaseStart;
            ++_progressionDiagnostics.PartitionReturned;
            _progressionDiagnostics.LastPartitionReturn = Clock::now();
            _streamingTiming.Partition += elapsed;
            _streamingTiming.MaxPartition = (std::max)(_streamingTiming.MaxPartition, elapsed);
            ++_streamingTiming.PartitionCalls;
        }
        if (!ObservePrivateStreamingLevels())
        {
            Fail("Foreign streaming-level ownership after policy update.");
            return false;
        }
        if (status_ == Status::Retiring)
            return false;
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope levelTiming(
                MiniMapLib::TerrainProfile::CaptureAdvancement,
                MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::LevelUpdate);
#endif
            const auto phaseStart = Clock::now();
            ++_progressionDiagnostics.LevelCalls;
            native_.AdvanceLevels(
                world_);
            const auto elapsed = Clock::now() - phaseStart;
            ++_progressionDiagnostics.LevelReturned;
            _progressionDiagnostics.LastLevelReturn = Clock::now();
            _streamingTiming.Levels += elapsed;
            _streamingTiming.MaxLevels = (std::max)(_streamingTiming.MaxLevels, elapsed);
            ++_streamingTiming.LevelsCalls;
        }
        if (!ObservePrivateStreamingLevels())
        {
            Fail("Foreign cell-level ownership after level update.");
            return false;
        }
        return status_ != Status::Retiring;
    }

    /** Emits one summary per timing window with counts sampled from the registered level list. */
    void PrivateStreamingSession::LogStreamingTiming()
    {
        using Clock = std::chrono::steady_clock;
        if (_streamingTiming.Advances == 0)
            return;
        /** Borrows level observations for the synchronous inventory sample. */
        struct LevelCounts
        {
            const Native::LevelStreamingAccess& Access;
            std::size_t Loaded = 0;
            std::size_t Visible = 0;
        } counts{_bindings.LevelStreaming};
        const auto observe = [](void* context, Native::ObjectHandleBase stream)
        {
            auto& levels = *static_cast<LevelCounts*>(context);
            if (stream && levels.Access.IsLoaded(levels.Access.Context, stream))
            {
                ++levels.Loaded;
                if (levels.Access.IsVisible(levels.Access.Context, stream))
                    ++levels.Visible;
            }
            return true;
        };
        const auto& streaming = _bindings.WorldStreaming;
        const bool counted = streaming.Enumerate(streaming.Context, world_, false, observe, &counts);
        const auto milliseconds = [](auto duration)
        {
            return std::chrono::duration<double, std::milli>(duration).count();
        };
        const int registeredLevels = _bindings.Worlds.GetStreamingLevelCount(_bindings.Worlds.Context, world_);
        const int consideredLevels = _bindings.Worlds.GetConsiderationLevelCount(
            _bindings.Worlds.Context, world_);
        _progressionDiagnostics.RegisteredLevels = registeredLevels;
        _progressionDiagnostics.ConsideredLevels = consideredLevels;
        _progressionDiagnostics.LoadedLevels = counts.Loaded;
        _progressionDiagnostics.VisibleLevels = counts.Visible;
        _progressionDiagnostics.LevelCountsAvailable = counted;
        _progressionDiagnostics.LastLevelCountsObservation = Clock::now();
        Logf(Level::Debug,
            "Private Terrain streaming timing, generation = %llu, world = %p, phase = streaming, advances = %u, totalMs = %.2f, maxAdvanceMs = %.2f, partitionCalls = %u, partitionMs = %.2f, maxPartitionMs = %.2f, levelCalls = %u, levelUpdateMs = %.2f, maxLevelUpdateMs = %.2f, endOfFrameMs = %.2f, readinessMs = %.2f, registeredLevels = %d, consideredLevels = %d, countsAvailable = %s, loadedLevels = %zu, visibleLevels = %zu",
            static_cast<unsigned long long>(generation_), world_.GetOpaque(), _streamingTiming.Advances,
            milliseconds(_streamingTiming.Total), milliseconds(_streamingTiming.Maximum),
            _streamingTiming.PartitionCalls, milliseconds(_streamingTiming.Partition),
            milliseconds(_streamingTiming.MaxPartition), _streamingTiming.LevelsCalls,
            milliseconds(_streamingTiming.Levels), milliseconds(_streamingTiming.MaxLevels),
            milliseconds(_streamingTiming.EndOfFrame), milliseconds(_streamingTiming.Readiness),
            registeredLevels, consideredLevels,
            counted ? "true" : "false", counts.Loaded, counts.Visible);
        _streamingTiming = {};
    }

    /** Routes the settled private scene, advances native Niagara, then fences deferred render work. */
    void PrivateStreamingSession::AdvanceResidencyReadiness()
    {
        ResidencyDiagnostics receipt;
        if (!HasRequiredCellResidency(&receipt))
        {
            ReportStreamingBlocker(receipt.FirstIncompleteCellReason
                ? receipt.FirstIncompleteCellReason : receipt.BlockingPredicate,
                receipt.FirstIncompleteCell, receipt.FirstObservedPrivatePackage, receipt.FirstSourceMatched);
            if (_niagaraCpuPreparationCompleted)
            {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
                LogNiagaraPhaseFallback("streaming", "required_cell_residency_lost");
#endif
                niagara_.Clear();
                _niagaraCpuPreparationCompleted = false;
            }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            ReportProgress("waiting_for_remaining_residency");
#endif
            return;
        }
        if (HasPendingDeferredWorldWork())
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            ReportProgress("waiting_for_deferred_world_work");
#endif
            return;
        }
        if (status_ == Status::Retiring || !AdvanceResidentLevelActorInitialization())
            return;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (!actorInitializationReported_)
        {
            LogActorInitializationDiagnostics();
            actorInitializationReported_ = true;
        }
#endif
        _bindings.Worlds.SendEndOfFrame(_bindings.Worlds.Context,
            world_);
        if (status_ == Status::Retiring)
            return;
        if (_niagaraCpuPreparationCompleted)
        {
            SubmitDeferredWorldWork();
            return;
        }
        auto residentLevels = GetResidentLevels();
        auto candidates = native_.FindResidentNiagaraComponents(
            world_, residentLevels,
            source_ ? _bindings.Worlds.GetComponentOwner(
                _bindings.Worlds.Context, source_) : Native::ObjectHandleBase{});
        niagara_.Begin(std::move(candidates));
        _niagaraCpuPreparationCompleted = false;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        LogNiagaraPreparationStart();
#endif
        if (status_ != Status::Retiring)
            status_ = Status::PreparingNiagara;
    }

    /** Advances CPU-only systems once each before native GPU progression is admitted. */
    void PrivateStreamingSession::AdvanceNiagaraPreparation()
    {
        if (status_ != Status::PreparingNiagara || retirementRequested_ || !world_)
        {
            niagara_.Clear();
            _niagaraCpuPreparationCompleted = false;
            if (status_ != Status::Retiring)
                status_ = Status::Streaming;
            return;
        }
        const auto component = niagara_.GetNextCpuComponent();
        if (component)
        {
            if (retirementRequested_ || status_ == Status::Retiring)
                return;
            if (!native_.IsComponentReady(component))
                niagara_.SkipNextCpuSystem(false);
            else if (!niagara_.AdvanceNextCpuSystem())
                niagara_.SkipNextCpuSystem(true);
            if (retirementRequested_ || status_ == Status::Retiring)
                return;
        }
        if (!niagara_.IsCpuComplete())
            return;
        _niagaraCpuPreparationCompleted = true;
        if (!niagara_.HasPendingGpuSteps())
        {
            niagara_.CompletePreparation();
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            LogNiagaraPreparationSummary();
#endif
        }
        SubmitDeferredWorldWork();
    }

    /** Polls the capture's ordering fence and completes preparation after all planned rounds. */
    void PrivateStreamingSession::AdvanceGpuNiagaraPreparation()
    {
        if (retirementRequested_ || !world_ || !capture_ || status_ != Status::PreparingNiagaraRendering)
            return;
        double orderingWaitMilliseconds = 0.0;
        if (!capture_->PollNiagaraPreparationFence(orderingWaitMilliseconds))
            return;
        niagara_.RecordOrderingWait(orderingWaitMilliseconds);
        if (niagara_.HasPendingGpuSteps())
        {
            AdvanceGpuNiagaraRound();
            return;
        }
        niagara_.CompletePreparation();
        SubmitDeferredWorldWork();
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (status_ != Status::Retiring)
            LogNiagaraPreparationSummary();
#endif
    }

    /** Advances every eligible GPU-containing system once and submits one common render view. */
    void PrivateStreamingSession::AdvanceGpuNiagaraRound()
    {
        niagara_.BeginGpuRound();
        bool advancedAnySystem = false;
        Native::ObjectHandleBase component;
        while (!retirementRequested_ && (component = niagara_.GetNextGpuComponent()))
        {
            if (!native_.IsComponentReady(component))
                niagara_.SkipNextGpuSystem(false);
            else if (!niagara_.AdvanceNextGpuSystem())
                niagara_.SkipNextGpuSystem(true);
            else
                advancedAnySystem = true;
            if (retirementRequested_ || status_ == Status::Retiring)
                return;
        }
        if (!advancedAnySystem)
            return;
        _bindings.Worlds.SendEndOfFrame(_bindings.Worlds.Context,
            world_);
        if (retirementRequested_ || status_ == Status::Retiring)
            return;
        if (!capture_->SubmitNiagaraPreparationView())
        {
            Fail("Native Niagara preparation renderer view submission failed.");
            return;
        }
        niagara_.RecordGpuProgressionRound();
    }

    /** Submits the native deferred-work boundary and fences the resulting render commands. */
    void PrivateStreamingSession::SubmitDeferredWorldWork()
    {
        BeginDeferredWorkCycle();
        _bindings.Worlds.SendEndOfFrame(_bindings.Worlds.Context,
            world_);
        RecordDeferredWorkObservation(DeferredWorkObservationPoint::AfterSend,
            ReadDeferredEndOfFrameState());
        if (status_ == Status::Retiring)
        {
            RecordDeferredWorkCyclePattern();
            return;
        }
        native_.BeginFence();
        if (status_ != Status::Retiring)
            status_ = Status::SubmittingDeferredWork;
        RecordDeferredFenceSubmission();
    }

    /** Maps the retained private streaming phase to a stable operational label. */
    const char* PrivateStreamingSession::StatusName(Status status) noexcept
    {
        switch (status)
        {
        case Status::Inactive: return "inactive";
        case Status::LoadingRoot: return "loading_root";
        case Status::Streaming: return "streaming";
        case Status::PreparingNiagara: return "preparing_niagara";
        case Status::SubmittingDeferredWork: return "deferred_work";
        case Status::PreparationReady: return "preparation_ready";
        case Status::PreparingNiagaraRendering: return "preparing_niagara_rendering";
        case Status::Ready: return "ready";
        case Status::Retiring: return "retiring";
        case Status::Retired: return "retired";
        }
        return "unknown";
    }

    /** Reports bounded session and existing native progression evidence without performing native queries. */
    void PrivateStreamingSession::ReportProgressionDiagnostics(const char* reason, bool force)
    {
        using Clock = std::chrono::steady_clock;
        auto& diagnostics = _progressionDiagnostics;
        const auto now = Clock::now();
        if (diagnostics.WindowStart == Clock::time_point{})
            diagnostics.WindowStart = now;
        const bool stateChanged = !diagnostics.HasReportedState ||
            diagnostics.LastReportedStatus != status_ || diagnostics.LastReportedGate != diagnostics.LastGate ||
            diagnostics.LastReportedDeferredBranch != diagnostics.LastDeferredBranch ||
            diagnostics.LastReportedDeferredWorkPattern != diagnostics.LastDeferredWorkPattern;
        const bool transitionRateLimited = stateChanged && !force && diagnostics.LastReport != Clock::time_point{} &&
            now - diagnostics.LastReport < std::chrono::seconds(1);
        if (!force && (transitionRateLimited ||
            (!stateChanged && now - diagnostics.WindowStart < std::chrono::seconds(5))))
            return;
        LogProgressionSummary(force ? reason : stateChanged ? "state transition" : reason, now);
        diagnostics.WindowStart = now;
        diagnostics.LastReport = now;
        diagnostics.ReportedSessionCalls = diagnostics.SessionCalls;
        diagnostics.ReportedReentrantRejects = diagnostics.ReentrantRejects;
        diagnostics.ReportedInactiveRejects = diagnostics.InactiveRejects;
        diagnostics.ReportedCanAdvanceRejects = diagnostics.CanAdvanceRejects;
        diagnostics.ReportedAdmittedCalls = diagnostics.AdmittedCalls;
        diagnostics.ReportedStreamingCalls = diagnostics.StreamingCalls;
        diagnostics.ReportedPartitionCalls = diagnostics.PartitionCalls;
        diagnostics.ReportedPartitionReturned = diagnostics.PartitionReturned;
        diagnostics.ReportedLevelCalls = diagnostics.LevelCalls;
        diagnostics.ReportedLevelReturned = diagnostics.LevelReturned;
        diagnostics.ReportedDeferredFenceSubmissions = diagnostics.DeferredFenceSubmissions;
        diagnostics.ReportedDeferredFencePolls = diagnostics.DeferredFencePolls;
        diagnostics.ReportedDeferredFenceCompletions = diagnostics.DeferredFenceCompletions;
        diagnostics.ReportedRetirementFencePolls = diagnostics.RetirementFencePolls;
        diagnostics.ReportedRetirementFenceCompletions = diagnostics.RetirementFenceCompletions;
        diagnostics.LastReportedStatus = status_;
        diagnostics.LastReportedGate = diagnostics.LastGate;
        diagnostics.LastReportedDeferredBranch = diagnostics.LastDeferredBranch;
        diagnostics.LastReportedDeferredWorkPattern = diagnostics.LastDeferredWorkPattern;
        diagnostics.ReportedDeferredWorkPatternOccurrences = diagnostics.DeferredWorkPatternOccurrences;
        diagnostics.HasReportedState = true;
    }

    /** Formats the latest copied progression observations as one bounded operational receipt. */
    void PrivateStreamingSession::LogProgressionSummary(const char* reason,
        std::chrono::steady_clock::time_point now) const
    {
        using Clock = std::chrono::steady_clock;
        const auto& diagnostics = _progressionDiagnostics;
        const auto milliseconds = [](Clock::duration duration)
        {
            return std::chrono::duration<double, std::milli>(duration).count();
        };
        const auto elapsedSince = [&now, &milliseconds](Clock::time_point timestamp)
        {
            return timestamp == Clock::time_point{} ? -1.0 : milliseconds(now - timestamp);
        };
        const char* sourceState = !diagnostics.SourceObserved ? "not observed" :
            diagnostics.SourceComplete ? "complete" : "incomplete";
        const char* countsState = diagnostics.LevelCountsAvailable ? "available" : "not observed";
        const char* requestState = diagnostics.PendingPackageRequestsObserved ? "observed" : "not observed";
        const char* fencePollState = !diagnostics.LastFencePollObserved ? "not evaluated" :
            diagnostics.LastFencePollComplete ? "complete" : "pending";
        const char* currentFencePollState = !diagnostics.CurrentFencePollObserved ? "not evaluated" :
            diagnostics.LastFencePollComplete ? "complete" : "pending";
        const char* deferredResidencyState = !diagnostics.DeferredResidencyObserved ? "not evaluated" :
            diagnostics.DeferredResidencyReady ? "ready" : "not ready";
        const char* deferredVisibilityState = !diagnostics.DeferredVisibilityObserved ? "not evaluated" :
            diagnostics.DeferredVisibilityPending ? "pending" : "clear";
        const char* deferredEndOfFrameState = !diagnostics.DeferredEndOfFrameObserved ? "not evaluated" :
            diagnostics.DeferredEndOfFramePending ? "pending" : "clear";
        const char* retirementFenceState = !diagnostics.RetirementFenceOwnershipObserved ? "not evaluated" :
            diagnostics.RetirementFenceActive ? "active" : "inactive";
        const char* retirementBlockerState = !diagnostics.RetirementFenceBlockerObserved ? "not evaluated" :
            diagnostics.RetirementFenceBlocker ? "yes" : "no";
        const char* deferredWorkCycleState = diagnostics.DeferredWorkCycle == 0 ? "not started" :
            diagnostics.DeferredWorkCycleActive ? "active" : "complete";
        const auto deferredWorkPatternCycles = diagnostics.DeferredWorkPatternOccurrences -
            diagnostics.ReportedDeferredWorkPatternOccurrences;
        Logf(Level::Debug,
            "Private Terrain progression, generation = %llu, world = %p, reason = %s, windowMs = %.0f, status = %s, phase = %s, gate = %s, sessionCalls = %llu, reentrantRejects = %llu, inactiveRejects = %llu, canAdvanceRejects = %llu, admittedCalls = %llu, streamingCalls = %llu, partitionCalls = %llu, partitionReturned = %llu, levelCalls = %llu, levelReturned = %llu, deferredFenceSubmissions = %llu, deferredFencePolls = %llu, deferredFenceCompletions = %llu, retirementFencePolls = %llu, retirementFenceCompletions = %llu, lastFencePoll = %s, currentFencePoll = %s, fenceAgeMs = %.0f, deferredResidency = %s, visibility = %s, endOfFrame = %s, deferredBranch = %s, deferredWorkCycle = %llu, deferredWorkCycleState = %s, endFrameBeforeSend = %s, endFrameAfterSend = %s, endFrameAfterFence = %s, endFrameAfterResidency = %s, endFrameFinalReadiness = %s, endFramePattern = %s, endFramePatternCycles = %llu, retirementFence = %s, retirementFenceBlocker = %s, lastCanAdvanceReason = %s, sourceState = %s, sourceAvailable = %s, sourceAgeMs = %.0f, requestState = %s, pendingPackageRequests = %zu, registeredLevels = %d, consideredLevels = %d, loadedLevels = %zu, visibleLevels = %zu, countsState = %s, countsAgeMs = %.0f, lastSessionCallAgoMs = %.0f, lastAdmittedCallAgoMs = %.0f, lastStreamingCallAgoMs = %.0f, lastPartitionReturnAgoMs = %.0f, lastLevelReturnAgoMs = %.0f, blocker = %s",
            static_cast<unsigned long long>(generation_), world_.GetOpaque(),
            reason,
            milliseconds(now - diagnostics.WindowStart), StatusName(status_), capture_ ? "capture" : StatusName(status_),
            diagnostics.LastGate,
            static_cast<unsigned long long>(diagnostics.SessionCalls - diagnostics.ReportedSessionCalls),
            static_cast<unsigned long long>(diagnostics.ReentrantRejects - diagnostics.ReportedReentrantRejects),
            static_cast<unsigned long long>(diagnostics.InactiveRejects - diagnostics.ReportedInactiveRejects),
            static_cast<unsigned long long>(diagnostics.CanAdvanceRejects - diagnostics.ReportedCanAdvanceRejects),
            static_cast<unsigned long long>(diagnostics.AdmittedCalls - diagnostics.ReportedAdmittedCalls),
            static_cast<unsigned long long>(diagnostics.StreamingCalls - diagnostics.ReportedStreamingCalls),
            static_cast<unsigned long long>(diagnostics.PartitionCalls - diagnostics.ReportedPartitionCalls),
            static_cast<unsigned long long>(diagnostics.PartitionReturned - diagnostics.ReportedPartitionReturned),
            static_cast<unsigned long long>(diagnostics.LevelCalls - diagnostics.ReportedLevelCalls),
            static_cast<unsigned long long>(diagnostics.LevelReturned - diagnostics.ReportedLevelReturned),
            static_cast<unsigned long long>(diagnostics.DeferredFenceSubmissions -
                diagnostics.ReportedDeferredFenceSubmissions),
            static_cast<unsigned long long>(diagnostics.DeferredFencePolls - diagnostics.ReportedDeferredFencePolls),
            static_cast<unsigned long long>(diagnostics.DeferredFenceCompletions -
                diagnostics.ReportedDeferredFenceCompletions),
            static_cast<unsigned long long>(diagnostics.RetirementFencePolls -
                diagnostics.ReportedRetirementFencePolls),
            static_cast<unsigned long long>(diagnostics.RetirementFenceCompletions -
                diagnostics.ReportedRetirementFenceCompletions),
            fencePollState, currentFencePollState, elapsedSince(diagnostics.ActiveFenceSubmittedAt), deferredResidencyState,
            deferredVisibilityState, deferredEndOfFrameState, diagnostics.LastDeferredBranch,
            static_cast<unsigned long long>(diagnostics.DeferredWorkCycle), deferredWorkCycleState,
            DeferredWorkObservationStateName(diagnostics.EndFrameBeforeSend),
            DeferredWorkObservationStateName(diagnostics.EndFrameAfterSend),
            DeferredWorkObservationStateName(diagnostics.EndFrameAfterFence),
            DeferredWorkObservationStateName(diagnostics.EndFrameAfterResidency),
            DeferredWorkObservationStateName(diagnostics.EndFrameFinalReadiness),
            diagnostics.LastDeferredWorkPattern.c_str(),
            static_cast<unsigned long long>(deferredWorkPatternCycles),
            retirementFenceState, retirementBlockerState,
            diagnostics.LastCanAdvanceReason.c_str(), sourceState,
            diagnostics.SourceAvailable ? "true" : "false", elapsedSince(diagnostics.LastSourceObservation),
            requestState, diagnostics.PendingPackageRequests,
            diagnostics.RegisteredLevels, diagnostics.ConsideredLevels,
            diagnostics.LoadedLevels, diagnostics.VisibleLevels, countsState,
            elapsedSince(diagnostics.LastLevelCountsObservation), elapsedSince(diagnostics.LastSessionCall),
            elapsedSince(diagnostics.LastAdmittedCall), elapsedSince(diagnostics.LastStreamingCall),
            elapsedSince(diagnostics.LastPartitionReturn),
            elapsedSince(diagnostics.LastLevelReturn), diagnostics.LastBlocker.c_str());
    }

    /** Starts one deferred fence cycle and observes end-of-frame state before its dispatch. */
    void PrivateStreamingSession::BeginDeferredWorkCycle()
    {
        auto& diagnostics = _progressionDiagnostics;
        ++diagnostics.DeferredWorkCycle;
        diagnostics.DeferredWorkCycleActive = true;
        diagnostics.EndFrameBeforeSend = DeferredWorkObservationState::NotEvaluated;
        diagnostics.EndFrameAfterSend = DeferredWorkObservationState::NotEvaluated;
        diagnostics.EndFrameAfterFence = DeferredWorkObservationState::NotEvaluated;
        diagnostics.EndFrameAfterResidency = DeferredWorkObservationState::NotEvaluated;
        diagnostics.EndFrameFinalReadiness = DeferredWorkObservationState::NotEvaluated;
        RecordDeferredWorkObservation(DeferredWorkObservationPoint::BeforeSend,
            ReadDeferredEndOfFrameState());
    }

    /** Reads the existing side-effect-free end-of-frame predicate without changing native state. */
    PrivateStreamingSession::DeferredWorkObservationState
        PrivateStreamingSession::ReadDeferredEndOfFrameState() const
    {
        if (!world_ || !_bindings.Worlds.HasEndOfFrameUpdates)
            return DeferredWorkObservationState::Unavailable;
        return _bindings.Worlds.HasEndOfFrameUpdates(_bindings.Worlds.Context, world_)
            ? DeferredWorkObservationState::Pending : DeferredWorkObservationState::Clear;
    }

    /** Records one end-of-frame predicate result at its matching cycle boundary. */
    void PrivateStreamingSession::RecordDeferredWorkObservation(DeferredWorkObservationPoint point,
        DeferredWorkObservationState state)
    {
        auto& diagnostics = _progressionDiagnostics;
        switch (point)
        {
        case DeferredWorkObservationPoint::BeforeSend:
            diagnostics.EndFrameBeforeSend = state;
            break;
        case DeferredWorkObservationPoint::AfterSend:
            diagnostics.EndFrameAfterSend = state;
            break;
        case DeferredWorkObservationPoint::AfterFence:
            diagnostics.EndFrameAfterFence = state;
            break;
        case DeferredWorkObservationPoint::AfterResidency:
            diagnostics.EndFrameAfterResidency = state;
            break;
        case DeferredWorkObservationPoint::FinalReadiness:
            diagnostics.EndFrameFinalReadiness = state;
            break;
        }
    }

    /** Formats and reports only a first or changed five-boundary observation pattern. */
    void PrivateStreamingSession::RecordDeferredWorkCyclePattern()
    {
        auto& diagnostics = _progressionDiagnostics;
        if (!diagnostics.DeferredWorkCycleActive)
            return;
        const auto stateName = [](DeferredWorkObservationState state)
        {
            return DeferredWorkObservationStateName(state);
        };
        std::string pattern = stateName(diagnostics.EndFrameBeforeSend);
        pattern.append(">");
        pattern.append(stateName(diagnostics.EndFrameAfterSend));
        pattern.append(">");
        pattern.append(stateName(diagnostics.EndFrameAfterFence));
        pattern.append(">");
        pattern.append(stateName(diagnostics.EndFrameAfterResidency));
        pattern.append(">");
        pattern.append(stateName(diagnostics.EndFrameFinalReadiness));
        diagnostics.DeferredWorkCycleActive = false;
        if (diagnostics.LastDeferredWorkPattern == pattern)
        {
            ++diagnostics.DeferredWorkPatternOccurrences;
            return;
        }
        diagnostics.LastDeferredWorkPattern = std::move(pattern);
        diagnostics.DeferredWorkPatternOccurrences = 1;
        diagnostics.ReportedDeferredWorkPatternOccurrences = 0;
    }

    /** Maps one end-of-frame predicate observation to its stable diagnostic label. */
    const char* PrivateStreamingSession::DeferredWorkObservationStateName(
        DeferredWorkObservationState state) noexcept
    {
        switch (state)
        {
        case DeferredWorkObservationState::NotEvaluated: return "not evaluated";
        case DeferredWorkObservationState::Clear: return "clear";
        case DeferredWorkObservationState::Pending: return "pending";
        case DeferredWorkObservationState::Unavailable: return "unavailable";
        }
        return "unavailable";
    }

    /** Records a completed private-world fence submission and its diagnostic age origin. */
    void PrivateStreamingSession::RecordDeferredFenceSubmission()
    {
        auto& diagnostics = _progressionDiagnostics;
        ++diagnostics.DeferredFenceSubmissions;
        diagnostics.ActiveFenceSubmittedAt = std::chrono::steady_clock::now();
        diagnostics.CurrentFencePollObserved = false;
        diagnostics.DeferredResidencyObserved = false;
        diagnostics.DeferredVisibilityObserved = false;
        diagnostics.DeferredEndOfFrameObserved = false;
        diagnostics.RetirementFenceOwnershipObserved = true;
        diagnostics.RetirementFenceActive = native_.HasFence();
        diagnostics.RetirementFenceBlockerObserved = false;
        diagnostics.RetirementFencePollObserved = false;
        if (diagnostics.DeferredFenceSubmissions == 1)
            RecordDeferredBranch("fence submitted");
    }

    /** Publishes only changed deferred branch observations through existing bounded receipts. */
    void PrivateStreamingSession::RecordDeferredBranch(const char* branch)
    {
        auto& diagnostics = _progressionDiagnostics;
        if (std::strcmp(diagnostics.LastDeferredBranch, branch) == 0)
            return;
        diagnostics.LastDeferredBranch = branch;
        ReportProgressionDiagnostics("deferred branch", true);
    }

    /** Records an existing retirement fence poll and whether it currently blocks cleanup. */
    void PrivateStreamingSession::RecordRetirementFencePoll(bool fenceComplete)
    {
        auto& diagnostics = _progressionDiagnostics;
        const bool changed = !diagnostics.RetirementFencePollObserved ||
            diagnostics.RetirementFencePollComplete != fenceComplete;
        ++diagnostics.RetirementFencePolls;
        diagnostics.LastFencePollObserved = true;
        diagnostics.LastFencePollComplete = fenceComplete;
        diagnostics.CurrentFencePollObserved = true;
        diagnostics.RetirementFencePollObserved = true;
        diagnostics.RetirementFencePollComplete = fenceComplete;
        diagnostics.RetirementFenceOwnershipObserved = true;
        diagnostics.RetirementFenceActive = native_.HasFence();
        diagnostics.RetirementFenceBlockerObserved = true;
        diagnostics.RetirementFenceBlocker = !fenceComplete;
        if (fenceComplete)
            ++diagnostics.RetirementFenceCompletions;
        if (changed)
            ReportProgressionDiagnostics("retirement fence state", true);
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Returns the current phase without advancing or inspecting native state. */
    const char* PrivateStreamingSession::GetDiagnosticPhaseName() const noexcept
    {
        return StatusName(status_);
    }

    /** Returns the current capture page key without advancing or inspecting native state. */
    std::string_view PrivateStreamingSession::GetDiagnosticCaptureLevel() const noexcept
    {
        return capture_ ? std::string_view(capture_->definition_.Page.CollectionKey) : std::string_view{};
    }

#endif

    /** Records reentrancy, lifecycle, and native runtime admission before advancing one session phase. */
    bool PrivateStreamingSession::AdmitSessionAdvance(std::chrono::steady_clock::time_point callTime)
    {
        auto& progression = _progressionDiagnostics;
        if (advancing_)
        {
            ++progression.ReentrantRejects;
            progression.LastGate = "reentrant rejection";
            ReportProgressionDiagnostics("session rejected", false);
            return false;
        }
        if (status_ == Status::Inactive || status_ == Status::Retired)
        {
            ++progression.InactiveRejects;
            progression.LastGate = status_ == Status::Inactive ? "inactive session" : "retired session";
            if (admissionNeedsRetirement_)
                TryShutdown();
            ReportProgressionDiagnostics("session rejected", false);
            return false;
        }
        const char* rejectionReason = nullptr;
        if (!CanAdvance(_bindings.Runtime, &rejectionReason))
        {
            ++progression.CanAdvanceRejects;
            progression.LastCanAdvanceReason = rejectionReason ? rejectionReason : "unknown rejection";
            progression.LastGate = "CanAdvance rejected";
            ReportProgressionDiagnostics("session rejected", false);
            return false;
        }
        ++progression.AdmittedCalls;
        progression.LastAdmittedCall = callTime;
        progression.LastCanAdvanceReason = "none";
        progression.LastGate = "admitted";
        return true;
    }

    /** Serializes engine progression and leaves all ownership intact if an exception interrupts it. */
    void PrivateStreamingSession::Advance()
    {
        using Clock = std::chrono::steady_clock;
        auto& progression = _progressionDiagnostics;
        const auto callTime = Clock::now();
        if (progression.WindowStart == Clock::time_point{})
            progression.WindowStart = callTime;
        progression.LastSessionCall = callTime;
        ++progression.SessionCalls;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope timing(
            MiniMapLib::TerrainProfile::CaptureAdvancement,
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::SessionAdvance,
            capture_ ? std::string_view(capture_->definition_.Page.CollectionKey) : std::string_view{},
            GetDiagnosticPhaseName(), "");
#endif
        if (!AdmitSessionAdvance(callTime))
            return;
        advancing_ = true;
        try
        {
            AdvanceCurrentPhase();
        }
        catch (...)
        {
            advancing_ = false;
            Fail("Native private streaming advancement threw; ownership remains retained.");
            ReportProgressionDiagnostics("advancement threw", false);
            throw;
        }
        advancing_ = false;
        if (status_ == Status::Retiring)
        {
            niagara_.Clear();
            _niagaraCpuPreparationCompleted = false;
            if (rootLoad_)
                rootLoad_->Cancel();
        }
        ReportProgressionDiagnostics("periodic summary", false);
    }

    /** Preserves the one-phase-per-advance state machine without changing its admission or wait behavior. */
    void PrivateStreamingSession::AdvanceCurrentPhase()
    {
        if (capture_)
            AdvanceCapture();
        else if (status_ == Status::Retiring)
            AdvanceRetirement();
        else if (status_ == Status::LoadingRoot)
            AdvanceRoot();
        else if (status_ == Status::Streaming)
            AdvanceStreaming();
        else if (status_ == Status::PreparingNiagara)
            AdvanceNiagaraPreparation();
        else if (status_ == Status::SubmittingDeferredWork)
            AdvanceDeferredWorldWork();
        else if ((status_ == Status::Ready || status_ == Status::PreparationReady) &&
            status_ != Status::Retiring)
            AdvanceReadyPhase();
    }

    /** Polls the submitted render fence before making the private scene capture-ready. */
    void PrivateStreamingSession::AdvanceDeferredWorldWork()
    {
        bool fenceReady = false;
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope fenceTiming(
                MiniMapLib::TerrainProfile::CaptureAdvancement,
                MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::FencePoll);
#endif
            fenceReady = native_.PollFence();
        }
        auto& diagnostics = _progressionDiagnostics;
        ++diagnostics.DeferredFencePolls;
        diagnostics.LastFencePollObserved = true;
        diagnostics.LastFencePollComplete = fenceReady;
        diagnostics.CurrentFencePollObserved = true;
        diagnostics.RetirementFenceOwnershipObserved = true;
        diagnostics.RetirementFenceActive = native_.HasFence();
        if (fenceReady)
            ++diagnostics.DeferredFenceCompletions;
        if (!fenceReady && std::strcmp(diagnostics.LastDeferredBranch, "end of frame work pending") != 0 &&
            std::strcmp(diagnostics.LastDeferredBranch, "deferred work pending") != 0)
            RecordDeferredBranch("fence pending");
        if (!fenceReady)
            return;
        RecordDeferredWorkObservation(DeferredWorkObservationPoint::AfterFence,
            ReadDeferredEndOfFrameState());
        if (status_ == Status::Retiring)
        {
            RecordDeferredWorkCyclePattern();
            return;
        }
        const bool residencyReady = HasRequiredCellResidency();
        diagnostics.DeferredResidencyObserved = true;
        diagnostics.DeferredResidencyReady = residencyReady;
        RecordDeferredWorkObservation(DeferredWorkObservationPoint::AfterResidency,
            ReadDeferredEndOfFrameState());
        if (!residencyReady)
        {
            RecordDeferredWorkCyclePattern();
            RecordDeferredBranch("required residency incomplete");
            if (capture_)
            {
                Fail("Private required-cell residency was lost after Niagara preparation.");
                return;
            }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            LogNiagaraPhaseFallback("deferred_work", "required_cell_residency_lost");
#endif
            niagara_.Clear();
            _niagaraCpuPreparationCompleted = false;
            status_ = Status::Streaming;
            return;
        }
        if (HasPendingDeferredWorldWork())
        {
            RecordDeferredWorkCyclePattern();
            const bool visibilityPending = HasPendingWorldPartitionVisibility();
            diagnostics.DeferredVisibilityObserved = true;
            diagnostics.DeferredVisibilityPending = visibilityPending;
            if (visibilityPending)
            {
                RecordDeferredBranch("visibility pending");
                if (capture_)
                {
                    Fail("World Partition visibility remained pending while capture resources were owned.");
                    return;
                }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
                LogNiagaraPhaseFallback("deferred_work", "visibility_pending_requires_streaming_advance");
#endif
                status_ = Status::Streaming;
            }
            else
            {
                RecordDeferredBranch(diagnostics.DeferredEndOfFrameObserved &&
                    diagnostics.DeferredEndOfFramePending
                    ? "end of frame work pending" : "deferred work pending");
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
                ReportProgress("waiting_for_deferred_world_work");
#endif
                SubmitDeferredWorldWork();
            }
            return;
        }
        RecordDeferredWorkCyclePattern();
        RecordDeferredBranch("deferred work clear");
        if (_atmosphericSunlightIntensityMultiplier != 1.0f && !_atmosphericSunlightConfigured)
        {
            if (!ConfigureAtmosphericSunlight())
            {
                Fail("Private atmospheric sunlight configuration was not accepted.");
                return;
            }
            BeginDeferredWorkCycle();
            _bindings.Worlds.SendEndOfFrame(_bindings.Worlds.Context,
            world_);
            RecordDeferredWorkObservation(DeferredWorkObservationPoint::AfterSend,
                ReadDeferredEndOfFrameState());
            if (status_ == Status::Retiring)
            {
                RecordDeferredWorkCyclePattern();
                return;
            }
            native_.BeginFence();
            status_ = Status::SubmittingDeferredWork;
            RecordDeferredFenceSubmission();
            return;
        }
        if (!IsAtmosphericSunlightCurrent())
        {
            Fail("Private atmospheric sunlight changed before capture readiness.");
            return;
        }
        status_ = niagara_.HasPendingGpuSteps() ? Status::PreparationReady : Status::Ready;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        ReportProgress(status_ == Status::PreparationReady
            ? "niagara_renderer_preparation_ready" : "capture_ready_residency");
#endif
        MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Info,
                "MiniMap: private terrain residency ready generation=%llu",
                static_cast<unsigned long long>(generation_));
    }

    /** Revalidates a ready scene and advances streaming when native visibility is unsettled. */
    void PrivateStreamingSession::AdvanceReadyPhase()
    {
        if (!HasRequiredCellResidency())
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            LogNiagaraPhaseFallback("ready", "required_cell_residency_lost");
#endif
            niagara_.Clear();
            _niagaraCpuPreparationCompleted = false;
            status_ = Status::Streaming;
            return;
        }
        if (HasPendingWorldPartitionVisibility())
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            LogNiagaraPhaseFallback("ready", "visibility_pending_requires_streaming_advance");
#endif
            status_ = Status::Streaming;
            return;
        }
        if (HasPendingDeferredWorldWork())
            SubmitDeferredWorldWork();
    }

    /** Separates logical cancellation from native unregistration, package completion and final cleanup. */
    void PrivateStreamingSession::RequestRetirement()
    {
        if (retirementRequested_ || status_ == Status::Inactive || status_ == Status::Retired)
            return;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (status_ == Status::PreparingNiagara || status_ == Status::PreparationReady ||
            status_ == Status::PreparingNiagaraRendering)
            LogNiagaraPreparationCancellation(reason_.empty()
                ? "private_session_retirement_requested" : reason_.c_str());
#endif
        retirementRequested_ = true;
        _progressionDiagnostics.RetirementFenceOwnershipObserved = true;
        _progressionDiagnostics.RetirementFenceActive = native_.HasFence();
        _progressionDiagnostics.RetirementFenceBlockerObserved = false;
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Debug,
            "Private terrain world retirement requested, generation = %llu, world = %p, initialized = %s",
            static_cast<unsigned long long>(generation_), world_.GetOpaque(), initialized_ ? "true" : "false");
        if (!advancing_)
        {
            niagara_.Clear();
            _niagaraCpuPreparationCompleted = false;
        }
        if (captureResultStatus_ == CaptureResultStatus::ImageAvailable)
            captureResultStatus_ = CaptureResultStatus::Completed;
        completedImage_.reset();
        processingPixels_.reset();
        processingPixelCount_ = 0;
        processingDepthPixels_.reset();
        processingDepthPixelCount_ = 0;
        if (captureResultStatus_ == CaptureResultStatus::Processing)
            captureResultStatus_ = CaptureResultStatus::Completed;
        RetireCapture();
        status_ = Status::Retiring;
        _progressionDiagnostics.LastGate = "retirement requested";
        ReportProgressionDiagnostics("retirement summary", true);
        if (rootLoad_ && !advancing_)
            rootLoad_->Cancel();
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        ReportProgress("retirement_requested");
#endif
    }

    /** Records failure without discarding native work or claiming readiness/retirement. */
    void PrivateStreamingSession::Fail(const char* reason)
    {
        reason_ = reason;
        const bool discoveryFailure = reason != nullptr &&
            std::strcmp(reason, "Native runtime cell discovery produced no valid exact-bounds residency set.") == 0;
        const bool privateInitializationFailure = reason != nullptr &&
            std::strcmp(reason, "Private initialization, effective modes or Data Layer validation failed.") == 0;
        if (reason != nullptr && !discoveryFailure && !privateInitializationFailure)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Private streaming operation failed, operation = Fail, reason = %s",
                reason);
        }
        RequestRetirement();
    }

    /** Retains the complete observed union before normal native uninitialization joins policy work and unregisters. */
    bool PrivateStreamingSession::CloseRegistration()
    {
        if (!RetireCapture())
            return false;
        if (unregistered_)
            return true;
        if (!world_ || WorldPartitionAdmissionScope::HasOpenScope() || !ObservePrivateStreamingLevels())
            return false;
        LogStreamingTiming();
        if (!WorldPartitionUnregistration::Unregister(
            _bindings.WorldPartitions, _bindings.Admission, _bindings.Objects, _bindings.Worlds,
            _bindings.Runtime, world_,
            source_, owners_))
            return false;
        unregistered_ = true;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        ReportProgress("partition_unregistered");
#endif
        if (!ObservePrivateStreamingLevels())
            return false;
        levels_.RequestUnload(_bindings.LevelStreaming);
        return true;
    }

    /** Synchronously retires only this gameplay world's private session before its stale-world check. */
    bool PrivateStreamingSession::BeforeGameplayWorldEnd(Native::WorldHandle worldHandle)
    {
        if (worldHandle != gameplayWorld_ || status_ == Status::Inactive || status_ == Status::Retired)
            return true;
        RequestRetirement();
        return TryShutdown();
    }

    /** Keeps all owners through real package, visibility, component and RHI-submission acknowledgement boundaries. */
    void PrivateStreamingSession::AdvanceRetirement()
    {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope retirementTiming(
            MiniMapLib::TerrainProfile::CaptureAdvancement,
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::RetirementCleanup);
#endif
        _progressionDiagnostics.RetirementFenceBlockerObserved = false;
        if (capture_)
        {
            AdvanceCapture();
            if (capture_)
                return;
        }
        if (rootLoad_ && !rootLoad_->PollNativeRetirement())
            return;
        if (!initialized_)
        {
            FinishRetirement();
            return;
        }
        if (!CloseRegistration())
            return;
        const bool retirementFenceComplete = native_.PollFence();
        RecordRetirementFencePoll(retirementFenceComplete);
        if (!retirementFenceComplete)
            return;
        if (cleaned_)
        {
            FinishRetirement();
            return;
        }
        if (!ObservePrivateStreamingLevels())
            return;
        levels_.RequestUnload(_bindings.LevelStreaming);
        native_.AdvanceLevels(
            world_);
        if (!ObservePrivateStreamingLevels() ||
            !levels_.IsUnloaded(_bindings.LevelStreaming) ||
            _bindings.Worlds.IsVisibilityPending(_bindings.Worlds.Context,
            world_))
            return;
        _bindings.Worlds.SendEndOfFrame(_bindings.Worlds.Context,
            world_);
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Debug,
            "Private terrain world retirement initiated, generation = %llu, world = %p",
            static_cast<unsigned long long>(generation_), world_.GetOpaque());
        _bindings.Worlds.CleanupWorld(_bindings.Worlds.Context, world_, true, true, 0);
        cleaned_ = true;
        native_.BeginFence();
        _progressionDiagnostics.ActiveFenceSubmittedAt = std::chrono::steady_clock::now();
        _progressionDiagnostics.CurrentFencePollObserved = false;
        _progressionDiagnostics.RetirementFenceOwnershipObserved = true;
        _progressionDiagnostics.RetirementFenceActive = native_.HasFence();
        _progressionDiagnostics.RetirementFenceBlockerObserved = false;
        ReportProgressionDiagnostics("retirement fence submitted", true);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        ReportProgress("world_cleanup_submitted");
#endif
    }

    /** Acknowledges admission retirement before releasing owners after native requests and cleanup retire. */
    void PrivateStreamingSession::FinishRetirement()
    {
        if (capture_ || native_.HasFence() || !unregistered_ || (rootLoad_ && !rootLoad_->IsNativeRetired()))
            return;
        if (!_bindings.Admission.Retire(_bindings.Admission.Context, _bindings.Runtime, _bindings.Admission))
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            ReportProgress("waiting_for_admission_retirement");
#endif
            return;
        }
        admissionNeedsRetirement_ = false;
        if (initialized_)
            levels_.ClearAfterRetirement(_bindings.Runtime, _bindings.LevelStreaming);
        rootLoad_.reset();
        dataLayers_.clear();
        for (const auto owner : owners_)
            _bindings.Objects.Release(_bindings.Objects.Context, owner);
        owners_.clear();
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Debug,
            "Private terrain world retirement acknowledged, generation = %llu, world = %p",
            static_cast<unsigned long long>(generation_), world_.GetOpaque());
        _bindings = {};
        world_ = {};
        package_ = {};
        partition_ = {};
        subsystem_ = {};
        source_ = {};
        gameplayWorld_ = {};
        initialized_ = false;
        status_ = Status::Retired;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        ReportProgress("retired");
#endif
        MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Info,
                "MiniMap: private terrain world retirement acknowledged generation=%llu",
                static_cast<unsigned long long>(generation_));
    }

    /** Blocks only on actual owned package IDs; unresolved native work or hook debt prevents shutdown success. */
    bool PrivateStreamingSession::TryShutdown()
    {
        if (advancing_)
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            ReportProgress("shutdown_blocked_by_native_reentry");
#endif
            return false;
        }
        if ((status_ == Status::Inactive || status_ == Status::Retired) && !capture_)
        {
            if (!admissionNeedsRetirement_)
                return true;
            if (!_bindings.Admission.Retire(_bindings.Admission.Context,
                    _bindings.Runtime, _bindings.Admission))
                return false;
            admissionNeedsRetirement_ = false;
            _bindings = {};
            status_ = Status::Retired;
            return true;
        }
        if (!CanAdvance(_bindings.Runtime))
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            ReportProgress("shutdown_blocked_by_native_context");
#endif
            return false;
        }
        RequestRetirement();
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (capture_)
            ReportProgress("draining_capture");
#endif
        if (!RetireCaptureSynchronously())
            return false;
        if (!DrainOwnedRequests())
            return false;
        Advance();
        if (status_ != Status::Retired)
        {
            if (!DrainOwnedRequests())
                return false;
            Advance();
        }
        return (status_ == Status::Inactive || status_ == Status::Retired) &&
            !admissionNeedsRetirement_;
    }

    /** Waits only at explicit shutdown and leaves every native owner alive when completion is not acknowledged. */
    bool PrivateStreamingSession::DrainOwnedRequests()
    {
        if (capture_ || !CanAdvance(_bindings.Runtime))
            return false;
        advancing_ = true;
        bool drained = false;
        try
        {
            drained = DrainStreamingRequests();
            if (drained && native_.HasFence())
            {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
                ReportProgress("draining_render_fence");
#endif
                drained = native_.WaitFence();
            }
        }
        catch (...)
        {
            advancing_ = false;
            Fail("Native request-specific retirement wait threw; ownership remains retained.");
            throw;
        }
        advancing_ = false;
        return drained;
    }

    /** Closes registration, retires owned requests and waits for visibility before allowing CleanupWorld. */
    bool PrivateStreamingSession::DrainStreamingRequests()
    {
        if (!CloseRegistration())
            return false;
        if (rootLoad_ && !rootLoad_->IsNativeRetired())
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            ReportProgress("draining_root_package");
#endif
            if (!rootLoad_->WaitForNativeRetirement())
                return false;
        }
        if (!initialized_)
            return true;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (!cleaned_)
            ReportProgress("draining_cell_requests_and_visibility");
#endif
        if (!ObservePrivateStreamingLevels() ||
            !levels_.WaitForRequests(_bindings.LevelStreaming))
            return false;
        if (cleaned_)
            return true;
        levels_.RequestUnload(_bindings.LevelStreaming);
        native_.FlushVisibility(
            world_);
        return ObservePrivateStreamingLevels() &&
            levels_.IsUnloaded(_bindings.LevelStreaming) &&
            !_bindings.Worlds.IsVisibilityPending(_bindings.Worlds.Context,
            world_);
    }
}



