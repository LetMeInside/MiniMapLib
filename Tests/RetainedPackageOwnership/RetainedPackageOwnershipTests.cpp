// Exercises package ownership adoption with portable opaque handles and retention callbacks.
#include "RetainedPackageOwnershipTests.h"

#include <MiniMapLib/Services/Map/Terrain/Native/RetainedPackageObjectAdopter.h>

#include <iostream>
#include <vector>

using MiniMapLib::Services::Map::Terrain::Native::ObjectHandleBase;
using MiniMapLib::Services::Map::Terrain::Native::ObjectOwnershipAccess;
using MiniMapLib::Services::Map::Terrain::Native::RetainedPackageObjectAdopter;
using MiniMapLib::Services::Map::Terrain::Native::RetainedPackageObjects;

/** Counts fake native references changed through the production ownership callback table. */
struct RetainedPackageOwnershipCounts final
{
    int ActiveReferences = 0;
    int RetainCalls = 0;
    int ReleaseCalls = 0;
};

/** Implements the test executable's portable assertions and callback observations. */
class RetainedPackageOwnershipTestSupport final
{
public:
    /** Increments the fake native reference count for one retained object. */
    static void Retain(void* context, ObjectHandleBase)
    {
        auto& counts = *static_cast<RetainedPackageOwnershipCounts*>(context);
        ++counts.ActiveReferences;
        ++counts.RetainCalls;
    }

    /** Decrements one fake native reference and records the balancing callback. */
    static void Release(void* context, ObjectHandleBase)
    {
        auto& counts = *static_cast<RetainedPackageOwnershipCounts*>(context);
        --counts.ActiveReferences;
        ++counts.ReleaseCalls;
    }

    /** Reports one failed assertion without requiring a test framework dependency. */
    static bool Check(bool condition, const char* message)
    {
        if (!condition)
        {
            std::cerr << message << '\n';
        }
        return condition;
    }

    /** Builds the callback table over one stack-owned counter object. */
    static ObjectOwnershipAccess MakeOwnership(RetainedPackageOwnershipCounts& counts)
    {
        return {&counts, &Retain, &Release};
    }
};

/** Runs all portable transferred-reference ownership cases. */
int RetainedPackageOwnershipTests::Run()
{
    const bool passed = VerifyDistinctTransferredReferences() && VerifyDuplicateTransferredReferences() &&
        VerifyExistingOwnerReference() && VerifyNullReference();
    return passed ? 0 : 1;
}

/** Checks unique package and world handles are adopted without another retain call. */
bool RetainedPackageOwnershipTests::VerifyDistinctTransferredReferences()
{
    int packageToken = 0;
    int worldToken = 0;
    RetainedPackageOwnershipCounts counts{2, 0, 0};
    const auto ownership = RetainedPackageOwnershipTestSupport::MakeOwnership(counts);
    std::vector<ObjectHandleBase> owners;
    RetainedPackageObjectAdopter::Adopt(
        {MiniMapLib::Services::Map::Terrain::Native::PackageHandle::FromOpaque(&packageToken),
            MiniMapLib::Services::Map::Terrain::Native::WorldHandle::FromOpaque(&worldToken)},
        ownership, owners);
    if (owners.size() != 2)
    {
        return RetainedPackageOwnershipTestSupport::Check(
            false, "Distinct transferred objects must produce two session owners.");
    }
    const bool adopted = RetainedPackageOwnershipTestSupport::Check(
        owners.size() == 2 && counts.ActiveReferences == 2 && counts.RetainCalls == 0 && counts.ReleaseCalls == 0,
        "Distinct transferred objects must be adopted without extra retain or release calls.");
    ownership.Release(ownership.Context, owners[0]);
    ownership.Release(ownership.Context, owners[1]);
    return adopted && RetainedPackageOwnershipTestSupport::Check(
        counts.ActiveReferences == 0 && counts.ReleaseCalls == 2,
        "Distinct adopted references must each release once.");
}

/** Checks that duplicate output handles release the redundant transferred reference. */
bool RetainedPackageOwnershipTests::VerifyDuplicateTransferredReferences()
{
    int token = 0;
    RetainedPackageOwnershipCounts counts{2, 0, 0};
    const auto ownership = RetainedPackageOwnershipTestSupport::MakeOwnership(counts);
    std::vector<ObjectHandleBase> owners;
    RetainedPackageObjectAdopter::Adopt(
        {MiniMapLib::Services::Map::Terrain::Native::PackageHandle::FromOpaque(&token),
            MiniMapLib::Services::Map::Terrain::Native::WorldHandle::FromOpaque(&token)},
        ownership, owners);
    if (owners.size() != 1)
    {
        return RetainedPackageOwnershipTestSupport::Check(
            false, "Duplicate transferred identities must produce one session owner.");
    }
    const bool deduplicated = RetainedPackageOwnershipTestSupport::Check(
        owners.size() == 1 && counts.ActiveReferences == 1 && counts.ReleaseCalls == 1,
        "Duplicate transferred identities must release one redundant reference.");
    ownership.Release(ownership.Context, owners.front());
    return deduplicated && RetainedPackageOwnershipTestSupport::Check(
        counts.ActiveReferences == 0 && counts.ReleaseCalls == 2,
        "Duplicate transferred references must balance after the session releases its unique owner.");
}

/** Checks that a transfer into an existing owner immediately balances only the new reference. */
bool RetainedPackageOwnershipTests::VerifyExistingOwnerReference()
{
    int token = 0;
    RetainedPackageOwnershipCounts counts{2, 0, 0};
    const auto ownership = RetainedPackageOwnershipTestSupport::MakeOwnership(counts);
    const auto object = ObjectHandleBase::FromOpaque(&token);
    std::vector<ObjectHandleBase> owners{object};
    RetainedPackageObjectAdopter::Adopt(
        {MiniMapLib::Services::Map::Terrain::Native::PackageHandle::FromOpaque(&token), {}}, ownership, owners);
    if (owners.size() != 1)
    {
        return RetainedPackageOwnershipTestSupport::Check(
            false, "Existing native owner must remain the only session owner.");
    }
    const bool balanced = RetainedPackageOwnershipTestSupport::Check(
        owners.size() == 1 && counts.ActiveReferences == 1 && counts.ReleaseCalls == 1,
        "An object already owned by the session must release its newly transferred reference.");
    ownership.Release(ownership.Context, owners.front());
    return balanced && RetainedPackageOwnershipTestSupport::Check(
        counts.ActiveReferences == 0 && counts.ReleaseCalls == 2,
        "Existing and transferred references must each be balanced once.");
}

/** Checks that null output slots create no owners and invoke no callbacks. */
bool RetainedPackageOwnershipTests::VerifyNullReference()
{
    RetainedPackageOwnershipCounts counts{};
    const auto ownership = RetainedPackageOwnershipTestSupport::MakeOwnership(counts);
    std::vector<ObjectHandleBase> owners;
    RetainedPackageObjectAdopter::Adopt({}, ownership, owners);
    return RetainedPackageOwnershipTestSupport::Check(
        owners.empty() && counts.ActiveReferences == 0 && counts.RetainCalls == 0 && counts.ReleaseCalls == 0,
        "Null transferred handles must not invoke ownership callbacks.");
}

/** Dispatches the ownership checks as a standalone console regression executable. */
int main()
{
    return RetainedPackageOwnershipTests::Run();
}
