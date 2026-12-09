// Separates the private partition's synchronous registration boundary from final native retirement.
// Every additional native retention is transferred into the caller's session-owned retirement list.
#pragma once
#if defined(MODLOADER_CLIENT_BUILD)
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h>
#include <vector>

namespace Services::Map::Terrain::Capture
{
    /** Performs only early unregistration on the game thread outside native streaming/loading callbacks.
     * The caller exclusively owns the private world and keeps nativeOwners, world/subsystem/source,
     * level/request and render owners until their separate final-drain conditions are established.
     */
    class WorldPartitionUnregistration final
    {
    public:
        /** Removes the private source and uninitializes registered partitions before gameplay unregisters.
         * True proves empty registration after native return, or failed admission with no subsystem,
         * initialized root, runtime partition managers/policy, source or streaming levels.
         * It does not prove packages, levels, components, resources or callbacks are retired.
         * nativeOwners receives AddRef-owned objects, including on failure; no references are released here.
         */
        static bool Unregister(const Native::WorldPartitionAccess& access,
            const Native::WorldPartitionAdmissionAccess& admission,
            const Native::ObjectOwnershipAccess& ownership, const Native::WorldAccess& worldAccess,
            const Native::RuntimeStateAccess& runtimeState, Native::WorldHandle world,
            Native::ObjectHandleBase source, std::vector<Native::ObjectHandleBase>& nativeOwners);

    private:
        /** Borrows the collection result and durable retention list during one synchronous enumeration. */
        struct EnumerationState;
        /** Appends and retains one partition using the borrowed EnumerationState context. */
        static bool CollectPartition(void* context, Native::WorldPartitionHandle partition);
        /** Marks the borrowed boolean false and stops after the first registered partition. */
        static bool ObservePartition(void* context, Native::WorldPartitionHandle partition);
        /** Adds one distinct extra native reference to the caller's durable retirement ownership. */
        static void RetainOwner(const Native::ObjectOwnershipAccess& ownership,
            Native::ObjectHandleBase object, std::vector<Native::ObjectHandleBase>& nativeOwners);
        /** Copies registered partitions without mutating the engine collection during enumeration. */
        static std::vector<Native::WorldPartitionHandle> CollectPartitions(const Native::WorldPartitionAccess& access,
            Native::WorldPartitionSubsystemHandle subsystem, std::vector<Native::ObjectHandleBase>& nativeOwners,
            const Native::ObjectOwnershipAccess& ownership);
        /** Uninitializes subpartitions first and the persistent root last, preserving native ownership. */
        static void UnregisterPartitions(const Native::WorldPartitionAccess& access,
            const std::vector<Native::WorldPartitionHandle>& partitions,
            Native::WorldPartitionHandle root);
        /** Observes the private registration set through the native enumerator after uninitialization. */
        static bool IsRegistrationEmpty(const Native::WorldPartitionAccess& access,
            Native::WorldPartitionSubsystemHandle subsystem);

        static thread_local bool _active;
    };
}
#endif
