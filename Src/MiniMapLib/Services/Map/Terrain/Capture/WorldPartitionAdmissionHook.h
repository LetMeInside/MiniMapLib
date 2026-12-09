// Owns one admission detour through the existing hook service under the engine's game-thread contract.
// Installation is explicit; the detour grants no exception without WorldPartitionAdmissionScope.
#pragma once
#if defined(MODLOADER_CLIENT_BUILD)
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h>
#include <atomic>
#include <cstdint>

namespace Services::Map::Terrain::Capture
{
    /** Owns at most one admission detour at a time and preserves its broker continuation.
     * Install and Stop run on the game thread outside subsystem initialization/detour execution.
     * The host supplies its established hook backend; this is not a generic concurrent-unload contract.
     */
    class WorldPartitionAdmissionHook final
    {
    public:
        /** Creates an inert hook owner without accessing the engine or loader. */
        WorldPartitionAdmissionHook() = default;
        /** Requires successful explicit stop before hook-service/native binding destruction. */
        ~WorldPartitionAdmissionHook();
        /** Keeps the backend handle and publication identity stationary. */
        WorldPartitionAdmissionHook(const WorldPartitionAdmissionHook&) = delete;
        /** Prevents replacing an owner while its detour can execute. */
        WorldPartitionAdmissionHook& operator=(const WorldPartitionAdmissionHook&) = delete;

        /** Installs only without active or uncertain ownership and validates the returned original; reports a rejection code.
         * No engine admission call may reenter this game-thread installation operation.
         */
        bool Install(Native::HookBackend backend, std::uintptr_t target, void* detourEntry,
            Native::SubsystemAdmissionOriginal invokeOriginal, Native::RuntimeStateAccess runtimeState,
            const Native::WorldPartitionAdmissionAccess& admission, const char** rejectionReason = nullptr);
        /** Removes on the game thread after all controlled scopes and detour entries have returned.
         * Success covers this engine admission entry only, not other callbacks/resources or DLL unload as a whole.
         */
        bool Stop();
        /** Reports installation/ownership debt that must keep this owner and plugin code alive. */
        bool HasRetirementDebt() const noexcept;
        /** Dispatches opaque SDK identities from the host's generated-signature detour entry. */
        static bool Dispatch(Native::ObjectHandleBase subsystemDefault, Native::ObjectHandleBase outer);

    private:
        /** Writes one static rejection code without allocation and returns false. */
        static bool RejectInstall(const char** rejectionReason, const char* reason) noexcept;
        /** Requires the game-thread, nonreentrant hook-change context and reports its first failed predicate. */
        static bool CanChangeHook(Native::RuntimeStateAccess runtimeState,
            const Native::WorldPartitionAdmissionAccess& admission,
            const char** rejectionReason = nullptr) noexcept;
        /** Classifies the backend installation result without changing its ownership/debt semantics. */
        static const char* FindInstallFailureReason(
            const Native::HookInstallResult& installation,
            std::uint64_t hookHandle) noexcept;
        /** Receives the broker continuation before Install returns to the game-thread caller. */
        static void PublishOriginal(void* owner, void* original) noexcept;
        /** Unwraps borrowed SDK object identities only at the host detour boundary. */
        static std::atomic<void*> _original;
        static Native::SubsystemAdmissionOriginal _invokeOriginal;
        static bool _installationActiveOrUncertain;
        static thread_local unsigned _entryDepth;
        Native::HookBackend _backend{};
        Native::RuntimeStateAccess _runtimeState{};
        Native::WorldPartitionAdmissionAccess _admissionAccess{};
        std::uintptr_t _target = 0;
        void* _detourEntry = nullptr;
        std::uint64_t _hookHandle = 0;
        bool _ownershipUncertain = false;
        bool _originalValidated = false;
    };
}
#endif
