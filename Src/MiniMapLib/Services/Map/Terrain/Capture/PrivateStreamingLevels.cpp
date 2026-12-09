// Tracks private streams through host bindings while preserving session-owned native retention.
#if defined(MODLOADER_CLIENT_BUILD)
#include "PrivateStreamingLevels.h"
#include <algorithm>
#include <exception>

namespace Services::Map::Terrain::Capture
{
    /** Adds one balanced native reference without duplicating session ownership. */
    void PrivateStreamingLevels::Retain(const Native::ObjectOwnershipAccess& ownership,
        Native::ObjectHandleBase object, std::vector<Native::ObjectHandleBase>& nativeOwners)
    {
        if (object && std::find(nativeOwners.begin(), nativeOwners.end(), object) == nativeOwners.end())
        {
            nativeOwners.push_back(object);
            ownership.Retain(ownership.Context, object);
        }
    }

    /** Admits one world-owned stream and retains its loaded references before later native progression. */
    bool PrivateStreamingLevels::ObserveLevel(const Native::ObjectOwnershipAccess& ownership,
        Native::ObjectHandleBase level, Native::WorldHandle world,
        std::vector<Native::ObjectHandleBase>& nativeOwners,
        const Native::LevelStreamingAccess& levelStreaming)
    {
        if (!level)
            return true;
        if (levelStreaming.GetOuterWorld(levelStreaming.Context, level) != world)
            return false;
        Retain(ownership, level, nativeOwners);
        if (std::find(_levels.begin(), _levels.end(), level) == _levels.end())
            _levels.push_back(level);
        const auto loadedLevel = levelStreaming.GetLoadedLevel(levelStreaming.Context, level);
        Retain(ownership, loadedLevel, nativeOwners);
        const auto pendingUnloadLevel = levelStreaming.GetPendingUnloadLevel(levelStreaming.Context, level);
        Retain(ownership, pendingUnloadLevel, nativeOwners);
        return (!loadedLevel || levelStreaming.GetLevelOwningWorld(levelStreaming.Context, loadedLevel) == world) &&
            (!pendingUnloadLevel ||
                levelStreaming.GetLevelOwningWorld(levelStreaming.Context, pendingUnloadLevel) == world);
    }

    /** Visits a native world list while preserving the original admission failure state. */
    bool PrivateStreamingLevels::ObserveEnumeratedLevel(void* context, Native::ObjectHandleBase level)
    {
        auto& observation = *static_cast<ObservationContext*>(context);
        observation.Succeeded = observation.Succeeded &&
            observation.Levels->ObserveLevel(
                *observation.Ownership, level, observation.World,
                *observation.NativeOwners,
                *observation.LevelStreaming);
        return observation.Succeeded;
    }

    /** Observes registered and considered streams before rechecking the retained union. */
    bool PrivateStreamingLevels::Observe(const Native::ObjectOwnershipAccess& ownership,
        Native::WorldHandle world, std::vector<Native::ObjectHandleBase>& nativeOwners,
        const Native::WorldStreamingAccess& worldStreaming,
        const Native::LevelStreamingAccess& levelStreaming)
    {
        if (!world || !worldStreaming.CanObserve ||
            !worldStreaming.CanObserve(worldStreaming.Context, world))
            return false;
        ObservationContext context{this, &ownership, world, &nativeOwners, &levelStreaming, true};
        if (!worldStreaming.Enumerate ||
            !worldStreaming.Enumerate(worldStreaming.Context, world, false, &ObserveEnumeratedLevel, &context) ||
            !context.Succeeded ||
            !worldStreaming.Enumerate(worldStreaming.Context, world, true, &ObserveEnumeratedLevel, &context) ||
            !context.Succeeded)
            return false;
        for (const auto level : _levels)
        {
            if (!ObserveLevel(ownership, level, world, nativeOwners, levelStreaming))
                return false;
        }
        return true;
    }

    /** Copies IDs from every retained stream so unregistration cannot erase the last observation path. */
    std::vector<std::int32_t> PrivateStreamingLevels::GetRequestIds(
        const Native::LevelStreamingAccess& levelStreaming) const
    {
        std::vector<std::int32_t> requests;
        for (const auto level : _levels)
            levelStreaming.Observe(levelStreaming.Context, level, requests);
        return requests;
    }

    /** Withdraws private level demand after the root owner unregisters its source. */
    void PrivateStreamingLevels::RequestUnload(const Native::LevelStreamingAccess& levelStreaming)
    {
        for (const auto level : _levels)
            levelStreaming.RequestUnload(levelStreaming.Context, level);
    }

    /** Services real request IDs only during explicit retirement, then re-reads the retained objects. */
    bool PrivateStreamingLevels::WaitForRequests(const Native::LevelStreamingAccess& levelStreaming)
    {
        void* waitContext = nullptr;
        if (!levelStreaming.BeginRequestWait ||
            !levelStreaming.BeginRequestWait(levelStreaming.Context, &waitContext))
            return false;
        const auto requests = GetRequestIds(levelStreaming);
        if (requests.empty())
            return true;
        if (!levelStreaming.CanFlushRequests ||
            !levelStreaming.CanFlushRequests(levelStreaming.Context, waitContext))
            return false;
        for (const auto request : requests)
            levelStreaming.FlushRequest(levelStreaming.Context, waitContext, request);
        return GetRequestIds(levelStreaming).empty();
    }

    /** Requires terminal native state, empty requests and no loaded or transitioning levels. */
    bool PrivateStreamingLevels::IsUnloaded(const Native::LevelStreamingAccess& levelStreaming) const
    {
        std::vector<std::int32_t> requests;
        for (const auto level : _levels)
        {
            if (!levelStreaming.Observe(levelStreaming.Context, level, requests) ||
                levelStreaming.GetLoadedLevel(levelStreaming.Context, level) ||
                levelStreaming.GetPendingUnloadLevel(levelStreaming.Context, level) ||
                levelStreaming.IsStreamingStatePending(levelStreaming.Context, level))
                return false;
        }
        return requests.empty();
    }

    /** Clears borrowed tracking only after host-confirmed native retirement. */
    void PrivateStreamingLevels::ClearAfterRetirement(const Native::RuntimeStateAccess& runtime,
        const Native::LevelStreamingAccess& levelStreaming)
    {
        if (!runtime.IsGameThread || !runtime.IsGameThread(runtime.Context) || !IsUnloaded(levelStreaming))
            std::terminate();
        _levels.clear();
    }
}
#endif
