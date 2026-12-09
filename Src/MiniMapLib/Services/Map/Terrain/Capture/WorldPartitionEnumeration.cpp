// Forwards a borrowed visitor through the supplied synchronous native partition capability.
#if defined(MODLOADER_CLIENT_BUILD)
#include "WorldPartitionEnumeration.h"

namespace Services::Map::Terrain::Capture
{
    /** Keeps the real function reference and its callable alive until native enumeration returns. */
    void WorldPartitionEnumeration::ForEach(const Native::WorldPartitionAccess& access,
        Native::WorldPartitionSubsystemHandle subsystemHandle, Visitor visitor, void* context)
    {
        access.Enumerate(access.Context, subsystemHandle, visitor, context);
    }
}
#endif
