// Defines shared Unreal operations for private capture worlds and streaming queries.
#pragma once

#include <Unreal/Compatibility/UnrealAdapterIntegration.h>
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace MiniMapLib::Services::Map::Native
{
    /** Performs reusable Unreal private-world mechanics while callers retain policy and native admission. */
    class UnrealPrivateWorldAdapter final
    {
    public:
        /** Populates reusable private-world observations without changing the caller's context. */
        static void PopulatePrivateWorldOperations(Terrain::Native::PrivateWorldAccess& access);

#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
        /** Initializes a private world and associates an engine context for the streaming owner.
         * The operation invokes UWorld::InitWorld and does not retain the world.
         * @param streamingContext Streaming owner that retires the context, or null for an unregistered capture world.
         * @param world Borrowed native world to initialize.
         * @param flags Existing native initialization flags, mapped by FWorldInitializationValues field order.
         */
        static void InitializeWorld(void* streamingContext, Terrain::Native::WorldHandle world, std::uint32_t flags);

        /** Retires the engine context owned by a private preview world after native cleanup and its render fence.
         * @param context Unused adapter context retained for the shared callback signature.
         * @param world Borrowed private preview world whose engine context is retired.
         */
        static void RetireWorldContext(void* context, Terrain::Native::WorldHandle world);

        /** Updates components in a borrowed world with the original Unreal update arguments.
         * @param context Unused adapter context retained for the shared callback signature.
         * @param world Borrowed native world whose components are updated.
         * @param rerunConstructionScripts Forwards Unreal's construction-script update flag.
         * @param currentLevelOnly Forwards Unreal's current-level-only update flag.
         * @param contextObject Optional borrowed component-registration context.
         */
        static void UpdateWorldComponents(void* context, Terrain::Native::WorldHandle world,
            bool rerunConstructionScripts, bool currentLevelOnly, void* contextObject);

        /** Reports whether a borrowed directional component has its authored atmosphere-sun flag enabled.
         * @param context Unused adapter context retained for the shared callback signature.
         * @param light Borrowed directional-light component to inspect.
         * @return True only when Unreal marks the component as an atmosphere sun.
         */
        static bool IsAtmosphericSun(void* context, Terrain::Native::ObjectHandleBase light);

        /** Formats native identities and lighting state into the existing diagnostic detail string.
         * @param context Unused adapter context retained for the shared callback signature.
         * @param world Borrowed private world containing the candidate.
         * @param level Borrowed level containing the actor.
         * @param actor Borrowed candidate owner actor.
         * @param component Borrowed directional-light component to describe.
         * @param exclusivelyPrivate Whether shared ownership checks found exclusive private-world ownership.
         * @param registered Whether the component is registered.
         * @param renderState Whether the component has a created render state.
         * @param detail Receives the formatted diagnostic fields.
         * @return True when all required native objects were available and formatted.
         */
        static bool FormatDirectionalDiagnostic(void* context, Terrain::Native::WorldHandle world,
            Terrain::Native::ObjectHandleBase level, Terrain::Native::ObjectHandleBase actor,
            Terrain::Native::ObjectHandleBase component, bool exclusivelyPrivate,
            bool registered, bool renderState, std::string& detail);

        /** Copies one native cell's neutral spatial facts and forwards them without retaining the cell. */
        static bool CopyRuntimeGridCellMetadata(const void* cell,
            Terrain::Native::NativeNameIdentity gridName, double cellSize,
            Terrain::Native::PrivateWorldAccess::RuntimeGridCellVisitor visitor,
            void* visitorContext, std::size_t& cellCount);
#endif

        /** Populates reusable world queries without changing the caller's context. */
        static void PopulateWorldOperations(Terrain::Native::WorldAccess& access);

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

#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
        /** Resolves the shared directional-light component class for host policy. */
        static Terrain::Native::ClassHandle ResolveDirectionalLightClass(void* context);

        /** Sets directional-light visibility and optionally propagates it to children. */
        static void SetDirectionalLightVisibility(void* context,
            Terrain::Native::ObjectHandleBase light, bool visible, bool propagateToChildren);

        /** Sets the native directional-light intensity in Unreal's configured units. */
        static void SetDirectionalLightIntensity(void* context,
            Terrain::Native::ObjectHandleBase light, float intensity);
#endif

#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
        /** Begins deferred construction of the requested actor in the supplied private world. */
        static Terrain::Native::ObjectHandleBase BeginDeferredActorSpawn(void* context,
            Terrain::Native::WorldHandle world, Terrain::Native::ClassHandle actorClass);

        /** Completes construction of one actor returned by BeginDeferredActorSpawn. */
        static Terrain::Native::ObjectHandleBase FinishActorSpawning(void* context,
            Terrain::Native::ObjectHandleBase actor);

        /** Creates one UObject of the requested class under its supplied outer. */
        static Terrain::Native::ObjectHandleBase SpawnObject(void* context,
            Terrain::Native::ClassHandle nativeClass, Terrain::Native::ObjectHandleBase outer);

        /** Returns the current root component of one native actor. */
        static Terrain::Native::ObjectHandleBase GetActorRootComponent(void* context,
            Terrain::Native::ObjectHandleBase actor);

        /** Assigns one existing scene component as the native actor root. */
        static void SetActorRootComponent(void* context, Terrain::Native::ObjectHandleBase actor,
            Terrain::Native::ObjectHandleBase rootComponent);

        /** Moves a scene component to the supplied world position in centimeters. */
        static void SetSceneComponentWorldPosition(void* context,
            Terrain::Native::ObjectHandleBase component, const std::array<double, 3>& position);

        /** Verifies the component reached the supplied world position. */
        static bool IsSceneComponentAtWorldPosition(void* context,
            Terrain::Native::ObjectHandleBase component, const std::array<double, 3>& position);

        /** Registers one component with its supplied native world. */
        static void RegisterComponent(void* context, Terrain::Native::ObjectHandleBase component,
            Terrain::Native::WorldHandle world);

        /** Enables or disables the native streaming source component. */
        static void SetStreamingSourceEnabled(void* context,
            Terrain::Native::ObjectHandleBase source, bool enabled);

        /** Selects the native Activated streaming-source target state. */
        static void SetStreamingSourceActivatedTarget(void* context,
            Terrain::Native::ObjectHandleBase source);

        /** Reports completion of the native streaming source component. */
        static bool IsStreamingSourceComplete(void* context,
            Terrain::Native::ObjectHandleBase source);

        /** Reports whether required public actor and streaming-source classes are available. */
        static bool SourceConstructionAvailable(void* context);

        /** Copies world-space cell bounds through the public runtime-cell API. */
        static bool ReadRuntimeCellBounds(void* context, Terrain::Native::ObjectHandleBase cell,
            Terrain::Native::RuntimeCellBounds& bounds);

        /** Copies native runtime grid names, cell/loading settings and per-cell bounds for shared resolution. */
        static bool EnumerateRuntimeGridCells(void* context, Terrain::Native::ObjectHandleBase runtimeHash,
            Terrain::Native::PrivateWorldAccess::RuntimeGridCellVisitor visitor,
            void* visitorContext, std::size_t& cellCount);

        /** Reads the cell's effective wanted state within one supplied streaming context. */
        static Terrain::Native::RuntimeCellEffectiveState GetRuntimeCellEffectiveState(void* context,
            Terrain::Native::ObjectHandleBase cell, void* streamingContext);

        /** Visits native spatial query candidates while their query and world context remain alive. */
        static bool QueryRuntimeCellCandidatesNative(void* context, Terrain::Native::WorldHandle world,
            Terrain::Native::ObjectHandleBase streamingPolicy,
            const Terrain::Native::RuntimeCellQueryDescription& query,
            Terrain::Native::PrivateWorldAccess::RuntimeCellCandidateVisitor visitor,
            void* visitorContext, std::size_t& candidateCount);

        /** Reads the native global World Partition HLOD enablement state. */
        static bool IsHlodEnabled(void* context);

        /** Constructs a render fence in storage owned by private-world capture policy. */
        static void ConstructFence(void* context, void* storage);

        /** Destroys a render fence at its established retirement point. */
        static void DestroyFence(void* context, void* storage);

        /** Enqueues a render-thread fence after previously submitted cleanup work. */
        static void BeginFence(void* context, void* storage);

        /** Polls one render fence without waiting. */
        static bool PollFence(void* context, const void* storage);

        /** Waits for a render fence using the caller's existing shutdown policy. */
        static void WaitFence(void* context, const void* storage, bool flush);
#endif

#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
        /** Resolves the exact native actor base used for capture-owned actors. */
        static Terrain::Native::ClassHandle ResolveActorClass(void* context);

        /** Resolves the exact native scene-component base used for capture components. */
        static Terrain::Native::ClassHandle ResolveSceneComponentClass(void* context);

        /** Resolves the native World Partition streaming-source component class. */
        static Terrain::Native::ClassHandle ResolveStreamingSourceComponentClass(void* context);

        /** Resolves the exact native world base used for capture-world operations. */
        static Terrain::Native::ClassHandle ResolveWorldClass(void* context);

        /** Resolves the native two-dimensional texture render-target class. */
        static Terrain::Native::ClassHandle ResolveRenderTargetClass(void* context);

        /** Resolves Niagara's native particle-system component class. */
        static Terrain::Native::ClassHandle ResolveNiagaraComponentClass(void* context);

        /** Reports whether one borrowed Niagara component is active. */
        static bool IsNiagaraComponentActive(void* context, Terrain::Native::ObjectHandleBase component);

        /** Returns the component's borrowed Niagara system asset. */
        static Terrain::Native::ObjectHandleBase GetNiagaraComponentAsset(
            void* context, Terrain::Native::ObjectHandleBase component);

        /** Advances one Niagara component by its requested tick count and delta. */
        static void AdvanceNiagaraComponent(void* context, Terrain::Native::ObjectHandleBase component,
            std::int32_t stepCount, float tickDeltaSeconds);

        /** Reports whether the Niagara system has both system scripts. */
        static bool HasNiagaraSystemScripts(void* context, Terrain::Native::ObjectHandleBase asset);

        /** Returns the Niagara system's emitter-handle count. */
        static std::uint32_t GetNiagaraEmitterCount(void* context, Terrain::Native::ObjectHandleBase asset);

        /** Copies one emitter handle's identity, selected version, enabled state and mode. */
        static bool ReadNiagaraEmitterHandle(void* context, Terrain::Native::ObjectHandleBase asset,
            std::uint32_t index, Terrain::Native::NiagaraEmitterHandleFacts& facts);

        /** Returns the number of authored versions on one borrowed Niagara emitter. */
        static std::uint32_t GetNiagaraVersionDataCount(void* context,
            Terrain::Native::ObjectHandleBase emitter);

        /** Copies one emitter version's script availability and simulation target. */
        static bool ReadNiagaraVersionData(void* context, Terrain::Native::ObjectHandleBase emitter,
            std::uint32_t index, Terrain::Native::NiagaraEmitterVersionFacts& facts);

        /** Copies the Niagara system's authored fixed-tick settings. */
        static void ReadNiagaraTickSettings(void* context, Terrain::Native::ObjectHandleBase asset,
            Terrain::Native::NiagaraTickSettings& settings);

        /** Compares a native class path with the exact requested engine name. */
        static bool HasClassFullName(void* context, Terrain::Native::ClassHandle nativeClass,
            const char* fullName);

        /** Checks a borrowed object against one supplied native base class. */
        static bool IsA(void* context, Terrain::Native::ObjectHandleBase object,
            Terrain::Native::ClassHandle baseClass);

        /** Adds the requested object flags to one existing native object. */
        static void SetObjectFlags(void* context, Terrain::Native::ObjectHandleBase object,
            std::uint32_t flags);

        /** Applies mip, UAV, gamma and clear-color configuration to one render target. */
        static void SetRenderTargetProperties(void* context, Terrain::Native::ObjectHandleBase target,
            bool autoGenerateMips, bool supportsUav, float targetGamma,
            const std::array<float, 4>& clearColor);

        /** Initializes the target resource with the selected native pixel format and gamma mode. */
        static void InitializeRenderTarget(void* context, Terrain::Native::ObjectHandleBase target,
            std::uint32_t width, std::uint32_t height,
            Terrain::Native::TerrainRenderTargetFormat format, bool forceLinearGamma);

        /** Places the neutral scene component at the capture's requested world position. */
        static void SetCaptureComponentTransform(void* context,
            Terrain::Native::ObjectHandleBase component, const std::array<double, 3>& position);

        /** Reports whether scene-capture and render-target native classes are available. */
        static bool CaptureBindingsAvailable(void* context);

        /** Unregisters one capture component from its native world. */
        static void UnregisterComponent(void* context, Terrain::Native::ObjectHandleBase component);

        /** Destroys one capture-owned actor component and applies the requested child policy. */
        static void DestroyComponent(void* context, Terrain::Native::ObjectHandleBase component,
            bool promoteChildren);

        /** Destroys the supplied actor while preserving the explicit level-modification choice. */
        static bool DestroyActor(void* context, Terrain::Native::ObjectHandleBase actor,
            bool shouldModifyLevel, bool shouldDestroyComponents);
#endif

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
        /** Adapts the level state operation to the native callback signature. */
        static bool ReadLevelStateCallback(void* context, Terrain::Native::ObjectHandleBase level,
            bool includeReadinessState, bool includeActorInitializationState,
            Terrain::Native::PrivateWorldAccess::BasicLevelState& state);

        /** Adapts the teardown observation to the native callback signature. */
        static bool IsWorldTearingDownCallback(void* context, Terrain::Native::WorldHandle world);

        /** Adapts the component state operation to the native callback signature. */
        static bool ReadComponentStateCallback(void* context, Terrain::Native::ObjectHandleBase component,
            bool includeRenderState, bool renderStateWhenUnregistered,
            Terrain::Native::PrivateWorldAccess::BasicComponentState& state);

        /** Adapts the component owner query to the native callback signature. */
        static Terrain::Native::ObjectHandleBase GetComponentOwnerCallback(
            void* context, Terrain::Native::ObjectHandleBase component);

        /** Adapts actor initialization observation to the native callback signature. */
        static bool IsActorInitializedCallback(void* context, Terrain::Native::ObjectHandleBase actor);

        /** Adapts component initialization observation to the native callback signature. */
        static bool HasComponentBeenInitializedCallback(void* context,
            Terrain::Native::ObjectHandleBase component);

        /** Adapts template and archetype observation to the native callback signature. */
        static bool IsTemplateOrArchetypeCallback(void* context, Terrain::Native::ObjectHandleBase object);

        /** Adapts synchronous level actor enumeration to the native callback signature. */
        static bool EnumerateLevelActorsCallback(void* context, Terrain::Native::ObjectHandleBase level,
            Terrain::Native::PrivateWorldAccess::ActorVisitor visitor, void* visitorContext);

        /** Adapts synchronous actor component enumeration to the native callback signature. */
        static bool EnumerateActorComponentsCallback(void* context, Terrain::Native::ObjectHandleBase actor,
            Terrain::Native::PrivateWorldAccess::ComponentVisitor visitor, void* visitorContext);

        /** Adapts target grid replacement to the native callback signature. */
        static void ReplaceStreamingSourceTargetGridsCallback(void* context,
            Terrain::Native::ObjectHandleBase source, const Terrain::Native::NativeNameIdentity* targetGrids,
            std::size_t targetGridCount);

        /** Adapts streaming shape replacement to the native callback signature. */
        static void ReplaceStreamingSourceShapeCallback(void* context,
            Terrain::Native::ObjectHandleBase source, bool useGridLoadingRange, float radius);

        /** Adapts include behavior configuration to the native callback signature. */
        static void SetStreamingSourceIncludeBehaviorCallback(void* context,
            Terrain::Native::ObjectHandleBase source);

        /** Adapts source enablement to the native callback signature. */
        static void EnableStreamingSourceCallback(void* context, Terrain::Native::ObjectHandleBase source);

        /** Adapts source enablement observation to the native callback signature. */
        static bool IsStreamingSourceEnabledCallback(void* context, Terrain::Native::ObjectHandleBase source);

        /** Adapts directional light intensity observation to the native callback signature. */
        static float GetDirectionalLightIntensityCallback(void* context,
            Terrain::Native::ObjectHandleBase light);

        /** Adapts directional light visibility observation to the native callback signature. */
        static bool IsDirectionalLightVisibleCallback(void* context, Terrain::Native::ObjectHandleBase light);

        /** Adapts runtime cell HLOD observation to the native callback signature. */
        static bool IsRuntimeCellHlodCallback(void* context, Terrain::Native::ObjectHandleBase cell);

        /** Adapts synchronous runtime cell field enumeration to the native callback signature. */
        static bool EnumerateRuntimeCellFieldsCallback(void* context,
            Terrain::Native::ObjectHandleBase cell,
            Terrain::Native::PrivateWorldAccess::RuntimeCellFieldVisitor visitor, void* visitorContext);

        /** Adapts runtime cell property facts observation to the native callback signature. */
        static bool ReadRuntimeCellPropertyFactsCallback(void* context, void* field,
            Terrain::Native::RuntimeCellPropertyFacts& facts);

        /** Adapts accepted runtime cell object property access to the native callback signature. */
        static Terrain::Native::ObjectHandleBase GetRuntimeCellPropertyObjectCallback(void* context,
            Terrain::Native::ObjectHandleBase cell, void* property);

        /** Adapts runtime cell package name observation to the native callback signature. */
        static Terrain::Native::NativeNameIdentity GetRuntimeCellPackageNameCallback(
            void* context, Terrain::Native::ObjectHandleBase cell);

        /** Adapts the persistent level query to the native callback signature. */
        static Terrain::Native::ObjectHandleBase GetPersistentLevelCallback(
            void* context, Terrain::Native::WorldHandle world);

        /** Adapts the outer UObject query to the native callback signature. */
        static Terrain::Native::ObjectHandleBase GetOuterCallback(
            void* context, Terrain::Native::ObjectHandleBase object);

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

#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
        /** Registers an engine context for the validated borrowed streaming world. */
        static void AssociateStreamingWorldContext(Terrain::Native::WorldHandle world);
#endif

#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
        /** Describes a borrowed IWorldPartitionCell during the synchronous native query. */
        static Terrain::Native::RuntimeCellCandidate DescribeRuntimeCellCandidate(const void* candidate);
#endif

        /** Prevents construction of this stateless adapter. */
        UnrealPrivateWorldAdapter() = delete;
    };
}
