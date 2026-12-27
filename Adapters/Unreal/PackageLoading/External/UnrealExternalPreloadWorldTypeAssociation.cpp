// Mutates the qualified native FName preload map without exposing its container to the portable archive.
#include "UnrealExternalPreloadWorldTypeAssociation.h"

#if defined(MINIMAPLIB_UNREAL_ADAPTER_EXTERNAL)
#include <Unreal/Compatibility/PackageLoadUEConfiguration.h>
#include <Unreal/PackageLoading/External/UnrealExternalPackageLoadRequest.h>
#include <MiniMapLib/Services/Log.h>
#include "CoreMinimal.h"
#include "Engine/EngineTypes.h"
#include "Containers/Map.h"
#include <cstdlib>
#include <exception>

using MiniMapLib::Services::Map::Terrain::Native::UnrealExternalPackageLoadRequest;

/** Supplies the qualified engine name hash required by native TMap operations. */
uint32 GetTypeHash(FNameEntryId entry)
{
    return UnrealExternalPackageLoadRequest::RequireNativeBindings().hashNameEntry(entry);
}

/** Preserves the native invalid-set failure path for the real preload map. */
void UE::Core::Private::OnInvalidSetNum(unsigned long long count)
{
    UnrealExternalPackageLoadRequest::RequireNativeBindings().invalidSetCount(count);
    std::abort();
}

namespace MiniMapLib::Services::Map::Terrain::Native
{
    /** Holds one native destination key and the claim that this request owns its association. */
    struct UnrealExternalPreloadWorldTypeAssociation::State final
    {
        using PreloadMap = TMap<FName, EWorldType::Type>;
        static_assert(sizeof(PreloadMap) == 80 && alignof(PreloadMap) == 8);
        static_assert(sizeof(EWorldType::Type) == 4 && EWorldType::GamePreview == 5);
        static_assert(sizeof(FName) == 8 && WITH_CASE_PRESERVING_NAME == 0);
        static_assert(UE_FNAME_OUTLINE_NUMBER == 0 && UE_ENABLE_ARRAY_SLACK_TRACKING == 0);

        FName Destination;
        bool Owned = false;

        /** Borrows the real native map only under the existing game-thread and collection guards. */
        static PreloadMap* GetMap()
        {
            const auto& bindings = UnrealExternalPackageLoadRequest::RequireNativeBindings();
            const auto& host = UnrealExternalPackageLoadRequest::RequireHostAccess();
            if (!host.IsGameThread(host.Context) || host.IsGarbageCollectingAndLocking(host.Context))
            {
                return nullptr;
            }
            return static_cast<PreloadMap*>(bindings.worldTypePreloadMap);
        }
    };

    /** Allocates only local ownership metadata, not a second native map. */
    UnrealExternalPreloadWorldTypeAssociation::UnrealExternalPreloadWorldTypeAssociation()
        : _state(std::make_unique<State>())
    {
    }

    /** Rejects destruction while native loader work may still observe the map entry. */
    UnrealExternalPreloadWorldTypeAssociation::~UnrealExternalPreloadWorldTypeAssociation()
    {
        if (_state->Owned)
        {
            std::terminate();
        }
    }

    /** Inserts GamePreview only after proving the unique destination is absent. */
    bool UnrealExternalPreloadWorldTypeAssociation::Acquire(std::int32_t comparisonIndex,
        std::uint32_t number)
    {
        auto* map = State::GetMap();
        if (!map || _state->Owned || comparisonIndex <= 0)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "MiniMap preload world type association failed, operation = Acquire, mapAvailable = %s, alreadyOwned = %s, comparisonIndex = %d, packageNumber = %u",
                map ? "true" : "false", _state->Owned ? "true" : "false", comparisonIndex, number);
            return false;
        }

        const FName destination = FName::CreateFromDisplayId(
            FNameEntryId::FromUnstableInt(comparisonIndex), number);
        if (map->Contains(destination))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "MiniMap preload world type association failed, operation = Acquire, reason = destination already has an association, destinationNameIndex = %d, destinationNameNumber = %u",
                comparisonIndex, number);
            return false;
        }

        map->Add(destination, EWorldType::GamePreview);
        _state->Destination = destination;
        _state->Owned = true;
        return true;
    }

    /** Removes only this owner's still-unchanged entry and preserves any foreign replacement. */
    bool UnrealExternalPreloadWorldTypeAssociation::Release()
    {
        if (!_state->Owned)
        {
            return true;
        }

        auto* map = State::GetMap();
        if (!map)
        {
            return false;
        }

        const auto* type = map->Find(_state->Destination);
        if (!type || *type != EWorldType::GamePreview || map->Remove(_state->Destination) != 1)
        {
            return false;
        }

        _state->Owned = false;
        return true;
    }
}
#endif
