// Tracks the union of private streaming levels; native retention belongs to the session's one inventory.
#pragma once
#if defined(MODLOADER_CLIENT_BUILD)
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h>
#include <vector>
#include <cstdint>

namespace Services::Map::Terrain::Capture
{
    /** Borrows levels retained in the session inventory; removed levels remain observable.
     * The session must Observe before/after native progression and immediately before partition unregistration.
     */
    class PrivateStreamingLevels final
    {
    public:
        /** Creates an empty inventory without engine access. */
        PrivateStreamingLevels() = default;
        /** Prevents copying borrowed tracking into another session. */
        PrivateStreamingLevels(const PrivateStreamingLevels&) = delete;
        /** Prevents overwriting retained objects. */
        PrivateStreamingLevels& operator=(const PrivateStreamingLevels&) = delete;
        /** Adds registered/considered/previously seen levels to the shared session-owned retention inventory. */
        bool Observe(const Native::ObjectOwnershipAccess& ownership, Native::WorldHandle world,
            std::vector<Native::ObjectHandleBase>& nativeOwners,
            const Native::WorldStreamingAccess& worldStreaming,
            const Native::LevelStreamingAccess& levelStreaming);
        /** Copies positive IDs from every retained streaming object, including removed entries. */
        std::vector<std::int32_t> GetRequestIds(const Native::LevelStreamingAccess& levelStreaming) const;
        /** Requests private unload/removal without cancellation of any native package request. */
        void RequestUnload(const Native::LevelStreamingAccess& levelStreaming);
        /** Flushes only actual private IDs during explicit retirement; refuses suspended loading. */
        bool WaitForRequests(const Native::LevelStreamingAccess& levelStreaming);
        /** Requires empty IDs, terminal native states, no loaded/pending level and no streaming transitions. */
        bool IsUnloaded(const Native::LevelStreamingAccess& levelStreaming) const;
        /** Clears borrowed tracking only after retirement; the session balances the shared native references. */
        void ClearAfterRetirement(const Native::RuntimeStateAccess& runtime,
            const Native::LevelStreamingAccess& levelStreaming);
    private:
        /** Carries borrowed callbacks and owner inventory during synchronous world enumeration. */
        struct ObservationContext final
        {
            PrivateStreamingLevels* Levels = nullptr;
            const Native::ObjectOwnershipAccess* Ownership = nullptr;
            Native::WorldHandle World{};
            std::vector<Native::ObjectHandleBase>* NativeOwners = nullptr;
            const Native::LevelStreamingAccess* LevelStreaming = nullptr;
            bool Succeeded = true;
        };
        /** Admits one enumerated world level while retaining its referenced native objects. */
        static bool ObserveEnumeratedLevel(void* context, Native::ObjectHandleBase level);
        /** Admits one world-owned level and retains it before later callbacks can remove it from the world. */
        bool ObserveLevel(const Native::ObjectOwnershipAccess& ownership,
            Native::ObjectHandleBase level, Native::WorldHandle world,
            std::vector<Native::ObjectHandleBase>& nativeOwners,
            const Native::LevelStreamingAccess& levelStreaming);
        /** Adds one balanced native reference without duplicating ownership. */
        static void Retain(const Native::ObjectOwnershipAccess& ownership,
            Native::ObjectHandleBase object, std::vector<Native::ObjectHandleBase>& nativeOwners);
        std::vector<Native::ObjectHandleBase> _levels;
    };
}
#endif
