// Declares ownership of a qualified external Unreal world-type preload entry.
#pragma once

#include <cstdint>
#include <memory>

namespace MiniMapLib::Services::Map::Terrain::Native
{
    /** Owns one absent native package key as GamePreview until its package request retires. */
    class UnrealExternalPreloadWorldTypeAssociation final
    {
    public:
        /** Creates an inert association owner with no native map mutation. */
        UnrealExternalPreloadWorldTypeAssociation();

        /** Refuses destruction while this owner still holds a native map entry. */
        ~UnrealExternalPreloadWorldTypeAssociation();

        /** Keeps the native key stationary for all outstanding requests. */
        UnrealExternalPreloadWorldTypeAssociation(const UnrealExternalPreloadWorldTypeAssociation&) = delete;

        /** Prevents replacing an association that may still have native readers. */
        UnrealExternalPreloadWorldTypeAssociation& operator=(
            const UnrealExternalPreloadWorldTypeAssociation&) = delete;

        /** Claims only an absent destination key and associates it with GamePreview. */
        bool Acquire(std::int32_t comparisonIndex, std::uint32_t number);

        /** Removes only this owner's unchanged association after native request retirement. */
        bool Release();

    private:
        struct State;

        std::unique_ptr<State> _state;
    };
}
