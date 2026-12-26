// Adopts references transferred by one retired native package request.
#pragma once

#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h>

#include <algorithm>
#include <vector>

namespace MiniMapLib::Services::Map::Terrain::Native
{
    /** Moves request-owned references into the session's unique native object owner list. */
    class RetainedPackageObjectAdopter final
    {
    public:
        /** Adopts one reference for each non-null output slot and releases duplicate references immediately. */
        static void Adopt(const RetainedPackageObjects& objects, const ObjectOwnershipAccess& ownership,
            std::vector<ObjectHandleBase>& retainedObjects)
        {
            AdoptOne(ObjectHandleBase::FromOpaque(objects.Package.GetOpaque()), ownership, retainedObjects);
            AdoptOne(ObjectHandleBase::FromOpaque(objects.World.GetOpaque()), ownership, retainedObjects);
        }

    private:
        /** Adds one moved reference or balances it when the session already owns the same native object. */
        static void AdoptOne(ObjectHandleBase object, const ObjectOwnershipAccess& ownership,
            std::vector<ObjectHandleBase>& retainedObjects)
        {
            if (!object)
            {
                return;
            }
            if (std::find(retainedObjects.begin(), retainedObjects.end(), object) != retainedObjects.end())
            {
                ownership.Release(ownership.Context, object);
                return;
            }
            retainedObjects.push_back(object);
        }
    };
}
