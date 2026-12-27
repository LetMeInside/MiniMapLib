// Implements isolated CacheRoot regression cases and cross-build comparison transcripts.
#include "CacheRootTestRunner.h"

/** Records every operational message so the test logger is not a silent fallback. */
void CacheRootTestRunner::Write(MiniMapLib::Services::Level, std::string_view utf8) noexcept
{
    try
    {
        _logLines.emplace_back(utf8);
    }
    catch (...)
    {
    }
}

#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <stdexcept>

#include <windows.h>

/** Retains the isolated roots and controlled executable identity fixtures for one process. */
CacheRootTestRunner::CacheRootTestRunner(const std::filesystem::path& workRoot,
    const std::filesystem::path& primaryExecutable,
    const std::filesystem::path& alternateExecutable,
    const std::filesystem::path& resultPath)
    : _workRoot(workRoot), _primaryExecutable(primaryExecutable),
      _alternateExecutable(alternateExecutable), _resultPath(resultPath)
{
    _loggerRegistration.Acquire(*this);
}

/** Dispatches the suite or one half of the two-process restart test. */
int CacheRootTestRunner::Run(int argumentCount, wchar_t** arguments)
{
    try
    {
        if (argumentCount == 6 && std::wstring(arguments[1]) == L"--suite")
        {
            CacheRootTestRunner runner(arguments[2], arguments[3], arguments[4], arguments[5]);
            return runner.RunSuite();
        }
        if (argumentCount == 4 && std::wstring(arguments[1]) == L"--restart-create")
        {
            CacheRootTestRunner runner(arguments[2], arguments[3], {}, {});
            const bool passed = runner.CreateRestartFixture();
            std::cout << "persistent restart first process|" << (passed ? "PASS" : "FAIL") << "\n";
            return passed ? 0 : 1;
        }
        if (argumentCount == 5 && std::wstring(arguments[1]) == L"--restart-verify")
        {
            CacheRootTestRunner runner(arguments[2], arguments[3], {}, arguments[4]);
            const bool passed = runner.VerifyRestartFixture();
            std::cout << "persistent restart second process|" << (passed ? "PASS" : "FAIL") << "\n";
            return passed ? 0 : 1;
        }
        std::cerr << "Invalid CacheRoot test arguments.\n";
        return 2;
    }
    catch (const std::exception& exception)
    {
        std::cerr << "Unhandled test harness error: " << exception.what() << "\n";
        return 2;
    }
}

/** Runs all deterministic regression cases and emits explicit outcome totals. */
int CacheRootTestRunner::RunSuite()
{
    RecordCase("central logger registration ownership", TestLoggerRegistration());
    RecordCase("cold initialization", TestColdInitialization());
    RecordCase("warm initialization", TestWarmInitialization());
    RecordCase("incorrect metadata size", TestMetadataRejection("incorrect-size", MetadataMutation::IncorrectSize));
    RecordCase("truncated metadata", TestMetadataRejection("truncated", MetadataMutation::Truncated));
    RecordCase("incorrect metadata magic", TestMetadataRejection("incorrect-magic", MetadataMutation::IncorrectMagic));
    RecordCase("unsupported format version", TestMetadataRejection("unsupported-format", MetadataMutation::UnsupportedFormat));
    RecordCase("graphics revision mismatch", TestMetadataRejection("graphics-mismatch", MetadataMutation::GraphicsMismatch));
    RecordCase("executable identity mismatch", TestMetadataRejection("executable-mismatch", MetadataMutation::ExecutableMismatch));
    RecordCase("repeatable VERSIONINFO fingerprint", TestFingerprintRepeatability());
    RecordCase("missing executable fingerprint failure", TestFingerprintFailure(true));
    RecordCase("invalid executable fingerprint failure", TestFingerprintFailure(false));
    RecordCase("configured startup clear", TestConfiguredStartupClear());
    RecordCase("disabled exit clear", TestDisabledExitClear());
    RecordCase("successful one-shot exit clear", TestSuccessfulExitClear());
    RecordCase("failed one-shot exit clear", TestFailedExitClear());
    RecordCase("failed startup owner callback", TestStartupCallbackFailure());
    RecordCase("metadata publication failure", TestMetadataPublicationFailure());
    RecordCase("metadata removal failure", TestMetadataRemovalFailure());
    RecordCase("existing temporary metadata file", TestExistingTemporaryMetadata());
#if !defined(CACHE_ROOT_REFERENCE_BUILD)
    RecordCase("Library Terrain only clears persisted absent Building cache",
        TestLibraryTerrainOnlyClearsAbsentBuildingCache());
    RecordCase("Library clear without configured cache owners", TestLibraryClearWithoutConfiguredOwners());
    RecordCase("Library clear failure keeps admission closed", TestLibraryClearFailureKeepsAdmissionClosed());
#endif
    RecordCase("relative cache root rejection", TestRelativeCacheRoot());
    RecordCase("extended path handling", TestExtendedPathHandling());
    RecordSkippedCase("ACL-denied filesystem path", "Access-denied behavior depends on machine policy; tests make no ACL changes and require no administrator privilege.");
    if (!WriteResultTranscript())
    {
        std::cerr << "Could not write result transcript.\n";
        return 2;
    }
    std::cout << "SUMMARY PASS=" << _passed << " FAIL=" << _failed << " SKIP=" << _skipped << "\n";
    return _failed == 0 ? 0 : 1;
}

/** Verifies shared ownership and clears the registration before recreating it. */
bool CacheRootTestRunner::TestLoggerRegistration()
{
    MiniMapLib::Services::LoggerRegistration overlappingRegistration;
    const bool sameLoggerAccepted = overlappingRegistration.Acquire(*this);
    CacheRootTestRunner conflictingRunner({}, {}, {}, {});
    const bool conflictingLoggerRejected = !conflictingRunner._loggerRegistration.IsRegistered();
    const bool sharedLoggerPreserved =
        MiniMapLib::Services::LoggerRegistration::GetRegisteredLogger() == this;
    overlappingRegistration.Release();
    const bool firstReleasePreservedRegistration =
        MiniMapLib::Services::LoggerRegistration::GetRegisteredLogger() == this;
    _loggerRegistration.Release();
    const bool finalReleaseClearedRegistration =
        !MiniMapLib::Services::LoggerRegistration::HasRegisteredLogger();
    const bool sequentialRegistrationAccepted = _loggerRegistration.Acquire(*this);
    return sameLoggerAccepted && conflictingLoggerRejected && sharedLoggerPreserved &&
        firstReleasePreservedRegistration && finalReleaseClearedRegistration &&
        sequentialRegistrationAccepted;
}

/** Resets one uniquely named fixture root and all case observations. */
void CacheRootTestRunner::StartCase(const std::string& caseName, bool startupClearRequested)
{
    _caseName = caseName;
    _caseRoot = _workRoot / std::filesystem::path(caseName);
    std::error_code error;
    std::filesystem::remove_all(_caseRoot, error);
    error.clear();
    std::filesystem::create_directories(_caseRoot, error);
    if (error)
    {
        throw std::runtime_error("Could not create an isolated case directory.");
    }
    _cacheRoot.Reset();
    _details.clear();
    _lastFailure.clear();
    _callbackShouldSucceed = true;
    ResetCallbackObservations(startupClearRequested);
}

/** Creates one sentinel file below each independently owned cache subtree. */
bool CacheRootTestRunner::PopulateOwnerSentinels()
{
    std::error_code error;
    std::filesystem::create_directories(_caseRoot / L"Terrain", error);
    if (error)
    {
        return false;
    }
    std::filesystem::create_directories(_caseRoot / L"Buildings", error);
    if (error)
    {
        return false;
    }
    std::ofstream terrain(_caseRoot / L"Terrain" / L"sentinel.bin", std::ios::binary);
    terrain << "terrain-cache-sentinel";
    std::ofstream buildings(_caseRoot / L"Buildings" / L"sentinel.bin", std::ios::binary);
    buildings << "building-cache-sentinel";
    return terrain.good() && buildings.good();
}

/** Checks that both mock cache owners still have their sentinel files. */
bool CacheRootTestRunner::OwnerSentinelsExist() const
{
    return std::filesystem::exists(_caseRoot / L"Terrain" / L"sentinel.bin") &&
        std::filesystem::exists(_caseRoot / L"Buildings" / L"sentinel.bin");
}

/** Invokes CacheRoot with the current isolated root and owner callback. */
bool CacheRootTestRunner::Initialize(const std::filesystem::path& executablePath,
    const char** failure)
{
    const char* localFailure = nullptr;
    const bool initialized = _cacheRoot.Initialize(_caseRoot, executablePath,
        _startupClearRequested, this, &CacheRootTestRunner::ClearOwnerCaches, localFailure);
    _lastFailure = localFailure == nullptr ? std::string() : std::string(localFailure);
    if (failure != nullptr)
    {
        *failure = localFailure;
    }
    return initialized;
}

/** Publishes a valid record through CacheRoot so later cases start with authentic metadata. */
bool CacheRootTestRunner::SeedMetadata(const std::filesystem::path& executablePath)
{
    _startupClearRequested = false;
    _callbackShouldSucceed = true;
    return Initialize(executablePath) && _cacheRoot.IsAdmitted();
}

/** Reads the complete metadata record as bytes for compatibility assertions. */
bool CacheRootTestRunner::ReadMetadata(std::vector<unsigned char>& bytes) const
{
    std::ifstream stream(MetadataPath(), std::ios::binary);
    if (!stream)
    {
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    return stream.eof() || stream.good();
}

/** Writes exact test bytes to the isolated root-level metadata path. */
bool CacheRootTestRunner::WriteMetadata(const std::vector<unsigned char>& bytes) const
{
    std::ofstream stream(MetadataPath(), std::ios::binary | std::ios::trunc);
    if (!stream)
    {
        return false;
    }
    stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return stream.good();
}

/** Checks size, magic, format version and graphics revision in emitted metadata. */
bool CacheRootTestRunner::MetadataHasCurrentFormat(const std::vector<unsigned char>& bytes) const
{
    constexpr std::array<unsigned char, 8> magic{'M','M','C','A','C','H','E','1'};
    return bytes.size() == 48 && std::equal(magic.begin(), magic.end(), bytes.begin()) &&
        bytes[8] == 1 && bytes[9] == 0 && bytes[10] == 0 && bytes[11] == 0 &&
        bytes[44] == 2 && bytes[45] == 0 && bytes[46] == 0 && bytes[47] == 0;
}

/** Converts metadata bytes to stable lowercase hexadecimal for reference comparison. */
std::string CacheRootTestRunner::MetadataHex(const std::vector<unsigned char>& bytes) const
{
    constexpr char digits[] = "0123456789abcdef";
    std::string output;
    output.reserve(bytes.size() * 2);
    for (unsigned char value : bytes)
    {
        output.push_back(digits[value >> 4]);
        output.push_back(digits[value & 0x0F]);
    }
    return output;
}

/** Enters the per-instance callback through CacheRoot's existing function-pointer API. */
bool CacheRootTestRunner::ClearOwnerCaches(void* context)
{
    auto* runner = static_cast<CacheRootTestRunner*>(context);
    return runner != nullptr && runner->ClearOwnerCachesForCase();
}

/** Records callback observations, then clears Terrain before Buildings like the host callback. */
bool CacheRootTestRunner::ClearOwnerCachesForCase()
{
    ++_callbackCount;
    _callbackInfoExisted = std::filesystem::exists(MetadataPath());
    _callbackAdmission = _cacheRoot.IsAdmitted();
    std::error_code terrainError;
    std::filesystem::remove_all(_caseRoot / L"Terrain", terrainError);
    std::error_code buildingError;
    std::filesystem::remove_all(_caseRoot / L"Buildings", buildingError);
    _callbackResult = _callbackShouldSucceed && !terrainError && !buildingError;
    _callbackTrace = "requested=" + std::to_string(_startupClearRequested ? 1 : 0) +
        ";info=" + std::to_string(_callbackInfoExisted ? 1 : 0) +
        ";admitted=" + std::to_string(_callbackAdmission ? 1 : 0) +
        ";order=Terrain>Buildings;result=" + std::to_string(_callbackResult ? 1 : 0);
    return _callbackResult;
}

/** Resets callback observations while retaining the configured callback outcome. */
void CacheRootTestRunner::ResetCallbackObservations(bool clearRequested)
{
    _startupClearRequested = clearRequested;
    _callbackTrace.clear();
    _callbackCount = 0;
    _callbackInfoExisted = false;
    _callbackAdmission = false;
    _callbackResult = false;
}

/** Emits one named result line with callback and metadata evidence. */
void CacheRootTestRunner::RecordCase(const std::string& caseName, bool passed)
{
    if (passed)
    {
        ++_passed;
    }
    else
    {
        ++_failed;
    }
    const std::string line = caseName + "|" + (passed ? "PASS" : "FAIL") +
        "|callbacks=" + std::to_string(_callbackCount) +
        "|callback=" + (_callbackTrace.empty() ? "none" : _callbackTrace) + "|" + _details;
    _transcript.push_back(line);
    std::cout << line << "\n";
}

/** Emits an explicit skip record for a filesystem condition not forced safely by this suite. */
void CacheRootTestRunner::RecordSkippedCase(const std::string& caseName,
    const std::string& reason)
{
    ++_skipped;
    const std::string line = caseName + "|SKIP|" + reason;
    _transcript.push_back(line);
    std::cout << line << "\n";
}

/** Returns the isolated root-level metadata file path. */
std::filesystem::path CacheRootTestRunner::MetadataPath() const
{
    return _caseRoot / L"CacheInfo";
}

/** Returns the exact sibling temp path used by CacheRoot publication. */
std::filesystem::path CacheRootTestRunner::TemporaryMetadataPath() const
{
    return _caseRoot / L"CacheInfo.tmp";
}


/** Verifies cold admission clears both owners before publishing valid CacheInfo. */
bool CacheRootTestRunner::TestColdInitialization()
{
    StartCase("cold-initialization");
    const bool sentinelsCreated = PopulateOwnerSentinels();
    const bool initialized = Initialize(_primaryExecutable);
    std::vector<unsigned char> bytes;
    const bool bytesRead = ReadMetadata(bytes);
    _details = "metadata=" + MetadataHex(bytes);
    return sentinelsCreated && initialized && _cacheRoot.IsAdmitted() &&
        _callbackCount == 1 && !_callbackInfoExisted && !_callbackAdmission &&
        _callbackResult && !OwnerSentinelsExist() && bytesRead && MetadataHasCurrentFormat(bytes) &&
        !std::filesystem::exists(TemporaryMetadataPath());
}

/** Verifies matching metadata preserves owner contents and avoids an unnecessary callback. */
bool CacheRootTestRunner::TestWarmInitialization()
{
    StartCase("warm-initialization");
    if (!SeedMetadata(_primaryExecutable))
    {
        return false;
    }
    std::vector<unsigned char> before;
    const bool readBefore = ReadMetadata(before);
    const bool sentinelsCreated = PopulateOwnerSentinels();
    ResetCallbackObservations(false);
    const bool initialized = Initialize(_primaryExecutable);
    std::vector<unsigned char> after;
    const bool readAfter = ReadMetadata(after);
    _details = "metadata=" + MetadataHex(after);
    return readBefore && sentinelsCreated && initialized && _cacheRoot.IsAdmitted() &&
        _callbackCount == 0 && OwnerSentinelsExist() && readAfter && before == after;
}

/** Exercises one malformed record or a valid record from a different executable identity. */
bool CacheRootTestRunner::TestMetadataRejection(const std::string& caseName,
    MetadataMutation mutation)
{
    StartCase(caseName);
    const auto& seedExecutable = mutation == MetadataMutation::ExecutableMismatch
        ? _alternateExecutable : _primaryExecutable;
    if (!SeedMetadata(seedExecutable))
    {
        return false;
    }
    std::vector<unsigned char> before;
    if (!ReadMetadata(before))
    {
        return false;
    }
    if (mutation == MetadataMutation::IncorrectSize)
    {
        before.push_back(0xA5);
    }
    else if (mutation == MetadataMutation::Truncated)
    {
        before.resize(12);
    }
    else if (mutation == MetadataMutation::IncorrectMagic)
    {
        before[0] ^= 0xFF;
    }
    else if (mutation == MetadataMutation::UnsupportedFormat)
    {
        before[8] = 2;
    }
    else if (mutation == MetadataMutation::GraphicsMismatch)
    {
        before[44] = 3;
    }
    const bool metadataWritten = WriteMetadata(before);
    const bool sentinelsCreated = PopulateOwnerSentinels();
    ResetCallbackObservations(false);
    const bool initialized = Initialize(_primaryExecutable);
    std::vector<unsigned char> after;
    const bool readAfter = ReadMetadata(after);
    _details = "metadata=" + MetadataHex(after);
    return metadataWritten && sentinelsCreated && initialized && _cacheRoot.IsAdmitted() &&
        _callbackCount == 1 && _callbackInfoExisted && !_callbackAdmission && _callbackResult &&
        !OwnerSentinelsExist() && readAfter && MetadataHasCurrentFormat(after) &&
        !std::filesystem::exists(TemporaryMetadataPath());
}

/** Compares real VERSIONINFO fingerprints from repeated runs and different controlled fixtures. */
bool CacheRootTestRunner::TestFingerprintRepeatability()
{
    StartCase("fingerprint-repeat-first");
    const bool firstInitialized = Initialize(_primaryExecutable);
    std::vector<unsigned char> first;
    const bool firstRead = ReadMetadata(first);
    StartCase("fingerprint-repeat-second");
    const bool secondInitialized = Initialize(_primaryExecutable);
    std::vector<unsigned char> second;
    const bool secondRead = ReadMetadata(second);
    StartCase("fingerprint-alternate");
    const bool alternateInitialized = Initialize(_alternateExecutable);
    std::vector<unsigned char> alternate;
    const bool alternateRead = ReadMetadata(alternate);
    _details = "primary=" + MetadataHex(second) + ";alternate=" + MetadataHex(alternate);
    return firstInitialized && secondInitialized && alternateInitialized && firstRead &&
        secondRead && alternateRead && MetadataHasCurrentFormat(first) &&
        first == second && first != alternate;
}

/** Verifies failed PE fingerprinting clears owners and removes stale metadata before admission. */
bool CacheRootTestRunner::TestFingerprintFailure(bool missingExecutable)
{
    const std::string name = missingExecutable ? "missing-executable" : "invalid-executable";
    StartCase("fingerprint-failure-" + name);
    if (!SeedMetadata(_primaryExecutable) || !PopulateOwnerSentinels())
    {
        return false;
    }
    const auto invalidPath = _caseRoot / L"invalid-executable.bin";
    if (!missingExecutable)
    {
        std::ofstream invalid(invalidPath, std::ios::binary);
        invalid << "not a PE executable";
        if (!invalid.good())
        {
            return false;
        }
    }
    ResetCallbackObservations(false);
    const auto& executable = missingExecutable ? _caseRoot / L"missing.exe" : invalidPath;
    const bool initialized = Initialize(executable);
    _details = "failure=" + (_lastFailure.empty() ? "none" : _lastFailure);
    return initialized && _cacheRoot.IsAdmitted() && _callbackCount == 1 &&
        _callbackInfoExisted && !_callbackAdmission && _callbackResult &&
        !std::filesystem::exists(MetadataPath()) && !OwnerSentinelsExist();
}


/** Verifies the configured startup policy clears otherwise matching cache contents. */
bool CacheRootTestRunner::TestConfiguredStartupClear()
{
    StartCase("configured-startup-clear");
    if (!SeedMetadata(_primaryExecutable) || !PopulateOwnerSentinels())
    {
        return false;
    }
    ResetCallbackObservations(true);
    const bool initialized = Initialize(_primaryExecutable);
    std::vector<unsigned char> bytes;
    const bool read = ReadMetadata(bytes);
    _details = "metadata=" + MetadataHex(bytes);
    return initialized && _cacheRoot.IsAdmitted() && _callbackCount == 1 &&
        _callbackInfoExisted && !_callbackAdmission && _callbackResult &&
        !OwnerSentinelsExist() && read && MetadataHasCurrentFormat(bytes);
}

/** Confirms disabled exit clearing closes admission without clearing owner files. */
bool CacheRootTestRunner::TestDisabledExitClear()
{
    StartCase("disabled-exit-clear");
    if (!SeedMetadata(_primaryExecutable) || !PopulateOwnerSentinels())
    {
        return false;
    }
    ResetCallbackObservations(false);
    bool attempted = true;
    const bool succeeded = _cacheRoot.ClearOnExit(false, true,
        this, &CacheRootTestRunner::ClearOwnerCaches, attempted);
    _details = "attempted=" + std::to_string(attempted ? 1 : 0);
    return succeeded && !attempted && !_cacheRoot.IsAdmitted() &&
        _callbackCount == 0 && OwnerSentinelsExist();
}

/** Confirms exit clearing waits for drainage, then clears once and retains success. */
bool CacheRootTestRunner::TestSuccessfulExitClear()
{
    StartCase("successful-exit-clear");
    if (!SeedMetadata(_primaryExecutable) || !PopulateOwnerSentinels())
    {
        return false;
    }
    ResetCallbackObservations(true);
    bool attempted = true;
    const bool premature = _cacheRoot.ClearOnExit(true, false,
        this, &CacheRootTestRunner::ClearOwnerCaches, attempted);
    const bool noAttempt = !attempted && _callbackCount == 0;
    attempted = false;
    const bool succeeded = _cacheRoot.ClearOnExit(true, true,
        this, &CacheRootTestRunner::ClearOwnerCaches, attempted);
    const bool didAttempt = attempted && _callbackCount == 1;
    attempted = true;
    const bool repeated = _cacheRoot.ClearOnExit(true, true,
        this, &CacheRootTestRunner::ClearOwnerCaches, attempted);
    _details = "first=" + std::to_string(succeeded ? 1 : 0) +
        ";repeatAttempted=" + std::to_string(attempted ? 1 : 0);
    return !premature && noAttempt && succeeded && didAttempt && repeated && !attempted &&
        !_cacheRoot.IsAdmitted() && _callbackResult && !OwnerSentinelsExist();
}

/** Confirms a failed exit clear is attempted once and its failure result is retained. */
bool CacheRootTestRunner::TestFailedExitClear()
{
    StartCase("failed-exit-clear");
    if (!SeedMetadata(_primaryExecutable) || !PopulateOwnerSentinels())
    {
        return false;
    }
    ResetCallbackObservations(true);
    _callbackShouldSucceed = false;
    bool attempted = false;
    const bool first = _cacheRoot.ClearOnExit(true, true,
        this, &CacheRootTestRunner::ClearOwnerCaches, attempted);
    const bool firstAttempted = attempted && _callbackCount == 1;
    _callbackShouldSucceed = true;
    attempted = true;
    const bool repeated = _cacheRoot.ClearOnExit(true, true,
        this, &CacheRootTestRunner::ClearOwnerCaches, attempted);
    _details = "first=" + std::to_string(first ? 1 : 0) +
        ";repeatAttempted=" + std::to_string(attempted ? 1 : 0);
    return !first && firstAttempted && !repeated && !attempted &&
        _callbackCount == 1 && !_callbackResult && !_cacheRoot.IsAdmitted();
}

/** Confirms failed required startup clearing leaves admission closed and prevents publication. */
bool CacheRootTestRunner::TestStartupCallbackFailure()
{
    StartCase("startup-callback-failure");
    if (!PopulateOwnerSentinels())
    {
        return false;
    }
    _callbackShouldSucceed = false;
    const bool initialized = Initialize(_primaryExecutable);
    _details = "failure=" + _lastFailure;
    return !initialized && !_cacheRoot.IsAdmitted() && _callbackCount == 1 &&
        !_callbackResult && !std::filesystem::exists(MetadataPath());
}

/** Uses a CacheInfo directory to force metadata publication failure without production hooks. */
bool CacheRootTestRunner::TestMetadataPublicationFailure()
{
    StartCase("metadata-publication-failure");
    std::filesystem::create_directories(MetadataPath());
    if (!PopulateOwnerSentinels())
    {
        return false;
    }
    const bool initialized = Initialize(_primaryExecutable);
    _details = "failure=" + _lastFailure;
    return !initialized && !_cacheRoot.IsAdmitted() && _callbackCount == 1 &&
        _callbackInfoExisted && !_callbackAdmission && _callbackResult &&
        std::filesystem::is_directory(MetadataPath()) &&
        !std::filesystem::exists(TemporaryMetadataPath());
}

/** Uses a nonempty CacheInfo directory to force stale metadata removal failure deterministically. */
bool CacheRootTestRunner::TestMetadataRemovalFailure()
{
    StartCase("metadata-removal-failure");
    std::filesystem::create_directories(MetadataPath());
    std::ofstream child(MetadataPath() / L"retained-child.bin", std::ios::binary);
    child << "prevent-directory-removal";
    child.close();
    const auto invalidExecutable = _caseRoot / L"invalid.exe";
    std::ofstream invalid(invalidExecutable, std::ios::binary);
    invalid << "invalid PE";
    invalid.close();
    if (!PopulateOwnerSentinels())
    {
        return false;
    }
    const bool initialized = Initialize(invalidExecutable);
    _details = "failure=" + _lastFailure;
    return !initialized && !_cacheRoot.IsAdmitted() && _callbackCount == 1 &&
        _callbackInfoExisted && !_callbackAdmission && _callbackResult &&
        _lastFailure == "stale root CacheInfo removal failed" &&
        std::filesystem::exists(MetadataPath() / L"retained-child.bin") && !OwnerSentinelsExist();
}

/** Confirms a preexisting sibling temp file is replaced during normal metadata publication. */
bool CacheRootTestRunner::TestExistingTemporaryMetadata()
{
    StartCase("existing-temporary-metadata");
    std::ofstream temporary(TemporaryMetadataPath(), std::ios::binary);
    temporary << "stale temporary bytes";
    temporary.close();
    if (!PopulateOwnerSentinels())
    {
        return false;
    }
    const bool initialized = Initialize(_primaryExecutable);
    std::vector<unsigned char> bytes;
    const bool read = ReadMetadata(bytes);
    _details = "metadata=" + MetadataHex(bytes);
    return initialized && _cacheRoot.IsAdmitted() && _callbackCount == 1 &&
        !_callbackInfoExisted && _callbackResult && read && MetadataHasCurrentFormat(bytes) &&
        !std::filesystem::exists(TemporaryMetadataPath()) && !OwnerSentinelsExist();
}

#if !defined(CACHE_ROOT_REFERENCE_BUILD)
/** Verifies Library invalidates an absent Building subtree without deleting unrelated root content. */
bool CacheRootTestRunner::TestLibraryTerrainOnlyClearsAbsentBuildingCache()
{
    StartCase("library-terrain-only-absent-building-cache");
    std::error_code error;
    const auto buildingRoot = _caseRoot / L"Buildings";
    std::filesystem::create_directories(buildingRoot, error);
    if (error)
    {
        _details = "buildingRootCreateError=" + error.message();
        return false;
    }
    std::ofstream buildingSentinel(buildingRoot / L"persisted-sprite.bin", std::ios::binary);
    buildingSentinel << "obsolete building cache";
    buildingSentinel.close();
    std::ofstream unrelated(_caseRoot / L"unrelated.txt", std::ios::binary);
    unrelated << "preserve this file";
    unrelated.close();
    MiniMapLib::Library library;
    if (!library.Initialize(*this)) return false;
    const char* failure = nullptr;
    const bool initialized = library.InitializeCaches(_caseRoot, _primaryExecutable, false, failure);
    const bool admitted = library.IsCacheAdmitted();
    const bool buildingCleared = !std::filesystem::exists(buildingRoot);
    const bool unrelatedPreserved = std::filesystem::exists(_caseRoot / L"unrelated.txt");
    _details = "initialized=" + std::to_string(initialized ? 1 : 0) +
        ";admitted=" + std::to_string(admitted ? 1 : 0) +
        ";absentBuildingCleared=" + std::to_string(buildingCleared ? 1 : 0) +
        ";unrelatedPreserved=" + std::to_string(unrelatedPreserved ? 1 : 0) +
        ";failure=" + (failure ? failure : "none");
    return initialized && admitted && buildingCleared && unrelatedPreserved;
}

/** Verifies Library treats an unconfigured owner set as a successful no-op clear. */
bool CacheRootTestRunner::TestLibraryClearWithoutConfiguredOwners()
{
    StartCase("library-clear-without-configured-owners");
    MiniMapLib::Library library;
    if (!library.Initialize(*this)) return false;
    bool attempted = false;
    const bool succeeded = library.ClearCachesOnExit(true, true, attempted);
    _details = "attempted=" + std::to_string(attempted ? 1 : 0) +
        ";admitted=" + std::to_string(library.IsCacheAdmitted() ? 1 : 0);
    return succeeded && attempted && !library.IsCacheAdmitted() &&
        !std::filesystem::exists(MetadataPath()) && !std::filesystem::exists(_caseRoot / L"Terrain") &&
        !std::filesystem::exists(_caseRoot / L"Buildings");
}

/** Locks one persisted Building file against deletion and verifies failed invalidation is not admitted. */
bool CacheRootTestRunner::TestLibraryClearFailureKeepsAdmissionClosed()
{
    StartCase("library-clear-failure-keeps-admission-closed");
    const auto buildingRoot = _caseRoot / L"Buildings";
    std::error_code error;
    std::filesystem::create_directories(buildingRoot, error);
    if (error)
    {
        _details = "buildingRootCreateError=" + error.message();
        return false;
    }
    const auto lockedPath = buildingRoot / L"locked-cache.bin";
    std::ofstream lockedFile(lockedPath, std::ios::binary);
    lockedFile << "persisted building cache";
    lockedFile.close();
    HANDLE fileHandle = CreateFileW(lockedPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (fileHandle == INVALID_HANDLE_VALUE)
    {
        _details = "lockedFileOpen=failed";
        return false;
    }
    MiniMapLib::Library library;
    if (!library.Initialize(*this)) return false;
    const char* failure = nullptr;
    const bool initialized = library.InitializeCaches(_caseRoot, _primaryExecutable, false, failure);
    const bool admitted = library.IsCacheAdmitted();
    const bool cacheInfoPublished = std::filesystem::exists(MetadataPath());
    const bool cacheFilePreserved = std::filesystem::exists(lockedPath);
    CloseHandle(fileHandle);
    _details = "initialized=" + std::to_string(initialized ? 1 : 0) +
        ";admitted=" + std::to_string(admitted ? 1 : 0) +
        ";cacheInfoPublished=" + std::to_string(cacheInfoPublished ? 1 : 0) +
        ";cacheFilePreserved=" + std::to_string(cacheFilePreserved ? 1 : 0) +
        ";failure=" + (failure ? failure : "none");
    return !initialized && !admitted && !cacheInfoPublished && cacheFilePreserved &&
        failure != nullptr && std::string(failure) == "owned cache invalidation failed";
}
#endif


/** Confirms a relative cache root is rejected before fingerprinting or callback work. */
bool CacheRootTestRunner::TestRelativeCacheRoot()
{
    StartCase("relative-cache-root");
    const char* failure = nullptr;
    const bool initialized = _cacheRoot.Initialize(L"relative-cache-root",
        _primaryExecutable, false, this, &CacheRootTestRunner::ClearOwnerCaches, failure);
    _lastFailure = failure == nullptr ? std::string() : std::string(failure);
    _details = "failure=" + _lastFailure;
    return !initialized && !_cacheRoot.IsAdmitted() && _callbackCount == 0 &&
        _lastFailure == "absolute extended cache root normalization";
}

/** Verifies ordinary, normalized, extended, UNC, relative and device path behavior. */
bool CacheRootTestRunner::TestExtendedPathHandling()
{
    StartCase("extended-path-handling");
    const std::filesystem::path ordinary(L"C:\\MiniMapLib\\CacheRoot\\One\\..\\Two");
    const std::filesystem::path expected(L"\\\\?\\C:\\MiniMapLib\\CacheRoot\\Two");
    std::filesystem::path normalized;
    const bool ordinaryWorks = MiniMapLib::Services::CacheRoot::CacheRoot::MakeExtendedPath(ordinary, normalized) &&
        normalized == expected;
    std::filesystem::path repeated;
    const bool extendedWorks = MiniMapLib::Services::CacheRoot::CacheRoot::MakeExtendedPath(normalized, repeated) &&
        repeated == expected;
    const std::filesystem::path unc(L"\\\\server\\share\\folder\\..\\cache");
    const std::filesystem::path expectedUnc(L"\\\\?\\UNC\\server\\share\\cache");
    std::filesystem::path normalizedUnc;
    const bool uncWorks = MiniMapLib::Services::CacheRoot::CacheRoot::MakeExtendedPath(unc, normalizedUnc) &&
        normalizedUnc == expectedUnc;
    std::filesystem::path ignored;
    const bool relativeRejected = !MiniMapLib::Services::CacheRoot::CacheRoot::MakeExtendedPath(L"relative", ignored);
    const bool deviceRejected = !MiniMapLib::Services::CacheRoot::CacheRoot::MakeExtendedPath(
        L"\\\\.\\PhysicalDrive0", ignored);
    _details = "drive=" + std::to_string(ordinaryWorks ? 1 : 0) +
        ";extended=" + std::to_string(extendedWorks ? 1 : 0) +
        ";unc=" + std::to_string(uncWorks ? 1 : 0);
    return ordinaryWorks && extendedWorks && uncWorks && relativeRejected && deviceRejected;
}

/** Creates metadata in process one and writes owner sentinels for the next process to preserve. */
bool CacheRootTestRunner::CreateRestartFixture()
{
    _caseName = "persistent-restart";
    _caseRoot = _workRoot / L"persistent-restart";
    std::error_code error;
    std::filesystem::remove_all(_caseRoot, error);
    error.clear();
    std::filesystem::create_directories(_caseRoot, error);
    if (error || !PopulateOwnerSentinels())
    {
        return false;
    }
    _cacheRoot.Reset();
    ResetCallbackObservations(false);
    if (!Initialize(_primaryExecutable) || !_cacheRoot.IsAdmitted() || _callbackCount != 1)
    {
        return false;
    }
    std::filesystem::create_directories(_caseRoot / L"Terrain", error);
    std::ofstream terrain(_caseRoot / L"Terrain" / L"restart.marker", std::ios::binary);
    terrain << "preserve across process restart";
    std::filesystem::create_directories(_caseRoot / L"Buildings", error);
    std::ofstream buildings(_caseRoot / L"Buildings" / L"restart.marker", std::ios::binary);
    buildings << "preserve across process restart";
    return !error && terrain.good() && buildings.good();
}

/** Verifies process two reuses metadata without callbacks and preserves both owner sentinels. */
bool CacheRootTestRunner::VerifyRestartFixture()
{
    _caseName = "persistent-restart";
    _caseRoot = _workRoot / L"persistent-restart";
    _cacheRoot.Reset();
    ResetCallbackObservations(false);
    const bool initialized = Initialize(_primaryExecutable);
    const bool preserved = std::filesystem::exists(_caseRoot / L"Terrain" / L"restart.marker") &&
        std::filesystem::exists(_caseRoot / L"Buildings" / L"restart.marker");
    const bool passed = initialized && _cacheRoot.IsAdmitted() && _callbackCount == 0 && preserved;
    _transcript = {std::string("persistent-restart-second-process|") + (passed ? "PASS" : "FAIL")};
    return passed && WriteResultTranscript();
}

/** Writes stable result lines for byte-for-byte reference comparison. */
bool CacheRootTestRunner::WriteResultTranscript() const
{
    if (_resultPath.empty())
    {
        return true;
    }
    std::error_code error;
    std::filesystem::create_directories(_resultPath.parent_path(), error);
    if (error)
    {
        return false;
    }
    std::ofstream output(_resultPath, std::ios::binary | std::ios::trunc);
    for (const std::string& line : _transcript)
    {
        output << line << "\n";
    }
    return output.good();
}
