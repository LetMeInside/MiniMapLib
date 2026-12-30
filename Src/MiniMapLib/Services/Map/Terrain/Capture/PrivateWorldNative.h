// Owns private-world policy and render-fence retirement through neutral native bindings.
#pragma once
#include <memory>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <MiniMapLib/Services/Map/Terrain/Capture/PrivateStreamingDefinition.h>
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h>
namespace MiniMapLib::Services::Map::Terrain::Capture
{
    /** Owns private-world policy and fence lifetime while native object handles remain borrowed. */
    class PrivateWorldNative final
    {
    public:
        /** Carries an opaque component identity and copied readiness observations. */
        struct NiagaraComponentCandidate final
        {
            Native::ObjectHandleBase Component{};
            bool Registered = false;
            bool RenderStateCreated = false;
        };
        /** Counts the dispositions of candidates sharing one native grid identity. */
        struct GridDiscoveryCounts final
        {
            StreamingName Grid{};
            std::size_t Candidates = 0;
            std::size_t Spatial = 0;
            std::size_t NonSpatial = 0;
            std::size_t Hlod = 0;
            std::size_t Required = 0;
            std::size_t DataLayerExcluded = 0;
            std::size_t HlodExcluded = 0;
            std::size_t BoundsExcluded = 0;
            std::size_t Duplicates = 0;
        };
        /** Owns copied package identities and query counts, retaining no native runtime cell pointer. */
        struct CellDiscoveryResult final
        {
            std::vector<RequiredStreamingCell> RequiredCells;
            std::vector<GridDiscoveryCounts> Grids;
            GridDiscoveryCounts OtherGrids;
            std::size_t SpatialCells = 0;
            std::size_t NonSpatialCells = 0;
            double HighestMinimumZ = 0;
            double LowestMaximumZ = 0;
            StreamingName HighestMinimumPackage{};
            StreamingName LowestMaximumPackage{};
            std::size_t CandidateCount = 0;
            std::size_t VisitedCount = 0;
            std::size_t ValidBoundsCount = 0;
            std::size_t InvalidStateCount = 0;
            std::size_t UnavailableBoundsCount = 0;
            std::size_t MalformedBoundsCount = 0;
            std::size_t IdentityRejectedCount = 0;
            std::size_t DuplicateCount = 0;
            std::size_t DataLayerExcluded = 0;
            std::size_t BoundsExcluded = 0;
            std::size_t HLODExcluded = 0;
        };
        /** Owns copied native cell facts plus batch residency bounds and grid settings. */
        struct ResolvedSpatialConfiguration final
        {
            ITerrainDataProvider::Bounds CaptureBounds;
            ITerrainDataProvider::Bounds StreamingBounds;
            std::vector<StreamingName> TargetGrids;
            std::vector<Native::RuntimeGridCellMetadata> IntersectingCells;
            double MinimumCellSize = 0.0;
            std::size_t IntersectingCellCount = 0;
        };
        /** Carries a borrowed unique private atmospheric sun identity from one resident-level census. */
        struct AtmosphericSunDiscovery final
        {
            bool DirectionalLightTypeResolved = false;
            std::size_t EligibleCandidateCount = 0;
            Native::ObjectHandleBase Candidate{};
        };
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        /** Owns copied actor/component counts and formatted diagnostics without retaining native pointers. */
        struct ActorInitializationDiagnostics final
        {
            /** Owns one copied directional-light diagnostic line. */
            struct DirectionalLightRecord final
            {
                std::string Detail;
            };
            std::uint32_t ActorCount = 0;
            std::uint32_t InitializedActorCount = 0;
            std::uint32_t ComponentCount = 0;
            std::uint32_t InitializedComponentCount = 0;
            bool DirectionalLightTypeResolved = false;
            std::vector<DirectionalLightRecord> DirectionalLights;
        };
#endif
        /** Allocates only inert storage; native fence construction waits for submitted cleanup work. */
        explicit PrivateWorldNative(Native::PrivateWorldAccess access = {});
        /** Replaces borrowed host bindings before native operations begin; never alters fence state. */
        void SetAccess(Native::PrivateWorldAccess access) noexcept;
        /** Requires every submitted native fence to have retired before destruction. */
        ~PrivateWorldNative();
        /** Prevents duplicating the owner of native fence storage. */
        PrivateWorldNative(const PrivateWorldNative&) = delete;
        /** Prevents replacing an owner with outstanding native fence storage. */
        PrivateWorldNative& operator=(const PrivateWorldNative&) = delete;
        /** Advances the validated subsystem through its resolved native interface entry. */
        void AdvancePartition(Native::WorldPartitionSubsystemHandle subsystem) const;
        /** Advances only level streaming with a genuine unset timeout and no arbitrary budget. */
        void AdvanceLevels(Native::WorldHandle world) const;
        /** Performs the retirement-only per-world visibility flush. */
        void FlushVisibility(Native::WorldHandle world) const;
        /** Requires registered components and native visibility after AddToWorld completes registration. */
        bool IsLevelReady(Native::ObjectHandleBase level, const char** blocker = nullptr) const;
        /** Routes the level without an actor limit and returns native completion state. */
        bool RouteActorInitialization(Native::ObjectHandleBase level) const;
        /** Reads the native routing completion state without changing initialization flags. */
        bool IsActorInitializationComplete(Native::ObjectHandleBase level) const;
        /** Finds uniquely eligible suns in the caller's full borrowed private-world level snapshot. */
        AtmosphericSunDiscovery DiscoverAtmosphericSun(Native::WorldHandle privateWorld,
            const std::vector<Native::ObjectHandleBase>& residentLevels, bool requireRenderState) const;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        /** Returns initialization counts and copied directional-light details for one private resident level. */
        ActorInitializationDiagnostics GetActorInitializationDiagnostics(Native::ObjectHandleBase level,
            Native::WorldHandle privateWorld) const;
#endif
        /** Preserves the native component-creation guard for missing or tearing-down worlds. */
        bool CanCreateComponentInWorld(Native::WorldHandle world) const;
        /** Reads native component registration state through the host binding. */
        bool IsComponentRegistered(Native::ObjectHandleBase component) const;
        /** Requires native registration and render-state creation. */
        bool IsComponentReady(Native::ObjectHandleBase component) const;
        /** Selects Niagara components through native visitation and host class identity. */
        std::vector<NiagaraComponentCandidate> FindResidentNiagaraComponents(Native::WorldHandle world,
            const std::vector<Native::ObjectHandleBase>& residentLevels,
            Native::ObjectHandleBase excludedActor) const;
        /** Writes genuine source arrays before registration and reports the existing static rejection reason. */
        bool ConfigureSource(Native::ObjectHandleBase source,
            const PrivateStreamingDefinition& definition, const char** failureReason) const;
        /** Runs the native query and retains shared candidate policy and exact 3D bounds filtering. */
        bool DiscoverRequiredCells(Native::WorldHandle world, Native::ObjectHandleBase streamingPolicy,
            const ITerrainDataProvider::Bounds& bounds, const PrivateStreamingDefinition& definition,
            const std::vector<StreamingName>& effectiveDataLayers, StreamingName levelStreamingPropertyName,
            StreamingName levelStreamingClassName, CellDiscoveryResult& result, bool imageDerived) const;
        /** Derives operational Z and residency bounds from the submitted page or batch footprint. */
        bool ResolveSpatialConfiguration(Native::ObjectHandleBase runtimeHash,
            const ITerrainDataProvider::Bounds& resolutionFootprintBounds,
            ResolvedSpatialConfiguration& result) const;
        /** Derives one page's capture Z and selected grids from the session's copied native facts. */
        bool ResolvePageSpatialConfiguration(const ResolvedSpatialConfiguration& sessionConfiguration,
            const ITerrainDataProvider::Bounds& pageBounds, ResolvedSpatialConfiguration& pageConfiguration) const;
        /** Starts an RHI-thread fence covering preceding native cleanup submissions. */
        void BeginFence();
        /** Reports completion only after native fence acknowledgement and destruction. */
        bool PollFence();
        /** Performs the existing explicit shutdown wait and completion/destruction observation. */
        bool WaitFence();
        /** Reports native fence ownership independently of logical readiness or cancellation. */
        bool HasFence() const noexcept;
    private:
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        /** Carries one diagnostic traversal's shared policy state without retaining native objects. */
        struct DiagnosticTraversalContext final
        {
            const PrivateWorldNative* Owner = nullptr;
            Native::ObjectHandleBase Level{};
            Native::WorldHandle PrivateWorld{};
            Native::ClassHandle DirectionalLightClass{};
            ActorInitializationDiagnostics* Diagnostics = nullptr;
        };
        /** Carries the current diagnostic actor through one synchronous component enumeration. */
        struct DiagnosticComponentTraversalContext final
        {
            DiagnosticTraversalContext* Parent = nullptr;
            Native::ObjectHandleBase Actor{};
        };
#endif
        /** Carries sun discovery policy while actors and components remain native-owned and borrowed. */
        struct AtmosphericSunTraversalContext final
        {
            const PrivateWorldNative* Owner = nullptr;
            Native::WorldHandle PrivateWorld{};
            Native::ObjectHandleBase Level{};
            Native::ClassHandle DirectionalLightClass{};
            bool RequireRenderState = false;
            AtmosphericSunDiscovery* Discovery = nullptr;
            Native::ObjectHandleBase Actor{};
        };
        /** Carries Niagara selection inputs across synchronous native visitor callbacks. */
        struct NiagaraTraversalContext final
        {
            const PrivateWorldNative* Owner = nullptr;
            Native::ObjectHandleBase Level{};
            Native::ObjectHandleBase ExcludedActor{};
            Native::ClassHandle NiagaraClass{};
            std::vector<NiagaraComponentCandidate>* Candidates = nullptr;
            Native::ObjectHandleBase Actor{};
        };
        /** Carries policy inputs while a host-owned native query visits borrowed candidates. */
        struct RuntimeCellTraversalContext final
        {
            const PrivateWorldNative* Owner = nullptr;
            const ITerrainDataProvider::Bounds* Bounds = nullptr;
            StreamingName LevelStreamingPropertyName{};
            StreamingName LevelStreamingClassName{};
            CellDiscoveryResult* Result = nullptr;
            bool ImageDerived = false;
        };
        /** Carries the batch footprint and owned resolution output across native grid visitation. */
        struct SpatialResolutionTraversalContext final
        {
            const ITerrainDataProvider::Bounds* ResolutionFootprintBounds = nullptr;
            ResolvedSpatialConfiguration* Result = nullptr;
            bool HasCellBounds = false;
        };
        /** Carries shared reflection validation while a native field-chain visitor is active. */
        struct RuntimeCellPropertyTraversalContext final
        {
            const PrivateWorldNative* Owner = nullptr;
            Native::ObjectHandleBase Cell{};
            StreamingName PropertyName{};
            StreamingName ClassName{};
            Native::ObjectHandleBase LevelStreaming{};
            bool MatchedField = false;
            bool Accepted = false;
        };
        /** Reads and validates the finite closed spatial box for one candidate. */
        bool ReadOrderedCandidateBounds(Native::ObjectHandleBase candidate,
            Native::RuntimeCellBounds& cellBounds, CellDiscoveryResult& result) const;
        /** Copies and validates distinct source and private destination identities. */
        bool ResolveRequiredPackagePair(Native::ObjectHandleBase cell, Native::ObjectHandleBase stream,
            StreamingName& sourcePackage, StreamingName& privatePackage) const;
        /** Checks native ownership identities and default/archetype exclusions in original order. */
        bool HasExclusivePrivateWorldOwnership(Native::WorldHandle privateWorld,
            Native::ObjectHandleBase level, Native::ObjectHandleBase actor,
            Native::ObjectHandleBase component) const;
        /** Reports the actual selection stages after a traversal aborts or completes without a residency set. */
        static void ReportCellDiscoveryFailure(bool traversalCompleted,
            const Native::RuntimeCellQueryDescription& query, const ITerrainDataProvider::Bounds& bounds,
            const CellDiscoveryResult& result);
        /** Applies shared sun eligibility policy to one synchronously borrowed component. */
        void CountAtmosphericSunComponent(AtmosphericSunTraversalContext& context,
            Native::ObjectHandleBase actor, Native::ObjectHandleBase component) const;
        /** Visits one diagnostic actor while retaining the original count and observation order. */
        static bool VisitDiagnosticActor(void* context, Native::ObjectHandleBase actor);
        /** Visits one diagnostic component after incrementing its copied counts. */
        static bool VisitDiagnosticComponent(void* context, Native::ObjectHandleBase component);
        /** Applies private-level actor selection for atmospheric sun discovery. */
        static bool VisitAtmosphericSunActor(void* context, Native::ObjectHandleBase actor);
        /** Applies ownership, readiness and uniqueness policy to one atmospheric sun candidate. */
        static bool VisitAtmosphericSunComponent(void* context, Native::ObjectHandleBase component);
        /** Applies the original actor outer, exclusion and template filters for Niagara discovery. */
        static bool VisitNiagaraActor(void* context, Native::ObjectHandleBase actor);
        /** Applies the original component ownership and class filters for Niagara discovery. */
        static bool VisitNiagaraComponent(void* context, Native::ObjectHandleBase component);
        /** Visits query candidates in native order while MiniMapLib applies all eligibility policy. */
        static bool VisitRuntimeCellCandidate(void* context, const Native::RuntimeCellCandidate& candidate,
            void* streamingContext);
        /** Copies runtime grid and cell metadata intersecting the submitted batch envelope. */
        static bool VisitRuntimeGridCellMetadata(void* context,
            const Native::RuntimeGridCellMetadata& metadata);
        /** Tests finite census bounds with positive XY area and a possibly planar Z range. */
        static bool HasUsableGridBounds(const ITerrainDataProvider::Bounds& bounds);
        /** Logs numeric validity and XY intersection for one box rejected by shared grid visitation. */
        static void ReportRejectedGridBox(const void* traversal, const char* boxName,
            const Native::RuntimeCellBounds& bounds, const ITerrainDataProvider::Bounds& footprint);
        /** Adds validated intersecting cell facts to the session-owned spatial result. */
        static void AccumulateRuntimeGridCellMetadata(SpatialResolutionTraversalContext& traversal,
            const Native::RuntimeGridCellMetadata& metadata,
            const ITerrainDataProvider::Bounds& resolutionFootprintBounds,
            const ITerrainDataProvider::Bounds& cellBounds);
        /** Applies existing native eligibility before copying required package identities. */
        bool CopyRequiredCell(void* streamingContext, const Native::RuntimeCellCandidate& candidate,
            const RuntimeCellTraversalContext& traversal, GridDiscoveryCounts* grid) const;
        /** Filters by the appropriate footprint and retains the candidate's exact package pair. */
        bool CopyIntersectingCellIdentity(const Native::RuntimeCellCandidate& candidate,
            const RuntimeCellTraversalContext& traversal, GridDiscoveryCounts* grid) const;
        /** Selects a bounded grid census bucket using the same candidate metadata as residency. */
        static GridDiscoveryCounts& CountGridCandidate(const Native::RuntimeCellCandidate& candidate,
            CellDiscoveryResult& result);
        /** Accumulates limiting Z endpoints from a selected spatial cell after package validation. */
        static void AccumulateRequiredElevation(const Native::RuntimeCellBounds& bounds,
            StreamingName package, CellDiscoveryResult& result);
        /** Applies the original property-name and type-validation order during borrowed field traversal. */
        static bool VisitRuntimeCellProperty(void* context,
            Native::NativeNameIdentity fieldName, void* field);
        /** Finds the first matching validated LevelStreaming property without retaining its object. */
        Native::ObjectHandleBase ResolveCellLevelStreaming(Native::ObjectHandleBase cell,
            StreamingName propertyName, StreamingName className) const;
        /** Copies a native name observation after preserving the original signed-range checks. */
        static bool CopyPackageIdentity(Native::NativeNameIdentity nativeName, StreamingName& identity);
        Native::PrivateWorldAccess _access{};
        /** Owns genuine-sized fence storage and tracks its exact active lifetime. */
        struct State;
        std::unique_ptr<State> _state;
    };
}
