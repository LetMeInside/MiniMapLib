// Declares portable regression checks for package-reference adoption.
#pragma once

/** Verifies balanced callback ownership when transferred native identities are deduplicated. */
class RetainedPackageOwnershipTests final
{
public:
    /** Runs distinct, duplicate, existing-owner and null-slot ownership cases. */
    static int Run();

private:
    /** Checks that distinct transferred references become session-owned without an extra retain. */
    static bool VerifyDistinctTransferredReferences();

    /** Checks that a duplicate transferred slot is released once after the first slot is adopted. */
    static bool VerifyDuplicateTransferredReferences();

    /** Checks that a transferred reference already owned by the session is balanced immediately. */
    static bool VerifyExistingOwnerReference();

    /** Checks that null handles do not produce ownership callbacks. */
    static bool VerifyNullReference();
};
