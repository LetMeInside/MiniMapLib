// Owns genuine Unreal private-world traversal and render-fence retirement for Terrain capture.
#pragma once
#if defined(MODLOADER_CLIENT_BUILD)
#include <memory>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <MiniMapLib/Services/Map/Terrain/Capture/PrivateStreamingDefinition.h>
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h>
class AActor;
class FName;
class UActorComponent;
class ULevel;
class ULevelStreaming;
class UWorld;
class IWorldPartitionCell;
class UWorldPartitionRuntimeCell;

namespace Services::Map::Terrain::Capture
{
    /** Owns genuine UE query/traversal work and a native render fence; object handles remain borrowed. */
    class PrivateWorldNative final
    {
    public:
        /** Carries an opaque SDK component identity and copied UE readiness observations. */
        struct NiagaraComponentCandidate final
        {
            Native::ObjectHandleBase Component{};
            bool Registered = false;
            bool RenderStateCreated = false;
        };
        /** Owns copied package identities and query counts, retaining no native runtime cell pointer. */
        struct CellDiscoveryResult final
        {
            std::vector<RequiredStreamingCell> RequiredCells;
            std::size_t CandidateCount = 0;
            std::size_t DataLayerExcluded = 0;
            std::size_t BoundsExcluded = 0;
            std::size_t HLODExcluded = 0;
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
        bool IsLevelReady(Native::ObjectHandleBase level) const;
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
        /** Reads genuine UE component registration state. */
        bool IsComponentRegistered(Native::ObjectHandleBase component) const;
        /** Requires genuine UE registration and render-state creation. */
        bool IsComponentReady(Native::ObjectHandleBase component) const;
        /** Finds Niagara components through genuine UE actor/component traversal and host class identity. */
        std::vector<NiagaraComponentCandidate> FindResidentNiagaraComponents(Native::WorldHandle world,
            const std::vector<Native::ObjectHandleBase>& residentLevels,
            Native::ObjectHandleBase excludedActor) const;
        /** Writes genuine source arrays before registration and reports the existing static rejection reason. */
        bool ConfigureSource(Native::ObjectHandleBase source,
            const PrivateStreamingDefinition& definition, const char** failureReason) const;
        /** Runs the exact runtime-hash query and copies eligible identities after exact 3D bounds filtering. */
        bool DiscoverRequiredCells(Native::WorldHandle world, Native::WorldPartitionHandle partition,
            const ITerrainDataProvider::Bounds& bounds, const PrivateStreamingDefinition& definition,
            const std::vector<StreamingName>& effectiveDataLayers, StreamingName levelStreamingPropertyName,
            StreamingName levelStreamingClassName, CellDiscoveryResult& result) const;
        /** Returns the partition-owned streaming policy using the instruction-decoded member displacement. */
        Native::ObjectHandleBase ResolveStreamingPolicy(Native::WorldPartitionHandle partition) const;
        /** Starts an RHI-thread fence covering preceding native cleanup submissions. */
        void BeginFence();
        /** Reports completion only after native fence acknowledgement and destruction. */
        bool PollFence();
        /** Performs the existing explicit shutdown wait and completion/destruction observation. */
        bool WaitFence();
        /** Reports native fence ownership independently of logical readiness or cancellation. */
        bool HasFence() const noexcept;
    private:
        /** Checks the retained UE ownership chain and excludes defaults and archetypes. */
        static bool HasExclusivePrivateWorldOwnership(const UWorld* privateWorld, const ULevel* level,
            const AActor* actor, const UActorComponent* component);
        /** Counts only registered, render-ready SDK-classified atmospheric suns. */
        void CountAtmosphericSunComponents(const UWorld* privateWorld, const ULevel* level,
            const AActor* actor, Native::ClassHandle directionalLightClass,
            const std::vector<Native::ObjectHandleBase>& components, bool requireRenderState,
            AtmosphericSunDiscovery& discovery) const;
        /** Copies actor-owned UE components into borrowed opaque identities. */
        void AppendOwnedComponents(const AActor* actor,
            std::vector<Native::ObjectHandleBase>& components) const;
        /** Adds Niagara candidates from actors directly owned by one initialized resident level. */
        void AppendNiagaraComponentsFromLevel(const ULevel* level, const AActor* excludedActor,
            Native::ClassHandle niagaraClass, std::vector<Native::ObjectHandleBase>& ownedComponents,
            std::vector<NiagaraComponentCandidate>& candidates) const;
        /** Builds the native source query using provider grids, radius and copied layer names. */
        void ConfigureCellQuery(void* querySource, const PrivateStreamingDefinition& definition,
            const std::vector<StreamingName>& effectiveDataLayers) const;
        /** Runs the required policy query into the caller-owned native output array. */
        bool QueryRuntimeHash(const void* policy, const void* querySources, void* candidates) const;
        /** Applies Data Layer, HLOD and exact 3D bounds filters before copying package FNames. */
        bool CopyRequiredCells(const void* context, const void* candidates,
            const ITerrainDataProvider::Bounds& bounds, const FName& levelStreamingPropertyName,
            const FName& levelStreamingClassName, CellDiscoveryResult& result) const;
        /** Filters one borrowed native query candidate and copies its exact streaming identities. */
        bool CopyRequiredCell(const void* context, const IWorldPartitionCell* candidate,
            const ITerrainDataProvider::Bounds& bounds, const FName& levelStreamingPropertyName,
            const FName& levelStreamingClassName, CellDiscoveryResult& result) const;
        /** Validates runtime data bounds and copies one intersecting cell's source/destination pair. */
        bool CopyIntersectingCellIdentity(const IWorldPartitionCell* candidate,
            const UWorldPartitionRuntimeCell* cell, const ITerrainDataProvider::Bounds& bounds,
            const FName& levelStreamingPropertyName, const FName& levelStreamingClassName,
            CellDiscoveryResult& result) const;
        /** Reads the reflected streaming object without retaining its native UObject pointer. */
        static ULevelStreaming* ResolveCellLevelStreaming(const UWorldPartitionRuntimeCell* cell,
            const FName& propertyName, const FName& className);
        /** Copies an FName after validating the positive signed comparison-index contract. */
        static bool CopyPackageIdentity(const FName& nativeName, StreamingName& identity);
        Native::PrivateWorldAccess _access{};
        /** Owns genuine-sized fence storage and tracks its exact active lifetime. */
        struct State;
        std::unique_ptr<State> _state;
    };
}
#endif
