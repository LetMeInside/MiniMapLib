// Uses the normal native partition uninitializer while retaining owners for later asynchronous drainage.
// This is an early registration boundary, not world cleanup, a global GC manager or a completion shortcut.
#if defined(MODLOADER_CLIENT_BUILD)
#include <MiniMapLib/Services/Map/Terrain/Capture/WorldPartitionUnregistration.h>
#include <MiniMapLib/Services/Map/Terrain/Capture/WorldPartitionEnumeration.h>
#include <algorithm>

namespace Services::Map::Terrain::Capture
{
    thread_local bool WorldPartitionUnregistration::_active = false;

    /** References partition handles only for the duration of the synchronous native call. */
    struct WorldPartitionUnregistration::EnumerationState final
    {
        std::vector<Native::WorldPartitionHandle>& Partitions;
        std::vector<Native::ObjectHandleBase>& NativeOwners;
        const Native::ObjectOwnershipAccess& Ownership;
    };

    /** Preserves collection-before-mutation and publishes each partition's native retention. */
    bool WorldPartitionUnregistration::CollectPartition(void* context, Native::WorldPartitionHandle partitionHandle)
    {
        auto& state = *static_cast<EnumerationState*>(context);
        state.Partitions.push_back(partitionHandle);
        RetainOwner(state.Ownership,
            Native::ObjectHandleBase::FromOpaque(partitionHandle.GetOpaque()), state.NativeOwners);
        return true;
    }

    /** Preserves the native early-stop observation used for final empty-registration verification. */
    bool WorldPartitionUnregistration::ObservePartition(void* context, Native::WorldPartitionHandle)
    {
        *static_cast<bool*>(context) = false;
        return false;
    }

    /** Publishes retention ownership before any native call that can advance partition teardown. */
    void WorldPartitionUnregistration::RetainOwner(const Native::ObjectOwnershipAccess& ownership,
        Native::ObjectHandleBase object,
        std::vector<Native::ObjectHandleBase>& nativeOwners)
    {
        if (object && std::find(nativeOwners.begin(), nativeOwners.end(), object) == nativeOwners.end())
        {
            nativeOwners.push_back(object);
            ownership.Retain(ownership.Context, object);
        }
    }

    /** Copies SDK partition pointers through the synchronous bridge and retains them in the session pool. */
    std::vector<Native::WorldPartitionHandle> WorldPartitionUnregistration::CollectPartitions(
        const Native::WorldPartitionAccess& access, Native::WorldPartitionSubsystemHandle subsystem,
        std::vector<Native::ObjectHandleBase>& nativeOwners,
        const Native::ObjectOwnershipAccess& ownership)
    {
        std::vector<Native::WorldPartitionHandle> partitions;
        EnumerationState state{partitions, nativeOwners, ownership};
        WorldPartitionEnumeration::ForEach(access, subsystem, &CollectPartition, &state);
        return partitions;
    }

    /** Calls normal native uninitialization, which joins prior policy work before broadcasting removal. */
    void WorldPartitionUnregistration::UnregisterPartitions(const Native::WorldPartitionAccess& access,
        const std::vector<Native::WorldPartitionHandle>& partitions, Native::WorldPartitionHandle root)
    {
        for (const auto partition : partitions)
        {
            if (partition != root && access.IsInitialized(access.Context, partition))
                access.Uninitialize(access.Context, partition);
        }
        if (root && access.IsInitialized(access.Context, root))
            access.Uninitialize(access.Context, root);
    }

    /** A successful native return plus an empty registration inventory closes the GC snapshot boundary. */
    bool WorldPartitionUnregistration::IsRegistrationEmpty(const Native::WorldPartitionAccess& access,
        Native::WorldPartitionSubsystemHandle subsystem)
    {
        bool empty = true;
        WorldPartitionEnumeration::ForEach(access, subsystem, &ObservePartition, &empty);
        return empty;
    }

    /** Retains the graph, suppresses only private demand, then acknowledges registration rather than final retirement. */
    bool WorldPartitionUnregistration::Unregister(const Native::WorldPartitionAccess& access,
        const Native::WorldPartitionAdmissionAccess& admission,
        const Native::ObjectOwnershipAccess& ownership, const Native::WorldAccess& worldAccess,
        const Native::RuntimeStateAccess& runtimeState, Native::WorldHandle world,
        Native::ObjectHandleBase source, std::vector<Native::ObjectHandleBase>& nativeOwners)
    {
        if (_active || !admission.IsCurrentAndComplete ||
            !admission.IsCurrentAndComplete(admission.Context) || !runtimeState.IsGameThread ||
            !runtimeState.IsGameThread(runtimeState.Context) || !runtimeState.IsGarbageCollectingAndLocking ||
            !worldAccess.IsGameWorld || !worldAccess.IsPreviewWorld ||
            !worldAccess.HasNetworkDriver || !worldAccess.HasOwningGameInstance ||
            !worldAccess.GetPersistentLevel || !worldAccess.GetWorldSettings ||
            !worldAccess.GetWorldPartition || !worldAccess.GetWorldSubsystem ||
            !worldAccess.GetOuter || !worldAccess.GetComponentOwner ||
            !worldAccess.GetStreamingLevelCount || !worldAccess.GetConsiderationLevelCount ||
            !worldAccess.ForceUnload ||
            !access.IsInitialized || !access.Enumerate || !access.Uninitialize ||
            !access.GetStreamingPolicy || !access.GetDataLayerManager ||
            !access.GetExternalDataLayerManager || !access.DisableStreamingSource ||
            !access.UnregisterStreamingSource || !world ||
            !worldAccess.IsGameWorld(worldAccess.Context, world) ||
            !worldAccess.IsPreviewWorld(worldAccess.Context, world) ||
            worldAccess.HasNetworkDriver(worldAccess.Context, world) ||
            worldAccess.HasOwningGameInstance(worldAccess.Context, world) ||
            runtimeState.IsGarbageCollectingAndLocking(runtimeState.Context))
            return false;
        const auto persistentLevel = worldAccess.GetPersistentLevel(worldAccess.Context, world);
        if (!persistentLevel)
            return false;
        const auto settings = worldAccess.GetWorldSettings(worldAccess.Context, persistentLevel);
        if (!settings)
            return false;
        const auto subsystemObject = worldAccess.GetWorldSubsystem(worldAccess.Context, world,
            admission.WorldPartitionSubsystemClass);
        const auto worldObject = Native::ObjectHandleBase::FromOpaque(world.GetOpaque());
        if (!subsystemObject)
        {
            // Failed admission skips native partition initialization and its subsystem-owned registration.
            const auto rootHandle = worldAccess.GetWorldPartition(worldAccess.Context, settings);
            return !source && rootHandle && !access.IsInitialized(access.Context, rootHandle) &&
                !access.GetStreamingPolicy(access.Context, rootHandle) &&
                !access.GetDataLayerManager(access.Context, rootHandle) &&
                !access.GetExternalDataLayerManager(access.Context, rootHandle) &&
                worldAccess.GetStreamingLevelCount(worldAccess.Context, world) == 0 &&
                worldAccess.GetConsiderationLevelCount(worldAccess.Context, world) == 0;
        }
        const auto subsystem = Native::WorldPartitionSubsystemHandle::FromOpaque(subsystemObject.GetOpaque());
        const auto actor = source ? worldAccess.GetComponentOwner(worldAccess.Context, source) :
            Native::ObjectHandleBase{};
        if (worldAccess.GetOuter(worldAccess.Context, subsystemObject) != worldObject ||
            (source && (!actor || worldAccess.GetOuter(worldAccess.Context, actor) != persistentLevel)))
            return false;
        RetainOwner(ownership, worldObject, nativeOwners);
        RetainOwner(ownership, worldAccess.GetOuter(worldAccess.Context, worldObject), nativeOwners);
        RetainOwner(ownership, subsystemObject, nativeOwners);
        RetainOwner(ownership, source, nativeOwners);
        RetainOwner(ownership, actor, nativeOwners);
        _active = true;
        try
        {
            if (source)
            {
                access.DisableStreamingSource(access.Context, source);
                access.UnregisterStreamingSource(access.Context, source);
            }
            auto partitions = CollectPartitions(access, subsystem, nativeOwners, ownership);
            worldAccess.ForceUnload(worldAccess.Context, world, true);
            const auto currentLevel = worldAccess.GetPersistentLevel(worldAccess.Context, world);
            const auto currentSettings = worldAccess.GetWorldSettings(worldAccess.Context, currentLevel);
            const auto root = worldAccess.GetWorldPartition(worldAccess.Context, currentSettings);
            UnregisterPartitions(access, partitions, root);
            const bool empty = IsRegistrationEmpty(access, subsystem);
            _active = false;
            return empty;
        }
        catch (...)
        {
            _active = false;
            throw;
        }
    }
}
#endif
