// Defines SDK-independent host capabilities used by the Terrain native pipeline.
// Contracts describe borrowed Terrain capabilities and admission lifecycle without assuming an engine ABI.
#pragma once

#include <MiniMapLib/Services/Map/Native/NativeGpuReadbackBindings.h>
#include <MiniMapLib/Services/Map/Native/NativeOrthographicRenderer.h>

#include <cstdint>
#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>
#include <MiniMapLib/Services/Map/Native/NativeTextureReference.h>
#include "TerrainNativeHandles.h"

namespace MiniMapLib::Services::Map::Terrain::Native
{
    /** Provides the library-owned continuation entry used by a host's generated native detour adapter. */
    class TerrainAdmissionDispatcher final
    {
    public:
        /** Dispatches opaque subsystem and outer identities through the active capture admission scope. */
        static bool Dispatch(ObjectHandleBase subsystemDefault, ObjectHandleBase outer);
    };

    /** Describes one borrowed detour request without exposing a host hook framework. */
    struct DetourRequest final
    {
        std::uintptr_t Target = 0;
        void* Entry = nullptr;
        void (*PublishOriginal)(void* owner, void* callableOriginal) noexcept = nullptr;
        void* Owner = nullptr;
    };

    /** Distinguishes accepted, rejected, and uncertain backend ownership results. */
    enum class HookInstallState : std::uint8_t
    {
        Active,
        Rejected,
        BackendUnknown,
    };

    /** Carries the hook backend result without collapsing ownership uncertainty into failure. */
    struct HookInstallResult final
    {
        std::uint64_t Handle = 0;
        HookInstallState State = HookInstallState::BackendUnknown;
        bool StatusSucceeded = false;
    };

    /** Reports whether hook removal was accepted by the registry. */
    struct HookRemovalResult final
    {
        bool StatusSucceeded = false;
        bool RequestReturned = false;
    };

    /** Supplies the host's existing hook service through a small function table.
     * Context is borrowed and must outlive the installed hook and its acknowledged removal.
     * Install and Remove retain the host hook backend's own thread and callback-lifetime rules.
     */
    struct HookBackend final
    {
        using InstallFunction = HookInstallResult (*)(void* context, const DetourRequest& request);
        using RemoveFunction = HookRemovalResult (*)(void* context, std::uint64_t handle);

        void* Context = nullptr;
        InstallFunction Install = nullptr;
        RemoveFunction Remove = nullptr;
    };

    /** Copies one native name identity without exposing the host SDK name representation. */
    struct NativeNameIdentity final
    {
        std::int32_t ComparisonIndex = 0;
        std::uint32_t Number = 0;
        /** Rejects None and invalid comparison identities without consulting the host name table. */
        bool IsValid() const noexcept { return ComparisonIndex > 0; }
        /** Compares exact current-process name identity. */
        bool operator==(const NativeNameIdentity&) const = default;
    };
    /** Copies one Data Layer asset name and whether its instance participates in runtime streaming. */
    struct NativeDataLayerIdentity final
    {
        NativeNameIdentity Name{};
        bool Runtime = false;
    };

    /** Supplies partition enumeration and state transitions without exposing a host SDK type.
     * Enumerate is synchronous; its visitor/context are borrowed only until it returns.
     */
    struct WorldPartitionAccess final
    {
        using Visitor = bool (*)(void* context, WorldPartitionHandle partition);
        using EnumerateFunction = void (*)(void* context, WorldPartitionSubsystemHandle subsystem,
            Visitor visitor, void* visitorContext);
        using PartitionPredicate = bool (*)(void* context, WorldPartitionHandle partition);
        using PartitionOperation = void (*)(void* context, WorldPartitionHandle partition);
        using ObjectQuery = ObjectHandleBase (*)(void* context, WorldPartitionHandle partition);
        using DataLayerEnumeration = bool (*)(void* context, ObjectHandleBase manager,
            std::vector<NativeDataLayerIdentity>& layers);
        using DataLayerResolver = ObjectHandleBase (*)(void* context, ObjectHandleBase manager,
            NativeNameIdentity assetPackage, NativeNameIdentity assetName);
        using DataLayerPredicate = bool (*)(void* context, ObjectHandleBase manager, ObjectHandleBase layer);
        using PrivateDataLayerPredicate = bool (*)(void* context, ObjectHandleBase layer, WorldHandle world);
        using DataLayerStateSetter = void (*)(void* context, ObjectHandleBase manager,
            ObjectHandleBase layer, std::uint8_t state, bool recursive);
        using DataLayerStateQuery = std::uint8_t (*)(void* context,
            ObjectHandleBase manager, ObjectHandleBase layer);
        using SourceOperation = void (*)(void* context, ObjectHandleBase source);

        void* Context = nullptr;
        EnumerateFunction Enumerate = nullptr;
        PartitionPredicate IsInitialized = nullptr;
        PartitionOperation Uninitialize = nullptr;
        PartitionPredicate CanStream = nullptr;
        PartitionOperation EnableServerStreaming = nullptr;
        PartitionOperation EnableServerStreamingOut = nullptr;
        PartitionPredicate IsServerStreamingEnabled = nullptr;
        PartitionPredicate IsServerStreamingOutEnabled = nullptr;
        ObjectQuery GetStreamingPolicy = nullptr;
        ObjectQuery GetDataLayerManager = nullptr;
        DataLayerEnumeration EnumerateDataLayers = nullptr;
        DataLayerResolver ResolveDataLayer = nullptr;
        DataLayerPredicate IsDataLayerInstanceManaged = nullptr;
        PrivateDataLayerPredicate IsPrivateRuntimeDataLayer = nullptr;
        DataLayerStateSetter SetDataLayerRuntimeState = nullptr;
        DataLayerStateQuery GetDataLayerEffectiveRuntimeState = nullptr;
        ObjectQuery GetExternalDataLayerManager = nullptr;
        ObjectQuery GetRuntimeHash = nullptr;
        SourceOperation DisableStreamingSource = nullptr;
        SourceOperation UnregisterStreamingSource = nullptr;
    };

    /** Balances one existing host-native object reference through the host's established ownership API.
     * The handle is borrowed; Retain adds one native reference and Release balances one acquired reference.
     * The host implementation preserves the original reference API's thread-affinity requirements.
     */
    struct ObjectOwnershipAccess final
    {
        using ObjectFunction = void (*)(void* context, ObjectHandleBase object);

        void* Context = nullptr;
        ObjectFunction Retain = nullptr;
        ObjectFunction Release = nullptr;
    };

    /** Supplies world identity checks, synchronous borrowed level enumeration, cleanup and package lookup.
     * Level visitors receive borrowed handles in native order and may stop enumeration synchronously.
     */
    struct WorldAccess final
    {
        using WorldPredicate = bool (*)(void* context, WorldHandle world);
        using FindWorldFunction = WorldHandle (*)(void* context, PackageHandle package);
        using PackageNameQuery = NativeNameIdentity (*)(void* context, PackageHandle package);
        using ForceUnloadFunction = void (*)(void* context, WorldHandle world, bool force);
        using WorldOperation = void (*)(void* context, WorldHandle world);
        using ObjectQuery = ObjectHandleBase (*)(void* context, ObjectHandleBase object);
        using WorldObjectQuery = ObjectHandleBase (*)(void* context, WorldHandle world);
        using LevelWorldQuery = WorldHandle (*)(void* context, ObjectHandleBase level);
        using PartitionQuery = WorldPartitionHandle (*)(void* context, ObjectHandleBase settings);
        using SubsystemQuery = ObjectHandleBase (*)(void* context, WorldHandle world, ClassHandle subsystemClass);
        using WorldCountQuery = std::int32_t (*)(void* context, WorldHandle world);
        using LevelVisitor = bool (*)(void* visitorContext, ObjectHandleBase level);
        using LevelEnumeration = bool (*)(void* context, WorldHandle world,
            LevelVisitor visitor, void* visitorContext);
        using WorldCleanupFunction = void (*)(void* context, WorldHandle world,
            bool cleanupObjects, bool cleanupComponents, std::int32_t finalArgument);

        void* Context = nullptr;
        WorldPredicate IsGameWorld = nullptr;
        WorldPredicate IsPreviewWorld = nullptr;
        FindWorldFunction FindWorldInPackage = nullptr;
        PackageNameQuery GetPackageName = nullptr;
        ObjectQuery GetOuter = nullptr;
        WorldPredicate HasNetworkDriver = nullptr;
        WorldPredicate HasDemoNetworkDriver = nullptr;
        WorldPredicate HasOwningGameInstance = nullptr;
        WorldObjectQuery GetPersistentLevel = nullptr;
        LevelWorldQuery GetLevelOwningWorld = nullptr;
        /** Receives the persistent-level handle and returns its owning world's settings object. */
        ObjectQuery GetWorldSettings = nullptr;
        PartitionQuery GetWorldPartition = nullptr;
        SubsystemQuery GetWorldSubsystem = nullptr;
        WorldPredicate HasNetworkOrOwningGameInstance = nullptr;
        WorldCountQuery GetStreamingLevelCount = nullptr;
        WorldCountQuery GetConsiderationLevelCount = nullptr;
        LevelEnumeration EnumerateLevels = nullptr;
        WorldCleanupFunction CleanupWorld = nullptr;
        ObjectQuery GetComponentOwner = nullptr;
        WorldPredicate IsVisibilityPending = nullptr;
        WorldPredicate HasEndOfFrameUpdates = nullptr;
        ForceUnloadFunction ForceUnload = nullptr;
        WorldOperation SendEndOfFrame = nullptr;
    };

    /** Calls the validated original subsystem-admission continuation with borrowed opaque identities. */
    using SubsystemAdmissionOriginal = bool (*)(void* context,
        ObjectHandleBase subsystemDefault, ObjectHandleBase outer);

    struct RuntimeStateAccess;

    /** Supplies shared admission identities plus host-specific preparation and retirement operations. */
    struct WorldPartitionAdmissionAccess final
    {
        using AvailabilityQuery = bool (*)(void* context);
        using PreparationOperation = bool (*)(void* context,
            const RuntimeStateAccess& runtime, const WorldPartitionAdmissionAccess& admission,
            const char** rejectionReason);
        using RetirementOperation = bool (*)(void* context, const RuntimeStateAccess& runtime,
            const WorldPartitionAdmissionAccess& admission);
        using ClassQuery = ClassHandle (*)(void* context, ObjectHandleBase object);
        using DefaultObjectQuery = ObjectHandleBase (*)(void* context, ClassHandle subsystemClass);
        using ObjectPredicate = bool (*)(void* context, ObjectHandleBase object);
        using IsAQuery = bool (*)(void* context, ObjectHandleBase object, ClassHandle baseClass);

        void* Context = nullptr;
        AvailabilityQuery IsCurrent = nullptr;
        AvailabilityQuery IsCurrentAndComplete = nullptr;
        PreparationOperation Prepare = nullptr;
        RetirementOperation Retire = nullptr;
        ClassHandle WorldPartitionSubsystemClass{};
        ClassHandle WorldPartitionHlodRuntimeSubsystemClass{};
        ClassHandle WorldSubsystemClass{};
        ClassQuery GetClass = nullptr;
        DefaultObjectQuery GetClassDefaultObject = nullptr;
        ObjectPredicate IsClassDefaultObject = nullptr;
        IsAQuery IsA = nullptr;
    };

    /** Samples existing game-thread and collection/purge state through host-native bindings. */
    struct RuntimeStateAccess final
    {
        enum class ExitPurgeState
        {
            BindingUnavailable,
            Inactive,
            Active,
        };

        using BooleanQuery = bool (*)(void* context);
        using ExitPurgeQuery = ExitPurgeState (*)(void* context);
        using DependencyBlockerQuery = const char* (*)(void* context);

        void* Context = nullptr;
        BooleanQuery IsGameThread = nullptr;
        ExitPurgeQuery GetExitPurgeState = nullptr;
        BooleanQuery IsGarbageCollectingAndLocking = nullptr;
        BooleanQuery IsIncrementalPurgePending = nullptr;
        BooleanQuery IsIncrementalReachabilityPending = nullptr;
        DependencyBlockerQuery GetNativeDependencyBlocker = nullptr;
        BooleanQuery IsCaptureAdmissionComplete = nullptr;
        BooleanQuery IsGameThreadBindingAvailable = nullptr;
        BooleanQuery IsGarbageCollectionBindingAvailable = nullptr;
        BooleanQuery IsIncrementalPurgeBindingAvailable = nullptr;
        BooleanQuery IsIncrementalReachabilityBindingAvailable = nullptr;
    };

    /** Identifies the existing native render-target formats without exposing Unreal enums. */
    enum class TerrainRenderTargetFormat : std::uint8_t
    {
        FloatRgba,
        R32Float,
    };

    /** Resolves and formats process-local native names through the host's established SDK wrappers.
     * Operations preserve comparison-index/number identity; the host controls thread/context admission.
     */
    struct NameIdentityAccess final
    {
        using ContextCheck = bool (*)(void* context, const char** rejectionReason);
        using InternFunction = bool (*)(void* context, const std::string& text,
            std::int32_t& comparisonIndex, std::uint32_t& number);
        using FormatFunction = bool (*)(void* context, std::int32_t comparisonIndex,
            std::uint32_t number, std::string& text);
        using GuidFunction = void (*)(void* context, std::array<std::uint32_t, 4>& words);

        void* Context = nullptr;
        ContextCheck CanResolve = nullptr;
        InternFunction Intern = nullptr;
        FormatFunction Format = nullptr;
        GuidFunction CreateGuidWords = nullptr;
    };

    /** Enumerates the world's registered streams before its consideration streams, preserving native order. */
    struct WorldStreamingAccess final
    {
        using Visitor = bool (*)(void* context, ObjectHandleBase level);
        using WorldPredicate = bool (*)(void* context, WorldHandle world);
        using EnumerateFunction = bool (*)(void* context, WorldHandle world,
            bool considerationList, Visitor visitor, void* visitorContext);

        void* Context = nullptr;
        WorldPredicate CanObserve = nullptr;
        EnumerateFunction Enumerate = nullptr;
    };

    /** Reads verified streaming state and performs existing retirement-only unload/package operations.
     * The level handle is borrowed for each synchronous call; no callback retains it.
     */
    struct LevelStreamingAccess final
    {
        using ObserveFunction = bool (*)(void* context, ObjectHandleBase level,
            std::vector<std::int32_t>& requestIds);
        using ObjectQuery = ObjectHandleBase (*)(void* context, ObjectHandleBase level);
        using WorldQuery = WorldHandle (*)(void* context, ObjectHandleBase level);
        using NameQuery = NativeNameIdentity (*)(void* context, ObjectHandleBase level);
        using TransitionPredicate = bool (*)(void* context, ObjectHandleBase level);
        using Operation = void (*)(void* context, ObjectHandleBase level);
        using BeginWaitFunction = bool (*)(void* context, void** waitContext);
        using WaitPredicate = bool (*)(void* context, void* waitContext);
        using FlushFunction = void (*)(void* context, void* waitContext, std::int32_t requestId);

        void* Context = nullptr;
        ObserveFunction Observe = nullptr;
        WorldQuery GetOuterWorld = nullptr;
        ObjectQuery GetLoadedLevel = nullptr;
        ObjectQuery GetPendingUnloadLevel = nullptr;
        WorldQuery GetLevelOwningWorld = nullptr;
        NameQuery GetPackageNameToLoad = nullptr;
        TransitionPredicate IsLoaded = nullptr;
        TransitionPredicate IsVisible = nullptr;
        TransitionPredicate IsStreamingStatePending = nullptr;
        Operation RequestUnload = nullptr;
        BeginWaitFunction BeginRequestWait = nullptr;
        WaitPredicate CanFlushRequests = nullptr;
        FlushFunction FlushRequest = nullptr;
    };

    /** Supplies the target-resource query and common opaque GPU readback operations from the host.
     * The host owns native address resolution, native layouts and allocator pairing; Terrain retains
     * scheduling, transition ordering, completion policy, extraction, and retirement.
     * Context and every callback must remain valid until all submitted render callbacks are destroyed.
     */
    struct TerrainReadbackAccess final
    {
        using AvailabilityQuery = bool (*)(void* context);
        using TargetResourceQuery = void* (*)(void* context, ObjectHandleBase target);

        void* Context = nullptr;
        AvailabilityQuery IsAvailable = nullptr;
        TargetResourceQuery GetTargetResource = nullptr;
        MiniMapLib::Services::Map::Native::NativeTextureAccess Texture{};
        MiniMapLib::Services::Map::Native::NativeGpuReadbackBindings GpuReadback{};

        /** Reports whether every operation required by this readback path is bound. */
        bool IsComplete() const noexcept
        {
            return IsAvailable && IsAvailable(Context) && GetTargetResource && Texture.IsComplete() &&
                GpuReadback.IsComplete();
        }
    };

    /** Represents the selected Niagara emitter version using SDK-independent identifiers. */
    struct NiagaraVersionIdentity final
    {
        std::uint32_t A = 0;
        std::uint32_t B = 0;
        std::uint32_t C = 0;
        std::uint32_t D = 0;
    };

    /** Describes one borrowed emitter handle without retaining generated SDK objects. */
    enum class NiagaraEmitterMode : std::uint8_t
    {
        Standard,
        Stateless,
        Other,
    };

    /** Describes a Niagara simulation target copied from selected emitter data. */
    enum class NiagaraSimulationTarget : std::uint8_t
    {
        Cpu,
        Gpu,
        Other,
    };

    /** Carries SDK facts for one borrowed Niagara emitter handle. */
    struct NiagaraEmitterHandleFacts final
    {
        ObjectHandleBase Emitter{};
        NiagaraVersionIdentity SelectedVersion{};
        NiagaraEmitterMode Mode = NiagaraEmitterMode::Other;
        bool Enabled = false;
    };

    /** Carries copied script and simulation facts for one emitter version. */
    struct NiagaraEmitterVersionFacts final
    {
        NiagaraVersionIdentity Version{};
        NiagaraSimulationTarget Target = NiagaraSimulationTarget::Other;
        bool HasSpawnScript = false;
        bool HasUpdateScript = false;
    };

    /** Carries authored Niagara timestep settings without exposing generated SDK types. */
    struct NiagaraTickSettings final
    {
        bool UsesFixedTickDelta = false;
        float FixedTickDeltaSeconds = 0.0f;
    };

    /** Describes native query inputs with name sequences borrowed through one synchronous query call. */
    struct RuntimeCellQueryDescription final
    {
        std::array<double, 3> SourcePosition{};
        float Radius = 0.0f;
        const NativeNameIdentity* TargetGrids = nullptr;
        std::size_t TargetGridCount = 0;
        const NativeNameIdentity* DataLayers = nullptr;
        std::size_t DataLayerCount = 0;
    };

    /** Carries copied runtime-cell streaming bounds without exposing FBox. */
    struct RuntimeCellBounds final
    {
        bool Valid = false;
        std::array<double, 3> Minimum{};
        std::array<double, 3> Maximum{};
    };

    /** Copies only runtime grid identity, authored grid settings, and one cell's native bounds. */
    struct RuntimeGridCellMetadata final
    {
        NativeNameIdentity GridName{};
        double CellSize = 0.0;
        RuntimeCellBounds CellBounds{};
        RuntimeCellBounds StreamingBounds{};
    };

    /** Describes how a native runtime cell participates in spatial selection. */
    enum class RuntimeCellSpatialClass : std::uint8_t
    {
        Unavailable,
        Spatial,
        NonSpatial,
    };

    /** Borrows one native cell and carries same-cell metadata for the synchronous query visitor. */
    struct RuntimeCellCandidate final
    {
        ObjectHandleBase Cell{};
        NativeNameIdentity GridName{};
        RuntimeCellSpatialClass SpatialClass = RuntimeCellSpatialClass::Unavailable;
        bool GridObserved = false;
    };

    /** Represents effective state categories without exposing Unreal's enum representation. */
    enum class RuntimeCellEffectiveState : std::uint8_t
    {
        NotActivated,
        Activated,
        Invalid,
    };

    /** Carries native property facts for MiniMapLib's existing reflection acceptance rules. */
    struct RuntimeCellPropertyFacts final
    {
        bool IsObjectProperty = false;
        std::int32_t ArrayDimension = 0;
        std::size_t ElementSize = 0;
        ClassHandle PropertyClass{};
        NativeNameIdentity PropertyClassName{};
        void* Property = nullptr;
    };

    /** Supplies native observations and synchronous borrowed-object visits to private-world policy.
     * Visitors run before native enumeration returns and may stop that enumeration by returning false.
     * The reusable implementation owns filtering, query selection, fence storage, and retirement.
     */
    struct PrivateWorldAccess final
    {
        /** Carries native observations without exposing level or component layouts. */
        struct BasicLevelState final
        {
            bool ComponentsRegistered = false;
            bool Visible = false;
            bool ActorInitializationComplete = false;
        };
        /** Carries one native component registration and render-state observation. */
        struct BasicComponentState final
        {
            bool Registered = false;
            bool RenderStateCreated = false;
        };
        using WorldPartitionOperation = void (*)(void* context, WorldPartitionSubsystemHandle subsystem);
        using WorldOperation = void (*)(void* context, WorldHandle world);
        using LevelStateQuery = bool (*)(void* context, ObjectHandleBase level,
            bool includeReadinessState, bool includeActorInitializationState, BasicLevelState& state);
        using LevelOperation = void (*)(void* context, ObjectHandleBase level);
        using WorldTeardownPredicate = bool (*)(void* context, WorldHandle world);
        using ComponentStateQuery = bool (*)(void* context, ObjectHandleBase component,
            bool includeRenderState, bool renderStateWhenUnregistered, BasicComponentState& state);
        using ObjectQuery = ObjectHandleBase (*)(void* context, ObjectHandleBase object);
        using LevelWorldQuery = WorldHandle (*)(void* context, ObjectHandleBase level);
        using ActorVisitor = bool (*)(void* visitorContext, ObjectHandleBase actor);
        using ActorEnumeration = bool (*)(void* context, ObjectHandleBase level,
            ActorVisitor visitor, void* visitorContext);
        using ComponentVisitor = bool (*)(void* visitorContext, ObjectHandleBase component);
        using ComponentEnumeration = bool (*)(void* context, ObjectHandleBase actor,
            ComponentVisitor visitor, void* visitorContext);
        using ClassQuery = ClassHandle (*)(void* context);
        using IsAQuery = bool (*)(void* context, ObjectHandleBase object, ClassHandle baseClass);
        using ObjectPredicate = bool (*)(void* context, ObjectHandleBase object);
        using DirectionalDiagnostic = bool (*)(void* context, WorldHandle world,
            ObjectHandleBase level, ObjectHandleBase actor, ObjectHandleBase component,
            bool exclusivelyPrivate, bool registered, bool renderState, std::string& detail);
        using FenceConstruct = void (*)(void* context, void* storage);
        using FenceDestroy = void (*)(void* context, void* storage);
        using FenceBegin = void (*)(void* context, void* storage);
        using FencePoll = bool (*)(void* context, const void* storage);
        using FenceWait = void (*)(void* context, const void* storage, bool flush);
        using NativeContextQuery = void* (*)(void* context);
        using WorldInitializationCall = void (*)(void* context, WorldHandle world, std::uint32_t flags);
        using WorldComponentsUpdateCall = void (*)(void* context, WorldHandle world,
            bool updateAllComponents, bool prioritize, void* view);
        using NiagaraAssetQuery = ObjectHandleBase (*)(void* context, ObjectHandleBase component);
        using NiagaraAdvance = void (*)(void* context, ObjectHandleBase component,
            std::int32_t stepCount, float tickDeltaSeconds);
        using NiagaraSystemScriptPredicate = bool (*)(void* context, ObjectHandleBase asset);
        using NiagaraEmitterCountQuery = std::uint32_t (*)(void* context, ObjectHandleBase asset);
        using NiagaraEmitterHandleQuery = bool (*)(void* context, ObjectHandleBase asset,
            std::uint32_t index, NiagaraEmitterHandleFacts& facts);
        using NiagaraVersionCountQuery = std::uint32_t (*)(void* context, ObjectHandleBase emitter);
        using NiagaraVersionDataQuery = bool (*)(void* context, ObjectHandleBase emitter,
            std::uint32_t index, NiagaraEmitterVersionFacts& facts);
        using NiagaraTickSettingsQuery = void (*)(void* context, ObjectHandleBase asset,
            NiagaraTickSettings& settings);
        using ClassNamePredicate = bool (*)(void* context, ClassHandle nativeClass, const char* fullName);
        using DeferredActorSpawn = ObjectHandleBase (*)(void* context, WorldHandle world, ClassHandle actorClass);
        using ActorSpawnFinish = ObjectHandleBase (*)(void* context, ObjectHandleBase actor);
        using ObjectCreation = ObjectHandleBase (*)(void* context, ClassHandle nativeClass,
            ObjectHandleBase outer);
        using ActorRootQuery = ObjectHandleBase (*)(void* context, ObjectHandleBase actor);
        using ActorRootSetter = void (*)(void* context, ObjectHandleBase actor,
            ObjectHandleBase rootComponent);
        using ComponentPositionSetter = void (*)(void* context, ObjectHandleBase component,
            const std::array<double, 3>& position);
        using ComponentPositionPredicate = bool (*)(void* context, ObjectHandleBase component,
            const std::array<double, 3>& position);
        using ComponentRegistration = void (*)(void* context, ObjectHandleBase component,
            WorldHandle world);
        using StreamingSourceBooleanSetter = void (*)(void* context, ObjectHandleBase source, bool enabled);
        using StreamingSourceOperation = void (*)(void* context, ObjectHandleBase source);
        using StreamingSourcePredicate = bool (*)(void* context, ObjectHandleBase source);
        /** Replaces native grids synchronously from a borrowed neutral name sequence. */
        using StreamingSourceTargetGridReplacement = void (*)(void* context, ObjectHandleBase source,
            const NativeNameIdentity* targetGrids, std::size_t targetGridCount);
        /** Replaces the source's native shape array with one configured shape. */
        using StreamingSourceShapeReplacement = void (*)(void* context, ObjectHandleBase source,
            bool useGridLoadingRange, float radius);
        /** Visits candidates in native order while the native context and cell collection remain alive. */
        using RuntimeCellCandidateVisitor = bool (*)(void* visitorContext,
            const RuntimeCellCandidate& candidate, void* streamingContext);
        /** Constructs and destroys native query objects around synchronous core-owned candidate policy. */
        using RuntimeCellCandidateQuery = bool (*)(void* context, WorldHandle world,
            ObjectHandleBase streamingPolicy, const RuntimeCellQueryDescription& query,
            RuntimeCellCandidateVisitor visitor, void* visitorContext, std::size_t& candidateCount);
        using RuntimeCellStateQuery = RuntimeCellEffectiveState (*)(void* context,
            ObjectHandleBase cell, void* streamingContext);
        using RuntimeCellHlodQuery = bool (*)(void* context);
        using RuntimeCellPredicate = bool (*)(void* context, ObjectHandleBase cell);
        using RuntimeCellBoundsQuery = bool (*)(void* context,
            ObjectHandleBase cell, RuntimeCellBounds& bounds);
        /** Visits copied runtime grid and cell facts synchronously without retaining native cell pointers. */
        using RuntimeGridCellVisitor = bool (*)(void* visitorContext,
            const RuntimeGridCellMetadata& metadata);
        using RuntimeGridCellEnumeration = bool (*)(void* context, ObjectHandleBase runtimeHash,
            RuntimeGridCellVisitor visitor, void* visitorContext, std::size_t& cellCount);
        using RuntimeCellFieldVisitor = bool (*)(void* visitorContext,
            NativeNameIdentity fieldName, void* field);
        using RuntimeCellFieldEnumeration = bool (*)(void* context, ObjectHandleBase cell,
            RuntimeCellFieldVisitor visitor, void* visitorContext);
        using RuntimeCellPropertyFactsQuery = bool (*)(void* context,
            void* field, RuntimeCellPropertyFacts& facts);
        using RuntimeCellPropertyObjectQuery = ObjectHandleBase (*)(void* context,
            ObjectHandleBase cell, void* property);
        using RuntimeCellPackageNameQuery = NativeNameIdentity (*)(void* context, ObjectHandleBase cell);
        using DirectionalLightIntensityQuery = float (*)(void* context, ObjectHandleBase light);
        using DirectionalLightVisibilityQuery = bool (*)(void* context, ObjectHandleBase light);
        using DirectionalLightVisibilitySetter = void (*)(void* context, ObjectHandleBase light,
            bool visible, bool propagateToChildren);
        using DirectionalLightIntensitySetter = void (*)(void* context, ObjectHandleBase light, float intensity);
        using AvailabilityQuery = bool (*)(void* context);
        using ObjectFlagsSetter = void (*)(void* context, ObjectHandleBase object, std::uint32_t flags);
        using RenderTargetPropertiesSetter = void (*)(void* context, ObjectHandleBase target,
            bool autoGenerateMips, bool supportsUav, float targetGamma,
            const std::array<float, 4>& clearColor);
        using RenderTargetInitialize = void (*)(void* context, ObjectHandleBase target,
            std::uint32_t width, std::uint32_t height, TerrainRenderTargetFormat format, bool forceLinearGamma);
        using ComponentTransformSetter = void (*)(void* context, ObjectHandleBase component,
            const std::array<double, 3>& position);
        using ObjectOperation = void (*)(void* context, ObjectHandleBase object);
        using ComponentDestroy = void (*)(void* context, ObjectHandleBase component, bool promoteChildren);
        using ActorDestroy = bool (*)(void* context, ObjectHandleBase actor, bool shouldModifyLevel,
            bool shouldDestroyComponents);

        void* Context = nullptr;
        ClassQuery ResolveActorClass = nullptr;
        ClassQuery ResolveSceneComponentClass = nullptr;
        ClassQuery ResolveStreamingSourceComponentClass = nullptr;
        ClassQuery ResolveWorldClass = nullptr;
        ClassQuery ResolveWorldPartitionHlodRuntimeSubsystemClass = nullptr;
        ClassNamePredicate HasClassFullName = nullptr;
        DeferredActorSpawn BeginDeferredActorSpawn = nullptr;
        ActorSpawnFinish FinishActorSpawning = nullptr;
        ObjectCreation SpawnObject = nullptr;
        ActorRootQuery GetActorRootComponent = nullptr;
        ActorRootSetter SetActorRootComponent = nullptr;
        ComponentPositionSetter SetSceneComponentWorldPosition = nullptr;
        ComponentPositionPredicate IsSceneComponentAtWorldPosition = nullptr;
        ComponentRegistration RegisterComponent = nullptr;
        StreamingSourceBooleanSetter SetStreamingSourceEnabled = nullptr;
        StreamingSourceOperation SetStreamingSourceActivatedTarget = nullptr;
        StreamingSourceOperation SetStreamingSourceIncludeBehavior = nullptr;
        StreamingSourceTargetGridReplacement ReplaceStreamingSourceTargetGrids = nullptr;
        StreamingSourceShapeReplacement ReplaceStreamingSourceShape = nullptr;
        StreamingSourceOperation EnableStreamingSource = nullptr;
        StreamingSourcePredicate IsStreamingSourceEnabled = nullptr;
        ObjectPredicate IsStreamingSourceComplete = nullptr;
        AvailabilityQuery SourceConstructionAvailable = nullptr;
        AvailabilityQuery CaptureBindingsAvailable = nullptr;
        ClassQuery ResolveRenderTargetClass = nullptr;
        ObjectFlagsSetter SetObjectFlags = nullptr;
        RenderTargetPropertiesSetter SetRenderTargetProperties = nullptr;
        RenderTargetInitialize InitializeRenderTarget = nullptr;
        ComponentTransformSetter SetCaptureComponentTransform = nullptr;
        ObjectOperation UnregisterComponent = nullptr;
        ComponentDestroy DestroyComponent = nullptr;
        ActorDestroy DestroyActor = nullptr;
        DirectionalLightIntensityQuery GetDirectionalLightIntensity = nullptr;
        DirectionalLightVisibilityQuery IsDirectionalLightVisible = nullptr;
        DirectionalLightVisibilitySetter SetDirectionalLightVisibility = nullptr;
        DirectionalLightIntensitySetter SetDirectionalLightIntensity = nullptr;
        ClassQuery ResolveNiagaraComponentClass = nullptr;
        ClassQuery ResolveDirectionalLightClass = nullptr;
        IsAQuery IsA = nullptr;
        ObjectPredicate IsAtmosphericSun = nullptr;
        DirectionalDiagnostic FormatDirectionalDiagnostic = nullptr;
        WorldPartitionOperation AdvancePartition = nullptr;
        WorldOperation AdvanceLevels = nullptr;
        WorldOperation FlushVisibility = nullptr;
        LevelStateQuery ReadBasicLevelState = nullptr;
        LevelOperation RouteActorInitialization = nullptr;
        WorldTeardownPredicate IsWorldTearingDown = nullptr;
        ComponentStateQuery ReadBasicComponentState = nullptr;
        ObjectQuery GetOuter = nullptr;
        LevelWorldQuery GetLevelOwningWorld = nullptr;
        ObjectQuery GetComponentOwner = nullptr;
        ObjectPredicate IsActorInitialized = nullptr;
        ObjectPredicate HasComponentBeenInitialized = nullptr;
        ObjectPredicate IsTemplateOrArchetype = nullptr;
        ActorEnumeration EnumerateLevelActors = nullptr;
        ComponentEnumeration EnumerateActorComponents = nullptr;
        RuntimeCellCandidateQuery QueryRuntimeCellCandidates = nullptr;
        RuntimeCellStateQuery GetRuntimeCellEffectiveState = nullptr;
        RuntimeCellHlodQuery IsHlodEnabled = nullptr;
        RuntimeCellPredicate IsRuntimeCellHlod = nullptr;
        RuntimeCellBoundsQuery ReadRuntimeCellBounds = nullptr;
        RuntimeGridCellEnumeration EnumerateRuntimeGridCells = nullptr;
        RuntimeCellFieldEnumeration EnumerateRuntimeCellFields = nullptr;
        RuntimeCellPropertyFactsQuery ReadRuntimeCellPropertyFacts = nullptr;
        RuntimeCellPropertyObjectQuery GetRuntimeCellPropertyObject = nullptr;
        RuntimeCellPackageNameQuery GetRuntimeCellPackageName = nullptr;
        LevelStreamingAccess::NameQuery GetStreamingLevelPackageName = nullptr;
        FenceConstruct ConstructFence = nullptr;
        FenceDestroy DestroyFence = nullptr;
        FenceBegin BeginFence = nullptr;
        FencePoll PollFence = nullptr;
        FenceWait WaitFence = nullptr;
        NativeContextQuery GetNativeContext = nullptr;
        WorldInitializationCall InitializeWorld = nullptr;
        WorldComponentsUpdateCall UpdateWorldComponents = nullptr;
        ObjectPredicate IsNiagaraComponentActive = nullptr;
        NiagaraAssetQuery GetNiagaraComponentAsset = nullptr;
        NiagaraAdvance AdvanceNiagaraComponent = nullptr;
        NiagaraSystemScriptPredicate HasNiagaraSystemScripts = nullptr;
        NiagaraEmitterCountQuery GetNiagaraEmitterCount = nullptr;
        NiagaraEmitterHandleQuery ReadNiagaraEmitterHandle = nullptr;
        NiagaraVersionCountQuery GetNiagaraVersionDataCount = nullptr;
        NiagaraVersionDataQuery ReadNiagaraVersionData = nullptr;
        NiagaraTickSettingsQuery ReadNiagaraTickSettings = nullptr;
    };

    /** Separates package request outcome from callback destruction and native retirement. */
    enum class PackageLoadResult
    {
        Pending,
        Succeeded,
        Failed,
        Cancelled,
    };

    /** Carries host-retained package objects after the callback owner acknowledges retirement. */
    struct RetainedPackageObjects final
    {
        PackageHandle Package{};
        WorldHandle World{};
    };

    /** Owns one host package request while exposing only request and retirement semantics. */
    class IPackageLoadRequest
    {
    public:
        /** Destroys the host carrier only after its native retirement contract is satisfied. */
        virtual ~IPackageLoadRequest() = default;

        /** Submits one source name to a unique destination name without owning either name. */
        virtual bool Submit(std::int32_t sourceComparisonIndex, std::uint32_t sourceNumber,
            std::int32_t instanceComparisonIndex, std::uint32_t instanceNumber) = 0;

        /** Cancels logical delivery without claiming native request cancellation. */
        virtual void Cancel() = 0;

        /** Waits only under the host carrier's existing explicit shutdown rules. */
        virtual bool WaitForNativeRetirement() = 0;

        /** Observes native callback destruction without forcing completion. */
        virtual bool PollNativeRetirement() noexcept = 0;

        /** Reports native retirement independently of logical result and object transfer. */
        virtual bool IsNativeRetired() const noexcept = 0;

        /** Borrows the retained package while this carrier owns it. */
        virtual PackageHandle GetRetainedPackage() const noexcept = 0;

        /** Borrows the retained world while this carrier owns it. */
        virtual WorldHandle GetRetainedWorld() const noexcept = 0;

        /** Transfers one retained reference per non-null output slot after retirement. The carrier either moves its
         * existing reference or calls ownership.Retain before releasing its wrapper-owned reference. A failed transfer
         * leaves objects unchanged and retains all carrier-owned references. On success, carrier getters return null.
         */
        virtual bool TransferRetainedObjects(RetainedPackageObjects& objects,
            const ObjectOwnershipAccess& ownership) = 0;

        /** Reports logical request outcome without implying callback retirement. */
        virtual PackageLoadResult GetResult() const noexcept = 0;
    };

    /** Creates the host's one request carrier without exposing its concrete callback representation. */
    using PackageLoadFactory = std::unique_ptr<IPackageLoadRequest> (*)();

    /** Groups the Terrain host capabilities that share the current native-binding lifetime.
     * Native operation contexts are borrowed and must remain valid through private-session retirement.
     */
    struct TerrainBindings final
    {
        PackageLoadFactory CreatePackageLoadRequest = nullptr;
        WorldPartitionAccess WorldPartitions{};
        ObjectOwnershipAccess Objects{};
        WorldAccess Worlds{};
        WorldPartitionAdmissionAccess Admission{};
        RuntimeStateAccess Runtime{};
        NameIdentityAccess Names{};
        WorldStreamingAccess WorldStreaming{};
        LevelStreamingAccess LevelStreaming{};
        TerrainReadbackAccess Readback{};
        MiniMapLib::Native::NativeOrthographicRendererAccess NativeRenderer{};
        PrivateWorldAccess PrivateWorld{};
    };

    /** Reports private streaming progression without exposing host-native object types. */
    enum class PrivateStreamingStatus
    {
        Inactive,
        LoadingRoot,
        Streaming,
        PreparingNiagara,
        SubmittingDeferredWork,
        PreparationReady,
        PreparingNiagaraRendering,
        Ready,
        Retiring,
        Retired,
    };

    /** Reports logical capture processing separately from private native retirement. */
    enum class CaptureResultStatus
    {
        None,
        Pending,
        Processing,
        ImageAvailable,
        Completed,
        Failed,
    };
}
