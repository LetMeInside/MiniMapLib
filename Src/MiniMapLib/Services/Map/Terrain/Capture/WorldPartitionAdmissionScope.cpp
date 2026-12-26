// Implements the exact private-world admission decision through opaque host bindings.
// It is dormant until an independently safe streaming owner and installed detour invoke it.
#include <MiniMapLib/Services/Map/Terrain/Capture/WorldPartitionAdmissionScope.h>
#include <exception>

namespace MiniMapLib::Services::Map::Terrain::Capture
{
    thread_local WorldPartitionAdmissionScope* WorldPartitionAdmissionScope::_current = nullptr;

    /** Opens admission only after validating and additionally retaining the exact private identity. */
    WorldPartitionAdmissionScope::WorldPartitionAdmissionScope(Native::WorldHandle worldHandle,
        Native::PackageHandle packageHandle, const std::uint64_t& generation, Native::WorldHandle sourceWorldHandle,
        const std::vector<Native::ClassHandle>& additionalSubsystemClasses,
        Native::ObjectOwnershipAccess objectOwnership, Native::WorldAccess worldAccess,
        Native::WorldPartitionAdmissionAccess admissionAccess, Native::RuntimeStateAccess runtimeState)
        : _world(worldHandle), _package(packageHandle),
          _objectOwnership(objectOwnership),
          _worldAccess(worldAccess),
          _admissionAccess(admissionAccess),
          _runtimeState(runtimeState),
          _currentGeneration(&generation), _generation(generation), _thread(std::this_thread::get_id())
    {
        const auto worldObject = Native::ObjectHandleBase::FromOpaque(_world.GetOpaque());
        const auto packageObject = Native::ObjectHandleBase::FromOpaque(_package.GetOpaque());
        const auto sourceWorldObject = Native::ObjectHandleBase::FromOpaque(sourceWorldHandle.GetOpaque());
        if (_current || !_generation || !CanAccessNativeObjects() || !_world || !_package ||
            !sourceWorldHandle || sourceWorldHandle == _world ||
            _worldAccess.GetOuter(_worldAccess.Context, sourceWorldObject) == packageObject ||
            !_admissionAccess.IsCurrentAndComplete ||
            !_admissionAccess.IsCurrentAndComplete(_admissionAccess.Context) ||
            !HasPrivateWorldAssociation())
            return;
        _targets.push_back({_admissionAccess.WorldPartitionSubsystemClass, {}});
        _targets.push_back({_admissionAccess.WorldPartitionHlodRuntimeSubsystemClass, {}});
        for (const auto subsystemClassHandle : additionalSubsystemClasses)
        {
            if (!subsystemClassHandle)
                return;
            for (const auto& target : _targets)
            {
                if (target.Class == subsystemClassHandle)
                    return;
            }
            _targets.push_back({subsystemClassHandle, {}});
        }
        for (auto& target : _targets)
        {
            target.DefaultObject = _admissionAccess.GetClassDefaultObject(
                _admissionAccess.Context, target.Class);
            if (!target.Class || !target.DefaultObject ||
                _admissionAccess.GetClass(_admissionAccess.Context, target.DefaultObject) != target.Class ||
                !_admissionAccess.IsClassDefaultObject(_admissionAccess.Context, target.DefaultObject) ||
                !_admissionAccess.IsA(_admissionAccess.Context, target.DefaultObject,
                    _admissionAccess.WorldSubsystemClass))
                return;
        }
        _objectOwnership.Retain(_objectOwnership.Context,
            worldObject);
        _objectOwnership.Retain(_objectOwnership.Context,
            packageObject);
        for (const auto& target : _targets)
            _objectOwnership.Retain(_objectOwnership.Context, target.DefaultObject);
        _current = this;
    }

    /** Closes admission before releasing the scope's extra world, package and CDO references. */
    WorldPartitionAdmissionScope::~WorldPartitionAdmissionScope()
    {
        if (_thread != std::this_thread::get_id())
            std::terminate();
        if (!IsOpen())
            return;
        if (!CanAccessNativeObjects())
            std::terminate();
        _current = nullptr;
        for (const auto& target : _targets)
            _objectOwnership.Release(_objectOwnership.Context, target.DefaultObject);
        _objectOwnership.Release(_objectOwnership.Context,
            Native::ObjectHandleBase::FromOpaque(_package.GetOpaque()));
        _objectOwnership.Release(_objectOwnership.Context,
            Native::ObjectHandleBase::FromOpaque(_world.GetOpaque()));
    }

    /** Reports successful opening on the constructing thread without consulting native objects. */
    bool WorldPartitionAdmissionScope::IsOpen() const noexcept
    {
        return _thread == std::this_thread::get_id() && _current == this;
    }

    /** Prevents removing the admission entry during its owning synchronous InitWorld scope. */
    bool WorldPartitionAdmissionScope::HasOpenScope() noexcept
    {
        return _current != nullptr;
    }

    /** Requires unchanged bindings, the game thread and no native GC/purge work. */
    bool WorldPartitionAdmissionScope::CanAccessNativeObjects() const noexcept
    {
        return _thread == std::this_thread::get_id() && _admissionAccess.IsCurrent &&
            _admissionAccess.IsCurrent(_admissionAccess.Context) &&
            _runtimeState.IsGameThread && _runtimeState.IsGameThread(_runtimeState.Context) &&
            _objectOwnership.Retain && _objectOwnership.Release &&
            _worldAccess.IsGameWorld && _worldAccess.IsPreviewWorld && _worldAccess.FindWorldInPackage &&
            _worldAccess.GetOuter && _worldAccess.HasNetworkDriver &&
            _worldAccess.HasDemoNetworkDriver && _worldAccess.HasOwningGameInstance &&
            _worldAccess.GetPersistentLevel && _worldAccess.GetLevelOwningWorld &&
            _worldAccess.GetWorldSettings && _worldAccess.GetWorldPartition &&
            _admissionAccess.GetClass && _admissionAccess.GetClassDefaultObject &&
            _admissionAccess.IsClassDefaultObject && _admissionAccess.IsA &&
            _admissionAccess.WorldPartitionSubsystemClass &&
            _admissionAccess.WorldPartitionHlodRuntimeSubsystemClass && _admissionAccess.WorldSubsystemClass &&
            _runtimeState.IsGarbageCollectingAndLocking &&
            !_runtimeState.IsGarbageCollectingAndLocking(_runtimeState.Context) &&
            _runtimeState.IsIncrementalPurgePending &&
            !_runtimeState.IsIncrementalPurgePending(_runtimeState.Context) &&
            _runtimeState.IsIncrementalReachabilityPending &&
            !_runtimeState.IsIncrementalReachabilityPending(_runtimeState.Context) &&
            _runtimeState.GetExitPurgeState &&
            _runtimeState.GetExitPurgeState(_runtimeState.Context) ==
                Native::RuntimeStateAccess::ExitPurgeState::Inactive;
    }

    /** Validates the root graph without transplanting partition objects or attaching gameplay state. */
    bool WorldPartitionAdmissionScope::HasPrivateWorldAssociation() const
    {
        const auto worldObject = Native::ObjectHandleBase::FromOpaque(_world.GetOpaque());
        const auto packageObject = Native::ObjectHandleBase::FromOpaque(_package.GetOpaque());
        if (!_worldAccess.IsGameWorld(_worldAccess.Context,
                _world) ||
            !_worldAccess.IsPreviewWorld(_worldAccess.Context,
                _world) ||
            _worldAccess.GetOuter(_worldAccess.Context, worldObject) != packageObject ||
            _worldAccess.FindWorldInPackage(_worldAccess.Context, _package) != _world ||
            _worldAccess.HasNetworkDriver(_worldAccess.Context, _world) ||
            _worldAccess.HasDemoNetworkDriver(_worldAccess.Context, _world) ||
            _worldAccess.HasOwningGameInstance(_worldAccess.Context, _world))
            return false;
        const auto level = _worldAccess.GetPersistentLevel(_worldAccess.Context, _world);
        if (!level || _worldAccess.GetOuter(_worldAccess.Context, level) != worldObject ||
            _worldAccess.GetLevelOwningWorld(_worldAccess.Context, level) != _world)
            return false;
        const auto settings = _worldAccess.GetWorldSettings(_worldAccess.Context, level);
        if (!settings || _worldAccess.GetOuter(_worldAccess.Context, settings) != level)
            return false;
        const auto partition = _worldAccess.GetWorldPartition(_worldAccess.Context, settings);
        return partition && _worldAccess.GetOuter(_worldAccess.Context,
            Native::ObjectHandleBase::FromOpaque(partition.GetOpaque())) == settings;
    }

    /** Admits only an exact target CDO and world while the retained session generation remains current. */
    bool WorldPartitionAdmissionScope::CanAdmit(Native::ObjectHandleBase subsystemDefaultHandle,
        Native::ObjectHandleBase outerHandle) const
    {
        const auto worldObject = Native::ObjectHandleBase::FromOpaque(_world.GetOpaque());
        if (!CanAccessNativeObjects() || *_currentGeneration != _generation || outerHandle != worldObject)
            return false;
        for (const auto& target : _targets)
        {
            if (subsystemDefaultHandle == target.DefaultObject &&
                _admissionAccess.GetClass(_admissionAccess.Context, subsystemDefaultHandle) == target.Class &&
                _admissionAccess.GetClassDefaultObject(_admissionAccess.Context, target.Class) ==
                    subsystemDefaultHandle &&
                _admissionAccess.IsClassDefaultObject(_admissionAccess.Context, subsystemDefaultHandle))
                return HasPrivateWorldAssociation();
        }
        return false;
    }

    /** Preserves unrelated and nested-world behavior through the supplied genuine original. */
    bool WorldPartitionAdmissionScope::Dispatch(Native::ObjectHandleBase subsystemDefault,
        Native::ObjectHandleBase outer, Native::SubsystemAdmissionOriginal original, void* originalContext)
    {
        if (ShouldAdmit(subsystemDefault, outer))
            return true;
        return original(originalContext, subsystemDefault, outer);
    }

    /** Reports the admission override without invoking a host-specific original-call mechanism. */
    bool WorldPartitionAdmissionScope::ShouldAdmit(Native::ObjectHandleBase subsystemDefault,
        Native::ObjectHandleBase outer)
    {
        return _current && _current->CanAdmit(subsystemDefault, outer);
    }
}
