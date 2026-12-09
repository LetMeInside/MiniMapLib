// Provides the console entry point for the CacheRoot test runner.
#include "CacheRootTestRunner.h"

/** Dispatches test suite and process-restart modes to the test runner. */
int wmain(int argumentCount, wchar_t** arguments)
{
    return CacheRootTestRunner::Run(argumentCount, arguments);
}
