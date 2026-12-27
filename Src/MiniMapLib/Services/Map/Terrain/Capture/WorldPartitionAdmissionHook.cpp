// Implements the narrow native admission hook lifecycle through the existing host hook backend.
// Its game-thread serialization follows subsystem collection creation, not a general hook-drain abstraction.
#include <MiniMapLib/Services/Map/Terrain/Capture/WorldPartitionAdmissionHook.h>
#include <MiniMapLib/Services/Map/Terrain/Capture/WorldPartitionAdmissionScope.h>
#include <MiniMapLib/Services/Log.h>
#include <cstdlib>
#include <exception>

namespace MiniMapLib::Services::Map::Terrain::Capture
{
    std::atomic<void*> WorldPartitionAdmissionHook::_original = nullptr;
    Native::SubsystemAdmissionOriginal WorldPartitionAdmissionHook::_invokeOriginal = nullptr;
    bool WorldPartitionAdmissionHook::_installationActiveOrUncertain = false;
    thread_local unsigned WorldPartitionAdmissionHook::_entryDepth = 0;

    /** Excludes detour/scope reentrancy and requires the native game-thread boundary. */
    bool WorldPartitionAdmissionHook::RejectInstall(const char** rejectionReason, const char* reason) noexcept
    {
        if (rejectionReason)
            *rejectionReason = reason;
        return false;
    }

    /** Excludes detour/scope reentrancy and requires the native game-thread boundary. */
    bool WorldPartitionAdmissionHook::CanChangeHook(Native::RuntimeStateAccess runtimeState,
        const Native::WorldPartitionAdmissionAccess& admission, const char** rejectionReason) noexcept
    {
        if (rejectionReason)
            *rejectionReason = nullptr;
        if (!admission.IsCurrent || !admission.IsCurrent(admission.Context) || !runtimeState.IsGameThread)
            return RejectInstall(rejectionReason, "native-game-thread-binding-unavailable");
        if (!runtimeState.IsGameThread(runtimeState.Context))
            return RejectInstall(rejectionReason, "not-on-native-game-thread");
        if (_entryDepth)
            return RejectInstall(rejectionReason, "admission-hook-detour-reentrant");
        if (WorldPartitionAdmissionScope::HasOpenScope())
            return RejectInstall(rejectionReason, "admission-scope-already-open");
        return true;
    }

    /** Maps the existing hook backend result to one stable diagnostic without changing ownership. */
    const char* WorldPartitionAdmissionHook::FindInstallFailureReason(
        const Native::HookInstallResult& installation,
        std::uint64_t hookHandle) noexcept
    {
        if (installation.State == Native::HookInstallState::Rejected)
            return "hook-backend-rejected-installation";
        if (installation.State == Native::HookInstallState::BackendUnknown)
            return "hook-backend-ownership-uncertain";
        if (!installation.StatusSucceeded)
            return "hook-backend-returned-error";
        if (installation.State != Native::HookInstallState::Active)
            return "hook-backend-not-active";
        if (!hookHandle)
            return "hook-backend-returned-no-handle";
        return nullptr;
    }

    /** Makes the broker continuation callable before the serialized caller may create any world. */
    void WorldPartitionAdmissionHook::PublishOriginal(void* owner, void* original) noexcept
    {
        auto* self = static_cast<WorldPartitionAdmissionHook*>(owner);
        if (!self || !self->_target || !self->_detourEntry || !original ||
            original == self->_detourEntry || original == reinterpret_cast<void*>(self->_target))
            return;
        _original.store(original, std::memory_order_release);
        self->_originalValidated = true;
    }

    /** Installs only without current/uncertain ownership; uncertainty remains retirement debt. */
    bool WorldPartitionAdmissionHook::Install(Native::HookBackend backend, std::uintptr_t target,
        void* detourEntry, Native::SubsystemAdmissionOriginal invokeOriginal,
        Native::RuntimeStateAccess runtimeState,
        const Native::WorldPartitionAdmissionAccess& admission, const char** rejectionReason)
    {
        if (rejectionReason)
            *rejectionReason = nullptr;
        if (!CanChangeHook(runtimeState, admission, rejectionReason))
            return false;
        if (_installationActiveOrUncertain)
            return RejectInstall(rejectionReason, "admission-hook-already-active-or-uncertain");
        if (!admission.IsCurrentAndComplete || !admission.IsCurrentAndComplete(admission.Context) ||
            !target || !detourEntry || !invokeOriginal || !backend.Context || !backend.Install || !backend.Remove)
            return RejectInstall(rejectionReason, "capture-admission-bindings-incomplete");
        _runtimeState = runtimeState;
        _admissionAccess = admission;
        _installationActiveOrUncertain = true;
        _originalValidated = false;
        _target = target;
        _detourEntry = detourEntry;
        _invokeOriginal = invokeOriginal;
        _backend = backend;
        const Native::DetourRequest detour{
            _target, _detourEntry, &PublishOriginal, this};
        _ownershipUncertain = true;
        Native::HookInstallResult installation{};
        try
        {
            installation = _backend.Install(_backend.Context, detour);
        }
        catch (const std::exception& exception)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "World Partition admission hook installation failed, operation = BackendInstall, target = %llu, reason = %s",
                static_cast<unsigned long long>(target), exception.what());
            return RejectInstall(rejectionReason, "hook-backend-threw-during-installation");
        }
        catch (...)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "World Partition admission hook installation failed, operation = BackendInstall, target = %llu, reason = unknown exception",
                static_cast<unsigned long long>(target));
            return RejectInstall(rejectionReason, "hook-backend-threw-during-installation");
        }
        _hookHandle = installation.Handle;
        const bool rejectedWithoutOwnership =
            installation.State == Native::HookInstallState::Rejected &&
            !_hookHandle && !_originalValidated;
        _ownershipUncertain = installation.State == Native::HookInstallState::BackendUnknown ||
            (installation.State == Native::HookInstallState::Active && !_hookHandle) ||
            (installation.State == Native::HookInstallState::Rejected && !rejectedWithoutOwnership);
        if (rejectedWithoutOwnership)
            _installationActiveOrUncertain = false;
        const auto* installationFailure = FindInstallFailureReason(installation, _hookHandle);
        if (installationFailure)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "World Partition admission hook installation failed, operation = BackendInstall, target = %llu, hookHandle = %llu, installState = %u, statusSucceeded = %u, reason = %s",
                static_cast<unsigned long long>(target), static_cast<unsigned long long>(_hookHandle),
                static_cast<unsigned>(installation.State), installation.StatusSucceeded ? 1u : 0u,
                installationFailure);
            return RejectInstall(rejectionReason, installationFailure);
        }
        if (!_originalValidated)
        {
            const bool stopped = Stop();
            return RejectInstall(rejectionReason, stopped
                ? "hook-original-continuation-invalid"
                : "hook-original-continuation-invalid-retirement-unacknowledged");
        }
        return true;
    }

    /** Stops only at a nonreentrant game-thread boundary; the broker's continuation remains allocated. */
    bool WorldPartitionAdmissionHook::Stop()
    {
        if (!HasRetirementDebt())
            return true;
        if (!CanChangeHook(_runtimeState, _admissionAccess) ||
            !_backend.Context || !_backend.Remove || _ownershipUncertain)
            return false;
        const auto removal = _backend.Remove(_backend.Context, _hookHandle);
        if (!removal.StatusSucceeded || !removal.RequestReturned)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "World Partition admission hook removal failed, operation = BackendRemove, hookHandle = %llu, statusSucceeded = %u, requestReturned = %u",
                static_cast<unsigned long long>(_hookHandle), removal.StatusSucceeded ? 1u : 0u,
                removal.RequestReturned ? 1u : 0u);
            _ownershipUncertain = true;
            return false;
        }
        _hookHandle = 0;
        _backend = {};
        _target = 0;
        _detourEntry = nullptr;
        _installationActiveOrUncertain = false;
        return true;
    }

    /** Reports backend debt independently of whether exceptional admission is currently open. */
    bool WorldPartitionAdmissionHook::HasRetirementDebt() const noexcept
    {
        return _hookHandle || _ownershipUncertain;
    }

    /** Tracks reentrancy on the engine admission thread and preserves original exceptions/return values. */
    bool WorldPartitionAdmissionHook::Dispatch(Native::ObjectHandleBase subsystemDefault,
        Native::ObjectHandleBase outer)
    {
        const auto original = _original.load(std::memory_order_acquire);
        if (!original || !_invokeOriginal)
            std::abort();
        ++_entryDepth;
        try
        {
            const bool result = WorldPartitionAdmissionScope::Dispatch(
                subsystemDefault, outer, _invokeOriginal, original);
            --_entryDepth;
            return result;
        }
        catch (...)
        {
            --_entryDepth;
            throw;
        }
    }

    /** Does not silently discard an installed hook or claim that uncertain backend removal succeeded. */
    WorldPartitionAdmissionHook::~WorldPartitionAdmissionHook()
    {
        if (HasRetirementDebt())
            std::terminate();
    }
}

namespace MiniMapLib::Services::Map::Terrain::Native
{
    bool TerrainAdmissionDispatcher::Dispatch(ObjectHandleBase subsystemDefault, ObjectHandleBase outer)
    {
        return Capture::WorldPartitionAdmissionHook::Dispatch(subsystemDefault, outer);
    }
}
