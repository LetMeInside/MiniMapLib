// Defines the isolated CacheRoot regression and compatibility test runner.
#pragma once

#if defined(CACHE_ROOT_REFERENCE_BUILD)
#include "CacheRoot.h"
#else
#include <MiniMapLib/Services/CacheRoot/CacheRoot.h>
#include <MiniMapLib/Library.h>
#endif

#include <filesystem>
#include <string>
#include <vector>
#include <MiniMapLib/Services/Log.h>

/** Runs CacheRoot behavior checks against one isolated root and records a stable comparison transcript. */
/** Owns isolated CacheRoot fixtures, owner callback observations and stable test results. */
class CacheRootTestRunner final : private MiniMapLib::Services::ILog
{
public:
    /** Runs the requested suite or one side of the process-restart check. */
    static int Run(int argumentCount, wchar_t** arguments);

private:
    /** Retains diagnostics written by the Library under regression coverage. */
    void Write(MiniMapLib::Services::Level level, std::string_view utf8) noexcept override;
    MiniMapLib::Services::LoggerRegistration _loggerRegistration;
    std::vector<std::string> _logLines;

    /** Describes byte-level mutations applied to an otherwise valid CacheInfo record. */
    enum class MetadataMutation
    {
        IncorrectSize,
        Truncated,
        IncorrectMagic,
        UnsupportedFormat,
        GraphicsMismatch,
        ExecutableMismatch
    };

    /** Holds paths shared by all cases in this one test process. */
    CacheRootTestRunner(const std::filesystem::path& workRoot,
        const std::filesystem::path& primaryExecutable,
        const std::filesystem::path& alternateExecutable,
        const std::filesystem::path& resultPath);

    /** Runs all deterministic regression cases and writes their stable results. */
    int RunSuite();

    /** Starts a new case with a dedicated root, reset admission state and callback observations. */
    void StartCase(const std::string& caseName, bool startupClearRequested = false);

    /** Creates Terrain and Buildings sentinel files in this case's private root. */
    bool PopulateOwnerSentinels();

    /** Returns true while both simulated owners retain their sentinel files. */
    bool OwnerSentinelsExist() const;

    /** Initializes the current root using the supplied executable and configured startup policy. */
    bool Initialize(const std::filesystem::path& executablePath, const char** failure = nullptr);

    /** Creates valid CacheInfo metadata through the actual implementation under test. */
    bool SeedMetadata(const std::filesystem::path& executablePath);

    /** Reads the complete CacheInfo file into a byte vector. */
    bool ReadMetadata(std::vector<unsigned char>& bytes) const;

    /** Writes exact test bytes to the root CacheInfo path. */
    bool WriteMetadata(const std::vector<unsigned char>& bytes) const;

    /** Checks the serialized record's length, magic, format and graphics revision. */
    bool MetadataHasCurrentFormat(const std::vector<unsigned char>& bytes) const;

    /** Converts metadata bytes to stable lowercase hexadecimal for reference comparison. */
    std::string MetadataHex(const std::vector<unsigned char>& bytes) const;

    /** Instruments owner callback count, order, metadata visibility, admission and result. */
    static bool ClearOwnerCaches(void* context);

    /** Performs the two mocked owner clears in the host's established order. */
    bool ClearOwnerCachesForCase();

    /** Resets callback observations without changing the configured callback outcome. */
    void ResetCallbackObservations(bool clearRequested);

    /** Records a named case and appends its deterministic observations to the transcript. */
    void RecordCase(const std::string& caseName, bool passed);

    /** Records an intentionally untestable scenario with a reason. */
    void RecordSkippedCase(const std::string& caseName, const std::string& reason);

    /** Tests missing metadata, existing owner content, callback ordering and publication. */
    bool TestColdInitialization();

    /** Verifies overlap, conflict rejection, final release and sequential registration. */
    bool TestLoggerRegistration();

    /** Tests a matching warm cache without owner clearing or sentinel loss. */
    bool TestWarmInitialization();

    /** Runs one malformed or incompatible metadata case and verifies invalidation. */
    bool TestMetadataRejection(const std::string& caseName, MetadataMutation mutation);

    /** Tests repeatable real VERSIONINFO fingerprints and distinct fixture identity. */
    bool TestFingerprintRepeatability();

    /** Tests failed fingerprint calculation for a missing or invalid executable. */
    bool TestFingerprintFailure(bool missingExecutable);

    /** Tests forced startup clearing with valid existing metadata. */
    bool TestConfiguredStartupClear();

    /** Tests disabled exit clearing and the requirement for drained file operations. */
    bool TestDisabledExitClear();

    /** Tests successful exit clearing, delayed eligibility and retained one-shot result. */
    bool TestSuccessfulExitClear();

    /** Tests failed exit clearing and retention of the failed one-shot result. */
    bool TestFailedExitClear();

    /** Tests a required startup callback failure keeping admission closed. */
    bool TestStartupCallbackFailure();

    /** Tests deterministic CacheInfo publication failure and temporary-file cleanup. */
    bool TestMetadataPublicationFailure();

    /** Tests deterministic stale CacheInfo removal failure after fingerprint failure. */
    bool TestMetadataRemovalFailure();

    /** Tests replacement of an existing CacheInfo.tmp file during publication. */
    bool TestExistingTemporaryMetadata();

#if !defined(CACHE_ROOT_REFERENCE_BUILD)
    /** Exercises Library clearing of an absent Building owner's persisted subtree. */
    bool TestLibraryTerrainOnlyClearsAbsentBuildingCache();

    /** Exercises Library clearing when no cache root or Building owner has been installed. */
    bool TestLibraryClearWithoutConfiguredOwners();

    /** Verifies failed Library-owned filesystem removal keeps admission closed. */
    bool TestLibraryClearFailureKeepsAdmissionClosed();
#endif

    /** Tests rejection of a relative cache root before callback invocation. */
    bool TestRelativeCacheRoot();

    /** Tests ordinary, normalized, extended, UNC, relative and device path handling. */
    bool TestExtendedPathHandling();

    /** Creates metadata in the first process for the persistent restart scenario. */
    bool CreateRestartFixture();

    /** Reopens the persisted root in a second process without clearing existing sentinels. */
    bool VerifyRestartFixture();

    /** Writes the accumulated canonical result lines to the requested result file. */
    bool WriteResultTranscript() const;

    /** Returns the current CacheInfo path. */
    std::filesystem::path MetadataPath() const;

    /** Returns the current CacheInfo.tmp path. */
    std::filesystem::path TemporaryMetadataPath() const;

    std::filesystem::path _workRoot;
    std::filesystem::path _primaryExecutable;
    std::filesystem::path _alternateExecutable;
    std::filesystem::path _resultPath;
    std::filesystem::path _caseRoot;
    std::string _caseName;
    std::string _details;
    std::string _callbackTrace;
    std::string _lastFailure;
    std::vector<std::string> _transcript;
    MiniMapLib::Services::CacheRoot::CacheRoot _cacheRoot;
    int _passed = 0;
    int _failed = 0;
    int _skipped = 0;
    int _callbackCount = 0;
    bool _startupClearRequested = false;
    bool _callbackShouldSucceed = true;
    bool _callbackInfoExisted = false;
    bool _callbackAdmission = false;
    bool _callbackResult = false;
};
