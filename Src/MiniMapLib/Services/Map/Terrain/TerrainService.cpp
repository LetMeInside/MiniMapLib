// Coordinates terrain selection, immutable encoded-image delivery and opaque private capture-session_ requests.
// Native capture and residency operations remain owned by the existing capture session_ classes.
#include "TerrainService.h"
#include <MiniMapLib/Services/Map/Terrain/Capture/PrivateStreamingDefinition.h>
#include <MiniMapLib/Services/Map/Terrain/Capture/CaptureResidency.h>
#include <MiniMapLib/Services/Map/Terrain/Capture/PrivateStreamingSession.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainProfile.h>
#include "Acquisition/TerrainImageAcquisition.h"
#include <MiniMapLib/Services/Map/Terrain/Processing/TerrainBc1Codec.h>
#include "Processing/TerrainImageProcessing.h"
#include <MiniMapLib/Services/Map/Terrain/Cache/TerrainCacheRecord.h>
#include <MiniMapLib/Services/Map/Terrain/Cache/TerrainFileCache.h>
#include <chrono>
#include <cstring>
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
#include <string_view>
#endif

#include <limits>
#include <algorithm>
#include <atomic>
#include <deque>
#include <list>
#include <exception>
#include <stdexcept>
#include <utility>

namespace MiniMapLib::Services::Map::Terrain
{
    struct TerrainService::RetainedSource
    {
        Registration Provider;
        std::shared_ptr<const TerrainImage> Image;
        ITerrainSourceRetrieval::Inspection Inspection;
    };

    struct TerrainService::Entry
    {
        std::shared_ptr<ITerrainDataProvider> Provider;
        ITerrainDataProvider::Coverage Coverage;
        std::shared_ptr<const RegistrationIdentity> Identity;
    };

    enum class TerrainService::CaptureBatchPhase
    {
        Idle, PendingResidencyAdmission, AwaitingResidency, Capturing, Processing, AwaitingCaptureRetirement
    };

    /** Owns one stable transient page identity and immutable image for the current Library session. */
    struct TerrainService::TransientCapturePage
    {
        Cache::TerrainCacheIdentity Identity;
        std::shared_ptr<const TerrainImage> Image;
    };

    struct TerrainService::CaptureBatchState
    {
        static constexpr std::size_t MaximumRetainedTransientPages = 16;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        std::chrono::steady_clock::time_point AdmissionStart{};
        double CacheLockWaitMs = 0.0;
#endif
        CaptureBatchStatus Status = CaptureBatchStatus::Idle;
        CaptureBatchPhase Phase = CaptureBatchPhase::Idle;
        std::vector<ITerrainDataProvider::CaptureDefinition> Definitions;
        std::vector<std::size_t> MissingDefinitionIndices;
        std::size_t NextMissingIndex = 0;
        std::size_t PassIndex = 0;
        std::unique_ptr<Processing::TerrainCaptureComposition> Composition;
        std::shared_ptr<std::atomic_bool> StoreAdmission;
        std::size_t CompletedImages = 0;
        std::size_t TotalImages = 0;
        std::size_t MissingCacheImages = 0;
        std::size_t InvalidCacheRecords = 0;
        CacheResult Cache;
        std::string Error;
        std::shared_ptr<const TerrainImage> UnpersistedImage;
        std::vector<TransientCapturePage> TransientPages;
        Session Context;
        Native::WorldHandle GameplayWorld{};
        Native::TerrainBindings PendingBindings{};
        bool OwnsStreamingSession = false;
    };

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    struct TerrainService::CacheLockWaitObservation final
    {
        std::chrono::steady_clock::time_point StartedAt{};
        double WaitMs = 0.0;
        bool Active = false;
    };
#endif

    struct TerrainService::State
    {
        bool _loggerConfigured = false;
        std::chrono::steady_clock::time_point _progressionWindowStart{};
        std::chrono::steady_clock::time_point _lastProgressionReport{};
        std::chrono::steady_clock::time_point _lastProgressionCall{};
        std::uint64_t _progressionCalls = 0;
        std::uint64_t _progressionSessionCalls = 0;
        std::uint64_t _progressionNoSessionCalls = 0;
        std::uint64_t _reportedProgressionCalls = 0;
        std::uint64_t _reportedProgressionSessionCalls = 0;
        std::uint64_t _reportedProgressionNoSessionCalls = 0;
        Capture::PrivateStreamingSession::Status _reportedProgressionStatus =
            Capture::PrivateStreamingSession::Status::Inactive;
        bool _reportedProgressionSessionPresent = false;
        bool _hasReportedProgressionSession = false;
        bool _hasReportedProgressionStatus = false;
        struct FailureState final
        {
            std::string Reason;
            std::chrono::steady_clock::time_point LastReported{};
            std::uint64_t SuppressedCount = 0;
        };
        mutable std::mutex _diagnosticMutex;
        mutable std::map<std::string, FailureState> _reportedFailures;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const ImageRequestTrace* _imageRequestTrace = nullptr;
#endif
        std::optional<Session> _session;
        std::vector<Entry> _entries;
        std::optional<ITerrainDataProvider::Position> _physicalPosition;
        Registration _selectedProvider;
        std::string _selectedRegionId;
        std::uint64_t _selectionRevision = 0;
        std::list<std::shared_ptr<Acquisition::TerrainImageAcquisition>> _imageRequests;
        std::deque<std::shared_ptr<Acquisition::TerrainImageAcquisition>> _pendingImageRequests;
        std::optional<TerrainImageDelivery::Stamp> _lastRequestStamp;
        RetainedSource _retainedSource;
        bool _advancingImages = false;
        CaptureBatchState _privateCaptureBatch;
        bool _advancingCaptureBatch = false;
        std::unique_ptr<Processing::TerrainImageProcessing> _imageProcessing;
        std::uint64_t _nextProcessingRequestId = 0;
        std::uint64_t _activeProcessingRequestId = 0;
        std::unique_ptr<Cache::TerrainFileCache> _fileCache;
        std::unique_ptr<Capture::PrivateStreamingSession> _privateStreaming;
        std::optional<ITerrainDataProvider::CaptureDefinition> _privateCaptureDefinition;
        CacheResult _privateCaptureCacheResult;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        bool _exportCaptureDiagnostics = false;
        std::chrono::steady_clock::time_point _privateCaptureStart{};
#endif
    };

    /** Returns the existing retained source registration by reference for the friend acquisition implementation. */
    const TerrainService::Registration& TerrainService::GetRetainedSourceProvider() const noexcept
    {
        return _state->_retainedSource.Provider;
    }

    /** Returns the existing shared immutable image owner by reference without copying its payload. */
    const std::shared_ptr<const TerrainImage>& TerrainService::GetRetainedSourceImage() const noexcept
    {
        return _state->_retainedSource.Image;
    }

    /** Returns the existing source inspection by reference for exact retained-source validation. */
    const ITerrainSourceRetrieval::Inspection& TerrainService::GetRetainedSourceInspection() const noexcept
    {
        return _state->_retainedSource.Inspection;
    }

    /** Stores the same three copied values as the former retained-source aggregate assignment. */
    void TerrainService::SetRetainedSource(const Registration& provider,
        const std::shared_ptr<const TerrainImage>& image,
        const ITerrainSourceRetrieval::Inspection& inspection)
    {
        _state->_retainedSource = {provider, image, inspection};
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Returns the call-local diagnostics pointer stored in this service's opaque state. */
    const TerrainService::ImageRequestTrace* TerrainService::GetImageRequestTrace() const noexcept
    {
        return _state->_imageRequestTrace;
    }
#endif

    /** Creates inert metadata/cache ownership without touching the filesystem or constructing providers. */
    TerrainService::TerrainService() : _state(std::make_unique<State>()) {}

    /** Records initialization only while the linked binary has a registered logger. */
    bool TerrainService::SetLogger() noexcept
    {
        if (_state->_loggerConfigured)
        {
            return true;
        }
        if (!MiniMapLib::Services::LoggerRegistration::HasRegisteredLogger())
        {
            return false;
        }
        _state->_loggerConfigured = true;
        return true;
    }

    /** Returns whether this service completed the existing logger-dependent setup step. */
    bool TerrainService::HasLogger() const noexcept
    {
        return _state->_loggerConfigured;
    }


    /** Reports changed failures immediately and repeats identical failures only after a bounded interval. */
    void TerrainService::ReportOperationalFailure(std::string_view operation, std::string_view identity,
        std::string_view reason) const noexcept
    {
        if (!HasLogger())
        {
            return;
        }
        try
        {
            std::string key(operation);
            key.push_back('\x1f');
            key.append(identity);
            const auto now = std::chrono::steady_clock::now();
            std::lock_guard lock(_state->_diagnosticMutex);
            auto [entry, inserted] = _state->_reportedFailures.try_emplace(std::move(key));
            const auto suppressed = entry->second.SuppressedCount;
            entry->second.Reason.assign(reason);
            entry->second.LastReported = now;
            entry->second.SuppressedCount = 0;
            if (_state->_reportedFailures.size() > 128)
            {
                const auto oldest = std::min_element(_state->_reportedFailures.begin(),
                    _state->_reportedFailures.end(), [](const auto& left, const auto& right)
                    {
                        return left.second.LastReported < right.second.LastReported;
                    });
                if (oldest != _state->_reportedFailures.end() && oldest != entry)
                {
                    _state->_reportedFailures.erase(oldest);
                }
            }
            const bool temporaryAdmissionDelay = operation == "PrivateTerrainStreamingAdmission" &&
                (reason == "garbage-collection-locking-active" ||
                    reason == "incremental-purge-pending" ||
                    reason == "incremental-reachability-pending");
            const auto severity = temporaryAdmissionDelay
                ? Services::Level::Warn
                : Services::Level::Error;
            const char* const description = temporaryAdmissionDelay
                ? "MiniMap Terrain admission deferred, operation = %.*s, identity = %.*s, reason = %.*s, suppressed = %llu"
                : "MiniMap Terrain operation failed, operation = %.*s, identity = %.*s, reason = %.*s, suppressed = %llu";
            Services::Logf(severity,
                description,
                static_cast<int>(operation.size()), operation.data(), static_cast<int>(identity.size()), identity.data(),
                static_cast<int>(reason.size()), reason.data(), static_cast<unsigned long long>(suppressed));
        }
        catch (...)
        {
            Services::Logf( Services::Level::Error,
                "MiniMap Terrain operation failed, operation = %.*s, reason = diagnostic allocation failed",
                static_cast<int>(operation.size()), operation.data());
        }
    }

    /** Emits one recovery event and forgets the matching stable failure identity. */
    void TerrainService::ReportOperationalRecovery(std::string_view operation, std::string_view identity) const noexcept
    {
        if (!HasLogger())
        {
            return;
        }
        try
        {
            std::string key(operation);
            key.push_back('\x1f');
            key.append(identity);
            std::lock_guard lock(_state->_diagnosticMutex);
            if (_state->_reportedFailures.erase(key) != 0)
            {
                Services::Logf( Services::Level::Info,
                    "MiniMap Terrain operation recovered, operation = %.*s, identity = %.*s",
                    static_cast<int>(operation.size()), operation.data(),
                    static_cast<int>(identity.size()), identity.data());
            }
        }
        catch (...)
        {
            Services::Logf( Services::Level::Error,
                "MiniMap Terrain recovery report could not be retained");
        }
    }

    /** Releases CPU state; the application first acknowledges private native shutdown and drains cache operations. */
    TerrainService::~TerrainService()
    {
        if (_state->_imageProcessing)
            _state->_imageProcessing->Stop();
        InvalidateImageRequests();
    }


    /** Copies one stable private-streaming admission rejection code and reports failure. */
    bool TerrainService::RejectPrivateStreaming(std::string* rejectionReason, const char* reason)
    {
        if (rejectionReason)
            *rejectionReason = reason;
        return false;
    }

    /** Keeps one DLL-lifetime native owner even when a failed native submission leaves retirement debt. */
    bool TerrainService::RequestPrivateStreaming(const ITerrainDataProvider::CaptureDefinition& definition,
        Native::WorldHandle gameplayWorld, Native::TerrainBindings bindings, std::string* rejectionReason)
    {
        if (rejectionReason)
            rejectionReason->clear();
        if (!HasLogger())
            return RejectPrivateStreaming(rejectionReason, "required operational logger was not configured");
        if (!_state->_session)
            return RejectPrivateStreaming(rejectionReason, "gameplay-session_-unavailable");
        if (!_state->_imageProcessing)
            return RejectPrivateStreaming(rejectionReason, "image-processing-worker-unavailable");
        if (_state->_privateStreaming)
            return RejectPrivateStreaming(rejectionReason, "private-streaming-session_-already-owned");
        if (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Running && !_state->_advancingCaptureBatch)
            return RejectPrivateStreaming(rejectionReason, "capture-batch-submission-outside-advancement");
        const char* conversionRejection = nullptr;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto conversionStart = std::chrono::steady_clock::now();
#endif
        auto streaming = Capture::PrivateStreamingDefinition::FromCaptureDefinition(
            definition, bindings.Names, &conversionRejection);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const double conversionMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - conversionStart).count();
#endif
        if (!streaming)
            return RejectPrivateStreaming(rejectionReason, conversionRejection
                ? conversionRejection : "streaming-definition-conversion-failed");
        const bool accepted = SubmitPrivateStreaming(
            std::move(*streaming), definition, gameplayWorld, bindings, rejectionReason);
        const std::string failureIdentity = definition.Source.SourceId + "/" + definition.Page.CollectionKey;
        if (accepted)
        {
            ReportOperationalRecovery("PrivateTerrainStreamingAdmission", failureIdentity);
        }
        else
        {
            const std::string reason = rejectionReason && !rejectionReason->empty()
                ? *rejectionReason : "private Terrain streaming submission rejected";
            ReportOperationalFailure("PrivateTerrainStreamingAdmission", failureIdentity, reason);
        }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
                Services::Logf( Services::Level::Debug,
                    "MiniMap: private streaming admission source=%s definitionConversionMs=%.2f "
            "sessionSubmitMs=%.2f accepted=%u rejection=%s",
            definition.Source.SourceId.c_str(), conversionMs,
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - conversionStart).count() - conversionMs,
            accepted ? 1u : 0u, rejectionReason && !rejectionReason->empty()
                ? rejectionReason->c_str() : "none");
#endif
        return accepted;
    }

    /** Submits the converted values and preserves both rejection details and any native retirement debt. */
    bool TerrainService::SubmitPrivateStreaming(Capture::PrivateStreamingDefinition definition,
        const ITerrainDataProvider::CaptureDefinition& residencyDefinition,
        Native::WorldHandle gameplayWorld, Native::TerrainBindings bindings, std::string* rejectionReason)
    {
        _state->_privateStreaming = std::make_unique<Capture::PrivateStreamingSession>();
        const char* submitRejection = nullptr;
        const bool accepted = _state->_privateStreaming->Submit(std::move(definition), gameplayWorld, _state->_session->Generation,
            residencyDefinition, bindings, &submitRejection);
        if (!accepted && rejectionReason)
        {
            const auto& sessionReason = _state->_privateStreaming->GetReason();
            if (!sessionReason.empty())
                *rejectionReason = sessionReason;
            else if (submitRejection)
                *rejectionReason = submitRejection;
            else
                *rejectionReason = "private-session_-submit-not-accepted";
        }
        if (!accepted && _state->_privateStreaming->GetStatus() == Capture::PrivateStreamingSession::Status::Inactive &&
            _state->_privateStreaming->TryShutdown())
        {
            _state->_privateStreaming.reset();
        }
        return accepted;
    }

    /** Submits one resolved batch pass to its private session_ and rechecks ownership after native entry. */
    bool TerrainService::SubmitPrivateCapturePass(const ITerrainDataProvider::CaptureDefinition& definition,
        const char** rejectionReason, bool* deferred)
    {
        if (rejectionReason)
            *rejectionReason = nullptr;
        if (deferred)
            *deferred = false;
        if (!_state->_session || !_state->_imageProcessing || _state->_imageProcessing->IsBusy() || !_state->_privateStreaming)
        {
            if (rejectionReason)
                *rejectionReason = "terrain-service-capture-admission-unavailable";
            return false;
        }
        const auto batchContext = _state->_privateCaptureBatch.Context;
        auto admittedDefinition = definition;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto admissionStart = std::chrono::steady_clock::now();
#endif
        const bool accepted = _state->_privateStreaming->RequestCapture(
            definition, _state->_session->Generation, rejectionReason, deferred);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto* page = GetCurrentBatchPage();
        const std::size_t pass = page ? _state->_privateCaptureBatch.PassIndex + 1u : 1u;
        const std::size_t passCount = page ? page->AdditionalPasses.size() + 1u : 1u;
        Services::Logf( Services::Level::Debug,
            "MiniMap: private capture admission source=%s pass=%zu/%zu gameThreadCallMs=%.2f accepted=%u deferred=%u rejection=%s",
            definition.Source.SourceId.c_str(), pass, passCount,
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - admissionStart).count(),
            accepted ? 1u : 0u, deferred && *deferred ? 1u : 0u,
            rejectionReason && *rejectionReason ? *rejectionReason : "none");
#endif
        if (!accepted)
            return false;
        if (_state->_privateCaptureBatch.Status != CaptureBatchStatus::Running ||
            !_state->_session || *_state->_session != batchContext) return false;
        if (!_state->_privateStreaming->ApplyResolvedSpatialConfiguration(admittedDefinition))
        {
            if (rejectionReason)
                *rejectionReason = "runtime-spatial-configuration-unavailable";
            return false;
        }
        _state->_privateCaptureDefinition = std::move(admittedDefinition);
        _state->_privateCaptureCacheResult = {};
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        _state->_privateCaptureStart = std::chrono::steady_clock::now();
#endif
        return accepted;
    }

    /** Transfers immutable completed output without exposing the private capture world or native target. */
    std::shared_ptr<const TerrainImage> TerrainService::TakePrivateCaptureImage()
    {
        if (!_state->_privateStreaming ||
            (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Running && !_state->_advancingCaptureBatch)) return nullptr;
        auto image = _state->_privateStreaming->TakeCompletedImage();
        if (!image || !_state->_privateCaptureDefinition) return image;
        const auto& definition = *_state->_privateCaptureDefinition;
        if (!MatchesCaptureDefinition(*image, definition))
        {
            _state->_privateCaptureCacheResult = {CacheStatus::InvalidInput};
            _state->_privateCaptureDefinition.reset();
            return image;
        }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Running &&
            _state->_privateCaptureBatch.NextMissingIndex == 0)
        {
            Services::Logf( Services::Level::Info,
                    "MiniMap: first immutable terrain image accepted source=%s admissionToImageMs=%.2f",
                    definition.Source.SourceId.c_str(), std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - _state->_privateCaptureBatch.AdmissionStart).count());
        }
#endif
        _state->_privateCaptureDefinition.reset();
        return image;
    }

    /** Returns the exact persistence result without changing capture or native ownership. */
    TerrainService::CacheResult TerrainService::GetPrivateCaptureCacheResult() const noexcept
    {
        return _state->_privateCaptureCacheResult;
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Applies application-owned Debug export configuration without performing file operations. */
    void TerrainService::ConfigureCaptureDiagnosticExport(bool enabled) noexcept
    {
        _state->_exportCaptureDiagnostics = enabled;
    }

    /** Retains pre-compression views only when they differ from lossless published RGBA8 pixels. */
    bool TerrainService::HasDistinctPreCompressionDiagnostic(
        const ITerrainDataProvider::CaptureDefinition& definition) noexcept
    {
        const bool identicalResolution = definition.CaptureWidthPixels == definition.WidthPixels &&
            definition.CaptureHeightPixels == definition.HeightPixels;
        return definition.OutputEncoding != TerrainImage::Encoding::Rgba8 || !identicalResolution;
    }
#endif

    /** Associates captures through stable output metadata and the provider's established page naming. */
    bool TerrainService::CreateCaptureCacheIdentity(
        const ITerrainDataProvider::CaptureDefinition& definition,
        Cache::TerrainCacheIdentity& identity) const
    {
        identity = {definition.Source, definition.Source.SourceId,
            definition.WidthPixels, definition.HeightPixels, definition.OutputEncoding,
            definition.SRgb, definition.ImageRegistration, definition.Page};
        return identity.IsValid();
    }

    /** Matches admitted output metadata, relying on immutable image construction for storage validity. */
    bool TerrainService::MatchesCaptureDefinition(const TerrainImage& image,
        const ITerrainDataProvider::CaptureDefinition& definition) const
    {
        const auto& actual = image.GetRegistration();
        const auto& expected = definition.ImageRegistration;
        return definition.Source.IsValid() && expected.IsValid() &&
            TerrainImage::IsValidSourceDimensions(definition.WidthPixels, definition.HeightPixels) &&
            image.GetIdentity() == definition.Source &&
            image.GetWidthPixels() == definition.WidthPixels && image.GetHeightPixels() == definition.HeightPixels &&
            image.IsSRgb() == definition.SRgb && actual.Origin.X == expected.Origin.X &&
            actual.Origin.Y == expected.Origin.Y && actual.U.X == expected.U.X && actual.U.Y == expected.U.Y &&
            actual.V.X == expected.V.X && actual.V.Y == expected.V.Y &&
            image.GetEncoding() == definition.OutputEncoding;
    }

    /** Rebuilds and compares cache ownership from the definition admitted for this capture. */
    bool TerrainService::MatchesCaptureCacheIdentity(const Cache::TerrainCacheIdentity& identity,
        const ITerrainDataProvider::CaptureDefinition& definition) const
    {
        Cache::TerrainCacheIdentity expected;
        if (!CreateCaptureCacheIdentity(definition, expected))
            return false;
        return identity.Source == expected.Source && identity.Locator == expected.Locator &&
            identity.Width == expected.Width && identity.Height == expected.Height &&
            identity.Encoding == expected.Encoding && identity.SRgb == expected.SRgb &&
            identity.Registration.Origin.X == expected.Registration.Origin.X &&
            identity.Registration.Origin.Y == expected.Registration.Origin.Y &&
            identity.Registration.U.X == expected.Registration.U.X &&
            identity.Registration.U.Y == expected.Registration.U.Y &&
            identity.Registration.V.X == expected.Registration.V.X &&
            identity.Registration.V.Y == expected.Registration.V.Y && identity.Page == expected.Page;
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Resolves the existing diagnostics subtree and safe page basename on the game thread. */
    bool TerrainService::GetCaptureDiagnosticPath(
        const ITerrainDataProvider::CaptureDefinition& definition,
        std::filesystem::path& directory, std::wstring& baseName) const
    {
        std::filesystem::path terrainCacheRoot;
        if (!GetTerrainCacheRoot(terrainCacheRoot) ||
            !Cache::TerrainCacheRecord::GetFilename(definition.Page, baseName))
            return false;
        const std::wstring terrainSuffix = L".terrain";
        if (baseName.size() < terrainSuffix.size())
            return false;
        baseName.resize(baseName.size() - terrainSuffix.size());
        if (definition.Page.FilenameStem.empty() && definition.Page.X == 0 && definition.Page.Y == 0)
        {
            const std::wstring originSuffix = L"_0_0";
            if (baseName.size() < originSuffix.size())
                return false;
            baseName.resize(baseName.size() - originSuffix.size());
        }
        directory = terrainCacheRoot / L"Diagnostics";
        return true;
    }
#endif

    /** Admits a validated finite collection, probes every page, then creates one shared resident world if needed. */
    bool TerrainService::RequestPrivateCaptureBatch(
        const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions,
        Native::WorldHandle gameplayWorld, Native::TerrainBindings bindings)
    {
        if (!HasLogger())
        {
            return false;
        }
        auto admittedDefinitions = definitions;
        for (auto& definition : admittedDefinitions)
            definition.ApplySpatialResolutionIdentity();
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope timing(
            MiniMapLib::TerrainProfile::CaptureAdvancement,
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::BatchRequest,
            definitions.empty() ? std::string_view{} : definitions.front().Page.CollectionKey,
            "batch_admission", "");
#endif
        if (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Running) return false;
        std::vector<TransientCapturePage> retainedPages;
        bool sameSession = false;
        try
        {
            if (!InitializePrivateCaptureBatch(admittedDefinitions, bindings, retainedPages, sameSession))
                return false;
            return AdmitPrivateCaptureBatch(
                admittedDefinitions, gameplayWorld, bindings, sameSession, retainedPages);
        }
        catch (const std::exception& error)
        {
            FailPrivateCaptureBatch(error.what());
            throw;
        }
        catch (...)
        {
            FailPrivateCaptureBatch("Capture batch cache admission threw an unknown exception.");
            throw;
        }
    }

    /** Validates and starts one exact batch while preserving eligible transient pages for its session. */
    bool TerrainService::InitializePrivateCaptureBatch(
        const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions,
        Native::TerrainBindings bindings, std::vector<TransientCapturePage>& retainedPages,
        bool& sameSession)
    {
        retainedPages = std::move(_state->_privateCaptureBatch.TransientPages);
        sameSession = _state->_session && _state->_privateCaptureBatch.Context == *_state->_session;
        std::string validationError;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope validationTiming(
            MiniMapLib::TerrainProfile::CaptureAdvancement,
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::BatchValidation);
#endif
        if (!ValidatePrivateCaptureBatch(definitions, validationError))
        {
            _state->_privateCaptureBatch = {};
            if (sameSession)
                _state->_privateCaptureBatch.TransientPages = std::move(retainedPages);
            _state->_privateCaptureBatch.PendingBindings = bindings;
            _state->_privateCaptureBatch.Status = CaptureBatchStatus::Failed;
            _state->_privateCaptureBatch.TotalImages = definitions.size();
            _state->_privateCaptureBatch.Definitions = definitions;
            if (_state->_session)
                _state->_privateCaptureBatch.Context = *_state->_session;
            _state->_privateCaptureBatch.Error = std::move(validationError);
            Services::Logf( Services::Level::Error,
                "MiniMap: private terrain capture batch failed during validation: %s",
                _state->_privateCaptureBatch.Error.c_str());
            _state->_privateCaptureBatch.PendingBindings = {};
            return false;
        }
        _state->_privateCaptureBatch = {};
        _state->_privateCaptureBatch.PendingBindings = bindings;
        _state->_privateCaptureBatch.Status = CaptureBatchStatus::Running;
        _state->_privateCaptureBatch.TotalImages = definitions.size();
        _state->_privateCaptureBatch.Definitions = definitions;
        _state->_privateCaptureBatch.Context = *_state->_session;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        _state->_privateCaptureBatch.AdmissionStart = std::chrono::steady_clock::now();
#endif
        return true;
    }

    /** Carries every retained page across same-session transient batches within the existing page limit. */
    void TerrainService::CarryTransientCapturePages(
        std::vector<TransientCapturePage>& retainedPages,
        const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions, bool sameSession)
    {
        if (!sameSession || definitions.empty() ||
            definitions.front().Persistence != ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient)
            return;
        for (auto& retainedPage : retainedPages)
        {
            if (_state->_privateCaptureBatch.TransientPages.size() ==
                CaptureBatchState::MaximumRetainedTransientPages)
                _state->_privateCaptureBatch.TransientPages.erase(
                    _state->_privateCaptureBatch.TransientPages.begin());
            _state->_privateCaptureBatch.TransientPages.push_back(std::move(retainedPage));
        }
    }

    /** Reuses retained transient output or persistent records, then submits misses through the existing owner. */
    bool TerrainService::AdmitPrivateCaptureBatch(
        const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions,
        Native::WorldHandle gameplayWorld, Native::TerrainBindings bindings, bool sameSession,
        std::vector<TransientCapturePage>& retainedPages)
    {
        _state->_privateCaptureBatch.GameplayWorld = gameplayWorld;
        CarryTransientCapturePages(retainedPages, definitions, sameSession);
        bool cacheAccepted = false;
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope cacheTiming(
                MiniMapLib::TerrainProfile::CaptureAdvancement,
                MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::CacheAdmission);
#endif
            cacheAccepted = CheckPrivateCaptureBatchCache();
        }
        if (!cacheAccepted)
            return false;
        LogPrivateCaptureBatchCacheSummary();
        if (_state->_privateCaptureBatch.MissingDefinitionIndices.empty())
        {
            CompletePrivateCaptureBatchFromCache();
            return true;
        }
        if (_state->_privateStreaming || !gameplayWorld || !bindings.Admission.Prepare ||
            !bindings.Admission.Retire || !bindings.CreatePackageLoadRequest)
        {
            FailPrivateCaptureBatch("A current gameplay world and an unused private streaming slot are required.");
            return false;
        }
        _state->_privateCaptureBatch.Phase = CaptureBatchPhase::PendingResidencyAdmission;
        return SubmitPrivateCaptureResidency();
    }

    /** Validates page hits with the same complete record identity and exposes only copied batch state. */
    TerrainService::CaptureBatchDelivery TerrainService::GetPrivateCaptureBatchDelivery() const
    {
        return {_state->_privateCaptureBatch.Status, _state->_privateCaptureBatch.CompletedImages,
            _state->_privateCaptureBatch.TotalImages, _state->_privateCaptureBatch.MissingCacheImages,
            _state->_privateCaptureBatch.InvalidCacheRecords, _state->_privateCaptureBatch.Cache,
            _state->_privateCaptureBatch.Error, _state->_privateCaptureBatch.UnpersistedImage};
    }

    /** Checks one exact immutable definition against cache admission and completed batch progression. */
    TerrainService::CaptureOutputState TerrainService::GetPrivateCaptureOutputState(
        const ITerrainDataProvider::CaptureDefinition& definition) const noexcept
    {
        if (!_state->_session || !_state->_session->IsValid())
            return CaptureOutputState::Unavailable;
        if (definition.Persistence == ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient &&
            GetTransientCaptureImage(definition))
            return CaptureOutputState::CacheReady;
        if (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Idle ||
            _state->_privateCaptureBatch.Context != *_state->_session)
            return CaptureOutputState::AwaitingBatchAdmission;
        std::size_t definitionIndex = _state->_privateCaptureBatch.Definitions.size();
        for (std::size_t index = 0; index < _state->_privateCaptureBatch.Definitions.size(); ++index)
        {
            if (HasSameCaptureOutput(definition, _state->_privateCaptureBatch.Definitions[index]))
            {
                definitionIndex = index;
                break;
            }
        }
        if (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Failed ||
            _state->_privateCaptureBatch.Status == CaptureBatchStatus::Cancelled)
            return definitionIndex < _state->_privateCaptureBatch.Definitions.size() ||
                _state->_privateCaptureBatch.Definitions.empty()
                ? CaptureOutputState::CacheReady
                : CaptureOutputState::Unavailable;
        if (definitionIndex >= _state->_privateCaptureBatch.Definitions.size())
            return definition.Persistence == ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient
                ? CaptureOutputState::AwaitingBatchAdmission
                : CaptureOutputState::Unavailable;
        if (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Completed)
            return CaptureOutputState::CacheReady;
        const auto missing = std::find(_state->_privateCaptureBatch.MissingDefinitionIndices.begin(),
            _state->_privateCaptureBatch.MissingDefinitionIndices.end(), definitionIndex);
        if (missing == _state->_privateCaptureBatch.MissingDefinitionIndices.end())
            return CaptureOutputState::CacheReady;
        const auto missingPosition = static_cast<std::size_t>(std::distance(
            _state->_privateCaptureBatch.MissingDefinitionIndices.begin(), missing));
        return missingPosition < _state->_privateCaptureBatch.NextMissingIndex
            ? CaptureOutputState::CacheReady
            : CaptureOutputState::Generating;
    }

    /** Returns one immutable transient page only while its application session and stable identity match. */
    std::shared_ptr<const TerrainImage> TerrainService::GetTransientCaptureImage(
        const ITerrainDataProvider::CaptureDefinition& definition) const noexcept
    {
        if (!_state->_session || !_state->_session->IsValid() ||
            _state->_privateCaptureBatch.Context != *_state->_session ||
            definition.Persistence != ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient)
            return {};
        try
        {
            Cache::TerrainCacheIdentity identity;
            if (!CreateCaptureCacheIdentity(definition, identity))
                return {};
            for (const auto& page : _state->_privateCaptureBatch.TransientPages)
            {
                if (HasSameCaptureCacheIdentity(page.Identity, identity) && page.Image &&
                    MatchesCaptureDefinition(*page.Image, definition))
                    return page.Image;
            }
        }
        catch (const std::exception& exception)
        {
            Logf( Level::Error,
                "MiniMap Terrain operation failed, operation = GetTransientCaptureImage, world = %s, generation = %llu, reason = %s",
                _state->_session->WorldId.c_str(),
                static_cast<unsigned long long>(_state->_session->Generation), exception.what());
            return {};
        }
        catch (...)
        {
            Logf( Level::Error,
                "MiniMap Terrain operation failed, operation = GetTransientCaptureImage, world = %s, generation = %llu, reason = unknown exception",
                _state->_session->WorldId.c_str(),
                static_cast<unsigned long long>(_state->_session->Generation));
            return {};
        }
        return {};
    }

    /** Marks the current generation terminal while keeping exact definitions available for one cache check. */
    void TerrainService::RejectPrivateCaptureBatchAdmission(
        const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions, std::string reason)
    {
        if (!_state->_session || _state->_privateCaptureBatch.Status == CaptureBatchStatus::Running ||
            (_state->_privateCaptureBatch.Context == *_state->_session &&
                _state->_privateCaptureBatch.Status != CaptureBatchStatus::Idle))
            return;
        _state->_privateCaptureBatch = {};
        _state->_privateCaptureBatch.Status = CaptureBatchStatus::Failed;
        _state->_privateCaptureBatch.Context = *_state->_session;
        _state->_privateCaptureBatch.TotalImages = definitions.size();
        _state->_privateCaptureBatch.Definitions = definitions;
        _state->_privateCaptureBatch.Error = std::move(reason);
        Services::Logf( Services::Level::Error,
            "MiniMap: private terrain capture batch admission failed: %s",
            _state->_privateCaptureBatch.Error.c_str());
        _state->_privateCaptureBatch.PendingBindings = {};
    }

    /** Logs completed cache probe counts after the full output set was inspected successfully. */
    void TerrainService::LogPrivateCaptureBatchCacheSummary() const
    {
        const bool transient = !_state->_privateCaptureBatch.Definitions.empty() &&
            _state->_privateCaptureBatch.Definitions.front().Persistence ==
                ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient;
        if (transient)
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            Services::Logf( Services::Level::Info,
                "MiniMap: private terrain capture batch admitted, transientImages = %zu, retainedPages = %zu, missingPages = %zu",
                _state->_privateCaptureBatch.TotalImages,
                _state->_privateCaptureBatch.TotalImages - _state->_privateCaptureBatch.MissingCacheImages,
                _state->_privateCaptureBatch.MissingCacheImages);
#else
            Services::Logf( Services::Level::Info,
                "MiniMap: private terrain capture batch admitted, transientImages = %zu, retainedPages = %zu, missingPages = %zu",
                _state->_privateCaptureBatch.TotalImages,
                _state->_privateCaptureBatch.TotalImages - _state->_privateCaptureBatch.MissingCacheImages,
                _state->_privateCaptureBatch.MissingCacheImages);
#endif
            return;
        }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            Services::Logf( Services::Level::Debug,
                "MiniMap: private terrain capture batch admitted images=%zu cacheHits=%zu cacheMisses=%zu invalidRecords=%zu cacheLockWaitMs=%.2f",
            _state->_privateCaptureBatch.TotalImages,
            _state->_privateCaptureBatch.TotalImages - _state->_privateCaptureBatch.MissingCacheImages,
            _state->_privateCaptureBatch.MissingCacheImages,
            _state->_privateCaptureBatch.InvalidCacheRecords, _state->_privateCaptureBatch.CacheLockWaitMs);
#else
        Services::Logf( Services::Level::Info,
            "MiniMap: private terrain capture batch admitted images=%zu cacheHits=%zu cacheMisses=%zu invalidRecords=%zu",
            _state->_privateCaptureBatch.TotalImages,
            _state->_privateCaptureBatch.TotalImages - _state->_privateCaptureBatch.MissingCacheImages,
            _state->_privateCaptureBatch.MissingCacheImages,
            _state->_privateCaptureBatch.InvalidCacheRecords);
#endif
    }

    /** Completes cache-only batches without creating private streaming ownership. */
    void TerrainService::CompletePrivateCaptureBatchFromCache()
    {
        _state->_privateCaptureBatch.Status = CaptureBatchStatus::Completed;
        _state->_privateCaptureBatch.Phase = CaptureBatchPhase::Idle;
        const bool transient = !_state->_privateCaptureBatch.Definitions.empty() &&
            _state->_privateCaptureBatch.Definitions.front().Persistence ==
                ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            Services::Logf( Services::Level::Info,
                transient
                    ? "MiniMap: private terrain capture batch completed from retained transient pages, images = %zu, totalBatchMs = %.2f"
                    : "MiniMap: private terrain capture batch completed from cache images=%zu totalBatchMs=%.2f",
                _state->_privateCaptureBatch.CompletedImages, std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - _state->_privateCaptureBatch.AdmissionStart).count());
#else
            Services::Logf( Services::Level::Info,
                transient
                    ? "MiniMap: private terrain capture batch completed from retained transient pages, images = %zu"
                    : "MiniMap: private terrain capture batch completed from cache images=%zu",
                _state->_privateCaptureBatch.CompletedImages);
#endif
        _state->_privateCaptureBatch.PendingBindings = {};
    }

    /** Rejects unsupported definitions, duplicate output/page identities and divergent residency requirements. */
    bool TerrainService::ValidatePrivateCaptureBatch(
        const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions, std::string& error) const
    {
        if (!_state->_session || !_state->_session->IsValid() || definitions.empty())
        {
            error = "Capture batch requires a current gameplay session_ and at least one definition.";
            return false;
        }
        if (!ValidateCaptureBatchPersistencePolicy(definitions, error))
            return false;
        std::vector<std::wstring> filenames;
        filenames.reserve(definitions.size());
        for (std::size_t index = 0; index < definitions.size(); ++index)
        {
            Cache::TerrainCacheIdentity identity;
            std::wstring filename;
            if (!ValidatePrivateCaptureDefinition(definitions[index], identity, filename))
            {
                error = "Capture batch contains an unsupported image, identity or cache page.";
                return false;
            }
            if (index && !Capture::CaptureResidency::AreEquivalent(definitions.front(), definitions[index]))
            {
                error = "Capture batch definitions do not share identical residency requirements.";
                return false;
            }
            for (std::size_t previous = 0; previous < index; ++previous)
            {
                if (definitions[previous].Source.SourceId == definitions[index].Source.SourceId)
                {
                    error = "Capture batch output identities must be independent.";
                    return false;
                }
                if (SameCaptureCacheFilename(filenames[previous], filename))
                {
                    error = "Capture batch page identities must name distinct cache records.";
                    return false;
                }
            }
            filenames.push_back(std::move(filename));
        }
        return true;
    }

    /** Keeps transient retention within its fixed page bound and rejects mixed batch storage behavior. */
    bool TerrainService::ValidateCaptureBatchPersistencePolicy(
        const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions, std::string& error) const
    {
        const bool transient = definitions.front().Persistence ==
            ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient;
        if (transient && definitions.size() > CaptureBatchState::MaximumRetainedTransientPages)
        {
            error = "Transient capture batch exceeds the bounded in-memory page delivery set.";
            return false;
        }
        for (const auto& definition : definitions)
        {
            if ((definition.Persistence ==
                ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient) != transient)
            {
                error = "Capture batch definitions must use one persistence policy.";
                return false;
            }
        }
        return true;
    }

    /** Uses capture geometry validation without resolving native names or preparing private streaming values. */
    bool TerrainService::ValidatePrivateCaptureDefinition(
        const ITerrainDataProvider::CaptureDefinition& definition,
        Cache::TerrainCacheIdentity& identity, std::wstring& filename) const
    {
        const auto exposureMode = definition.Exposure.ExposureMode;
        const bool validExposure =
            exposureMode == ITerrainDataProvider::CaptureDefinition::ExposureConfiguration::Mode::SceneDefaults ||
            (exposureMode == ITerrainDataProvider::CaptureDefinition::ExposureConfiguration::Mode::Manual &&
                std::isfinite(definition.Exposure.AutoExposureBias));
        if (!validExposure)
            return false;
        if (!std::isfinite(definition.AtmosphericSunlightIntensityMultiplier) ||
            definition.AtmosphericSunlightIntensityMultiplier < 0.0f)
            return false;
        for (std::size_t index = 0; index < definition.AdditionalPrivateWorldSubsystemClasses.size(); ++index)
        {
            const auto subsystemClass = definition.AdditionalPrivateWorldSubsystemClasses[index];
            if (!subsystemClass)
                return false;
            for (std::size_t previous = 0; previous < index; ++previous)
            {
                if (definition.AdditionalPrivateWorldSubsystemClasses[previous] == subsystemClass)
                    return false;
            }
        }
        std::vector<std::uint8_t> metadata;
        const bool resolvesSpatialMetadata = definition.SpatialResolution ==
            ITerrainDataProvider::CaptureDefinition::SpatialResolutionMode::IntersectingCaptureFootprint;
        const bool validSpatialInputs = resolvesSpatialMetadata
            ? definition.TargetGrids.empty() &&
                std::isfinite(definition.CaptureBounds.Minimum.X) &&
                std::isfinite(definition.CaptureBounds.Minimum.Y) &&
                std::isfinite(definition.CaptureBounds.Maximum.X) &&
                std::isfinite(definition.CaptureBounds.Maximum.Y) &&
                definition.CaptureBounds.Minimum.X < definition.CaptureBounds.Maximum.X &&
                definition.CaptureBounds.Minimum.Y < definition.CaptureBounds.Maximum.Y
            : !definition.TargetGrids.empty() && definition.StreamingBounds.IsValid();
        return definition.Source.IsValid() &&
            !definition.OriginalWorldPackage.empty() &&
            validSpatialInputs &&
            Capture::TerrainImageCapture::IsGeometrySupported(definition) &&
            ValidateAdditionalPasses(definition) && CreateCaptureCacheIdentity(definition, identity) &&
            Cache::TerrainCacheRecord::Describe(identity, metadata) &&
            Cache::TerrainCacheRecord::GetFilename(definition.Page, filename);
    }

    void TerrainService::ApplyAdditionalPass(ITerrainDataProvider::CaptureDefinition& definition,
        const ITerrainDataProvider::CaptureDefinition::CapturePass& pass)
    {
        definition.CaptureBounds.Minimum.Z = pass.MinimumZ;
        definition.CaptureBounds.Maximum.Z = pass.MaximumZ;
        definition.InclusionBoxes = pass.InclusionBoxes;
    }

    bool TerrainService::ValidateAdditionalPasses(const ITerrainDataProvider::CaptureDefinition& definition)
    {
        if (definition.AdditionalPasses.empty()) return true;
        auto nativeDefinition = definition;
        nativeDefinition.AdditionalPasses.clear();
        for (const auto& pass : definition.AdditionalPasses)
        {
            ApplyAdditionalPass(nativeDefinition, pass);
            if (!Capture::TerrainImageCapture::IsGeometrySupported(nativeDefinition)) return false;
        }
        return true;
    }

    /** Applies the cache's existing ASCII case-insensitive Windows filename equivalence. */
    bool TerrainService::SameCaptureCacheFilename(std::wstring left, std::wstring right)
    {
        if (left.size() != right.size()) return false;
        for (std::size_t index = 0; index < left.size(); ++index)
        {
            if (left[index] >= L'A' && left[index] <= L'Z') left[index] += L'a' - L'A';
            if (right[index] >= L'A' && right[index] <= L'Z') right[index] += L'a' - L'A';
            if (left[index] != right[index]) return false;
        }
        return true;
    }

    /** Checks one open v3 page and separates structural rejection from operational failure. */
    TerrainService::CacheResult TerrainService::CheckPrivateCapturePage(
        const Cache::TerrainCacheIdentity& identity, bool& complete, bool& invalidRecord,
        double& cacheLockWaitMs) const
    {
        const CacheTrace* trace = nullptr;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        CacheLockWaitObservation lockWait;
        const CacheTrace observation{&lockWait, &TerrainService::ObserveCacheLockWait};
        trace = &observation;
#else
        (void)cacheLockWaitMs;
#endif
        const auto result = _state->_fileCache ? _state->_fileCache->CheckPage(identity, trace) : CacheResult{};
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        cacheLockWaitMs += lockWait.WaitMs;
#endif
        complete = result.Status == CacheStatus::Hit;
        invalidRecord = result.Status == CacheStatus::InvalidFileSize || result.Status == CacheStatus::HeaderMismatch;
        return result;
    }

    /** Returns the stable diagnostic name for a Terrain cache operation result. */
    const char* TerrainService::CacheStatusName(CacheStatus status) noexcept
    {
        switch (status)
        {
        case CacheStatus::Unavailable:
            return "Unavailable";
        case CacheStatus::InvalidInput:
            return "InvalidInput";
        case CacheStatus::DirectoryFailure:
            return "DirectoryFailure";
        case CacheStatus::Miss:
            return "Miss";
        case CacheStatus::ExistenceFailure:
            return "ExistenceFailure";
        case CacheStatus::InvalidFileSize:
            return "InvalidFileSize";
        case CacheStatus::OpenFailure:
            return "OpenFailure";
        case CacheStatus::HeaderMismatch:
            return "HeaderMismatch";
        case CacheStatus::ReadFailure:
            return "ReadFailure";
        case CacheStatus::WriteFailure:
            return "WriteFailure";
        case CacheStatus::Hit:
            return "Hit";
        case CacheStatus::Stored:
            return "Stored";
        }

        return "Unknown";
    }

    /** Separates genuine misses and invalid records from operational lookup failures for each output. */
    bool TerrainService::CheckPrivateCaptureBatchCache()
    {
        for (std::size_t index = 0; index < _state->_privateCaptureBatch.Definitions.size(); ++index)
        {
            const auto& definition = _state->_privateCaptureBatch.Definitions[index];
            if (definition.Persistence == ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient)
            {
                if (GetTransientCaptureImage(definition))
                {
                    ++_state->_privateCaptureBatch.CompletedImages;
                    continue;
                }
                ++_state->_privateCaptureBatch.MissingCacheImages;
                _state->_privateCaptureBatch.MissingDefinitionIndices.push_back(index);
                continue;
            }
            Cache::TerrainCacheIdentity identity;
            CreateCaptureCacheIdentity(definition, identity);
            bool complete = false;
            bool invalidRecord = false;
            double cacheLockWaitMs = 0.0;
            const auto result = CheckPrivateCapturePage(identity, complete, invalidRecord, cacheLockWaitMs);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            _state->_privateCaptureBatch.CacheLockWaitMs += cacheLockWaitMs;
#endif
            _state->_privateCaptureBatch.Cache = result;
            if (complete)
            {
                ++_state->_privateCaptureBatch.CompletedImages;
                continue;
            }
            if (result.Status != CacheStatus::Miss && !invalidRecord)
            {
                const std::string cacheReason = result.Error
                    ? result.Error.message()
                    : "no underlying error reported";
                FailPrivateCaptureBatch("Capture cache lookup failed, status = " +
                    std::string(CacheStatusName(result.Status)) + ", reason = " + cacheReason + ".", result);
                return false;
            }
            ++_state->_privateCaptureBatch.MissingCacheImages;
            _state->_privateCaptureBatch.MissingDefinitionIndices.push_back(index);
            if (invalidRecord) ++_state->_privateCaptureBatch.InvalidCacheRecords;
        }
        return true;
    }

    /** Resolves only uncached page footprints and preserves pending admission for pre-ownership GC blocks. */
    bool TerrainService::SubmitPrivateCaptureResidency()
    {
        if (_state->_privateStreaming)
        {
            FailPrivateCaptureBatch("An unused private streaming slot is required.");
            return false;
        }
        auto submittedDefinition = _state->_privateCaptureBatch.Definitions[
            _state->_privateCaptureBatch.MissingDefinitionIndices.front()];
        if (submittedDefinition.SpatialResolution ==
            ITerrainDataProvider::CaptureDefinition::SpatialResolutionMode::IntersectingCaptureFootprint)
        {
            for (const auto definitionIndex : _state->_privateCaptureBatch.MissingDefinitionIndices)
            {
                const auto& definition = _state->_privateCaptureBatch.Definitions[definitionIndex];
                submittedDefinition.CaptureBounds.Minimum.X = (std::min)(
                    submittedDefinition.CaptureBounds.Minimum.X, definition.CaptureBounds.Minimum.X);
                submittedDefinition.CaptureBounds.Minimum.Y = (std::min)(
                    submittedDefinition.CaptureBounds.Minimum.Y, definition.CaptureBounds.Minimum.Y);
                submittedDefinition.CaptureBounds.Maximum.X = (std::max)(
                    submittedDefinition.CaptureBounds.Maximum.X, definition.CaptureBounds.Maximum.X);
                submittedDefinition.CaptureBounds.Maximum.Y = (std::max)(
                    submittedDefinition.CaptureBounds.Maximum.Y, definition.CaptureBounds.Maximum.Y);
            }
        }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope timing(
            MiniMapLib::TerrainProfile::CaptureAdvancement,
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::RootRequest,
            submittedDefinition.Page.CollectionKey, "batch_admission", "");
#endif
        const auto batchContext = _state->_privateCaptureBatch.Context;
        bool accepted = false;
        std::string submissionRejection;
        try
        {
            _state->_advancingCaptureBatch = true;
            accepted = RequestPrivateStreaming(submittedDefinition, _state->_privateCaptureBatch.GameplayWorld,
                _state->_privateCaptureBatch.PendingBindings, &submissionRejection);
            _state->_advancingCaptureBatch = false;
        }
        catch (const std::exception& error)
        {
            _state->_advancingCaptureBatch = false;
            _state->_privateCaptureBatch.OwnsStreamingSession = _state->_privateStreaming != nullptr;
            if (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Running &&
                _state->_session && *_state->_session == batchContext)
                FailPrivateCaptureBatch(error.what());
            throw;
        }
        catch (...)
        {
            _state->_advancingCaptureBatch = false;
            _state->_privateCaptureBatch.OwnsStreamingSession = _state->_privateStreaming != nullptr;
            if (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Running &&
                _state->_session && *_state->_session == batchContext)
                FailPrivateCaptureBatch("Private capture streaming submission threw an unknown exception.");
            throw;
        }
        _state->_privateCaptureBatch.OwnsStreamingSession = _state->_privateStreaming != nullptr;
        if (_state->_privateCaptureBatch.Status != CaptureBatchStatus::Running ||
            !_state->_session || *_state->_session != batchContext) return false;
        return CompletePrivateCaptureResidencyAdmission(accepted, std::move(submissionRejection));
    }

    /** Advances to residency on success, leaves transient requests pending, or records terminal failure. */
    bool TerrainService::CompletePrivateCaptureResidencyAdmission(bool accepted, std::string rejection)
    {
        if (accepted)
        {
            _state->_privateCaptureBatch.PendingBindings = {};
            _state->_privateCaptureBatch.Phase = CaptureBatchPhase::AwaitingResidency;
            return true;
        }
        if (!_state->_privateStreaming &&
            Capture::PrivateStreamingSession::IsTemporaryAdmissionBlock(rejection.c_str()))
            return true;
        FailPrivateCaptureBatch(rejection.empty()
            ? "Private capture streaming submission was rejected."
            : std::move(rejection));
        return false;
    }

    /** Advances the finite batch only when existing residency and capture-result contracts permit progress. */
    void TerrainService::AdvancePrivateCaptureBatch()
    {
        if (_state->_advancingCaptureBatch || _state->_privateCaptureBatch.Status != CaptureBatchStatus::Running) return;
        if (!_state->_session || *_state->_session != _state->_privateCaptureBatch.Context)
        {
            CancelPrivateCaptureBatch("Gameplay session_ changed during the capture batch.");
            return;
        }
        if (_state->_privateCaptureBatch.Phase == CaptureBatchPhase::PendingResidencyAdmission)
        {
            SubmitPrivateCaptureResidency();
            return;
        }
        if (!_state->_privateStreaming)
        {
            FailPrivateCaptureBatch("Private streaming ownership ended before the capture batch completed.");
            return;
        }
        if (_state->_privateCaptureBatch.Phase == CaptureBatchPhase::AwaitingResidency)
        {
            AdvanceCaptureBatchResidency();
            return;
        }
        if (_state->_privateCaptureBatch.Phase == CaptureBatchPhase::Capturing)
        {
            AdvanceCaptureBatchImage();
            return;
        }
        if (_state->_privateCaptureBatch.Phase == CaptureBatchPhase::Processing)
        {
            AdvanceCaptureBatchImage();
            return;
        }
        if (_state->_privateCaptureBatch.Phase == CaptureBatchPhase::AwaitingCaptureRetirement &&
            _state->_privateStreaming->IsCaptureRetired())
        {
            ContinuePrivateCaptureBatch();
        }
    }

    /** Starts only after the retained session_ publishes positive Ready residency. */
    void TerrainService::AdvanceCaptureBatchResidency()
    {
        const auto status = _state->_privateStreaming->GetStatus();
        if (status == Capture::PrivateStreamingSession::Status::Ready ||
            status == Capture::PrivateStreamingSession::Status::PreparationReady)
        {
            SubmitNextPrivateCapture();
            return;
        }
        if (status == Capture::PrivateStreamingSession::Status::Retiring ||
            status == Capture::PrivateStreamingSession::Status::Retired ||
            status == Capture::PrivateStreamingSession::Status::Inactive)
        {
            const auto reason = GetPrivateStreamingReason();
            FailPrivateCaptureBatch(reason.empty()
                ? "Private residency ended before required cells became ready."
                : reason);
        }
    }

    /** Waits for one existing capture result and consumes it exactly once. */
    void TerrainService::AdvanceCaptureBatchImage()
    {
        const auto status = _state->_privateStreaming->GetCaptureResultStatus();
        if (status == Capture::PrivateStreamingSession::CaptureResultStatus::Pending ||
            status == Capture::PrivateStreamingSession::CaptureResultStatus::Processing) return;
        if (status == Capture::PrivateStreamingSession::CaptureResultStatus::ImageAvailable)
        {
            ConsumePrivateCaptureBatchImage();
            return;
        }
        const auto reason = GetPrivateCaptureResultReason();
        FailPrivateCaptureBatch(reason.empty()
            ? "Private capture failed before producing a completed image."
            : reason);
    }

    const ITerrainDataProvider::CaptureDefinition* TerrainService::GetCurrentBatchPage() const noexcept
    {
        const auto& batch = _state->_privateCaptureBatch;
        if (batch.Status != CaptureBatchStatus::Running ||
            batch.NextMissingIndex >= batch.MissingDefinitionIndices.size())
            return nullptr;
        return &batch.Definitions[batch.MissingDefinitionIndices[batch.NextMissingIndex]];
    }

    /** Submits one missing definition only after the preceding native capture has retired. */
    bool TerrainService::SubmitNextPrivateCapture()
    {
        if (_state->_imageProcessing && _state->_imageProcessing->IsBusy())
            return true;
        const auto* page = GetCurrentBatchPage();
        if (!page)
        {
            _state->_privateCaptureBatch.Status = CaptureBatchStatus::Completed;
            _state->_privateCaptureBatch.Phase = CaptureBatchPhase::Idle;
            RetirePrivateStreaming();
            return true;
        }
        auto definition = *page;
        definition.AdditionalPasses.clear();
        if (_state->_privateCaptureBatch.PassIndex != 0)
            ApplyAdditionalPass(definition, page->AdditionalPasses[_state->_privateCaptureBatch.PassIndex - 1u]);
        const auto batchContext = _state->_privateCaptureBatch.Context;
        bool accepted = false;
        bool deferred = false;
        const char* rejectionReason = nullptr;
        try
        {
            _state->_advancingCaptureBatch = true;
            accepted = SubmitPrivateCapturePass(definition, &rejectionReason, &deferred);
            _state->_advancingCaptureBatch = false;
        }
        catch (...)
        {
            _state->_advancingCaptureBatch = false;
            throw;
        }
        if (_state->_privateCaptureBatch.Status != CaptureBatchStatus::Running ||
            !_state->_session || *_state->_session != batchContext) return false;
        if (!accepted)
        {
            if (deferred)
                return true;
            const auto reason = GetPrivateCaptureResultReason();
            const std::string rejection = rejectionReason ? rejectionReason : "";
            FailPrivateCaptureBatch(!rejection.empty() ? rejection : !reason.empty()
                ? reason
                : "The next missing capture was rejected after residency readiness.");
            return false;
        }
        _state->_privateCaptureBatch.Phase = CaptureBatchPhase::Capturing;
        return true;
    }

    /** Preserves a valid image when persistence fails and stops the batch before another capture is submitted. */
    void TerrainService::ConsumePrivateCaptureBatchImage()
    {
        const auto definitionIndex = _state->_privateCaptureBatch.MissingDefinitionIndices[
            _state->_privateCaptureBatch.NextMissingIndex];
        const auto& definition = _state->_privateCaptureBatch.Definitions[definitionIndex];
        std::shared_ptr<const TerrainImage> image;
        try
        {
            _state->_advancingCaptureBatch = true;
            image = TakePrivateCaptureImage();
            _state->_advancingCaptureBatch = false;
        }
        catch (...)
        {
            _state->_advancingCaptureBatch = false;
            throw;
        }
        const auto cache = GetPrivateCaptureCacheResult();
        _state->_privateCaptureBatch.Cache = cache;
        if (!image)
        {
            const auto reason = GetPrivateCaptureResultReason();
            FailPrivateCaptureBatch(reason.empty()
                ? "Private capture reported an image without returning immutable output."
                : reason, cache);
            return;
        }
        CompletePrivateCaptureBatchImage(definition, std::move(image), cache);
    }

    /** Validates persistent storage or retains transient output before advancing the existing batch. */
    void TerrainService::CompletePrivateCaptureBatchImage(
        const ITerrainDataProvider::CaptureDefinition& definition,
        std::shared_ptr<const TerrainImage> image, CacheResult cache)
    {
        const bool transient = definition.Persistence ==
            ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient;
        if (!transient && cache.Status != CacheStatus::Stored)
        {
            std::string persistenceFailure = "Completed capture persistence failed; cache status = ";
            persistenceFailure.append(CacheStatusName(cache.Status));
            if (cache.Error)
            {
                persistenceFailure.append(", filesystemError = ");
                persistenceFailure.append(std::to_string(cache.Error.value()));
                persistenceFailure.append(", filesystemReason = ");
                persistenceFailure.append(cache.Error.message());
            }
            persistenceFailure.push_back('.');
            FailPrivateCaptureBatch(std::move(persistenceFailure), cache, image);
            return;
        }
        Services::Logf( Services::Level::Info,
            transient
                ? "MiniMap: private terrain capture image delivered transiently, source = %s, completed = %zu/%zu"
                : "MiniMap: private terrain capture image persisted source=%s completed=%zu/%zu",
            definition.Source.SourceId.c_str(), _state->_privateCaptureBatch.CompletedImages + 1,
            _state->_privateCaptureBatch.TotalImages);
        if (transient && !RetainTransientCapturePage(definition, image))
        {
            FailPrivateCaptureBatch("Completed transient capture could not enter its bounded delivery set.",
                cache, image);
            return;
        }
        if (transient)
        {
            Services::Logf(Services::Level::Debug,
                "MiniMap: Private Terrain page retained, world = %s, generation = %llu, pageX = %d, pageY = %d, width = %u, height = %u, retainedPages = %zu",
                _state->_privateCaptureBatch.Context.WorldId.c_str(),
                static_cast<unsigned long long>(_state->_privateCaptureBatch.Context.Generation),
                static_cast<int>(definition.Page.X), static_cast<int>(definition.Page.Y),
                definition.WidthPixels, definition.HeightPixels,
                _state->_privateCaptureBatch.TransientPages.size());
        }
        ++_state->_privateCaptureBatch.CompletedImages;
        ++_state->_privateCaptureBatch.NextMissingIndex;
        _state->_privateCaptureBatch.PassIndex = 0;
        DiscardCapturePageWork();
        _state->_privateCaptureBatch.Phase = CaptureBatchPhase::AwaitingCaptureRetirement;
    }

    /** Continues only after the prior capture owner reached its native retirement boundary. */
    void TerrainService::ContinuePrivateCaptureBatch()
    {
        if (_state->_privateCaptureBatch.NextMissingIndex < _state->_privateCaptureBatch.MissingDefinitionIndices.size())
        {
            SubmitNextPrivateCapture();
            return;
        }
        _state->_privateCaptureBatch.Status = CaptureBatchStatus::Completed;
        _state->_privateCaptureBatch.Phase = CaptureBatchPhase::Idle;
        const bool transient = !_state->_privateCaptureBatch.Definitions.empty() &&
            _state->_privateCaptureBatch.Definitions.front().Persistence ==
                ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            Services::Logf( Services::Level::Info,
                transient
                    ? "MiniMap: private terrain capture batch completed, images = %zu, transientGenerated = %zu, totalBatchMs = %.2f"
                    : "MiniMap: private terrain capture batch completed images=%zu cacheMisses=%zu totalBatchMs=%.2f",
                _state->_privateCaptureBatch.CompletedImages, _state->_privateCaptureBatch.MissingCacheImages,
                std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - _state->_privateCaptureBatch.AdmissionStart).count());
#else
            Services::Logf( Services::Level::Info,
                transient
                    ? "MiniMap: private terrain capture batch completed, images = %zu, transientGenerated = %zu"
                    : "MiniMap: private terrain capture batch completed images=%zu cacheMisses=%zu",
                _state->_privateCaptureBatch.CompletedImages, _state->_privateCaptureBatch.MissingCacheImages);
#endif
        RetirePrivateStreaming();
    }

    /** Records terminal logical failure before requesting existing asynchronous session_ retirement. */
    void TerrainService::FailPrivateCaptureBatch(std::string reason, CacheResult cache,
        std::shared_ptr<const TerrainImage> unpersistedImage)
    {
        if (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Failed)
            return;
        _state->_privateCaptureBatch.Status = CaptureBatchStatus::Failed;
        _state->_privateCaptureBatch.Phase = CaptureBatchPhase::Idle;
        _state->_privateCaptureBatch.PendingBindings = {};
        DiscardCapturePageWork();
        _state->_privateCaptureBatch.Error = std::move(reason);
        if (cache.Status != CacheStatus::Unavailable || cache.Error)
            _state->_privateCaptureBatch.Cache = cache;
        _state->_privateCaptureBatch.UnpersistedImage = std::move(unpersistedImage);
        _state->_privateCaptureDefinition.reset();
        const std::string identity = _state->_privateCaptureBatch.Context.WorldId + "/" +
            std::to_string(_state->_privateCaptureBatch.Context.Generation);
        ReportOperationalFailure("PrivateTerrainCaptureBatch", identity, _state->_privateCaptureBatch.Error);
        Services::Logf( Services::Level::Error,
            "MiniMap: private terrain capture batch failed completed=%zu/%zu reason=%s",
            _state->_privateCaptureBatch.CompletedImages, _state->_privateCaptureBatch.TotalImages,
            _state->_privateCaptureBatch.Error.c_str());
        if (_state->_privateCaptureBatch.OwnsStreamingSession && _state->_privateStreaming)
            _state->_privateStreaming->RequestRetirement();
    }

    /** Withdraws logical batch progression without releasing any native session_ or capture owner. */
    void TerrainService::CancelPrivateCaptureBatch(std::string reason)
    {
        _state->_privateCaptureBatch.Status = CaptureBatchStatus::Cancelled;
        _state->_privateCaptureBatch.Phase = CaptureBatchPhase::Idle;
        _state->_privateCaptureBatch.PendingBindings = {};
        DiscardCapturePageWork();
        _state->_privateCaptureBatch.Error = std::move(reason);
        _state->_privateCaptureDefinition.reset();
        Services::Logf( Services::Level::Warn,
            "MiniMap: private terrain capture batch cancelled completed=%zu/%zu reason=%s",
            _state->_privateCaptureBatch.CompletedImages, _state->_privateCaptureBatch.TotalImages,
            _state->_privateCaptureBatch.Error.c_str());
    }

    /** Compares the exact copied world/cell/grid/layer/streaming-volume evidence used by the session_. */
    /** Rejects a matching identity when any residency, clipping, registration or output setting differs. */
    bool TerrainService::HasSameCaptureOutput(
        const ITerrainDataProvider::CaptureDefinition& left,
        const ITerrainDataProvider::CaptureDefinition& right) noexcept
    {
        const auto& leftCapture = left.CaptureBounds;
        const auto& rightCapture = right.CaptureBounds;
        const auto& leftRegistration = left.ImageRegistration;
        const auto& rightRegistration = right.ImageRegistration;
        return left.Source.SourceId == right.Source.SourceId &&
            left.Source.ContentRevision == right.Source.ContentRevision && left.Page == right.Page &&
            left.SpatialResolution == right.SpatialResolution &&
            Capture::CaptureResidency::AreEquivalent(left, right) &&
            left.InclusionBoxes == right.InclusionBoxes && left.AdditionalPasses == right.AdditionalPasses &&
            leftCapture.Minimum.X == rightCapture.Minimum.X && leftCapture.Minimum.Y == rightCapture.Minimum.Y &&
            leftCapture.Minimum.Z == rightCapture.Minimum.Z && leftCapture.Maximum.X == rightCapture.Maximum.X &&
            leftCapture.Maximum.Y == rightCapture.Maximum.Y && leftCapture.Maximum.Z == rightCapture.Maximum.Z &&
            leftRegistration.Origin.X == rightRegistration.Origin.X &&
            leftRegistration.Origin.Y == rightRegistration.Origin.Y && leftRegistration.U.X == rightRegistration.U.X &&
            leftRegistration.U.Y == rightRegistration.U.Y && leftRegistration.V.X == rightRegistration.V.X &&
            leftRegistration.V.Y == rightRegistration.V.Y &&
            left.CaptureWidthPixels == right.CaptureWidthPixels &&
            left.CaptureHeightPixels == right.CaptureHeightPixels && left.WidthPixels == right.WidthPixels &&
            left.HeightPixels == right.HeightPixels && left.SRgb == right.SRgb &&
            left.OutputEncoding == right.OutputEncoding &&
            left.OpaqueBackground == right.OpaqueBackground &&
            left.Exposure.ExposureMode == right.Exposure.ExposureMode &&
            left.Exposure.AutoExposureBias == right.Exposure.AutoExposureBias &&
            left.Exposure.ApplyPhysicalCameraExposure == right.Exposure.ApplyPhysicalCameraExposure &&
            left.Exposure.EnableEyeAdaptation == right.Exposure.EnableEyeAdaptation &&
            left.IsolateFloorBySceneDepth == right.IsolateFloorBySceneDepth &&
            left.EnableNiagaraParticles == right.EnableNiagaraParticles;
    }

    /** Reads the retained logical capture outcome without advancing native capture retirement. */
    Capture::PrivateStreamingSession::CaptureResultStatus TerrainService::GetPrivateCaptureResultStatus() const noexcept
    {
        return _state->_privateStreaming
            ? _state->_privateStreaming->GetCaptureResultStatus()
            : Capture::PrivateStreamingSession::CaptureResultStatus::None;
    }

    /** Copies a terminal capture failure explanation without changing capture or session_ ownership. */
    std::string TerrainService::GetPrivateCaptureResultReason() const
    {
        return _state->_privateStreaming ? _state->_privateStreaming->GetCaptureResultReason() : std::string{};
    }

    /** Remains inert during ordinary terrain use; retirement advances independently of provider/image admission. */
    void TerrainService::AdvancePrivateStreaming()
    {
        using Clock = std::chrono::steady_clock;
        const auto callTime = Clock::now();
        if (_state->_progressionWindowStart == Clock::time_point{})
            _state->_progressionWindowStart = callTime;
        _state->_lastProgressionCall = callTime;
        ++_state->_progressionCalls;
        if (_state->_privateStreaming)
            ++_state->_progressionSessionCalls;
        else
            ++_state->_progressionNoSessionCalls;
        if (!HasLogger())
        {
            throw std::logic_error("TerrainService requires SetLogger before private streaming advancement");
        }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        MiniMapLib::TerrainProfile::CaptureAdvancement.ObserveServiceCallback();
        MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope timing(
            MiniMapLib::TerrainProfile::CaptureAdvancement,
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::ServiceAdvance,
            _state->_privateStreaming && !_state->_privateStreaming->GetDiagnosticCaptureLevel().empty()
                ? _state->_privateStreaming->GetDiagnosticCaptureLevel()
                : GetCurrentCaptureDiagnosticLevel(),
            _state->_privateStreaming ? _state->_privateStreaming->GetDiagnosticPhaseName() : "no_session", "");
#endif
        AdvancePrivateStreamingCore();
    }

    /** Runs the prior streaming advancement and exception propagation under its existing service boundary. */
    void TerrainService::AdvancePrivateStreamingCore()
    {
        try
        {
            if (_state->_privateStreaming) _state->_privateStreaming->Advance();
            SubmitPendingImageProcessing();
            AcceptCompletedImageProcessing();
            AdvancePrivateCaptureBatch();
            if (_state->_privateStreaming && _state->_privateCaptureBatch.Status != CaptureBatchStatus::Running &&
                _state->_privateStreaming->GetStatus() == Capture::PrivateStreamingSession::Status::Retired &&
                _state->_privateStreaming->TryShutdown())
            {
                _state->_privateStreaming.reset();
                _state->_privateCaptureBatch.OwnsStreamingSession = false;
            }
        }
        catch (const std::exception& error)
        {
            if (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Running)
                FailPrivateCaptureBatch(error.what());
            LogPrivateStreamingProgression("advancement threw");
            throw;
        }
        catch (...)
        {
            if (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Running)
                FailPrivateCaptureBatch("Private capture batch advancement threw an unknown exception.");
            LogPrivateStreamingProgression("advancement threw");
            throw;
        }
        LogPrivateStreamingProgression("periodic summary");
    }

    /** Reports service invocation counts and current session presence without native polling. */
    void TerrainService::LogPrivateStreamingProgression(const char* reason)
    {
        using Clock = std::chrono::steady_clock;
        const auto now = Clock::now();
        const bool sessionPresent = static_cast<bool>(_state->_privateStreaming);
        const auto sessionStatus = sessionPresent
            ? _state->_privateStreaming->GetStatus()
            : Capture::PrivateStreamingSession::Status::Inactive;
        const bool sessionChanged = !_state->_hasReportedProgressionSession ||
            _state->_reportedProgressionSessionPresent != sessionPresent;
        const bool statusChanged = !_state->_hasReportedProgressionStatus ||
            _state->_reportedProgressionStatus != sessionStatus;
        const bool stateChanged = sessionChanged || statusChanged;
        const bool retirementTransition = statusChanged &&
            sessionStatus == Capture::PrivateStreamingSession::Status::Retiring;
        const bool transitionRateLimited = stateChanged && !retirementTransition &&
            _state->_lastProgressionReport != Clock::time_point{} &&
            now - _state->_lastProgressionReport < std::chrono::seconds(1);
        if (transitionRateLimited || (!stateChanged &&
            now - _state->_progressionWindowStart < std::chrono::seconds(5)))
            return;
        const auto milliseconds = [](Clock::duration duration)
        {
            return std::chrono::duration<double, std::milli>(duration).count();
        };
        const double lastCallAgeMs = _state->_lastProgressionCall == Clock::time_point{}
            ? -1.0 : milliseconds(now - _state->_lastProgressionCall);
        MiniMapLib::Services::Logf(reason && std::strcmp(reason, "advancement threw") == 0
                ? MiniMapLib::Services::Level::Warn : MiniMapLib::Services::Level::Debug,
            "Terrain service progression, reason = %s, windowMs = %.0f, calls = %llu, sessionCalls = %llu, noSessionCalls = %llu, totalCalls = %llu, totalSessionCalls = %llu, totalNoSessionCalls = %llu, sessionPresent = %s, lastCallAgoMs = %.0f",
            sessionChanged ? "session presence changed" : statusChanged ? "session state changed" : reason,
            milliseconds(now - _state->_progressionWindowStart),
            static_cast<unsigned long long>(_state->_progressionCalls - _state->_reportedProgressionCalls),
            static_cast<unsigned long long>(_state->_progressionSessionCalls -
                _state->_reportedProgressionSessionCalls),
            static_cast<unsigned long long>(_state->_progressionNoSessionCalls -
                _state->_reportedProgressionNoSessionCalls),
            static_cast<unsigned long long>(_state->_progressionCalls),
            static_cast<unsigned long long>(_state->_progressionSessionCalls),
            static_cast<unsigned long long>(_state->_progressionNoSessionCalls),
            sessionPresent ? "true" : "false", lastCallAgeMs);
        _state->_progressionWindowStart = now;
        _state->_lastProgressionReport = now;
        _state->_reportedProgressionCalls = _state->_progressionCalls;
        _state->_reportedProgressionSessionCalls = _state->_progressionSessionCalls;
        _state->_reportedProgressionNoSessionCalls = _state->_progressionNoSessionCalls;
        _state->_reportedProgressionStatus = sessionStatus;
        _state->_reportedProgressionSessionPresent = sessionPresent;
        _state->_hasReportedProgressionSession = true;
        _state->_hasReportedProgressionStatus = true;
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Copies only the next requested page label; the diagnostics owner stores it in fixed memory. */
    std::string_view TerrainService::GetCurrentCaptureDiagnosticLevel() const noexcept
    {
        if (_state->_privateCaptureBatch.Status != CaptureBatchStatus::Running)
            return {};
        if (_state->_privateCaptureBatch.NextMissingIndex >= _state->_privateCaptureBatch.MissingDefinitionIndices.size())
            return {};
        const auto definitionIndex = _state->_privateCaptureBatch.MissingDefinitionIndices[
            _state->_privateCaptureBatch.NextMissingIndex];
        if (definitionIndex >= _state->_privateCaptureBatch.Definitions.size())
            return {};
        return _state->_privateCaptureBatch.Definitions[definitionIndex].Page.CollectionKey;
    }
#endif

    /** Logical cancellation never destroys the native session_ or its callback owners. */
    void TerrainService::RetirePrivateStreaming()
    {
        if (!HasLogger())
        {
            throw std::logic_error("TerrainService requires SetLogger before private streaming retirement");
        }
        if (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Running)
            CancelPrivateCaptureBatch("Private capture batch was cancelled by streaming retirement.");
        if (_state->_privateStreaming)
            _state->_privateStreaming->RequestRetirement();
        LogPrivateStreamingProgression("retirement request");
    }

    /** Retires only the matching private session_ and releases it after terminal native acknowledgement. */
    bool TerrainService::BeforeGameplayWorldEnd(Native::WorldHandle world)
    {
        if (!HasLogger())
        {
            return false;
        }
        if (!_state->_privateStreaming || !_state->_privateStreaming->IsForGameplayWorld(world))
            return true;
        if (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Running &&
            _state->_privateCaptureBatch.GameplayWorld == world)
            CancelPrivateCaptureBatch("Gameplay world ended before the capture batch completed.");
        if (!_state->_privateStreaming->BeforeGameplayWorldEnd(world))
            return false;
        const auto status = _state->_privateStreaming->GetStatus();
        if (status != Capture::PrivateStreamingSession::Status::Inactive &&
            status != Capture::PrivateStreamingSession::Status::Retired)
            return false;
        _state->_privateStreaming.reset();
        _state->_privateCaptureBatch.OwnsStreamingSession = false;
        LogPrivateStreamingProgression("world retirement acknowledged");
        return true;
    }

    /** Keeps event advancement, hook ownership and NativeApi alive when any native acknowledgement is still missing. */
    bool TerrainService::ShutdownPrivateStreaming()
    {
        if (!HasLogger())
        {
            return false;
        }
        if (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Running)
            CancelPrivateCaptureBatch("Private capture batch was cancelled for shutdown.");
        if (_state->_privateStreaming && !_state->_privateStreaming->TryShutdown())
            return false;
        if (_state->_privateStreaming)
        {
            _state->_privateStreaming.reset();
            _state->_privateCaptureBatch.OwnsStreamingSession = false;
        }
        LogPrivateStreamingProgression("shutdown retirement acknowledged");
        if (_state->_imageProcessing)
            _state->_imageProcessing->Stop();
        _state->_activeProcessingRequestId = 0;
        _state->_privateCaptureDefinition.reset();
        return true;
    }

    /** Moves completed native readback pixels into the sole CPU job after existing retirement. */
    void TerrainService::SubmitPendingImageProcessing()
    {
        if (!_state->_privateStreaming || !_state->_imageProcessing || _state->_activeProcessingRequestId ||
            _state->_privateStreaming->GetCaptureResultStatus() !=
                Capture::PrivateStreamingSession::CaptureResultStatus::Processing)
            return;
        std::size_t pixelCount = 0;
        auto pixels = _state->_privateStreaming->TakeProcessingPixels(pixelCount);
        if (!pixels || pixelCount == 0 || !_state->_session || !_state->_privateCaptureDefinition ||
            _state->_nextProcessingRequestId == (std::numeric_limits<std::uint64_t>::max)())
        {
            _state->_privateStreaming->CompleteImageProcessing(nullptr, "Terrain CPU work could not be admitted.");
            return;
        }
        std::size_t sceneDepthPixelCount = 0;
        std::unique_ptr<float[]> sceneDepthPixels;
        if (_state->_privateCaptureDefinition->IsolateFloorBySceneDepth)
        {
            sceneDepthPixels = _state->_privateStreaming->TakeProcessingDepthPixels(sceneDepthPixelCount);
            if (!sceneDepthPixels || sceneDepthPixelCount == 0)
            {
                _state->_privateStreaming->CompleteImageProcessing(nullptr,
                    "Required terrain scene-depth readback was unavailable.");
                return;
            }
        }
        if (!TrySubmitImageProcessing(std::move(pixels), pixelCount,
            std::move(sceneDepthPixels), sceneDepthPixelCount))
            _state->_privateStreaming->CompleteImageProcessing(nullptr,
                "Terrain CPU processing job could not be created or admitted.");
    }

    /** Creates one permit for the logical page and shares it with its worker jobs. */
    std::shared_ptr<std::atomic_bool> TerrainService::GetPageStoreAdmission()
    {
        const auto* page = GetCurrentBatchPage();
        if (page && page->Persistence == ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient)
            return {};
        if (!_state->_privateCaptureBatch.StoreAdmission)
            _state->_privateCaptureBatch.StoreAdmission = std::make_shared<std::atomic_bool>(true);
        return _state->_privateCaptureBatch.StoreAdmission;
    }

    /** Retains at most one accepted lattice's worth of transient page payloads, evicting oldest results first. */
    bool TerrainService::RetainTransientCapturePage(
        const ITerrainDataProvider::CaptureDefinition& definition, std::shared_ptr<const TerrainImage> image)
    {
        Cache::TerrainCacheIdentity identity;
        if (!image || !CreateCaptureCacheIdentity(definition, identity) || !identity.MatchesImage(*image))
            return false;
        for (auto& page : _state->_privateCaptureBatch.TransientPages)
        {
            if (HasSameCaptureCacheIdentity(page.Identity, identity))
            {
                page.Image = std::move(image);
                return true;
            }
        }
        if (_state->_privateCaptureBatch.TransientPages.size() ==
            CaptureBatchState::MaximumRetainedTransientPages)
            _state->_privateCaptureBatch.TransientPages.erase(
                _state->_privateCaptureBatch.TransientPages.begin());
        _state->_privateCaptureBatch.TransientPages.push_back({std::move(identity), std::move(image)});
        return true;
    }

    /** Compares every stable page key field while leaving storage policy outside pixel identity. */
    bool TerrainService::HasSameCaptureCacheIdentity(
        const Cache::TerrainCacheIdentity& left, const Cache::TerrainCacheIdentity& right) noexcept
    {
        return left.Source == right.Source && left.Locator == right.Locator && left.Width == right.Width &&
            left.Height == right.Height && left.Encoding == right.Encoding && left.SRgb == right.SRgb &&
            left.Registration.Origin.X == right.Registration.Origin.X &&
            left.Registration.Origin.Y == right.Registration.Origin.Y &&
            left.Registration.U.X == right.Registration.U.X && left.Registration.U.Y == right.Registration.U.Y &&
            left.Registration.V.X == right.Registration.V.X && left.Registration.V.Y == right.Registration.V.Y &&
            left.Page == right.Page;
    }

    /** Revokes a pending write and drops CPU composition at a logical page boundary. */
    void TerrainService::DiscardCapturePageWork() noexcept
    {
        if (_state->_privateCaptureBatch.StoreAdmission)
            _state->_privateCaptureBatch.StoreAdmission->store(false);
        _state->_privateCaptureBatch.StoreAdmission.reset();
        _state->_privateCaptureBatch.Composition.reset();
    }

    bool TerrainService::HandleIntermediatePass(std::size_t resultPass, bool succeeded,
        const Cache::TerrainCacheIdentity& identity,
        std::unique_ptr<Processing::TerrainCaptureComposition>& composition, std::string& error)
    {
        const auto* page = GetCurrentBatchPage();
        const auto passIndex = page ? _state->_privateCaptureBatch.PassIndex : 0u;
        if (resultPass != passIndex)
        {
            error = "Terrain worker returned an unexpected pass.";
            const std::string identity = _state->_session
                ? _state->_session->WorldId + "/" + std::to_string(_state->_session->Generation)
                : "unavailableSession";
            ReportOperationalFailure("TerrainIntermediatePass", identity, error);
            _state->_privateStreaming->CompleteImageProcessing(nullptr, error);
            return true;
        }
        if (!page || passIndex == page->AdditionalPasses.size())
            return false;
        if (!succeeded || !composition || !MatchesCaptureCacheIdentity(identity, *page) ||
            !_state->_privateStreaming->CompleteIntermediatePass())
        {
            if (error.empty())
                error = "Terrain worker result did not complete the admitted intermediate pass.";
            const std::string identity = _state->_session
                ? _state->_session->WorldId + "/" + std::to_string(_state->_session->Generation)
                : "unavailableSession";
            ReportOperationalFailure("TerrainIntermediatePass", identity, error);
            _state->_privateStreaming->CompleteImageProcessing(nullptr, error);
            return true;
        }
        _state->_privateCaptureBatch.Composition = std::move(composition);
        ++_state->_privateCaptureBatch.PassIndex;
        _state->_privateCaptureBatch.Phase = CaptureBatchPhase::AwaitingCaptureRetirement;
        _state->_privateCaptureDefinition.reset();
        return true;
    }

    /** Copies stable request/cache/export values and admits one moved-pixel worker job. */
    /** Builds stable worker inputs while the current capture session is admitted. */
    /** Builds and admits one worker job from stable session and capture values. */
    bool TerrainService::SubmitImageProcessingJob(
        std::unique_ptr<std::uint16_t[]>&& pixels, std::size_t pixelCount,
        std::unique_ptr<float[]>&& sceneDepthPixels, std::size_t sceneDepthPixelCount)
    {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto dispatchStart = std::chrono::steady_clock::now();
#endif
        Processing::TerrainImageProcessing::Job job;
        job.RequestId = ++_state->_nextProcessingRequestId;
        job.WorldId = _state->_session->WorldId;
        job.Generation = _state->_session->Generation;
        job.Definition = *_state->_privateCaptureDefinition;
        const auto* page = GetCurrentBatchPage();
        job.PassIndex = page ? _state->_privateCaptureBatch.PassIndex : 0u;
        job.PassCount = page ? page->AdditionalPasses.size() + 1u : 1u;
        job.StoreAdmission = GetPageStoreAdmission();
        CreateCaptureCacheIdentity(job.Definition, job.CacheIdentity);
        job.CapturePixels = std::move(pixels);
        job.CapturePixelCount = pixelCount;
        job.SceneDepthPixels = std::move(sceneDepthPixels);
        job.SceneDepthPixelCount = sceneDepthPixelCount;
        job.FileCache = _state->_fileCache.get();
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        job.CaptureAdmissionAt = _state->_privateCaptureStart;
        job.ExportDiagnostics = _state->_exportCaptureDiagnostics;
        job.RetainPreCompressionPixels = job.ExportDiagnostics &&
            HasDistinctPreCompressionDiagnostic(job.Definition);
        if (job.ExportDiagnostics && !GetCaptureDiagnosticPath(job.Definition,
            job.DiagnosticsDirectory, job.DiagnosticBaseName))
            job.DiagnosticPathUnavailable = true;
        job.GameThreadDispatchMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - dispatchStart).count();
        job.DispatchedAt = std::chrono::steady_clock::now();
#endif
        const auto requestId = job.RequestId;
        job.Composition = std::move(_state->_privateCaptureBatch.Composition);
        std::string submitFailureReason;
        if (!_state->_imageProcessing->TrySubmit(std::move(job), submitFailureReason))
        {
            if (!submitFailureReason.empty())
            {
                ReportOperationalFailure("TerrainImageProcessingJob", std::to_string(requestId),
                    submitFailureReason);
            }
            return false;
        }
        _state->_activeProcessingRequestId = requestId;
        if (_state->_privateCaptureBatch.Status == CaptureBatchStatus::Running)
            _state->_privateCaptureBatch.Phase = CaptureBatchPhase::Processing;
        return true;
    }

    /** Transfers readback pixels to the worker and reports thrown admission failures. */
    bool TerrainService::TrySubmitImageProcessing(
        std::unique_ptr<std::uint16_t[]>&& pixels, std::size_t pixelCount,
        std::unique_ptr<float[]>&& sceneDepthPixels, std::size_t sceneDepthPixelCount)
    {
        try
        {
            return SubmitImageProcessingJob(std::move(pixels), pixelCount,
                std::move(sceneDepthPixels), sceneDepthPixelCount);
        }
        catch (const std::exception& exception)
        {
            const std::string identity = _state->_session
                ? _state->_session->WorldId + "/" + std::to_string(_state->_session->Generation)
                : "unavailableSession";
            ReportOperationalFailure("TerrainImageProcessingJob", identity, exception.what());
            return false;
        }
        catch (...)
        {
            const std::string identity = _state->_session
                ? _state->_session->WorldId + "/" + std::to_string(_state->_session->Generation)
                : "unavailableSession";
            ReportOperationalFailure("TerrainImageProcessingJob", identity,
                "worker job construction raised an unknown exception");
            return false;
        }
    }
    void TerrainService::AcceptCompletedImageProcessing()
    {
        if (!_state->_imageProcessing) return;
        Processing::TerrainImageProcessing::Result result;
        if (!_state->_imageProcessing->TryTakeResult(result)) return;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto acceptanceStart = std::chrono::steady_clock::now();
#endif
        if (!AcceptProcessingRequest(result.RequestId)) return;
        if (!IsCurrentImageProcessing(result.WorldId, result.Generation)) return;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto sourceId = _state->_privateCaptureDefinition->Source.SourceId;
        const auto* page = GetCurrentBatchPage();
        const auto passCount = page ? page->AdditionalPasses.size() + 1u : 1u;
#endif
        bool imageMatches = false;
        if (!HandleIntermediatePass(result.PassIndex, !result.ProcessingFailed && !result.Image,
            result.CacheIdentity, result.Composition, result.ProcessingError))
        {
            const auto& definition = *_state->_privateCaptureDefinition;
            imageMatches = result.Image && MatchesCaptureDefinition(*result.Image, definition);
            const bool cacheIdentityMatches = MatchesCaptureCacheIdentity(result.CacheIdentity, definition);
            if (!cacheIdentityMatches || (result.Image && !imageMatches))
            {
                result.Cache = {CacheStatus::InvalidInput};
                result.ProcessingError = "Terrain worker result did not match its admitted capture identity.";
            }
            _state->_privateCaptureCacheResult = result.Cache;
            const bool failed = result.ProcessingFailed || !imageMatches || !cacheIdentityMatches;
            if (failed && result.ProcessingError.empty())
                result.ProcessingError = "Terrain CPU image processing failed validation or conversion.";
            if (failed)
            {
                const std::string identity = result.CacheIdentity.Source.SourceId + "/" +
                    result.CacheIdentity.Page.CollectionKey + "/" +
                    std::to_string(result.CacheIdentity.Page.X) + "/" +
                    std::to_string(result.CacheIdentity.Page.Y);
                ReportOperationalFailure("TerrainImageProcessingResult", identity, result.ProcessingError);
            }
            _state->_privateStreaming->CompleteImageProcessing(failed ? nullptr : result.Image,
                failed ? result.ProcessingError : std::string{});
        }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const double completionToAcceptanceMs = std::chrono::duration<double, std::milli>(acceptanceStart - result.CompletedAt).count();
        const double acceptanceMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - acceptanceStart).count();
        LogImageProcessingResult(sourceId, result.PassIndex + 1u, passCount, result.ProcessingError,
            result.DiagnosticErrors, result.Timing.DispatchToStartMs, result.Timing.ConversionMs,
            result.Timing.InclusionMaskMs, result.Timing.OutputInitializationMs,
            result.Timing.MergedInclusionSpanCount,
            result.Timing.IncludedPixelCount, result.Timing.EncodeAndSealMs,
            result.Timing.CpuProcessingMs,
            completionToAcceptanceMs, result.Timing.GameThreadDispatchMs, acceptanceMs,
            result.Timing.CachePersistenceMs, result.Timing.CacheLockWaitMs,
            result.Timing.CacheLockHeldWorkMs, result.Timing.CacheFileOperationMs,
            result.Timing.DiagnosticExportMs, result.Timing.AdmissionToCompletionMs,
            result.Timing.WorkerExecutionMs, imageMatches ? result.Image.get() : nullptr,
            result.Timing.CandidateChunkCount);
#endif
    }


    /** Consumes the active request stamp and fails the current capture on an unexpected response. */
    bool TerrainService::AcceptProcessingRequest(std::uint64_t requestId)
    {
        if (requestId == std::exchange(_state->_activeProcessingRequestId, 0)) return true;
        if (_state->_privateStreaming && _state->_privateStreaming->GetCaptureResultStatus() ==
            Capture::PrivateStreamingSession::CaptureResultStatus::Processing)
        {
            const std::string identity = _state->_session
                ? _state->_session->WorldId + "/" + std::to_string(_state->_session->Generation)
                : "unavailableSession";
            ReportOperationalFailure("TerrainImageProcessingIdentity", identity,
                "Terrain CPU processing returned an unexpected request identity");
            _state->_privateStreaming->CompleteImageProcessing(nullptr,
                "Terrain CPU processing returned an unexpected request identity.");
        }
        return false;
    }

    /** Rejects obsolete or already-retired session_ work before examining its image/cache payload. */
    bool TerrainService::IsCurrentImageProcessing(const std::string& worldId,
        std::uint64_t generation) const noexcept
    {
        return _state->_session && _state->_session->WorldId == worldId && _state->_session->Generation == generation &&
            _state->_privateStreaming && _state->_privateCaptureDefinition &&
            _state->_privateStreaming->GetCaptureResultStatus() ==
                Capture::PrivateStreamingSession::CaptureResultStatus::Processing;
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Measures the existing game-thread cache mutex wait without retaining observer state. */
    void TerrainService::ObserveCacheLockWait(void* context, CacheActivity activity, bool entering) noexcept
    {
        if (activity != CacheActivity::FileLockWait)
            return;
        auto& observation = *static_cast<CacheLockWaitObservation*>(context);
        if (entering)
        {
            observation.StartedAt = std::chrono::steady_clock::now();
            observation.Active = true;
            return;
        }
        if (!observation.Active)
            return;
        observation.WaitMs += std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - observation.StartedAt).count();
        observation.Active = false;
    }

    /** Emits returned worker diagnostics from the game thread and separates worker time from blocking time. */
    void TerrainService::LogImageProcessingResult(const std::string& sourceId, std::size_t pass, std::size_t passCount,
        const std::string& processingError, const std::vector<std::string>& diagnosticErrors,
        double dispatchToStartMs,
        double conversionMs, double inclusionMaskMs, double outputInitializationMs,
        std::size_t mergedSpanCount,
        std::size_t includedPixelCount, double encodeAndSealMs,
        double cpuProcessingMs, double completionToAcceptanceMs, double dispatchMs,
        double acceptanceMs, double cachePersistenceMs, double cacheLockWaitMs,
        double cacheLockHeldWorkMs, double cacheFileOperationMs, double diagnosticExportMs,
        double admissionToWorkerCompletionMs,
        double workerExecutionMs, const TerrainImage* image, std::size_t candidateChunkCount) const
    {
        const auto logicalChunks = image ? image->GetChunkCount() : 0u;
            const auto occupiedChunks = image ? TerrainImage::CountOccupied(image->GetOccupancy(), logicalChunks) : 0u;
            const auto payloadBytes = image ? image->GetOccupiedBytes().size() : 0u;
            const auto candidateChunks = image ? candidateChunkCount : 0u;
            Services::Logf( Services::Level::Debug,
                "MiniMap: terrain CPU processing source=%s pass=%zu/%zu gameThreadDispatchMs=%.2f workerStartDelayMs=%.2f halfFloatConversionDownsampleTransferMs=%.2f spanGenerationMergingMs=%.2f outputInitializationMs=%.2f mergedSpans=%zu includedPixels=%zu encodeSealMs=%.2f cpuProcessingMs=%.2f workerExecutionMs=%.2f completionToAcceptanceMs=%.2f gameThreadAcceptanceMs=%.2f admissionToWorkerCompletionMs=%.2f cachePersistenceMs=%.2f cacheLockWaitMs=%.2f cacheLockHeldWorkMs=%.2f cacheFileOperationMs=%.2f diagnosticExportMs=%.2f"
                " logicalChunks=%zu candidateChunks=%zu omittedWithoutConversion=%zu omittedAfterExactBlack=%zu"
                " occupiedChunks=%zu occupiedPayloadBytes=%zu",
                sourceId.c_str(), pass, passCount, dispatchMs, dispatchToStartMs, conversionMs, inclusionMaskMs,
                outputInitializationMs,
                mergedSpanCount, includedPixelCount,
                encodeAndSealMs, cpuProcessingMs, workerExecutionMs,
                completionToAcceptanceMs, acceptanceMs, admissionToWorkerCompletionMs, cachePersistenceMs,
                cacheLockWaitMs, cacheLockHeldWorkMs, cacheFileOperationMs, diagnosticExportMs,
                logicalChunks, candidateChunks, logicalChunks - candidateChunks, candidateChunks - occupiedChunks,
                occupiedChunks, payloadBytes);
            if (!processingError.empty())
                Services::Logf( Services::Level::Error,
                    "MiniMap: terrain CPU processing failed source=%s pass=%zu/%zu reason=%s",
                    sourceId.c_str(), pass, passCount, processingError.c_str());
            for (const auto& error : diagnosticErrors)
                Services::Logf( Services::Level::Warn,
                    "MiniMap: terrain diagnostic failed source=%s pass=%zu/%zu reason=%s",
                    sourceId.c_str(), pass, passCount, error.c_str());
    }
#endif

    /** Reads state without submitting work or consulting native objects. */
    Capture::PrivateStreamingSession::Status TerrainService::GetPrivateStreamingStatus() const noexcept
    {
        return _state->_privateStreaming ? _state->_privateStreaming->GetStatus() : Capture::PrivateStreamingSession::Status::Inactive;
    }

    /** Returns copied failure evidence without changing native ownership. */
    std::string TerrainService::GetPrivateStreamingReason() const
    {
        return _state->_privateStreaming ? _state->_privateStreaming->GetReason() : std::string{};
    }

    /** Shares only CPU availability/image ownership; this call never progresses acquisition. */
    TerrainImageDelivery TerrainService::ImageRequest::GetDelivery() const
    {
        return _state ? _state->GetDelivery() : TerrainImageDelivery{};
    }

    /** Queues an exact selection-stamped demand without calling the provider or touching files. */
    TerrainService::ImageRequest TerrainService::RequestImage(ImageRequestParameters parameters)
    {
        if (!HasLogger())
        {
            throw std::logic_error("TerrainService requires SetLogger before image acquisition");
        }
        return AdmitImageRequest(std::move(parameters));
    }

    /** Allocates, validates and queues one request without committing a partial admission. */
    TerrainService::ImageRequest TerrainService::AdmitImageRequest(ImageRequestParameters parameters)
    {
        const std::uint64_t requestGeneration = parameters.Context.RequestGeneration;
        const char* operation = "AllocateRequestState";
        bool requestOwnerInserted = false;
        bool pendingRequestInserted = false;
        try
        {
            auto state = std::make_shared<Acquisition::TerrainImageAcquisition>(std::move(parameters),
                GetProvider(_state->_selectedProvider),
                _state->_physicalPosition.value_or(ITerrainDataProvider::Position{}));
            operation = "ValidateRequest";
            const bool validContext = ValidateImageRequestContext(state->_parameters);
            const bool validRectangle = ValidateImageRequestRectangle(state->_parameters);
            if (!validContext || !validRectangle)
            {
                state->Fail("Terrain image request validation failed; see field diagnostics.");
                state->_failureReported = true;
                return ImageRequest(std::move(state));
            }
            operation = "CopyRequestStamp";
            auto admittedStamp = state->_parameters.Context;
            operation = "InsertRequestOwner";
            _state->_imageRequests.push_back(state);
            requestOwnerInserted = true;
            operation = "InsertPendingRequest";
            _state->_pendingImageRequests.push_back(state);
            pendingRequestInserted = true;
            operation = "CommitRequestStamp";
            _state->_lastRequestStamp = std::move(admittedStamp);
            return ImageRequest(std::move(state));
        }
        catch (const std::exception& exception)
        {
            HandleRequestAdmissionFailure(operation, requestGeneration, exception.what(),
                requestOwnerInserted, pendingRequestInserted);
            throw;
        }
        catch (...)
        {
            HandleRequestAdmissionFailure(operation, requestGeneration, "unknown exception",
                requestOwnerInserted, pendingRequestInserted);
            throw;
        }
    }

    /** Reports and rolls back only queue entries that completed insertion. */
    void TerrainService::HandleRequestAdmissionFailure(const char* operation,
        std::uint64_t requestGeneration, const char* reason,
        bool requestOwnerInserted, bool pendingRequestInserted) noexcept
    {
        Logf( Level::Error,
            "MiniMap Terrain request admission failed, operation = %s, requestGeneration = %llu, reason = %s",
            operation, static_cast<unsigned long long>(requestGeneration), reason);
        if (pendingRequestInserted)
        {
            _state->_pendingImageRequests.pop_back();
        }
        if (requestOwnerInserted)
        {
            _state->_imageRequests.pop_back();
        }
    }

    /** Reports every independently checkable current service and provider identity requirement. */
    bool TerrainService::ValidateImageRequestContext(const ImageRequestParameters& parameters) const
    {
        const bool validSession = ValidateImageRequestSession(parameters);
        const bool validSelection = ValidateImageRequestSelection(parameters);
        return validSession && validSelection;
    }

    /** Reports active session and world generation mismatches separately. */
    bool TerrainService::ValidateImageRequestSession(const ImageRequestParameters& parameters) const
    {
        bool valid = true;
        const auto& context = parameters.Context;
        const std::string identity = context.WorldId.empty() ? "missingWorldIdentity" : context.WorldId;
        if (!_state->_session)
        {
            ReportOperationalFailure("TerrainImageRequestSession", identity,
                "actual session = unavailable, expected session = active");
            valid = false;
        }
        if (!_state->_physicalPosition)
        {
            ReportOperationalFailure("TerrainImageRequestPosition", identity,
                "actual physical position = unavailable, expected position = available");
            valid = false;
        }
        if (_state->_session && context.WorldId != _state->_session->WorldId)
        {
            const std::string reason = "actual worldId = " + context.WorldId +
                ", expected worldId = " + _state->_session->WorldId;
            ReportOperationalFailure("TerrainImageRequestWorld", identity, reason);
            valid = false;
        }
        if (_state->_session && context.SessionGeneration != _state->_session->Generation)
        {
            const std::string reason = "actual sessionGeneration = " +
                std::to_string(context.SessionGeneration) + ", expected sessionGeneration = " +
                std::to_string(_state->_session->Generation);
            ReportOperationalFailure("TerrainImageRequestSessionGeneration", identity, reason);
            valid = false;
        }
        return valid;
    }

    /** Reports selection, provider and region mismatches separately. */
    bool TerrainService::ValidateImageRequestSelection(const ImageRequestParameters& parameters) const
    {
        bool valid = true;
        const auto& context = parameters.Context;
        const std::string identity = context.WorldId.empty() ? "missingWorldIdentity" : context.WorldId;
        if (context.SelectionRevision != _state->_selectionRevision)
        {
            const std::string reason = "actual selectionRevision = " +
                std::to_string(context.SelectionRevision) + ", expected selectionRevision = " +
                std::to_string(_state->_selectionRevision);
            ReportOperationalFailure("TerrainImageRequestSelectionRevision", identity, reason);
            valid = false;
        }
        if (!_state->_selectedProvider.IsRegistered() || parameters.Provider != _state->_selectedProvider)
        {
            const std::string reason = "actual provider registered = " +
                std::to_string(parameters.Provider.IsRegistered()) + ", selected provider registered = " +
                std::to_string(_state->_selectedProvider.IsRegistered()) + ", expected provider = selected provider";
            ReportOperationalFailure("TerrainImageRequestProvider", identity, reason);
            valid = false;
        }
        if (parameters.RegionId != _state->_selectedRegionId)
        {
            const std::string reason = "actual regionId = " + parameters.RegionId +
                ", expected regionId = " + _state->_selectedRegionId;
            ReportOperationalFailure("TerrainImageRequestRegion", identity, reason);
            valid = false;
        }
        return valid;
    }

    /** Reports every independently checkable finite position, dimension, alignment and generation requirement. */
    bool TerrainService::ValidateImageRequestRectangle(const ImageRequestParameters& parameters) const
    {
        const bool validRectangle = ValidateImageRequestPixelRectangle(parameters);
        const bool validGeneration = ValidateImageRequestGeneration(parameters);
        return validRectangle && validGeneration;
    }

    /** Reports finite sample position, dimensions, and each BC1 coordinate alignment requirement. */
    bool TerrainService::ValidateImageRequestPixelRectangle(const ImageRequestParameters& parameters) const
    {
        bool valid = true;
        const std::string identity = parameters.Context.WorldId.empty()
            ? "missingWorldIdentity" : parameters.Context.WorldId;
        if (!parameters.SamplePosition.IsFinite())
        {
            const std::string reason = "actual sampleX = " + std::to_string(parameters.SamplePosition.X) +
                ", actual sampleY = " + std::to_string(parameters.SamplePosition.Y) + ", expected = finite coordinates";
            ReportOperationalFailure("TerrainImageRequestSamplePosition", identity, reason);
            valid = false;
        }
        if (!TerrainImage::IsValidSourceDimensions(parameters.WidthPixels, parameters.HeightPixels))
        {
            const std::string reason = "actual widthPixels = " + std::to_string(parameters.WidthPixels) +
                ", actual heightPixels = " + std::to_string(parameters.HeightPixels) +
                ", expected = positive dimensions divisible by " + std::to_string(TerrainImage::ChunkDimension) +
                " within the existing image byte limit";
            ReportOperationalFailure("TerrainImageRequestDimensions", identity, reason);
            valid = false;
        }
        if (parameters.PixelX % 4u)
        {
            const std::string reason = "actual pixelX = " + std::to_string(parameters.PixelX) +
                ", expected = multiple of 4 for BC1 block alignment";
            ReportOperationalFailure("TerrainImageRequestPixelX", identity, reason);
            valid = false;
        }
        if (parameters.PixelY % 4u)
        {
            const std::string reason = "actual pixelY = " + std::to_string(parameters.PixelY) +
                ", expected = multiple of 4 for BC1 block alignment";
            ReportOperationalFailure("TerrainImageRequestPixelY", identity, reason);
            valid = false;
        }
        return valid;
    }

    /** Reports zero and reused request generation values with their current sequence expectation. */
    bool TerrainService::ValidateImageRequestGeneration(const ImageRequestParameters& parameters) const
    {
        bool valid = true;
        const std::string identity = parameters.Context.WorldId.empty()
            ? "missingWorldIdentity" : parameters.Context.WorldId;
        if (!parameters.Context.RequestGeneration)
        {
            ReportOperationalFailure("TerrainImageRequestGeneration", identity,
                "actual requestGeneration = 0, expected requestGeneration = positive");
            valid = false;
        }
        if (_state->_lastRequestStamp && parameters.Context.RequestGeneration <=
            _state->_lastRequestStamp->RequestGeneration)
        {
            const std::string reason = "actual requestGeneration = " +
                std::to_string(parameters.Context.RequestGeneration) + ", expected greater than lastRequestGeneration = " +
                std::to_string(_state->_lastRequestStamp->RequestGeneration);
            ReportOperationalFailure("TerrainImageRequestOrdering", identity, reason);
            valid = false;
        }
        return valid;
    }

    /** Preserves old demand unless its replacement has been successfully admitted by this service. */
    TerrainService::ImageRequest TerrainService::ReplaceImageRequest(
        const ImageRequest& previous, ImageRequestParameters parameters)
    {
        if (!previous._state || std::find(_state->_imageRequests.begin(), _state->_imageRequests.end(), previous._state) ==
            _state->_imageRequests.end())
        {
            const bool validContext = ValidateImageRequestContext(parameters);
            const bool validRectangle = ValidateImageRequestRectangle(parameters);
            auto rejected = std::make_shared<Acquisition::TerrainImageAcquisition>(std::move(parameters),
                nullptr, ITerrainDataProvider::Position{});
            rejected->Fail(validContext && validRectangle
                ? "Cannot replace a foreign or withdrawn terrain request."
                : "Terrain request replacement and request field validation failed; see field diagnostics.");
            ReportOperationalFailure("TerrainImageRequestReplacement", rejected->FailureIdentity(),
                rejected->_delivery.Error);
            rejected->_failureReported = true;
            return ImageRequest(std::move(rejected));
        }
        auto replacement = RequestImage(std::move(parameters));
        if (replacement._state->IsPending())
        {
            WithdrawImageRequest(previous);
            previous._state->_delivery.Error = "Terrain request superseded.";
        }
        return replacement;
    }

    /** Withdrawal retains the exact original stamp/region on all copies of the observation handle. */
    TerrainImageDelivery TerrainService::WithdrawImageRequest(const ImageRequest& request)
    {
        const auto found = std::find(_state->_imageRequests.begin(), _state->_imageRequests.end(), request._state);
        if (found == _state->_imageRequests.end()) return request.GetDelivery();
        request._state->Withdraw();
        _state->_imageRequests.erase(found);
        std::erase(_state->_pendingImageRequests, request._state);
        request._state->_delivery.Error = "Terrain request withdrawn.";
        return request.GetDelivery();
    }

    /** Completes available work for one queued request, without a phase cap or timing allowance. */
    void TerrainService::AdvanceImageRequests()
    {
        if (!HasLogger())
        {
            throw std::logic_error("TerrainService requires SetLogger before image advancement");
        }
        if (_state->_advancingImages || _state->_pendingImageRequests.empty()) return;
        auto request = _state->_pendingImageRequests.front();
        _state->_pendingImageRequests.pop_front();
        if (!IsRequestCurrent(*request)) return;
        _state->_advancingImages = true;
        try
        {
            request->Advance(*this);
            if (request->_delivery.State == TerrainImageDelivery::Availability::Failed &&
                !request->_failureReported)
            {
                ReportOperationalFailure("TerrainImageAcquisition", request->FailureIdentity(),
                    request->_delivery.Error);
                request->_failureReported = true;
            }
            if (request->IsPending() && IsRequestCurrent(*request)) _state->_pendingImageRequests.push_back(request);
            _state->_advancingImages = false;
        }
        catch (const std::exception& error)
        {
            _state->_advancingImages = false;
            if (IsRequestCurrent(*request)) request->Fail(error.what());
            if (!request->_failureReported)
            {
                ReportOperationalFailure("TerrainImageAcquisition", request->FailureIdentity(), error.what());
                request->_failureReported = true;
            }
            throw;
        }
        catch (...)
        {
            _state->_advancingImages = false;
            if (IsRequestCurrent(*request)) request->Fail("Terrain acquisition threw an unknown exception.");
            if (!request->_failureReported)
            {
                ReportOperationalFailure("TerrainImageAcquisition", request->FailureIdentity(),
                    "Terrain acquisition threw an unknown exception");
                request->_failureReported = true;
            }
            throw;
        }
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Borrows one observer through the unchanged advancement, restoring it on every exception path. */
    void TerrainService::AdvanceImageRequests(const ImageRequestTrace& trace)
    {
        if (_state->_advancingImages) return;
        _state->_imageRequestTrace = &trace;
        try
        {
            AdvanceImageRequests();
        }
        catch (...)
        {
            _state->_imageRequestTrace = nullptr;
            throw;
        }
        _state->_imageRequestTrace = nullptr;
    }
#endif

    /** Uses existing selection and delivery identity; no second native-world or generation registry exists. */
    bool TerrainService::IsRequestCurrent(const Acquisition::TerrainImageAcquisition& request) const noexcept
    {
        const auto& parameters = request._parameters;
        return request.IsPending() && _state->_session && _state->_physicalPosition &&
            parameters.Context.WorldId == _state->_session->WorldId &&
            parameters.Context.SessionGeneration == _state->_session->Generation &&
            parameters.Context.SelectionRevision == _state->_selectionRevision &&
            parameters.Provider == _state->_selectedProvider && _state->_selectedProvider.IsRegistered() &&
            parameters.RegionId == _state->_selectedRegionId;
    }

    /** Invalidates even externally retained completed handles; no source operation or filesystem work occurs. */
    void TerrainService::InvalidateImageRequests() noexcept
    {
        for (const auto& request : _state->_imageRequests) request->Withdraw();
        _state->_imageRequests.clear();
        _state->_pendingImageRequests.clear();
        _state->_retainedSource = {};
    }

    /** Validates metadata and transfers existing blocks without decompression or recompression. */
    std::optional<TerrainImage> TerrainService::IngestBc1(TerrainImage::Identity identity,
        std::uint32_t width, std::uint32_t height, TerrainImage::Registration registration,
        bool sRgb, std::vector<std::uint8_t>&& blocks)
    {
        if (!identity.IsValid() || !registration.IsValid() ||
            !TerrainImage::IsValidSourceDimensions(width, height) ||
            !Processing::TerrainBc1Codec::Validate(blocks, width, height)) return std::nullopt;
        return TerrainImage(std::move(identity), width, height, registration, sRgb, std::move(blocks));
    }

    /** Validates dense RGBA8 input and transfers it into canonical occupied tile storage. */
    std::optional<TerrainImage> TerrainService::IngestRgba8(TerrainImage::Identity identity,
        std::uint32_t width, std::uint32_t height, TerrainImage::Registration registration,
        bool sRgb, std::vector<std::uint8_t>&& pixels)
    {
        const auto requiredBytes = TerrainImage::CalculateByteCount(width, height, TerrainImage::Encoding::Rgba8);
        if (!identity.IsValid() || !registration.IsValid() ||
            !TerrainImage::IsValidSourceDimensions(width, height) || !requiredBytes ||
            pixels.size() != *requiredBytes) return std::nullopt;
        return TerrainImage(std::move(identity), width, height, registration, sRgb,
            TerrainImage::Encoding::Rgba8, std::move(pixels));
    }

    /** Encodes transient RGB8 into the sole immutable canonical image allocation. */
    std::optional<TerrainImage> TerrainService::IngestRgb(TerrainImage::Identity identity,
        std::uint32_t width, std::uint32_t height, TerrainImage::Registration registration,
        bool sRgb, std::span<const std::uint8_t> pixels, std::size_t rowStride)
    {
        if (!identity.IsValid() || !registration.IsValid() ||
            !TerrainImage::IsValidSourceDimensions(width, height)) return std::nullopt;
        std::vector<std::uint8_t> blocks;
        if (!Processing::TerrainBc1Codec::EncodeRgb(pixels, width, height, rowStride, blocks))
            return std::nullopt;
        return TerrainImage(std::move(identity), width, height, registration, sRgb, std::move(blocks));
    }

    /** Scales the affine basis by logical pixel ratios, excluding compressed block padding. */
    std::optional<TerrainImage> TerrainService::ExtractImage(const TerrainImage& image,
        std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height)
    {
        if (x == 0 && y == 0 && width == image.GetWidthPixels() && height == image.GetHeightPixels())
            return image;
        if (!TerrainImage::IsValidSourceDimensions(width, height) || x >= image.GetWidthPixels() || y >= image.GetHeightPixels() ||
            width > image.GetWidthPixels() - x || height > image.GetHeightPixels() - y || x % 4u || y % 4u)
            return std::nullopt;
        const auto& original = image.GetRegistration();
        const double u = static_cast<double>(width) / image.GetWidthPixels();
        const double v = static_cast<double>(height) / image.GetHeightPixels();
        TerrainImage::Registration registration{original.ImageToWorld(
            static_cast<double>(x) / image.GetWidthPixels(), static_cast<double>(y) / image.GetHeightPixels()),
            {original.U.X * u, original.U.Y * u}, {original.V.X * v, original.V.Y * v}};
        if (!registration.IsValid()) return std::nullopt;
        return image.Extract(x, y, width, height, registration);
    }

    /** Installs immutable application settings before any concurrent file operation. */
    bool TerrainService::ConfigureTerrainCache(const CacheConfiguration& configuration)
    {
        if (!HasLogger())
        {
            return false;
        }
        if (_state->_fileCache)
        {
            if (!_state->_fileCache->HasConfiguration(configuration) ||
                (_state->_imageProcessing && _state->_imageProcessing->IsBusy())) return false;
            _state->_fileCache->Close();
        }
        else
        {
            if (configuration.Root.empty() || !configuration.Root.is_absolute()) return false;
            _state->_fileCache = std::make_unique<Cache::TerrainFileCache>(configuration);
        }
        if (!_state->_imageProcessing)
            _state->_imageProcessing = std::make_unique<Processing::TerrainImageProcessing>();
        std::string startFailureReason;
        if (!_state->_imageProcessing->Start(startFailureReason))
        {
            ReportOperationalFailure("TerrainProcessingWorker", "threadStart",
                startFailureReason.empty() ? "worker thread creation failed" : startFailureReason);
            return false;
        }
        return true;
    }

    /** Reports the configured subtree without creating it. */
    bool TerrainService::GetTerrainCacheRoot(std::filesystem::path& root) const
    {
        if (!_state->_fileCache) return false;
        root = _state->_fileCache->GetRoot();
        return true;
    }

    /** Opens only after root invalidation, without changing cache identity or configuration. */
    void TerrainService::OpenTerrainCache()
    {
        if (!HasLogger())
        {
            throw std::logic_error("TerrainService requires SetLogger before cache admission");
        }
        if (_state->_fileCache) _state->_fileCache->Open();
    }

    /** Drains and closes the service-owned cache without taking shared CacheRoot locks. */
    void TerrainService::CloseTerrainCache()
    {
        if (!HasLogger())
        {
            throw std::logic_error("TerrainService requires SetLogger before cache retirement");
        }
        if (_state->_imageProcessing)
            _state->_imageProcessing->Stop();
        if (_state->_fileCache) _state->_fileCache->Close();
    }

    /** Delegates subtree clearing and concurrent IO exclusion to the cache owner. */
    bool TerrainService::ClearTerrainCache()
    {
        if (!HasLogger())
        {
            return false;
        }
        if (!_state->_fileCache)
        {
            ReportOperationalFailure("TerrainCacheClear", "service-state", "Terrain cache is not configured");
            return false;
        }

        std::error_code clearError;
        if (!_state->_fileCache->Clear(clearError))
        {
            const std::string reason = clearError
                ? clearError.message()
                : "cache removal returned false without a filesystem error";
            ReportOperationalFailure("TerrainCacheClear", "filesystem", reason);
            return false;
        }

        ReportOperationalRecovery("TerrainCacheClear", "filesystem");
        return true;
    }

    /** Forwards complete generic page evidence to the sole file IO owner without source access. */
    TerrainService::CacheResult TerrainService::TryLoadCacheTile(const Cache::TerrainCacheIdentity& key,
        int chunkX, int chunkY, std::vector<std::uint8_t>& compressedChunk, const CacheTrace* trace) const
    {
        if (!HasLogger())
        {
            return {CacheStatus::Unavailable, {}};
        }
        if (!_state->_fileCache) return {};
        return _state->_fileCache->TryLoadChunk(key, chunkX, chunkY, compressedChunk, trace);
    }

    /** Forwards one packed page read to the cache owner. */
    TerrainService::CacheResult TerrainService::TryLoadCachePage(const Cache::TerrainCacheIdentity& key,
        std::vector<std::uint8_t>& occupancy, std::vector<std::uint8_t>& payload, const CacheTrace* trace) const
    {
        if (!HasLogger())
        {
            return {CacheStatus::Unavailable, {}};
        }
        if (!_state->_fileCache) return {};
        return _state->_fileCache->TryLoadPage(key, occupancy, payload, trace);
    }

    /** Passes immutable image occupancy and payload to the cache owner. */
    TerrainService::CacheResult TerrainService::StoreCachePage(const Cache::TerrainCacheIdentity& key,
        const TerrainImage& image, const CacheTrace* trace) const
    {
        if (!HasLogger())
        {
            return {CacheStatus::Unavailable, {}};
        }
        if (!_state->_fileCache) return {};
        return _state->_fileCache->StorePage(key, image, trace);
    }

    /** Replaces prior session_ ownership only after copying/validating the next identity. */
    bool TerrainService::BeginSession(const Session& session)
    {
        if (!HasLogger())
        {
            return false;
        }
        if (!session.IsValid()) return false;
        if (_state->_session && *_state->_session == session) return true;
        Session nextSession = session;
        RetirePrivateStreaming();
        AdvanceSelectionRevision();
        ClearSession();
        _state->_session = std::move(nextSession);
        return true;
    }

    /** Clears only the expected active session_, ignoring obsolete world-end notifications. */
    bool TerrainService::StopSession(const Session& session)
    {
        if (!HasLogger())
        {
            return false;
        }
        if (!_state->_session || *_state->_session != session) return false;
        RetirePrivateStreaming();
        AdvanceSelectionRevision();
        ClearSession();
        return true;
    }

    /** Validates/copies coverage before admitting externally constructed shared provider ownership. */
    TerrainService::Registration TerrainService::RegisterProvider(
        std::shared_ptr<ITerrainDataProvider> provider)
    {
        if (!HasLogger())
        {
            return {};
        }
        if (!_state->_session || !provider) return {};
        auto coverage = provider->DescribeCoverage();
        if (!coverage.IsValid() || coverage.WorldId != _state->_session->WorldId ||
            !CanRegister(provider.get(), coverage)) return {};
        Entry entry{std::move(provider), std::move(coverage),
            std::make_shared<const RegistrationIdentity>()};
        Registration registration(entry.Identity);
        _state->_entries.push_back(std::move(entry));
        try
        {
            RefreshSelection();
        }
        catch (const std::exception& exception)
        {
            Logf( Level::Error,
                "MiniMap Terrain provider registration failed, world = %s, reason = %s",
                _state->_session->WorldId.c_str(), exception.what());
            _state->_entries.pop_back();
            throw;
        }
        catch (...)
        {
            Logf( Level::Error,
                "MiniMap Terrain provider registration failed, world = %s, reason = unknown exception",
                _state->_session->WorldId.c_str());
            _state->_entries.pop_back();
            throw;
        }
        return registration;
    }

    /** Withdraws a local registration immediately and selects any remaining applicable source. */
    bool TerrainService::UnregisterProvider(const Registration& registration)
    {
        if (!HasLogger())
        {
            return false;
        }
        for (auto entry = _state->_entries.begin(); entry != _state->_entries.end(); ++entry)
        {
            if (Registration(entry->Identity) != registration) continue;
            _state->_entries.erase(entry);
            RefreshSelection();
            return true;
        }
        return false;
    }

    /** Provides explicit shared ownership for metadata/capability use, never an unowned durable provider pointer. */
    std::shared_ptr<ITerrainDataProvider> TerrainService::GetProvider(
        const Registration& registration) const
    {
        const auto* entry = FindEntry(registration);
        return entry ? entry->Provider : nullptr;
    }

    /** Records finite current-session_ physical position; stale notifications cannot replace current selection. */
    bool TerrainService::UpdatePlayerPosition(const PhysicalPlayerSample& sample)
    {
        if (!HasLogger())
        {
            return false;
        }
        if (!_state->_session || *_state->_session != sample.Context) return false;
        if (!sample.WorldPosition.IsFinite())
        {
            _state->_physicalPosition.reset();
            RefreshSelection();
            return false;
        }
        _state->_physicalPosition = sample.WorldPosition;
        RefreshSelection();
        return true;
    }

    /** Returns copied observation identity without transferring service registration ownership. */
    std::optional<TerrainService::Selection> TerrainService::GetSelection() const
    {
        if (!_state->_session || !_state->_selectedProvider.IsRegistered()) return std::nullopt;
        return Selection{*_state->_session, _state->_selectedProvider, _state->_selectedRegionId, _state->_selectionRevision};
    }

    /** Membership is not player selection: Default rejects any Alternate's retained marker positions. */
    bool TerrainService::SelectionCoverage::ContainsMarker(ITerrainDataProvider::Position position) const noexcept
    {
        if (!Current.Provider.IsRegistered() || !position.IsFinite()) return false;
        if (SelectedRegion) return SelectedRegion->Contains(position);
        if (!AlternateRegions.empty())
        {
            for (const auto& region : AlternateRegions)
                if (region.Contains(position)) return false;
            return true;
        }
        if (SelectedBounds) return SelectedBounds->Contains(position);
        for (const auto& bounds : AlternateBounds)
            if (bounds.Contains(position)) return false;
        return true;
    }

    /** Uses only the immutable coverage copied at registration, including unavailable image sources. */
    std::optional<TerrainService::SelectionCoverage> TerrainService::GetSelectionCoverage() const
    {
        const auto selection = GetSelection();
        if (!selection) return std::nullopt;
        SelectionCoverage observation;
        observation.Current = *selection;
        for (const auto& entry : _state->_entries)
        {
            if (entry.Coverage.Role != ITerrainDataProvider::CoverageRole::Alternate) continue;
            for (const auto& region : entry.Coverage.Regions)
            {
                if (!region.SelectionEnabled)
                    continue;
                observation.AlternateRegions.push_back(region);
                if (!region.HorizontalSelectionBounds)
                    observation.AlternateBounds.push_back(region.SelectionBounds);
                if (Registration(entry.Identity) == selection->Provider && region.Id == selection->RegionId)
                {
                    observation.SelectedRegion = region;
                    if (!region.HorizontalSelectionBounds)
                        observation.SelectedBounds = region.SelectionBounds;
                }
            }
        }
        return observation;
    }

    /** Locates an entry by its unique weak ownership identity, also rejecting foreign-service handles. */
    const TerrainService::Entry* TerrainService::FindEntry(
        const Registration& registration) const noexcept
    {
        for (const auto& entry : _state->_entries)
        {
            if (Registration(entry.Identity) == registration) return &entry;
        }
        return nullptr;
    }

    /** Rejects duplicate objects/identifiers/defaults and ambiguous alternate-region coverage. */
    bool TerrainService::CanRegister(const ITerrainDataProvider* provider,
        const ITerrainDataProvider::Coverage& coverage) const noexcept
    {
        for (const auto& entry : _state->_entries)
        {
            if (entry.Provider.get() == provider || entry.Coverage.ProviderId == coverage.ProviderId)
                return false;
            if (entry.Coverage.Role == ITerrainDataProvider::CoverageRole::Default &&
                coverage.Role == ITerrainDataProvider::CoverageRole::Default) return false;
            if (HasRegionConflict(entry.Coverage, coverage)) return false;
        }
        return true;
    }

    /** Detects duplicate region IDs and positive-volume intersections, including regions of one world session_. */
    bool TerrainService::HasRegionConflict(const ITerrainDataProvider::Coverage& left,
        const ITerrainDataProvider::Coverage& right) noexcept
    {
        for (const auto& leftRegion : left.Regions)
        {
            for (const auto& rightRegion : right.Regions)
            {
                if (leftRegion.Id == rightRegion.Id ||
                    (leftRegion.SelectionEnabled && rightRegion.SelectionEnabled &&
                        leftRegion.Overlaps(rightRegion))) return true;
            }
        }
        return false;
    }

    /** Uses mutually exclusive alternate boxes first; a lone default requires a valid physical sample too. */
    void TerrainService::RefreshSelection()
    {
        if (!_state->_session || !_state->_physicalPosition)
        {
            SetSelection({}, {});
            return;
        }
        const Entry* defaultEntry = nullptr;
        for (const auto& entry : _state->_entries)
        {
            if (entry.Coverage.Role == ITerrainDataProvider::CoverageRole::Default)
                defaultEntry = &entry;
            for (const auto& region : entry.Coverage.Regions)
            {
                if (!region.SelectionEnabled)
                    continue;
                if (!region.Contains(*_state->_physicalPosition)) continue;
                SetSelection(Registration(entry.Identity), region.Id);
                return;
            }
        }
        SetSelection(defaultEntry ? Registration(defaultEntry->Identity) : Registration{}, {});
    }

    /** Preserves revision on same-region motion; changes carry a newly issued observation revision. */
    void TerrainService::SetSelection(Registration registration, const std::string& regionId)
    {
        if (_state->_selectedProvider == registration && _state->_selectedRegionId == regionId) return;
        std::string nextRegionId = regionId;
        AdvanceSelectionRevision();
        InvalidateImageRequests();
        _state->_selectedProvider = std::move(registration);
        _state->_selectedRegionId.swap(nextRegionId);
    }

    /** Fails explicitly before observation identity could wrap and alias an older selection. */
    void TerrainService::AdvanceSelectionRevision()
    {
        if (_state->_selectionRevision == (std::numeric_limits<std::uint64_t>::max)())
            throw std::overflow_error("Terrain selection revision exhausted.");
        ++_state->_selectionRevision;
    }

    /** Invalidates all handles before releasing providers; retains no synthetic async retirement state. */
    void TerrainService::ClearSession() noexcept
    {
        InvalidateImageRequests();
        _state->_lastRequestStamp.reset();
        _state->_selectedProvider = {};
        _state->_selectedRegionId.clear();
        _state->_physicalPosition.reset();
        _state->_entries.clear();
        _state->_privateCaptureBatch.TransientPages.clear();
        _state->_session.reset();
    }
}



