// Defines shared Unreal operations for private capture worlds and streaming queries.
#pragma once

#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h>
#include <cstddef>
#include <cstdint>

namespace MiniMapLib::Services::Map::Native
{
    /** Performs reusable Unreal private-world mechanics while callers retain policy and native admission. */
    class UnrealPrivateWorldAdapter final
    {
    public:
        /** Advances the validated partition subsystem using an admitted native function. */
        static void AdvancePartition(void* nativeFunction,
            Terrain::Native::WorldPartitionSubsystemHandle subsystem);

        /** Advances level streaming using the native unset timeout representation. */
        static void AdvanceLevels(void* nativeFunction, Terrain::Native::WorldHandle world);

        /** Flushes visibility through the admitted native world function. */
        static void FlushVisibility(void* nativeFunction, Terrain::Native::WorldHandle world);

        /** Copies requested level readiness and actor-routing observations. */
        static bool ReadLevelState(Terrain::Native::ObjectHandleBase level,
            bool includeReadinessState, bool includeActorInitializationState,
            Terrain::Native::PrivateWorldAccess::BasicLevelState& state);

        /** Routes actors using the admitted function and original unlimited count. */
        static void RouteActorInitialization(void* nativeFunction, Terrain::Native::ObjectHandleBase level);

        /** Reads the native teardown state used by component creation eligibility. */
        static bool IsWorldTearingDown(Terrain::Native::WorldHandle world);

        /** Returns the existing persistent level as a borrowed native object. */
        static Terrain::Native::ObjectHandleBase GetPersistentLevel(Terrain::Native::WorldHandle world);

        /** Copies component registration and render-state observations. */
        static bool ReadComponentState(Terrain::Native::ObjectHandleBase component,
            bool includeRenderState, bool renderStateWhenUnregistered,
            Terrain::Native::PrivateWorldAccess::BasicComponentState& state);

        /** Returns the borrowed owner of one native actor component. */
        static Terrain::Native::ObjectHandleBase GetComponentOwner(
            Terrain::Native::ObjectHandleBase component);

        /** Reads the native actor initialization state. */
        static bool IsActorInitialized(Terrain::Native::ObjectHandleBase actor);

        /** Reads the native component initialization state. */
        static bool HasComponentBeenInitialized(Terrain::Native::ObjectHandleBase component);

        /** Reads the native directional-light atmosphere selector fields. */
        static bool IsAtmosphericSun(Terrain::Native::ObjectHandleBase light);

        /** Reads the native directional-light intensity. */
        static float GetDirectionalLightIntensity(Terrain::Native::ObjectHandleBase light);

        /** Reads native scene-component visibility. */
        static bool IsDirectionalLightVisible(Terrain::Native::ObjectHandleBase light);

        /** Returns the borrowed outer UObject identity. */
        static Terrain::Native::ObjectHandleBase GetOuter(Terrain::Native::ObjectHandleBase object);

        /** Checks the original class-default-object and archetype flags. */
        static bool IsTemplateOrArchetype(Terrain::Native::ObjectHandleBase object);

        /** Visits level actors in native array order while their pointers remain borrowed. */
        static bool EnumerateLevelActors(Terrain::Native::ObjectHandleBase level,
            Terrain::Native::PrivateWorldAccess::ActorVisitor visitor, void* visitorContext);

        /** Visits actor components in native set order while their pointers remain borrowed. */
        static bool EnumerateActorComponents(Terrain::Native::ObjectHandleBase actor,
            Terrain::Native::PrivateWorldAccess::ComponentVisitor visitor, void* visitorContext);

        /** Replaces streaming target grids in the caller's original name order. */
        static void ReplaceStreamingSourceTargetGrids(Terrain::Native::ObjectHandleBase source,
            const Terrain::Native::NativeNameIdentity* targetGrids, std::size_t targetGridCount);

        /** Replaces streaming shapes with one native default-constructed configured shape. */
        static void ReplaceStreamingSourceShape(Terrain::Native::ObjectHandleBase source,
            bool useGridLoadingRange, float radius);

        /** Selects the native Include target behavior. */
        static void SetStreamingSourceIncludeBehavior(Terrain::Native::ObjectHandleBase source);

        /** Enables the native streaming source through its Unreal operation. */
        static void EnableStreamingSource(Terrain::Native::ObjectHandleBase source);

        /** Reads the native source enabled state. */
        static bool IsStreamingSourceEnabled(Terrain::Native::ObjectHandleBase source);

        /** Constructs an Unreal render fence in caller-owned aligned storage. */
        static void ConstructRenderFence(void* nativeFunction, void* storage);

        /** Destroys the render fence previously constructed in caller-owned storage. */
        static void DestroyRenderFence(void* nativeFunction, void* storage);

        /** Begins the fence after native cleanup submissions have been queued. */
        static void BeginRenderFence(void* nativeFunction, void* storage, std::int32_t syncDepth);

        /** Polls the native fence without waiting. */
        static bool PollRenderFence(void* nativeFunction, const void* storage);

        /** Performs the existing explicit shutdown wait on the native fence. */
        static void WaitRenderFence(void* nativeFunction, const void* storage, bool flush);

        /** Builds native query storage, calls the admitted query, and synchronously visits candidates. */
        static bool QueryRuntimeCellCandidates(void* queryFunctionAddress,
            void* querySourceConstructorAddress, void* querySourceDestructorAddress,
            void* createStreamingContextAddress, Terrain::Native::WorldHandle world,
            Terrain::Native::ObjectHandleBase streamingPolicy,
            const Terrain::Native::RuntimeCellQueryDescription& query,
            Terrain::Native::PrivateWorldAccess::RuntimeCellCandidateVisitor visitor,
            void* visitorContext, std::size_t& candidateCount);

        /** Reads runtime-cell HLOD state through the native Unreal interface. */
        static bool IsRuntimeCellHlod(Terrain::Native::ObjectHandleBase cell);

        /** Copies runtime-cell streaming bounds at the admitted field displacement. */
        static bool ReadRuntimeCellBounds(std::size_t dataOffset,
            Terrain::Native::ObjectHandleBase cell, Terrain::Native::RuntimeCellBounds& bounds);

        /** Visits reflected cell fields in the established derived-first linked-list order. */
        static bool EnumerateRuntimeCellFields(Terrain::Native::ObjectHandleBase cell,
            Terrain::Native::PrivateWorldAccess::RuntimeCellFieldVisitor visitor, void* visitorContext);

        /** Copies object-property type facts without applying shared acceptance rules. */
        static bool ReadRuntimeCellPropertyFacts(void* field,
            Terrain::Native::RuntimeCellPropertyFacts& facts);

        /** Reads a property value after MiniMapLib accepted its reflected facts. */
        static Terrain::Native::ObjectHandleBase GetRuntimeCellPropertyObject(
            Terrain::Native::ObjectHandleBase cell, void* property);

        /** Copies the native runtime cell's level-package name when its identity fits the neutral contract. */
        static Terrain::Native::NativeNameIdentity GetRuntimeCellPackageName(
            Terrain::Native::ObjectHandleBase cell);

    private:
        /** Configures one constructed query source from copied neutral inputs. */
        static void ConfigureRuntimeCellQuerySource(void* querySource,
            const Terrain::Native::RuntimeCellQueryDescription& query);

        /** Constructs and destroys one native query source around synchronous candidate visitation. */
        static bool RunRuntimeCellQuery(void* queryFunctionAddress,
            void* querySourceConstructorAddress, void* querySourceDestructorAddress,
            Terrain::Native::ObjectHandleBase streamingPolicy,
            const Terrain::Native::RuntimeCellQueryDescription& query,
            void* streamingContext,
            Terrain::Native::PrivateWorldAccess::RuntimeCellCandidateVisitor visitor,
            void* visitorContext, std::size_t& candidateCount);

        /** Prevents construction of this stateless adapter. */
        UnrealPrivateWorldAdapter() = delete;
    };
}
