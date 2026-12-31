// Declares consumer-owned UBT operations for MiniMapLib Building capture.
#pragma once

#include <MiniMapLib/Services/Map/Buildings/BuildingMapNativeIntegration.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace MiniMapLib::Adapters::Unreal::Building
{
    /** Owns one stable callback context and the resolved reflected capture field layout. */
    class UnrealBuildingCaptureAdapter final
    {
    public:
        /** Supplies narrow consumer-owned hooks around existing generic adapter operations. */
        struct HostSpecialization final
        {
            using BeforeWorldInitialization = bool (*)(void* context, void* world);
            using AfterWorldInitialization = bool (*)(void* context, void* world, bool initialized);
            using PrepareActor = bool (*)(void* context, void* actor);
            using GetActorBounds = bool (*)(void* context, const void* actor,
                double center[3], double extent[3]);
            using BeforeActorDestruction = bool (*)(void* context, void* actor);
            using AfterActorDestruction = bool (*)(void* context, void* actor, bool destroyed);
            using BeforeWorldCleanup = bool (*)(void* context, void* world);

            void* Context = nullptr;
            BeforeWorldInitialization BeforeInitializeWorld = nullptr;
            AfterWorldInitialization AfterInitializeWorld = nullptr;
            PrepareActor PrepareFinishedActor = nullptr;
            GetActorBounds AcquireActorBounds = nullptr;
            BeforeActorDestruction BeforeDestroyActor = nullptr;
            AfterActorDestruction AfterDestroyActor = nullptr;
            BeforeWorldCleanup RetireWorldManagers = nullptr;
        };

        /** Creates complete bindings and reports the first rejection. */
        static std::unique_ptr<UnrealBuildingCaptureAdapter> Create(std::string& failureReason,
            HostSpecialization specialization = {});

        /** Borrows the binding table while this adapter owner remains alive. */
        const Services::Map::Buildings::Capture::BuildingSpriteRendererBindings& GetBindings() const noexcept;

        /** Borrows the reflected field layout for publication to the shared renderer. */
        const Services::Map::Buildings::Capture::CaptureFieldOffsets& GetFieldOffsets() const noexcept;

        /** Prevents moving callback context addresses after table publication. */
        UnrealBuildingCaptureAdapter(const UnrealBuildingCaptureAdapter&) = delete;
        UnrealBuildingCaptureAdapter& operator=(const UnrealBuildingCaptureAdapter&) = delete;

        /** Retires the callback context after shared renderer shutdown has completed. */
        ~UnrealBuildingCaptureAdapter();

    private:
        struct State;

        /** Creates one stable context and complete native callback bindings. */
        explicit UnrealBuildingCaptureAdapter(HostSpecialization specialization);

        /** Resolves one ordinary native property offset by class and property name. */
        static bool ResolvePropertyOffset(void* classType, const wchar_t* propertyName,
            std::int32_t& output, std::string& failureReason);

        /** Resolves one packed boolean byte offset and its single-bit mask. */
        static bool ResolveBitField(void* classType, const wchar_t* propertyName,
            Services::Map::Buildings::Capture::CaptureFieldOffsets::ResolvedBitField& output,
            std::string& failureReason);

        /** Resolves nested tick capability bits relative to the actor component property. */
        static bool ResolveTickCapability(void* classType,
            Services::Map::Buildings::Capture::CaptureFieldOffsets::ResolvedBitField& output,
            std::string& failureReason);

        /** Resolves the full capture component and light property layout. */
        bool ResolveCaptureFieldOffsets(std::string& failureReason);

        /** Resolves the capture property array against the supplied native class owners. */
        static bool ResolveAllPropertyOffsets(void* actorComponent, void* sceneComponent,
            void* captureComponent, void* captureComponent2D, void* target, void* target2D,
            void* lightBase, void* directionalLight, std::array<std::int32_t,
            Services::Map::Buildings::Capture::CaptureFieldOffsets::PropertyCount>& output,
            std::string& failureReason);

        /** Resolves the packed capture and lighting flags against their native class owners. */
        static bool ResolveAllBitFields(void* actorComponent, void* captureComponent,
            void* captureComponent2D, void* target2D, void* lightBase, void* directionalLight, std::array<
            Services::Map::Buildings::Capture::CaptureFieldOffsets::ResolvedBitField,
            Services::Map::Buildings::Capture::CaptureFieldOffsets::BitFieldCount>& output,
            std::string& failureReason);

        /** Reports availability of the initialized native engine and shared readback operations. */
        static bool IsNativeAvailable(void* context);

        /** Reports the only supported thread for native UObject capture operations. */
        static bool IsNativeGameThread(void* context);

        /** Admits native GPU readback initialization after RHI and renderer startup. */
        static bool InitializeNativeCapture(void* context);

        /** Resolves one native object through Unreal's loaded object table. */
        static bool FindResidentObject(void* context, void* classType,
            const wchar_t* objectPath, bool exact, void** object);

        /** Applies Unreal class ancestry to borrowed native class objects. */
        static bool IsClassChildOf(void* context, void* childClass, void* parentClass);

        /** Creates one private UWorld with the supplied native initialization values. */
        static void* CreateWorld(void* context, std::int32_t worldType, bool transactional,
            bool nameIsNone, std::uintptr_t outer, bool shouldHandle,
            std::int32_t worldTypeForInitialization,
            const Services::Map::Buildings::Capture::BuildingWorldInitialization& values,
            bool createPhysicsScene);

        /** Initializes one created world through the shared native private-world adapter. */
        static void InitializeWorld(void* context, void* world,
            const Services::Map::Buildings::Capture::BuildingWorldInitialization& values);

        /** Applies the existing component update flags to one private world. */
        static void UpdateWorldComponents(void* context, void* world,
            bool reattach, bool updateCollision, void* contextObject);

        /** Cleans one private world using the shared service retirement arguments. */
        static void CleanupWorld(void* context, void* world, bool sessionEnded,
            bool cleanupResources, std::uintptr_t objectToModify);

        /** Creates one UObject of the requested resident class and outer. */
        static void* SpawnObject(void* context, void* objectClass, void* outer);

        /** Applies native object flags without changing class defaults. */
        static void SetObjectFlags(void* context, void* object, std::uint32_t flags);

        /** Retains a native object in the consumer context until paired release. */
        static void RetainObject(void* context, void* object);

        /** Releases the consumer's strong UObject reference after shared retirement. */
        static void ReleaseObject(void* context, void* object);

        /** Begins private-world actor construction with the requested transform policy. */
        static void* BeginDeferredActorSpawn(void* context, void* world, void* actorClass,
            const Services::Map::Buildings::Capture::BuildingActorSpawnTransform& transform,
            bool alwaysSpawn, bool multiplyWithRoot);

        /** Completes the deferred actor construction at its supplied transform. */
        static void* FinishActorSpawning(void* context, void* actor,
            const Services::Map::Buildings::Capture::BuildingActorSpawnTransform& transform,
            bool multiplyWithRoot);

        /** Copies actor bounds into neutral arrays without retaining native data. */
        static bool GetActorBounds(void* context, const void* actor,
            double center[3], double extent[3]);

        /** Destroys one private-world actor under the existing cleanup policy. */
        static bool DestroyActor(void* context, void* actor, bool netForce,
            bool shouldModifyLevel);

        /** Registers one capture component in its private world. */
        static void RegisterComponent(void* context, void* component,
            void* world, void* relativeTransform);

        /** Unregisters one capture component before its owner retires. */
        static void UnregisterComponent(void* context, void* component);

        /** Destroys one owned capture component with the requested child policy. */
        static void DestroyComponent(void* context, void* component, bool promoteChildren);

        /** Sets one capture rig component transform using neutral location and Euler values. */
        static void SetWorldLocationAndRotation(void* context, void* sceneComponent,
            const double location[3], const double rotationDegrees[3], bool sweep,
            void* sweepHitResult, bool teleport);

        /** Copies renderer-selected show flags into the live capture component. */
        static void SetShowFlagSettings(void* context, void* captureComponent,
            const Services::Map::Buildings::Capture::BuildingShowFlagSetting* settings,
            std::size_t count);

        /** Initializes one renderer-owned target using its requested image format. */
        static void InitializeRenderTarget(void* context, void* renderTarget,
            std::uint32_t width, std::uint32_t height, std::uint8_t format,
            bool forceLinearGamma);

        /** Returns the current render target resource for shared GPU readback acquisition. */
        static void* GetRenderTargetResource(void* context, void* renderTarget);

        /** Submits the existing component capture without waiting for GPU completion. */
        static void CaptureScene(void* context, void* captureComponent);

        /** Constructs one native render fence in shared renderer-owned storage. */
        static void ConstructRenderFence(void* context, void* storage);

        /** Begins the native fence after prior render submissions. */
        static void BeginRenderFence(void* context, void* storage, std::int32_t callsite);

        /** Polls completion of the native render fence without blocking. */
        static bool PollRenderFence(void* context, const void* storage);

        /** Waits for the native fence at the established shared retirement boundary. */
        static void WaitRenderFence(void* context, void* storage, bool processGameThreadTasks);

        /** Destroys one retired native fence. */
        static void DestroyRenderFence(void* context, void* storage);

        std::shared_ptr<State> _state;
        Services::Map::Buildings::Capture::CaptureFieldOffsets _fieldOffsets{};
        Services::Map::Buildings::Capture::BuildingSpriteRendererBindings _bindings{};
    };
}
