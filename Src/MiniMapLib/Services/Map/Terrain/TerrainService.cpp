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
#include <cstdarg>
#include <cstdio>
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
#include <chrono>
#include <string_view>
#endif

#include <limits>
#include <algorithm>
#include <atomic>
#include <deque>
#include <list>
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
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const ImageRequestTrace* imageRequestTrace_ = nullptr;
#endif
        std::optional<Session> session_;
        std::vector<Entry> entries_;
        std::optional<ITerrainDataProvider::Position> physicalPosition_;
        Registration selectedProvider_;
        std::string selectedRegionId_;
        std::uint64_t selectionRevision_ = 0;
        std::list<std::shared_ptr<Acquisition::TerrainImageAcquisition>> imageRequests_;
        std::deque<std::shared_ptr<Acquisition::TerrainImageAcquisition>> pendingImageRequests_;
        std::optional<TerrainImageDelivery::Stamp> lastRequestStamp_;
        RetainedSource retainedSource_;
        bool advancingImages_ = false;
        CaptureBatchState privateCaptureBatch_;
        bool advancingCaptureBatch_ = false;
        std::unique_ptr<Processing::TerrainImageProcessing> imageProcessing_;
        std::uint64_t nextProcessingRequestId_ = 0;
        std::uint64_t activeProcessingRequestId_ = 0;
        std::unique_ptr<Cache::TerrainFileCache> fileCache_;
        std::unique_ptr<Capture::PrivateStreamingSession> privateStreaming_;
        std::optional<ITerrainDataProvider::CaptureDefinition> privateCaptureDefinition_;
        CacheResult privateCaptureCacheResult_;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        bool exportCaptureDiagnostics_ = false;
        std::chrono::steady_clock::time_point privateCaptureStart_{};
#endif
    };

    /** Returns the existing retained source registration by reference for the friend acquisition implementation. */
    const TerrainService::Registration& TerrainService::GetRetainedSourceProvider() const noexcept
    {
        return state_->retainedSource_.Provider;
    }

    /** Returns the existing shared immutable image owner by reference without copying its payload. */
    const std::shared_ptr<const TerrainImage>& TerrainService::GetRetainedSourceImage() const noexcept
    {
        return state_->retainedSource_.Image;
    }

    /** Returns the existing source inspection by reference for exact retained-source validation. */
    const ITerrainSourceRetrieval::Inspection& TerrainService::GetRetainedSourceInspection() const noexcept
    {
        return state_->retainedSource_.Inspection;
    }

    /** Stores the same three copied values as the former retained-source aggregate assignment. */
    void TerrainService::SetRetainedSource(const Registration& provider,
        const std::shared_ptr<const TerrainImage>& image,
        const ITerrainSourceRetrieval::Inspection& inspection)
    {
        state_->retainedSource_ = {provider, image, inspection};
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Returns the call-local diagnostics pointer stored in this service's opaque state. */
    const TerrainService::ImageRequestTrace* TerrainService::GetImageRequestTrace() const noexcept
    {
        return state_->imageRequestTrace_;
    }
#endif

    /** Creates inert metadata/cache ownership without touching the filesystem or constructing providers. */
    TerrainService::TerrainService() : state_(std::make_unique<State>()) {}

    /** Releases CPU state; the application first acknowledges private native shutdown and drains cache operations. */
    TerrainService::~TerrainService()
    {
        if (state_->imageProcessing_)
            state_->imageProcessing_->Stop();
        InvalidateImageRequests();
    }


    /** Copies one stable private-streaming admission rejection code and reports failure. */
    bool TerrainService::RejectPrivateStreaming(std::string* rejectionReason, const char* reason)
    {
        if (rejectionReason)
            *rejectionReason = reason;
        return false;
    }

    /** Formats a complete message and forwards its existing severity through TerrainBindings. */
    void TerrainService::LogFormattedDiagnostic(const Native::TerrainBindings& bindings,
        Native::DiagnosticSeverity severity, const char* format, ...) const noexcept
    {
        if (!bindings.LogDiagnostic || !format)
            return;
        va_list arguments;
        va_start(arguments, format);
        try
        {
            va_list sizingArguments;
            va_copy(sizingArguments, arguments);
            const int length = std::vsnprintf(nullptr, 0, format, sizingArguments);
            va_end(sizingArguments);
            if (length >= 0)
            {
                std::vector<char> message(static_cast<std::size_t>(length) + 1);
                const int written = std::vsnprintf(message.data(), message.size(), format, arguments);
                if (written == length)
                    bindings.LogDiagnostic(bindings.DiagnosticContext, severity, message.data());
            }
        }
        catch (...)
        {
        }
        va_end(arguments);
    }

    /** Keeps one DLL-lifetime native owner even when a failed native submission leaves retirement debt. */
    bool TerrainService::RequestPrivateStreaming(const ITerrainDataProvider::CaptureDefinition& definition,
        Native::WorldHandle gameplayWorld, Native::TerrainBindings bindings, std::string* rejectionReason)
    {
        if (rejectionReason)
            rejectionReason->clear();
        if (!state_->session_)
            return RejectPrivateStreaming(rejectionReason, "gameplay-session_-unavailable");
        if (!state_->imageProcessing_)
            return RejectPrivateStreaming(rejectionReason, "image-processing-worker-unavailable");
        if (state_->privateStreaming_)
            return RejectPrivateStreaming(rejectionReason, "private-streaming-session_-already-owned");
        if (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Running && !state_->advancingCaptureBatch_)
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
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (bindings.LogDiagnostic)
            LogFormattedDiagnostic(bindings, Native::DiagnosticSeverity::Info,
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
        state_->privateStreaming_ = std::make_unique<Capture::PrivateStreamingSession>();
        const char* submitRejection = nullptr;
        const bool accepted = state_->privateStreaming_->Submit(std::move(definition), gameplayWorld, state_->session_->Generation,
            residencyDefinition, bindings, &submitRejection);
        if (!accepted && rejectionReason)
        {
            const auto& sessionReason = state_->privateStreaming_->GetReason();
            if (!sessionReason.empty())
                *rejectionReason = sessionReason;
            else if (submitRejection)
                *rejectionReason = submitRejection;
            else
                *rejectionReason = "private-session_-submit-not-accepted";
        }
        if (!accepted && state_->privateStreaming_->GetStatus() == Capture::PrivateStreamingSession::Status::Inactive &&
            state_->privateStreaming_->TryShutdown())
        {
            state_->privateStreaming_.reset();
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
        if (!state_->session_ || !state_->imageProcessing_ || state_->imageProcessing_->IsBusy() || !state_->privateStreaming_)
        {
            if (rejectionReason)
                *rejectionReason = "terrain-service-capture-admission-unavailable";
            return false;
        }
        const auto batchContext = state_->privateCaptureBatch_.Context;
        auto admittedDefinition = definition;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto admissionStart = std::chrono::steady_clock::now();
#endif
        const bool accepted = state_->privateStreaming_->RequestCapture(
            definition, state_->session_->Generation, rejectionReason, deferred);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto* page = GetCurrentBatchPage();
        const std::size_t pass = page ? state_->privateCaptureBatch_.PassIndex + 1u : 1u;
        const std::size_t passCount = page ? page->AdditionalPasses.size() + 1u : 1u;
        if (state_->privateCaptureBatch_.PendingBindings.LogDiagnostic)
            LogFormattedDiagnostic(state_->privateCaptureBatch_.PendingBindings,
                Native::DiagnosticSeverity::Info,
                "MiniMap: private capture admission source=%s pass=%zu/%zu gameThreadCallMs=%.2f accepted=%u deferred=%u rejection=%s",
                definition.Source.SourceId.c_str(), pass, passCount,
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - admissionStart).count(),
                accepted ? 1u : 0u, deferred && *deferred ? 1u : 0u,
                rejectionReason && *rejectionReason ? *rejectionReason : "none");
#endif
        if (!accepted)
            return false;
        if (state_->privateCaptureBatch_.Status != CaptureBatchStatus::Running ||
            !state_->session_ || *state_->session_ != batchContext) return false;
        if (!state_->privateStreaming_->ApplyResolvedSpatialConfiguration(admittedDefinition))
        {
            if (rejectionReason)
                *rejectionReason = "runtime-spatial-configuration-unavailable";
            return false;
        }
        state_->privateCaptureDefinition_ = std::move(admittedDefinition);
        state_->privateCaptureCacheResult_ = {};
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        state_->privateCaptureStart_ = std::chrono::steady_clock::now();
#endif
        return true;
    }

    /** Transfers immutable completed output without exposing the private capture world or native target. */
    std::shared_ptr<const TerrainImage> TerrainService::TakePrivateCaptureImage()
    {
        if (!state_->privateStreaming_ ||
            (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Running && !state_->advancingCaptureBatch_)) return nullptr;
        auto image = state_->privateStreaming_->TakeCompletedImage();
        if (!image || !state_->privateCaptureDefinition_) return image;
        const auto& definition = *state_->privateCaptureDefinition_;
        if (!MatchesCaptureDefinition(*image, definition))
        {
            state_->privateCaptureCacheResult_ = {CacheStatus::InvalidInput};
            state_->privateCaptureDefinition_.reset();
            return image;
        }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Running &&
            state_->privateCaptureBatch_.NextMissingIndex == 0 &&
            state_->privateCaptureBatch_.PendingBindings.LogDiagnostic)
        {
            LogFormattedDiagnostic(state_->privateCaptureBatch_.PendingBindings,
                    Native::DiagnosticSeverity::Info,
                    "MiniMap: first immutable terrain image accepted source=%s admissionToImageMs=%.2f",
                    definition.Source.SourceId.c_str(), std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - state_->privateCaptureBatch_.AdmissionStart).count());
        }
#endif
        state_->privateCaptureDefinition_.reset();
        return image;
    }

    /** Returns the exact persistence result without changing capture or native ownership. */
    TerrainService::CacheResult TerrainService::GetPrivateCaptureCacheResult() const noexcept
    {
        return state_->privateCaptureCacheResult_;
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Applies application-owned Debug export configuration without performing file operations. */
    void TerrainService::ConfigureCaptureDiagnosticExport(bool enabled) noexcept
    {
        state_->exportCaptureDiagnostics_ = enabled;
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
        if (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Running) return false;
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
        retainedPages = std::move(state_->privateCaptureBatch_.TransientPages);
        sameSession = state_->session_ && state_->privateCaptureBatch_.Context == *state_->session_;
        std::string validationError;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope validationTiming(
            MiniMapLib::TerrainProfile::CaptureAdvancement,
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::BatchValidation);
#endif
        if (!ValidatePrivateCaptureBatch(definitions, validationError))
        {
            state_->privateCaptureBatch_ = {};
            if (sameSession)
                state_->privateCaptureBatch_.TransientPages = std::move(retainedPages);
            state_->privateCaptureBatch_.PendingBindings = bindings;
            state_->privateCaptureBatch_.Status = CaptureBatchStatus::Failed;
            state_->privateCaptureBatch_.TotalImages = definitions.size();
            state_->privateCaptureBatch_.Definitions = definitions;
            if (state_->session_)
                state_->privateCaptureBatch_.Context = *state_->session_;
            state_->privateCaptureBatch_.Error = std::move(validationError);
            if (state_->privateCaptureBatch_.PendingBindings.LogDiagnostic)
                LogFormattedDiagnostic(state_->privateCaptureBatch_.PendingBindings,
                    Native::DiagnosticSeverity::Error,
                    "MiniMap: private terrain capture batch failed during validation: %s",
                    state_->privateCaptureBatch_.Error.c_str());
            state_->privateCaptureBatch_.PendingBindings = {};
            return false;
        }
        state_->privateCaptureBatch_ = {};
        state_->privateCaptureBatch_.PendingBindings = bindings;
        state_->privateCaptureBatch_.Status = CaptureBatchStatus::Running;
        state_->privateCaptureBatch_.TotalImages = definitions.size();
        state_->privateCaptureBatch_.Definitions = definitions;
        state_->privateCaptureBatch_.Context = *state_->session_;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        state_->privateCaptureBatch_.AdmissionStart = std::chrono::steady_clock::now();
#endif
        return true;
    }

    /** Carries only same-session retained pages that exactly match the newly requested transient outputs. */
    void TerrainService::CarryRequestedTransientCapturePages(
        std::vector<TransientCapturePage>& retainedPages,
        const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions, bool sameSession)
    {
        if (!sameSession || definitions.empty() ||
            definitions.front().Persistence != ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient)
            return;
        for (auto& retainedPage : retainedPages)
        {
            const bool stillRequested = std::any_of(definitions.begin(), definitions.end(),
                [&](const auto& definition)
                {
                    Cache::TerrainCacheIdentity requestedIdentity;
                    return CreateCaptureCacheIdentity(definition, requestedIdentity) &&
                        HasSameCaptureCacheIdentity(retainedPage.Identity, requestedIdentity);
                });
            if (stillRequested)
                state_->privateCaptureBatch_.TransientPages.push_back(std::move(retainedPage));
        }
    }

    /** Reuses retained transient output or persistent records, then submits misses through the existing owner. */
    bool TerrainService::AdmitPrivateCaptureBatch(
        const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions,
        Native::WorldHandle gameplayWorld, Native::TerrainBindings bindings, bool sameSession,
        std::vector<TransientCapturePage>& retainedPages)
    {
        state_->privateCaptureBatch_.GameplayWorld = gameplayWorld;
        CarryRequestedTransientCapturePages(retainedPages, definitions, sameSession);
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
        if (state_->privateCaptureBatch_.MissingDefinitionIndices.empty())
        {
            CompletePrivateCaptureBatchFromCache();
            return true;
        }
        if (state_->privateStreaming_ || !gameplayWorld || !bindings.Admission.Prepare ||
            !bindings.Admission.Retire || !bindings.CreatePackageLoadRequest)
        {
            FailPrivateCaptureBatch("A current gameplay world and an unused private streaming slot are required.");
            return false;
        }
        state_->privateCaptureBatch_.Phase = CaptureBatchPhase::PendingResidencyAdmission;
        return SubmitPrivateCaptureResidency();
    }

    /** Validates page hits with the same complete record identity and exposes only copied batch state. */
    TerrainService::CaptureBatchDelivery TerrainService::GetPrivateCaptureBatchDelivery() const
    {
        return {state_->privateCaptureBatch_.Status, state_->privateCaptureBatch_.CompletedImages,
            state_->privateCaptureBatch_.TotalImages, state_->privateCaptureBatch_.MissingCacheImages,
            state_->privateCaptureBatch_.InvalidCacheRecords, state_->privateCaptureBatch_.Cache,
            state_->privateCaptureBatch_.Error, state_->privateCaptureBatch_.UnpersistedImage};
    }

    /** Checks one exact immutable definition against cache admission and completed batch progression. */
    TerrainService::CaptureOutputState TerrainService::GetPrivateCaptureOutputState(
        const ITerrainDataProvider::CaptureDefinition& definition) const noexcept
    {
        if (!state_->session_ || !state_->session_->IsValid())
            return CaptureOutputState::Unavailable;
        if (definition.Persistence == ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient &&
            GetTransientCaptureImage(definition))
            return CaptureOutputState::CacheReady;
        if (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Idle ||
            state_->privateCaptureBatch_.Context != *state_->session_)
            return CaptureOutputState::AwaitingBatchAdmission;
        std::size_t definitionIndex = state_->privateCaptureBatch_.Definitions.size();
        for (std::size_t index = 0; index < state_->privateCaptureBatch_.Definitions.size(); ++index)
        {
            if (HasSameCaptureOutput(definition, state_->privateCaptureBatch_.Definitions[index]))
            {
                definitionIndex = index;
                break;
            }
        }
        if (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Failed ||
            state_->privateCaptureBatch_.Status == CaptureBatchStatus::Cancelled)
            return definitionIndex < state_->privateCaptureBatch_.Definitions.size() ||
                state_->privateCaptureBatch_.Definitions.empty()
                ? CaptureOutputState::CacheReady
                : CaptureOutputState::Unavailable;
        if (definitionIndex >= state_->privateCaptureBatch_.Definitions.size())
            return CaptureOutputState::Unavailable;
        if (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Completed)
            return CaptureOutputState::CacheReady;
        const auto missing = std::find(state_->privateCaptureBatch_.MissingDefinitionIndices.begin(),
            state_->privateCaptureBatch_.MissingDefinitionIndices.end(), definitionIndex);
        if (missing == state_->privateCaptureBatch_.MissingDefinitionIndices.end())
            return CaptureOutputState::CacheReady;
        const auto missingPosition = static_cast<std::size_t>(std::distance(
            state_->privateCaptureBatch_.MissingDefinitionIndices.begin(), missing));
        return missingPosition < state_->privateCaptureBatch_.NextMissingIndex
            ? CaptureOutputState::CacheReady
            : CaptureOutputState::Generating;
    }

    /** Returns one immutable transient page only while its application session and stable identity match. */
    std::shared_ptr<const TerrainImage> TerrainService::GetTransientCaptureImage(
        const ITerrainDataProvider::CaptureDefinition& definition) const noexcept
    {
        if (!state_->session_ || !state_->session_->IsValid() ||
            state_->privateCaptureBatch_.Context != *state_->session_ ||
            definition.Persistence != ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient)
            return {};
        try
        {
            Cache::TerrainCacheIdentity identity;
            if (!CreateCaptureCacheIdentity(definition, identity))
                return {};
            for (const auto& page : state_->privateCaptureBatch_.TransientPages)
            {
                if (HasSameCaptureCacheIdentity(page.Identity, identity) && page.Image &&
                    MatchesCaptureDefinition(*page.Image, definition))
                    return page.Image;
            }
        }
        catch (...)
        {
            return {};
        }
        return {};
    }

    /** Marks the current generation terminal while keeping exact definitions available for one cache check. */
    void TerrainService::RejectPrivateCaptureBatchAdmission(
        const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions, std::string reason)
    {
        RejectPrivateCaptureBatchAdmission(definitions, std::move(reason), {});
    }

    /** Marks the current generation terminal while keeping exact definitions available for one cache check. */
    void TerrainService::RejectPrivateCaptureBatchAdmission(
        const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions, std::string reason,
        Native::TerrainBindings diagnosticBindings)
    {
        if (!state_->session_ || state_->privateCaptureBatch_.Status == CaptureBatchStatus::Running ||
            (state_->privateCaptureBatch_.Context == *state_->session_ &&
                state_->privateCaptureBatch_.Status != CaptureBatchStatus::Idle))
            return;
        state_->privateCaptureBatch_ = {};
        state_->privateCaptureBatch_.PendingBindings = diagnosticBindings;
        state_->privateCaptureBatch_.Status = CaptureBatchStatus::Failed;
        state_->privateCaptureBatch_.Context = *state_->session_;
        state_->privateCaptureBatch_.TotalImages = definitions.size();
        state_->privateCaptureBatch_.Definitions = definitions;
        state_->privateCaptureBatch_.Error = std::move(reason);
        if (state_->privateCaptureBatch_.PendingBindings.LogDiagnostic)
            LogFormattedDiagnostic(state_->privateCaptureBatch_.PendingBindings,
                Native::DiagnosticSeverity::Error,
                "MiniMap: private terrain capture batch admission failed: %s",
                state_->privateCaptureBatch_.Error.c_str());
        state_->privateCaptureBatch_.PendingBindings = {};
    }

    /** Logs completed cache probe counts after the full output set was inspected successfully. */
    void TerrainService::LogPrivateCaptureBatchCacheSummary() const
    {
        if (!state_->privateCaptureBatch_.PendingBindings.LogDiagnostic)
            return;
        const bool transient = !state_->privateCaptureBatch_.Definitions.empty() &&
            state_->privateCaptureBatch_.Definitions.front().Persistence ==
                ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient;
        if (transient)
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            LogFormattedDiagnostic(state_->privateCaptureBatch_.PendingBindings,
                Native::DiagnosticSeverity::Info,
                "MiniMap: private terrain capture batch admitted, transientImages = %zu, retainedPages = %zu, missingPages = %zu",
                state_->privateCaptureBatch_.TotalImages,
                state_->privateCaptureBatch_.TotalImages - state_->privateCaptureBatch_.MissingCacheImages,
                state_->privateCaptureBatch_.MissingCacheImages);
#else
            LogFormattedDiagnostic(state_->privateCaptureBatch_.PendingBindings,
                Native::DiagnosticSeverity::Info,
                "MiniMap: private terrain capture batch admitted, transientImages = %zu, retainedPages = %zu, missingPages = %zu",
                state_->privateCaptureBatch_.TotalImages,
                state_->privateCaptureBatch_.TotalImages - state_->privateCaptureBatch_.MissingCacheImages,
                state_->privateCaptureBatch_.MissingCacheImages);
#endif
            return;
        }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        LogFormattedDiagnostic(state_->privateCaptureBatch_.PendingBindings,
            Native::DiagnosticSeverity::Info,
            "MiniMap: private terrain capture batch admitted images=%zu cacheHits=%zu cacheMisses=%zu invalidRecords=%zu cacheLockWaitMs=%.2f",
            state_->privateCaptureBatch_.TotalImages,
            state_->privateCaptureBatch_.TotalImages - state_->privateCaptureBatch_.MissingCacheImages,
            state_->privateCaptureBatch_.MissingCacheImages,
            state_->privateCaptureBatch_.InvalidCacheRecords, state_->privateCaptureBatch_.CacheLockWaitMs);
#else
        LogFormattedDiagnostic(state_->privateCaptureBatch_.PendingBindings,
            Native::DiagnosticSeverity::Info,
            "MiniMap: private terrain capture batch admitted images=%zu cacheHits=%zu cacheMisses=%zu invalidRecords=%zu",
            state_->privateCaptureBatch_.TotalImages,
            state_->privateCaptureBatch_.TotalImages - state_->privateCaptureBatch_.MissingCacheImages,
            state_->privateCaptureBatch_.MissingCacheImages,
            state_->privateCaptureBatch_.InvalidCacheRecords);
#endif
    }

    /** Completes cache-only batches without creating private streaming ownership. */
    void TerrainService::CompletePrivateCaptureBatchFromCache()
    {
        state_->privateCaptureBatch_.Status = CaptureBatchStatus::Completed;
        state_->privateCaptureBatch_.Phase = CaptureBatchPhase::Idle;
        const bool transient = !state_->privateCaptureBatch_.Definitions.empty() &&
            state_->privateCaptureBatch_.Definitions.front().Persistence ==
                ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient;
        if (state_->privateCaptureBatch_.PendingBindings.LogDiagnostic)
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            LogFormattedDiagnostic(state_->privateCaptureBatch_.PendingBindings,
                Native::DiagnosticSeverity::Info,
                transient
                    ? "MiniMap: private terrain capture batch completed from retained transient pages, images = %zu, totalBatchMs = %.2f"
                    : "MiniMap: private terrain capture batch completed from cache images=%zu totalBatchMs=%.2f",
                state_->privateCaptureBatch_.CompletedImages, std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - state_->privateCaptureBatch_.AdmissionStart).count());
#else
            LogFormattedDiagnostic(state_->privateCaptureBatch_.PendingBindings,
                Native::DiagnosticSeverity::Info,
                transient
                    ? "MiniMap: private terrain capture batch completed from retained transient pages, images = %zu"
                    : "MiniMap: private terrain capture batch completed from cache images=%zu",
                state_->privateCaptureBatch_.CompletedImages);
#endif
        state_->privateCaptureBatch_.PendingBindings = {};
    }

    /** Rejects unsupported definitions, duplicate output/page identities and divergent residency requirements. */
    bool TerrainService::ValidatePrivateCaptureBatch(
        const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions, std::string& error) const
    {
        if (!state_->session_ || !state_->session_->IsValid() || definitions.empty())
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
        const auto result = state_->fileCache_ ? state_->fileCache_->CheckPage(identity, trace) : CacheResult{};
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
        for (std::size_t index = 0; index < state_->privateCaptureBatch_.Definitions.size(); ++index)
        {
            const auto& definition = state_->privateCaptureBatch_.Definitions[index];
            if (definition.Persistence == ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient)
            {
                if (GetTransientCaptureImage(definition))
                {
                    ++state_->privateCaptureBatch_.CompletedImages;
                    continue;
                }
                ++state_->privateCaptureBatch_.MissingCacheImages;
                state_->privateCaptureBatch_.MissingDefinitionIndices.push_back(index);
                continue;
            }
            Cache::TerrainCacheIdentity identity;
            CreateCaptureCacheIdentity(definition, identity);
            bool complete = false;
            bool invalidRecord = false;
            double cacheLockWaitMs = 0.0;
            const auto result = CheckPrivateCapturePage(identity, complete, invalidRecord, cacheLockWaitMs);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            state_->privateCaptureBatch_.CacheLockWaitMs += cacheLockWaitMs;
#endif
            state_->privateCaptureBatch_.Cache = result;
            if (complete)
            {
                ++state_->privateCaptureBatch_.CompletedImages;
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
            ++state_->privateCaptureBatch_.MissingCacheImages;
            state_->privateCaptureBatch_.MissingDefinitionIndices.push_back(index);
            if (invalidRecord) ++state_->privateCaptureBatch_.InvalidCacheRecords;
        }
        return true;
    }

    /** Resolves only uncached page footprints and preserves pending admission for pre-ownership GC blocks. */
    bool TerrainService::SubmitPrivateCaptureResidency()
    {
        if (state_->privateStreaming_)
        {
            FailPrivateCaptureBatch("An unused private streaming slot is required.");
            return false;
        }
        auto submittedDefinition = state_->privateCaptureBatch_.Definitions[
            state_->privateCaptureBatch_.MissingDefinitionIndices.front()];
        if (submittedDefinition.SpatialResolution ==
            ITerrainDataProvider::CaptureDefinition::SpatialResolutionMode::IntersectingCaptureFootprint)
        {
            for (const auto definitionIndex : state_->privateCaptureBatch_.MissingDefinitionIndices)
            {
                const auto& definition = state_->privateCaptureBatch_.Definitions[definitionIndex];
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
        const auto batchContext = state_->privateCaptureBatch_.Context;
        bool accepted = false;
        std::string submissionRejection;
        try
        {
            state_->advancingCaptureBatch_ = true;
            accepted = RequestPrivateStreaming(submittedDefinition, state_->privateCaptureBatch_.GameplayWorld,
                state_->privateCaptureBatch_.PendingBindings, &submissionRejection);
            state_->advancingCaptureBatch_ = false;
        }
        catch (const std::exception& error)
        {
            state_->advancingCaptureBatch_ = false;
            state_->privateCaptureBatch_.OwnsStreamingSession = state_->privateStreaming_ != nullptr;
            if (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Running &&
                state_->session_ && *state_->session_ == batchContext)
                FailPrivateCaptureBatch(error.what());
            throw;
        }
        catch (...)
        {
            state_->advancingCaptureBatch_ = false;
            state_->privateCaptureBatch_.OwnsStreamingSession = state_->privateStreaming_ != nullptr;
            if (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Running &&
                state_->session_ && *state_->session_ == batchContext)
                FailPrivateCaptureBatch("Private capture streaming submission threw an unknown exception.");
            throw;
        }
        state_->privateCaptureBatch_.OwnsStreamingSession = state_->privateStreaming_ != nullptr;
        if (state_->privateCaptureBatch_.Status != CaptureBatchStatus::Running ||
            !state_->session_ || *state_->session_ != batchContext) return false;
        return CompletePrivateCaptureResidencyAdmission(accepted, std::move(submissionRejection));
    }

    /** Advances to residency on success, leaves transient requests pending, or records terminal failure. */
    bool TerrainService::CompletePrivateCaptureResidencyAdmission(bool accepted, std::string rejection)
    {
        if (accepted)
        {
            const auto diagnosticLog = state_->privateCaptureBatch_.PendingBindings.LogDiagnostic;
            void* const diagnosticContext = state_->privateCaptureBatch_.PendingBindings.DiagnosticContext;
            state_->privateCaptureBatch_.PendingBindings = {};
            state_->privateCaptureBatch_.PendingBindings.LogDiagnostic = diagnosticLog;
            state_->privateCaptureBatch_.PendingBindings.DiagnosticContext = diagnosticContext;
            state_->privateCaptureBatch_.Phase = CaptureBatchPhase::AwaitingResidency;
            return true;
        }
        if (!state_->privateStreaming_ &&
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
        if (state_->advancingCaptureBatch_ || state_->privateCaptureBatch_.Status != CaptureBatchStatus::Running) return;
        if (!state_->session_ || *state_->session_ != state_->privateCaptureBatch_.Context)
        {
            CancelPrivateCaptureBatch("Gameplay session_ changed during the capture batch.");
            return;
        }
        if (state_->privateCaptureBatch_.Phase == CaptureBatchPhase::PendingResidencyAdmission)
        {
            SubmitPrivateCaptureResidency();
            return;
        }
        if (!state_->privateStreaming_)
        {
            FailPrivateCaptureBatch("Private streaming ownership ended before the capture batch completed.");
            return;
        }
        if (state_->privateCaptureBatch_.Phase == CaptureBatchPhase::AwaitingResidency)
        {
            AdvanceCaptureBatchResidency();
            return;
        }
        if (state_->privateCaptureBatch_.Phase == CaptureBatchPhase::Capturing)
        {
            AdvanceCaptureBatchImage();
            return;
        }
        if (state_->privateCaptureBatch_.Phase == CaptureBatchPhase::Processing)
        {
            AdvanceCaptureBatchImage();
            return;
        }
        if (state_->privateCaptureBatch_.Phase == CaptureBatchPhase::AwaitingCaptureRetirement &&
            state_->privateStreaming_->IsCaptureRetired())
        {
            ContinuePrivateCaptureBatch();
        }
    }

    /** Starts only after the retained session_ publishes positive Ready residency. */
    void TerrainService::AdvanceCaptureBatchResidency()
    {
        const auto status = state_->privateStreaming_->GetStatus();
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
        const auto status = state_->privateStreaming_->GetCaptureResultStatus();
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
        const auto& batch = state_->privateCaptureBatch_;
        if (batch.Status != CaptureBatchStatus::Running ||
            batch.NextMissingIndex >= batch.MissingDefinitionIndices.size())
            return nullptr;
        return &batch.Definitions[batch.MissingDefinitionIndices[batch.NextMissingIndex]];
    }

    /** Submits one missing definition only after the preceding native capture has retired. */
    bool TerrainService::SubmitNextPrivateCapture()
    {
        if (state_->imageProcessing_ && state_->imageProcessing_->IsBusy())
            return true;
        const auto* page = GetCurrentBatchPage();
        if (!page)
        {
            state_->privateCaptureBatch_.Status = CaptureBatchStatus::Completed;
            state_->privateCaptureBatch_.Phase = CaptureBatchPhase::Idle;
            RetirePrivateStreaming();
            return true;
        }
        auto definition = *page;
        definition.AdditionalPasses.clear();
        if (state_->privateCaptureBatch_.PassIndex != 0)
            ApplyAdditionalPass(definition, page->AdditionalPasses[state_->privateCaptureBatch_.PassIndex - 1u]);
        const auto batchContext = state_->privateCaptureBatch_.Context;
        bool accepted = false;
        bool deferred = false;
        const char* rejectionReason = nullptr;
        try
        {
            state_->advancingCaptureBatch_ = true;
            accepted = SubmitPrivateCapturePass(definition, &rejectionReason, &deferred);
            state_->advancingCaptureBatch_ = false;
        }
        catch (...)
        {
            state_->advancingCaptureBatch_ = false;
            throw;
        }
        if (state_->privateCaptureBatch_.Status != CaptureBatchStatus::Running ||
            !state_->session_ || *state_->session_ != batchContext) return false;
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
        state_->privateCaptureBatch_.Phase = CaptureBatchPhase::Capturing;
        return true;
    }

    /** Preserves a valid image when persistence fails and stops the batch before another capture is submitted. */
    void TerrainService::ConsumePrivateCaptureBatchImage()
    {
        const auto definitionIndex = state_->privateCaptureBatch_.MissingDefinitionIndices[
            state_->privateCaptureBatch_.NextMissingIndex];
        const auto& definition = state_->privateCaptureBatch_.Definitions[definitionIndex];
        std::shared_ptr<const TerrainImage> image;
        try
        {
            state_->advancingCaptureBatch_ = true;
            image = TakePrivateCaptureImage();
            state_->advancingCaptureBatch_ = false;
        }
        catch (...)
        {
            state_->advancingCaptureBatch_ = false;
            throw;
        }
        const auto cache = GetPrivateCaptureCacheResult();
        state_->privateCaptureBatch_.Cache = cache;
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
            FailPrivateCaptureBatch("Completed capture persistence failed; cache status " +
                std::to_string(static_cast<int>(cache.Status)) + ".", cache, image);
            return;
        }
        if (state_->privateCaptureBatch_.PendingBindings.LogDiagnostic)
            LogFormattedDiagnostic(state_->privateCaptureBatch_.PendingBindings,
                Native::DiagnosticSeverity::Info,
                transient
                    ? "MiniMap: private terrain capture image delivered transiently, source = %s, completed = %zu/%zu"
                    : "MiniMap: private terrain capture image persisted source=%s completed=%zu/%zu",
                definition.Source.SourceId.c_str(), state_->privateCaptureBatch_.CompletedImages + 1,
                state_->privateCaptureBatch_.TotalImages);
        if (transient && !RetainTransientCapturePage(definition, image))
        {
            FailPrivateCaptureBatch("Completed transient capture could not enter its bounded delivery set.",
                cache, image);
            return;
        }
        ++state_->privateCaptureBatch_.CompletedImages;
        ++state_->privateCaptureBatch_.NextMissingIndex;
        state_->privateCaptureBatch_.PassIndex = 0;
        DiscardCapturePageWork();
        state_->privateCaptureBatch_.Phase = CaptureBatchPhase::AwaitingCaptureRetirement;
    }

    /** Continues only after the prior capture owner reached its native retirement boundary. */
    void TerrainService::ContinuePrivateCaptureBatch()
    {
        if (state_->privateCaptureBatch_.NextMissingIndex < state_->privateCaptureBatch_.MissingDefinitionIndices.size())
        {
            SubmitNextPrivateCapture();
            return;
        }
        state_->privateCaptureBatch_.Status = CaptureBatchStatus::Completed;
        state_->privateCaptureBatch_.Phase = CaptureBatchPhase::Idle;
        const bool transient = !state_->privateCaptureBatch_.Definitions.empty() &&
            state_->privateCaptureBatch_.Definitions.front().Persistence ==
                ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient;
        if (state_->privateCaptureBatch_.PendingBindings.LogDiagnostic)
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            LogFormattedDiagnostic(state_->privateCaptureBatch_.PendingBindings,
                Native::DiagnosticSeverity::Info,
                transient
                    ? "MiniMap: private terrain capture batch completed, images = %zu, transientGenerated = %zu, totalBatchMs = %.2f"
                    : "MiniMap: private terrain capture batch completed images=%zu cacheMisses=%zu totalBatchMs=%.2f",
                state_->privateCaptureBatch_.CompletedImages, state_->privateCaptureBatch_.MissingCacheImages,
                std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - state_->privateCaptureBatch_.AdmissionStart).count());
#else
            LogFormattedDiagnostic(state_->privateCaptureBatch_.PendingBindings,
                Native::DiagnosticSeverity::Info,
                transient
                    ? "MiniMap: private terrain capture batch completed, images = %zu, transientGenerated = %zu"
                    : "MiniMap: private terrain capture batch completed images=%zu cacheMisses=%zu",
                state_->privateCaptureBatch_.CompletedImages, state_->privateCaptureBatch_.MissingCacheImages);
#endif
        RetirePrivateStreaming();
    }

    /** Records terminal logical failure before requesting existing asynchronous session_ retirement. */
    void TerrainService::FailPrivateCaptureBatch(std::string reason, CacheResult cache,
        std::shared_ptr<const TerrainImage> unpersistedImage)
    {
        if (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Failed)
            return;
        state_->privateCaptureBatch_.Status = CaptureBatchStatus::Failed;
        state_->privateCaptureBatch_.Phase = CaptureBatchPhase::Idle;
        const auto diagnosticBindings = state_->privateCaptureBatch_.PendingBindings;
        state_->privateCaptureBatch_.PendingBindings = {};
        DiscardCapturePageWork();
        state_->privateCaptureBatch_.Error = std::move(reason);
        if (cache.Status != CacheStatus::Unavailable || cache.Error)
            state_->privateCaptureBatch_.Cache = cache;
        state_->privateCaptureBatch_.UnpersistedImage = std::move(unpersistedImage);
        state_->privateCaptureDefinition_.reset();
        if (diagnosticBindings.LogDiagnostic)
            LogFormattedDiagnostic(diagnosticBindings, Native::DiagnosticSeverity::Error,
                "MiniMap: private terrain capture batch failed completed=%zu/%zu reason=%s",
                state_->privateCaptureBatch_.CompletedImages, state_->privateCaptureBatch_.TotalImages,
                state_->privateCaptureBatch_.Error.c_str());
        if (state_->privateCaptureBatch_.OwnsStreamingSession && state_->privateStreaming_)
            state_->privateStreaming_->RequestRetirement();
    }

    /** Withdraws logical batch progression without releasing any native session_ or capture owner. */
    void TerrainService::CancelPrivateCaptureBatch(std::string reason)
    {
        state_->privateCaptureBatch_.Status = CaptureBatchStatus::Cancelled;
        state_->privateCaptureBatch_.Phase = CaptureBatchPhase::Idle;
        const auto diagnosticBindings = state_->privateCaptureBatch_.PendingBindings;
        state_->privateCaptureBatch_.PendingBindings = {};
        DiscardCapturePageWork();
        state_->privateCaptureBatch_.Error = std::move(reason);
        state_->privateCaptureDefinition_.reset();
        if (diagnosticBindings.LogDiagnostic)
            LogFormattedDiagnostic(diagnosticBindings, Native::DiagnosticSeverity::Warning,
                "MiniMap: private terrain capture batch cancelled completed=%zu/%zu reason=%s",
                state_->privateCaptureBatch_.CompletedImages, state_->privateCaptureBatch_.TotalImages,
                state_->privateCaptureBatch_.Error.c_str());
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
        return state_->privateStreaming_
            ? state_->privateStreaming_->GetCaptureResultStatus()
            : Capture::PrivateStreamingSession::CaptureResultStatus::None;
    }

    /** Copies a terminal capture failure explanation without changing capture or session_ ownership. */
    std::string TerrainService::GetPrivateCaptureResultReason() const
    {
        return state_->privateStreaming_ ? state_->privateStreaming_->GetCaptureResultReason() : std::string{};
    }

    /** Remains inert during ordinary terrain use; retirement advances independently of provider/image admission. */
    void TerrainService::AdvancePrivateStreaming()
    {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        MiniMapLib::TerrainProfile::CaptureAdvancement.ObserveServiceCallback();
        MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Scope timing(
            MiniMapLib::TerrainProfile::CaptureAdvancement,
            MiniMapLib::TerrainProfile::CaptureAdvancementDiagnostics::Node::ServiceAdvance,
            state_->privateStreaming_ && !state_->privateStreaming_->GetDiagnosticCaptureLevel().empty()
                ? state_->privateStreaming_->GetDiagnosticCaptureLevel()
                : GetCurrentCaptureDiagnosticLevel(),
            state_->privateStreaming_ ? state_->privateStreaming_->GetDiagnosticPhaseName() : "no_session", "");
#endif
        try
        {
            if (state_->privateStreaming_) state_->privateStreaming_->Advance();
            SubmitPendingImageProcessing();
            AcceptCompletedImageProcessing();
            AdvancePrivateCaptureBatch();
            if (state_->privateStreaming_ && state_->privateCaptureBatch_.Status != CaptureBatchStatus::Running &&
                state_->privateStreaming_->GetStatus() == Capture::PrivateStreamingSession::Status::Retired &&
                state_->privateStreaming_->TryShutdown())
            {
                state_->privateStreaming_.reset();
                state_->privateCaptureBatch_.OwnsStreamingSession = false;
            }
        }
        catch (const std::exception& error)
        {
            if (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Running)
                FailPrivateCaptureBatch(error.what());
            throw;
        }
        catch (...)
        {
            if (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Running)
                FailPrivateCaptureBatch("Private capture batch advancement threw an unknown exception.");
            throw;
        }
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Copies only the next requested page label; the diagnostics owner stores it in fixed memory. */
    std::string_view TerrainService::GetCurrentCaptureDiagnosticLevel() const noexcept
    {
        if (state_->privateCaptureBatch_.Status != CaptureBatchStatus::Running)
            return {};
        if (state_->privateCaptureBatch_.NextMissingIndex >= state_->privateCaptureBatch_.MissingDefinitionIndices.size())
            return {};
        const auto definitionIndex = state_->privateCaptureBatch_.MissingDefinitionIndices[
            state_->privateCaptureBatch_.NextMissingIndex];
        if (definitionIndex >= state_->privateCaptureBatch_.Definitions.size())
            return {};
        return state_->privateCaptureBatch_.Definitions[definitionIndex].Page.CollectionKey;
    }
#endif

    /** Logical cancellation never destroys the native session_ or its callback owners. */
    void TerrainService::RetirePrivateStreaming()
    {
        if (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Running)
            CancelPrivateCaptureBatch("Private capture batch was cancelled by streaming retirement.");
        if (state_->privateStreaming_)
            state_->privateStreaming_->RequestRetirement();
    }

    /** Retires only the matching private session_ and releases it after terminal native acknowledgement. */
    bool TerrainService::BeforeGameplayWorldEnd(Native::WorldHandle world)
    {
        if (!state_->privateStreaming_ || !state_->privateStreaming_->IsForGameplayWorld(world))
            return true;
        if (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Running &&
            state_->privateCaptureBatch_.GameplayWorld == world)
            CancelPrivateCaptureBatch("Gameplay world ended before the capture batch completed.");
        if (!state_->privateStreaming_->BeforeGameplayWorldEnd(world))
            return false;
        const auto status = state_->privateStreaming_->GetStatus();
        if (status != Capture::PrivateStreamingSession::Status::Inactive &&
            status != Capture::PrivateStreamingSession::Status::Retired)
            return false;
        state_->privateStreaming_.reset();
        state_->privateCaptureBatch_.OwnsStreamingSession = false;
        return true;
    }

    /** Keeps event advancement, hook ownership and NativeApi alive when any native acknowledgement is still missing. */
    bool TerrainService::ShutdownPrivateStreaming()
    {
        if (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Running)
            CancelPrivateCaptureBatch("Private capture batch was cancelled for shutdown.");
        if (state_->privateStreaming_ && !state_->privateStreaming_->TryShutdown())
            return false;
        if (state_->privateStreaming_)
        {
            state_->privateStreaming_.reset();
            state_->privateCaptureBatch_.OwnsStreamingSession = false;
        }
        if (state_->imageProcessing_)
            state_->imageProcessing_->Stop();
        state_->activeProcessingRequestId_ = 0;
        state_->privateCaptureDefinition_.reset();
        return true;
    }

    /** Moves completed native readback pixels into the sole CPU job after existing retirement. */
    void TerrainService::SubmitPendingImageProcessing()
    {
        if (!state_->privateStreaming_ || !state_->imageProcessing_ || state_->activeProcessingRequestId_ ||
            state_->privateStreaming_->GetCaptureResultStatus() !=
                Capture::PrivateStreamingSession::CaptureResultStatus::Processing)
            return;
        std::size_t pixelCount = 0;
        auto pixels = state_->privateStreaming_->TakeProcessingPixels(pixelCount);
        if (!pixels || pixelCount == 0 || !state_->session_ || !state_->privateCaptureDefinition_ ||
            state_->nextProcessingRequestId_ == (std::numeric_limits<std::uint64_t>::max)())
        {
            state_->privateStreaming_->CompleteImageProcessing(nullptr, "Terrain CPU work could not be admitted.");
            return;
        }
        std::size_t sceneDepthPixelCount = 0;
        std::unique_ptr<float[]> sceneDepthPixels;
        if (state_->privateCaptureDefinition_->IsolateFloorBySceneDepth)
        {
            sceneDepthPixels = state_->privateStreaming_->TakeProcessingDepthPixels(sceneDepthPixelCount);
            if (!sceneDepthPixels || sceneDepthPixelCount == 0)
            {
                state_->privateStreaming_->CompleteImageProcessing(nullptr,
                    "Required terrain scene-depth readback was unavailable.");
                return;
            }
        }
        if (!TrySubmitImageProcessing(std::move(pixels), pixelCount,
            std::move(sceneDepthPixels), sceneDepthPixelCount))
            state_->privateStreaming_->CompleteImageProcessing(nullptr,
                "Terrain CPU processing job could not be created or admitted.");
    }

    /** Creates one permit for the logical page and shares it with its worker jobs. */
    std::shared_ptr<std::atomic_bool> TerrainService::GetPageStoreAdmission()
    {
        const auto* page = GetCurrentBatchPage();
        if (page && page->Persistence == ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient)
            return {};
        if (!state_->privateCaptureBatch_.StoreAdmission)
            state_->privateCaptureBatch_.StoreAdmission = std::make_shared<std::atomic_bool>(true);
        return state_->privateCaptureBatch_.StoreAdmission;
    }

    /** Retains at most one accepted lattice's worth of transient page payloads, evicting oldest results first. */
    bool TerrainService::RetainTransientCapturePage(
        const ITerrainDataProvider::CaptureDefinition& definition, std::shared_ptr<const TerrainImage> image)
    {
        Cache::TerrainCacheIdentity identity;
        if (!image || !CreateCaptureCacheIdentity(definition, identity) || !identity.MatchesImage(*image))
            return false;
        for (auto& page : state_->privateCaptureBatch_.TransientPages)
        {
            if (HasSameCaptureCacheIdentity(page.Identity, identity))
            {
                page.Image = std::move(image);
                return true;
            }
        }
        if (state_->privateCaptureBatch_.TransientPages.size() ==
            CaptureBatchState::MaximumRetainedTransientPages)
            state_->privateCaptureBatch_.TransientPages.erase(
                state_->privateCaptureBatch_.TransientPages.begin());
        state_->privateCaptureBatch_.TransientPages.push_back({std::move(identity), std::move(image)});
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
        if (state_->privateCaptureBatch_.StoreAdmission)
            state_->privateCaptureBatch_.StoreAdmission->store(false);
        state_->privateCaptureBatch_.StoreAdmission.reset();
        state_->privateCaptureBatch_.Composition.reset();
    }

    bool TerrainService::HandleIntermediatePass(std::size_t resultPass, bool succeeded,
        const Cache::TerrainCacheIdentity& identity,
        std::unique_ptr<Processing::TerrainCaptureComposition>& composition, std::string& error)
    {
        const auto* page = GetCurrentBatchPage();
        const auto passIndex = page ? state_->privateCaptureBatch_.PassIndex : 0u;
        if (resultPass != passIndex)
        {
            error = "Terrain worker returned an unexpected pass.";
            state_->privateStreaming_->CompleteImageProcessing(nullptr, error);
            return true;
        }
        if (!page || passIndex == page->AdditionalPasses.size())
            return false;
        if (!succeeded || !composition || !MatchesCaptureCacheIdentity(identity, *page) ||
            !state_->privateStreaming_->CompleteIntermediatePass())
        {
            if (error.empty())
                error = "Terrain worker result did not complete the admitted intermediate pass.";
            state_->privateStreaming_->CompleteImageProcessing(nullptr, error);
            return true;
        }
        state_->privateCaptureBatch_.Composition = std::move(composition);
        ++state_->privateCaptureBatch_.PassIndex;
        state_->privateCaptureBatch_.Phase = CaptureBatchPhase::AwaitingCaptureRetirement;
        state_->privateCaptureDefinition_.reset();
        return true;
    }

    /** Copies stable request/cache/export values and admits one moved-pixel worker job. */
    bool TerrainService::TrySubmitImageProcessing(
        std::unique_ptr<std::uint16_t[]>&& pixels, std::size_t pixelCount,
        std::unique_ptr<float[]>&& sceneDepthPixels, std::size_t sceneDepthPixelCount)
    {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto dispatchStart = std::chrono::steady_clock::now();
#endif
        try
        {
            Processing::TerrainImageProcessing::Job job;
            job.RequestId = ++state_->nextProcessingRequestId_;
            job.WorldId = state_->session_->WorldId;
            job.Generation = state_->session_->Generation;
            job.Definition = *state_->privateCaptureDefinition_;
            const auto* page = GetCurrentBatchPage();
            job.PassIndex = page ? state_->privateCaptureBatch_.PassIndex : 0u;
            job.PassCount = page ? page->AdditionalPasses.size() + 1u : 1u;
            job.StoreAdmission = GetPageStoreAdmission();
            CreateCaptureCacheIdentity(job.Definition, job.CacheIdentity);
            job.CapturePixels = std::move(pixels);
            job.CapturePixelCount = pixelCount;
            job.SceneDepthPixels = std::move(sceneDepthPixels);
            job.SceneDepthPixelCount = sceneDepthPixelCount;
            job.FileCache = state_->fileCache_.get();
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            job.CaptureAdmissionAt = state_->privateCaptureStart_;
            job.ExportDiagnostics = state_->exportCaptureDiagnostics_;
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
            job.Composition = std::move(state_->privateCaptureBatch_.Composition);
            if (!state_->imageProcessing_->TrySubmit(std::move(job)))
                return false;
            state_->activeProcessingRequestId_ = requestId;
            if (state_->privateCaptureBatch_.Status == CaptureBatchStatus::Running)
                state_->privateCaptureBatch_.Phase = CaptureBatchPhase::Processing;
            return true;
        }
        catch (...)
        {
            return false;
        }
    }

    /** Polls the completion slot and publishes only the admitted image for the current generation. */
    void TerrainService::AcceptCompletedImageProcessing()
    {
        if (!state_->imageProcessing_) return;
        Processing::TerrainImageProcessing::Result result;
        if (!state_->imageProcessing_->TryTakeResult(result)) return;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto acceptanceStart = std::chrono::steady_clock::now();
#endif
        if (!AcceptProcessingRequest(result.RequestId)) return;
        if (!IsCurrentImageProcessing(result.WorldId, result.Generation)) return;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto sourceId = state_->privateCaptureDefinition_->Source.SourceId;
        const auto* page = GetCurrentBatchPage();
        const auto passCount = page ? page->AdditionalPasses.size() + 1u : 1u;
#endif
        bool imageMatches = false;
        if (!HandleIntermediatePass(result.PassIndex, !result.ProcessingFailed && !result.Image,
            result.CacheIdentity, result.Composition, result.ProcessingError))
        {
            const auto& definition = *state_->privateCaptureDefinition_;
            imageMatches = result.Image && MatchesCaptureDefinition(*result.Image, definition);
            const bool cacheIdentityMatches = MatchesCaptureCacheIdentity(result.CacheIdentity, definition);
            if (!cacheIdentityMatches || (result.Image && !imageMatches))
            {
                result.Cache = {CacheStatus::InvalidInput};
                result.ProcessingError = "Terrain worker result did not match its admitted capture identity.";
            }
            state_->privateCaptureCacheResult_ = result.Cache;
            const bool failed = result.ProcessingFailed || !imageMatches || !cacheIdentityMatches;
            if (failed && result.ProcessingError.empty())
                result.ProcessingError = "Terrain CPU image processing failed validation or conversion.";
            state_->privateStreaming_->CompleteImageProcessing(failed ? nullptr : result.Image,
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
        if (requestId == std::exchange(state_->activeProcessingRequestId_, 0)) return true;
        if (state_->privateStreaming_ && state_->privateStreaming_->GetCaptureResultStatus() ==
            Capture::PrivateStreamingSession::CaptureResultStatus::Processing)
            state_->privateStreaming_->CompleteImageProcessing(nullptr,
                "Terrain CPU processing returned an unexpected request identity.");
        return false;
    }

    /** Rejects obsolete or already-retired session_ work before examining its image/cache payload. */
    bool TerrainService::IsCurrentImageProcessing(const std::string& worldId,
        std::uint64_t generation) const noexcept
    {
        return state_->session_ && state_->session_->WorldId == worldId && state_->session_->Generation == generation &&
            state_->privateStreaming_ && state_->privateCaptureDefinition_ &&
            state_->privateStreaming_->GetCaptureResultStatus() ==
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
        const auto& bindings = state_->privateCaptureBatch_.PendingBindings;
        if (bindings.LogDiagnostic)
        {
            const auto logicalChunks = image ? image->GetChunkCount() : 0u;
            const auto occupiedChunks = image ? TerrainImage::CountOccupied(image->GetOccupancy(), logicalChunks) : 0u;
            const auto payloadBytes = image ? image->GetOccupiedBytes().size() : 0u;
            const auto candidateChunks = image ? candidateChunkCount : 0u;
            LogFormattedDiagnostic(bindings, Native::DiagnosticSeverity::Info,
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
                LogFormattedDiagnostic(bindings, Native::DiagnosticSeverity::Error,
                    "MiniMap: terrain CPU processing failed source=%s pass=%zu/%zu reason=%s",
                    sourceId.c_str(), pass, passCount, processingError.c_str());
            for (const auto& error : diagnosticErrors)
                LogFormattedDiagnostic(bindings, Native::DiagnosticSeverity::Warning,
                    "MiniMap: terrain diagnostic failed source=%s pass=%zu/%zu reason=%s",
                    sourceId.c_str(), pass, passCount, error.c_str());
        }
    }
#endif

    /** Reads state without submitting work or consulting native objects. */
    Capture::PrivateStreamingSession::Status TerrainService::GetPrivateStreamingStatus() const noexcept
    {
        return state_->privateStreaming_ ? state_->privateStreaming_->GetStatus() : Capture::PrivateStreamingSession::Status::Inactive;
    }

    /** Returns copied failure evidence without changing native ownership. */
    std::string TerrainService::GetPrivateStreamingReason() const
    {
        return state_->privateStreaming_ ? state_->privateStreaming_->GetReason() : std::string{};
    }

    /** Shares only CPU availability/image ownership; this call never progresses acquisition. */
    TerrainImageDelivery TerrainService::ImageRequest::GetDelivery() const
    {
        return state_ ? state_->GetDelivery() : TerrainImageDelivery{};
    }

    /** Queues an exact selection-stamped demand without calling the provider or touching files. */
    TerrainService::ImageRequest TerrainService::RequestImage(ImageRequestParameters parameters)
    {
        auto state = std::make_shared<Acquisition::TerrainImageAcquisition>(std::move(parameters),
            GetProvider(state_->selectedProvider_), state_->physicalPosition_.value_or(ITerrainDataProvider::Position{}));
        const auto& context = state->parameters_.Context;
        if (!IsRequestCurrent(*state) || !state->parameters_.SamplePosition.IsFinite() ||
            !context.RequestGeneration || !TerrainImage::IsValidSourceDimensions(
                state->parameters_.WidthPixels, state->parameters_.HeightPixels) ||
            state->parameters_.PixelX % 4u || state->parameters_.PixelY % 4u ||
            (state_->lastRequestStamp_ && context.RequestGeneration <= state_->lastRequestStamp_->RequestGeneration))
        {
            state->Fail("Invalid, stale or reused terrain request identity or rectangle.");
            return ImageRequest(std::move(state));
        }
        auto admittedStamp = context;
        state_->imageRequests_.push_back(state);
        try
        {
            state_->pendingImageRequests_.push_back(state);
        }
        catch (...)
        {
            state_->imageRequests_.pop_back();
            throw;
        }
        state_->lastRequestStamp_ = std::move(admittedStamp);
        return ImageRequest(std::move(state));
    }

    /** Preserves old demand unless its replacement has been successfully admitted by this service. */
    TerrainService::ImageRequest TerrainService::ReplaceImageRequest(
        const ImageRequest& previous, ImageRequestParameters parameters)
    {
        if (!previous.state_ || std::find(state_->imageRequests_.begin(), state_->imageRequests_.end(), previous.state_) ==
            state_->imageRequests_.end())
        {
            auto rejected = std::make_shared<Acquisition::TerrainImageAcquisition>(std::move(parameters),
                nullptr, ITerrainDataProvider::Position{});
            rejected->Fail("Cannot replace a foreign or withdrawn terrain request.");
            return ImageRequest(std::move(rejected));
        }
        auto replacement = RequestImage(std::move(parameters));
        if (replacement.state_->IsPending())
        {
            WithdrawImageRequest(previous);
            previous.state_->delivery_.Error = "Terrain request superseded.";
        }
        return replacement;
    }

    /** Withdrawal retains the exact original stamp/region on all copies of the observation handle. */
    TerrainImageDelivery TerrainService::WithdrawImageRequest(const ImageRequest& request)
    {
        const auto found = std::find(state_->imageRequests_.begin(), state_->imageRequests_.end(), request.state_);
        if (found == state_->imageRequests_.end()) return request.GetDelivery();
        request.state_->Withdraw();
        state_->imageRequests_.erase(found);
        std::erase(state_->pendingImageRequests_, request.state_);
        request.state_->delivery_.Error = "Terrain request withdrawn.";
        return request.GetDelivery();
    }

    /** Completes available work for one queued request, without a phase cap or timing allowance. */
    void TerrainService::AdvanceImageRequests()
    {
        if (state_->advancingImages_ || state_->pendingImageRequests_.empty()) return;
        auto request = state_->pendingImageRequests_.front();
        state_->pendingImageRequests_.pop_front();
        if (!IsRequestCurrent(*request)) return;
        state_->advancingImages_ = true;
        try
        {
            request->Advance(*this);
            if (request->IsPending() && IsRequestCurrent(*request)) state_->pendingImageRequests_.push_back(request);
            state_->advancingImages_ = false;
        }
        catch (const std::exception& error)
        {
            state_->advancingImages_ = false;
            if (IsRequestCurrent(*request)) request->Fail(error.what());
            throw;
        }
        catch (...)
        {
            state_->advancingImages_ = false;
            if (IsRequestCurrent(*request)) request->Fail("Terrain acquisition threw an unknown exception.");
            throw;
        }
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Borrows one observer through the unchanged advancement, restoring it on every exception path. */
    void TerrainService::AdvanceImageRequests(const ImageRequestTrace& trace)
    {
        if (state_->advancingImages_) return;
        state_->imageRequestTrace_ = &trace;
        try
        {
            AdvanceImageRequests();
        }
        catch (...)
        {
            state_->imageRequestTrace_ = nullptr;
            throw;
        }
        state_->imageRequestTrace_ = nullptr;
    }
#endif

    /** Uses existing selection and delivery identity; no second native-world or generation registry exists. */
    bool TerrainService::IsRequestCurrent(const Acquisition::TerrainImageAcquisition& request) const noexcept
    {
        const auto& parameters = request.parameters_;
        return request.IsPending() && state_->session_ && state_->physicalPosition_ &&
            parameters.Context.WorldId == state_->session_->WorldId &&
            parameters.Context.SessionGeneration == state_->session_->Generation &&
            parameters.Context.SelectionRevision == state_->selectionRevision_ &&
            parameters.Provider == state_->selectedProvider_ && state_->selectedProvider_.IsRegistered() &&
            parameters.RegionId == state_->selectedRegionId_;
    }

    /** Invalidates even externally retained completed handles; no source operation or filesystem work occurs. */
    void TerrainService::InvalidateImageRequests() noexcept
    {
        for (const auto& request : state_->imageRequests_) request->Withdraw();
        state_->imageRequests_.clear();
        state_->pendingImageRequests_.clear();
        state_->retainedSource_ = {};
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
        if (state_->fileCache_)
        {
            if (!state_->fileCache_->HasConfiguration(configuration) ||
                (state_->imageProcessing_ && state_->imageProcessing_->IsBusy())) return false;
            state_->fileCache_->Close();
        }
        else
        {
            if (configuration.Root.empty() || !configuration.Root.is_absolute()) return false;
            state_->fileCache_ = std::make_unique<Cache::TerrainFileCache>(configuration);
        }
        if (!state_->imageProcessing_)
            state_->imageProcessing_ = std::make_unique<Processing::TerrainImageProcessing>();
        if (!state_->imageProcessing_->Start())
            return false;
        return true;
    }

    /** Reports the configured subtree without creating it. */
    bool TerrainService::GetTerrainCacheRoot(std::filesystem::path& root) const
    {
        if (!state_->fileCache_) return false;
        root = state_->fileCache_->GetRoot();
        return true;
    }

    /** Opens only after root invalidation, without changing cache identity or configuration. */
    void TerrainService::OpenTerrainCache()
    {
        if (state_->fileCache_) state_->fileCache_->Open();
    }

    /** Drains and closes the service-owned cache without taking shared CacheRoot locks. */
    void TerrainService::CloseTerrainCache()
    {
        if (state_->imageProcessing_)
            state_->imageProcessing_->Stop();
        if (state_->fileCache_) state_->fileCache_->Close();
    }

    /** Delegates subtree clearing and concurrent IO exclusion to the cache owner. */
    bool TerrainService::ClearTerrainCache()
    {
        return state_->fileCache_ && state_->fileCache_->Clear();
    }

    /** Forwards complete generic page evidence to the sole file IO owner without source access. */
    TerrainService::CacheResult TerrainService::TryLoadCacheTile(const Cache::TerrainCacheIdentity& key,
        int chunkX, int chunkY, std::vector<std::uint8_t>& compressedChunk, const CacheTrace* trace) const
    {
        if (!state_->fileCache_) return {};
        return state_->fileCache_->TryLoadChunk(key, chunkX, chunkY, compressedChunk, trace);
    }

    /** Forwards one packed page read to the cache owner. */
    TerrainService::CacheResult TerrainService::TryLoadCachePage(const Cache::TerrainCacheIdentity& key,
        std::vector<std::uint8_t>& occupancy, std::vector<std::uint8_t>& payload, const CacheTrace* trace) const
    {
        if (!state_->fileCache_) return {};
        return state_->fileCache_->TryLoadPage(key, occupancy, payload, trace);
    }

    /** Passes immutable image occupancy and payload to the cache owner. */
    TerrainService::CacheResult TerrainService::StoreCachePage(const Cache::TerrainCacheIdentity& key,
        const TerrainImage& image, const CacheTrace* trace) const
    {
        if (!state_->fileCache_) return {};
        return state_->fileCache_->StorePage(key, image, trace);
    }

    /** Replaces prior session_ ownership only after copying/validating the next identity. */
    bool TerrainService::BeginSession(const Session& session_)
    {
        if (!session_.IsValid()) return false;
        if (state_->session_ && *state_->session_ == session_) return true;
        Session nextSession = session_;
        RetirePrivateStreaming();
        AdvanceSelectionRevision();
        ClearSession();
        state_->session_ = std::move(nextSession);
        return true;
    }

    /** Clears only the expected active session_, ignoring obsolete world-end notifications. */
    bool TerrainService::StopSession(const Session& session_)
    {
        if (!state_->session_ || *state_->session_ != session_) return false;
        RetirePrivateStreaming();
        AdvanceSelectionRevision();
        ClearSession();
        return true;
    }

    /** Validates/copies coverage before admitting externally constructed shared provider ownership. */
    TerrainService::Registration TerrainService::RegisterProvider(
        std::shared_ptr<ITerrainDataProvider> provider)
    {
        if (!state_->session_ || !provider) return {};
        auto coverage = provider->DescribeCoverage();
        if (!coverage.IsValid() || coverage.WorldId != state_->session_->WorldId ||
            !CanRegister(provider.get(), coverage)) return {};
        Entry entry{std::move(provider), std::move(coverage),
            std::make_shared<const RegistrationIdentity>()};
        Registration registration(entry.Identity);
        state_->entries_.push_back(std::move(entry));
        try
        {
            RefreshSelection();
        }
        catch (...)
        {
            state_->entries_.pop_back();
            throw;
        }
        return registration;
    }

    /** Withdraws a local registration immediately and selects any remaining applicable source. */
    bool TerrainService::UnregisterProvider(const Registration& registration)
    {
        for (auto entry = state_->entries_.begin(); entry != state_->entries_.end(); ++entry)
        {
            if (Registration(entry->Identity) != registration) continue;
            state_->entries_.erase(entry);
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
        if (!state_->session_ || *state_->session_ != sample.Context) return false;
        if (!sample.WorldPosition.IsFinite())
        {
            state_->physicalPosition_.reset();
            RefreshSelection();
            return false;
        }
        state_->physicalPosition_ = sample.WorldPosition;
        RefreshSelection();
        return true;
    }

    /** Returns copied observation identity without transferring service registration ownership. */
    std::optional<TerrainService::Selection> TerrainService::GetSelection() const
    {
        if (!state_->session_ || !state_->selectedProvider_.IsRegistered()) return std::nullopt;
        return Selection{*state_->session_, state_->selectedProvider_, state_->selectedRegionId_, state_->selectionRevision_};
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
        for (const auto& entry : state_->entries_)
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
        for (const auto& entry : state_->entries_)
        {
            if (Registration(entry.Identity) == registration) return &entry;
        }
        return nullptr;
    }

    /** Rejects duplicate objects/identifiers/defaults and ambiguous alternate-region coverage. */
    bool TerrainService::CanRegister(const ITerrainDataProvider* provider,
        const ITerrainDataProvider::Coverage& coverage) const noexcept
    {
        for (const auto& entry : state_->entries_)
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
        if (!state_->session_ || !state_->physicalPosition_)
        {
            SetSelection({}, {});
            return;
        }
        const Entry* defaultEntry = nullptr;
        for (const auto& entry : state_->entries_)
        {
            if (entry.Coverage.Role == ITerrainDataProvider::CoverageRole::Default)
                defaultEntry = &entry;
            for (const auto& region : entry.Coverage.Regions)
            {
                if (!region.SelectionEnabled)
                    continue;
                if (!region.Contains(*state_->physicalPosition_)) continue;
                SetSelection(Registration(entry.Identity), region.Id);
                return;
            }
        }
        SetSelection(defaultEntry ? Registration(defaultEntry->Identity) : Registration{}, {});
    }

    /** Preserves revision on same-region motion; changes carry a newly issued observation revision. */
    void TerrainService::SetSelection(Registration registration, const std::string& regionId)
    {
        if (state_->selectedProvider_ == registration && state_->selectedRegionId_ == regionId) return;
        std::string nextRegionId = regionId;
        AdvanceSelectionRevision();
        InvalidateImageRequests();
        state_->selectedProvider_ = std::move(registration);
        state_->selectedRegionId_.swap(nextRegionId);
    }

    /** Fails explicitly before observation identity could wrap and alias an older selection. */
    void TerrainService::AdvanceSelectionRevision()
    {
        if (state_->selectionRevision_ == (std::numeric_limits<std::uint64_t>::max)())
            throw std::overflow_error("Terrain selection revision exhausted.");
        ++state_->selectionRevision_;
    }

    /** Invalidates all handles before releasing providers; retains no synthetic async retirement state. */
    void TerrainService::ClearSession() noexcept
    {
        InvalidateImageRequests();
        state_->lastRequestStamp_.reset();
        state_->selectedProvider_ = {};
        state_->selectedRegionId_.clear();
        state_->physicalPosition_.reset();
        state_->entries_.clear();
        state_->privateCaptureBatch_.TransientPages.clear();
        state_->session_.reset();
    }
}
