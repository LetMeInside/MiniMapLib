// Restricts one synchronous InitWorld admission scope to a retained private GamePreview world.
// This guard installs no hook, creates no world and owns no streaming operation.
#pragma once

#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeHandles.h>
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h>
#include <cstdint>
#include <thread>
#include <vector>

namespace MiniMapLib::Services::Map::Terrain::Capture
{
    /** Adds temporary retention during controlled native initialization only.
     * The future session owner must already retain the world/package and outlive this scope,
     * the supplied generation reference and every native operation started by InitWorld.
     * Construction/destruction must occur synchronously on the game thread.
     */
    class WorldPartitionAdmissionScope final
    {
    public:
        /** Validates an independently owned graph and opens the thread-local exception.
         * package is the expected private instance; sourceWorld must be a distinct live world.
         * generation and additional subsystem classes are borrowed only until destruction;
         * zero generation, invalid identities or an existing scope reject admission.
         */
        WorldPartitionAdmissionScope(Native::WorldHandle world, Native::PackageHandle package,
            const std::uint64_t& generation, Native::WorldHandle sourceWorld,
            const std::vector<Native::ClassHandle>& additionalSubsystemClasses,
            Native::ObjectOwnershipAccess objectOwnership, Native::WorldAccess worldAccess,
            Native::WorldPartitionAdmissionAccess admissionAccess,
            Native::RuntimeStateAccess runtimeState);

        /** Closes admission before releasing only the scope's additional native retentions. */
        ~WorldPartitionAdmissionScope();

        /** Prevents moving or duplicating thread-local scope and native retention ownership. */
        WorldPartitionAdmissionScope(const WorldPartitionAdmissionScope&) = delete;
        /** Prevents replacing an active admission identity. */
        WorldPartitionAdmissionScope& operator=(const WorldPartitionAdmissionScope&) = delete;

        /** Reports whether this scope was admitted; callers must not initialize on rejection. */
        bool IsOpen() const noexcept;
        /** Reports an enclosing controlled initialization on this thread, for hook stop exclusion. */
        static bool HasOpenScope() noexcept;

        /** Implements the detour decision, forwarding every other invocation exactly once.
         * original must be the validated callable trampoline, never the intercepted entry.
         * Hook installation/publication and callback drain remain separate responsibilities.
         */
        static bool Dispatch(Native::ObjectHandleBase subsystemDefault, Native::ObjectHandleBase outer,
            Native::SubsystemAdmissionOriginal original, void* originalContext);

        /** Checks the current scope against the borrowed subsystem CDO and candidate outer world.
         * Returns true only for the exact admitted identity; it never invokes the native original.
         * subsystemDefault is the CDO passed to ShouldCreateSubsystem; outer is that call's world argument.
         */
        static bool ShouldAdmit(Native::ObjectHandleBase subsystemDefault,
            Native::ObjectHandleBase outer);

    private:
        /** Checks game-thread/native GC conditions without raw-memory validation. */
        bool CanAccessNativeObjects() const noexcept;
        /** Checks exact host-observed ownership links, absent live game attachment and package lookup. */
        bool HasPrivateWorldAssociation() const;
        /** Checks exact CDO/world identity, generation and actual GamePreview predicates. */
        bool CanAdmit(Native::ObjectHandleBase subsystemDefault, Native::ObjectHandleBase outer) const;

        static thread_local WorldPartitionAdmissionScope* _current;
        Native::WorldHandle _world{};
        Native::PackageHandle _package{};
        Native::ObjectOwnershipAccess _objectOwnership{};
        Native::WorldAccess _worldAccess{};
        Native::WorldPartitionAdmissionAccess _admissionAccess{};
        Native::RuntimeStateAccess _runtimeState{};
        /** Exact class and temporarily retained CDO admitted during this private InitWorld call. */
        struct AdmissionTarget
        {
            Native::ClassHandle Class{};
            Native::ObjectHandleBase DefaultObject{};
        };
        std::vector<AdmissionTarget> _targets;
        const std::uint64_t* _currentGeneration = nullptr;
        std::uint64_t _generation = 0;
        std::thread::id _thread;
    };
}
