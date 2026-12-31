// Owns terrain registrations, physical selection, explicitly advanced acquisition and encoded CPU image delivery.
// Client builds also route opaque capture requests through the retained private streaming session.
#pragma once
#include <atomic>

#include <MiniMapLib/Services/Map/Terrain/ITerrainDataProvider.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainImageDelivery.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainCacheTypes.h>
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h>
#include <MiniMapLib/Services/Log.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <filesystem>
#include <utility>
#include <map>
#include <mutex>

namespace MiniMapLib::Services::Map::Terrain
{
    namespace Cache { class TerrainFileCache; struct TerrainCacheIdentity; }
    namespace Acquisition { class TerrainImageAcquisition; }
    namespace Processing { class TerrainImageProcessing; struct TerrainCaptureComposition; }
    namespace Capture { class PrivateStreamingSession; struct PrivateStreamingDefinition; }
    /** Coordinates registrations and acquisition on one serialized calling thread, with application-scoped cache configuration.
     * Cache IO, clearing and close/drain use independent per-cache exclusion; configuration requires quiescent startup.
     * External provider calls may reenter session/selection/request invalidation. Destruction requires
     * quiescent acquisition and file operations; application supplies gameplay admission before advancement.
     */
    class TerrainService final
    {
    private:
        /** Gives one registration unique ownership identity without a global registry or native pointer. */
        struct RegistrationIdentity final {};

    public:
        /** Non-owning registration handle; expires immediately on unregister/session replacement/service destruction. */
        class Registration final
        {
        public:
            /** Creates an invalid handle, also returned when registration is rejected. */
            Registration() noexcept = default;

            /** Reports whether the issuing service still owns this registration's identity. */
            bool IsRegistered() const noexcept { return !_identity.expired(); }

            /** Compares issuing-registration identities, including expired handles, without dereferencing owners. */
            bool operator==(const Registration& other) const noexcept
            {
                return !_identity.owner_before(other._identity) && !other._identity.owner_before(_identity);
            }

        private:
            friend class TerrainService;

            /** Borrows the identity held by the issuing service; does not retain a provider. */
            explicit Registration(const std::shared_ptr<const RegistrationIdentity>& identity)
                : _identity(identity)
            {
            }

            std::weak_ptr<const RegistrationIdentity> _identity;
        };

        /** Identifies an application gameplay world incarnation, not source content or a native UWorld. */
        struct Session
        {
            std::string WorldId;
            std::uint64_t Generation = 0;

            /** Requires an explicit world identity and nonzero application generation. */
            bool IsValid() const noexcept { return !WorldId.empty() && Generation != 0; }
            /** Compares complete application world/session identity. */
            bool operator==(const Session&) const = default;
        };

        /** Supplies current physical character coordinates independently of tracking/view demand. */
        struct PhysicalPlayerSample
        {
            Session Context;
            ITerrainDataProvider::Position WorldPosition;
        };

        /** Copies selection evidence; a snapshot is not continued authorization after its handle expires. */
        struct Selection
        {
            Session Context;
            Registration Provider;
            std::string RegionId;
            std::uint64_t Revision = 0;
        };

        /** Passive, call-scoped observation of the service's frozen registered coverage.
         * Callers serialize capture/consumption against selection mutation and reject stale Context.
         * SelectedRegion preserves either geometry; legacy bounds fields expose XYZ regions only.
         * No image readiness is implied.
         */
        struct SelectionCoverage
        {
            Selection Current;
            /** Preserves the legacy selected XYZ bounds field when one is selected. */
            std::optional<ITerrainDataProvider::Bounds> SelectedBounds;
            /** Preserves the legacy list of selection-enabled XYZ alternate regions. */
            std::vector<ITerrainDataProvider::Bounds> AlternateBounds;
            /** Copies the selected region with its complete XYZ or horizontal geometry. */
            std::optional<ITerrainDataProvider::Region> SelectedRegion;
            /** Copies all selection-enabled alternate geometries for marker filtering. */
            std::vector<ITerrainDataProvider::Region> AlternateRegions;

            /** Tests retained finite XYZ against the selected Alternate, or excludes all Alternates
             * for Default. Uses only copied coverage, without querying/reselecting a provider.
             */
            bool ContainsMarker(ITerrainDataProvider::Position position) const noexcept;
        };

        /** Creates an inert service; constructs no provider and registers no runtime callbacks. */
        TerrainService();
        /** Records that this service's logger-dependent initialization is complete. */
        bool SetLogger() noexcept;
        /** Reports one actionable operational failure with stable bounded suppression. */
        void ReportOperationalFailure(std::string_view operation, std::string_view identity,
            std::string_view reason) const noexcept;
        /** Clears one failure identity after its operation succeeds. */
        void ReportOperationalRecovery(std::string_view operation, std::string_view identity) const noexcept;
        /** Prevents duplicating registration identity/session ownership. */
        TerrainService(const TerrainService&) = delete;
        /** Prevents replacing a service's registrations through assignment. */
        TerrainService& operator=(const TerrainService&) = delete;
        /** Keeps the issuing service and its single-threaded associations stationary. */
        TerrainService(TerrainService&&) = delete;
        /** Prevents transferring registrations into another service's storage. */
        TerrainService& operator=(TerrainService&&) = delete;
        /** Requires private native shutdown, then withdraws CPU requests and releases registrations/cache configuration. */
        ~TerrainService();

        /** Admits exact packed BC1 without conversion; moves owned bytes only after metadata validation.
         * Invalid metadata/layout returns no image. Successful admission preserves every compressed byte.
         * Caller relinquishes mutable aliases as required by TerrainImage; allocation exceptions propagate.
         */
        static std::optional<TerrainImage> IngestBc1(TerrainImage::Identity identity,
            std::uint32_t width, std::uint32_t height, TerrainImage::Registration registration,
            bool sRgb, std::vector<std::uint8_t>&& blocks);
        /** Admits exact row-major RGBA8 without conversion; moves opaque pixel bytes into immutable storage. */
        static std::optional<TerrainImage> IngestRgba8(TerrainImage::Identity identity,
            std::uint32_t width, std::uint32_t height, TerrainImage::Registration registration,
            bool sRgb, std::vector<std::uint8_t>&& pixels);
        /** Consumes borrowed RGB8 rows synchronously, encoding opaque BC1 before constructing an image.
         * Explicit byte stride includes row padding; final row needs only its logical RGB bytes.
         * Returns no image on invalid metadata/layout; retains no raw pixels or borrowed references.
         */
        static std::optional<TerrainImage> IngestRgb(TerrainImage::Identity identity,
            std::uint32_t width, std::uint32_t height, TerrainImage::Registration registration,
            bool sRgb, std::span<const std::uint8_t> pixels, std::size_t rowStride);
        /** Extracts an in-bounds logical rectangle with a 4-pixel-aligned origin, preserving registration.
         * Width/height must be positive multiples of 256; output covers exactly that canonical extent.
         * Whole-image requests share immutable storage. Other requests copy blocks without recompression.
         * Unaligned/out-of-bounds/empty requests return no image; allocation exceptions propagate.
         */
        static std::optional<TerrainImage> ExtractImage(const TerrainImage& image,
            std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height);

        /** Submits one internal region for the current gameplay generation through an admitted batch.
         * Stable capture residency inputs are converted privately; no capture/image request is submitted.
         * This service retains the native session independently of image requests.
         * A rejected native submission can still require AdvancePrivateStreaming/ShutdownPrivateStreaming.
         * The optional output receives a condition code for pre-root admission rejection.
         */
        bool RequestPrivateStreaming(const ITerrainDataProvider::CaptureDefinition& definition, Native::WorldHandle gameplayWorld,
            Native::TerrainBindings bindings, std::string* rejectionReason = nullptr);
        /** Transfers completed immutable output after one cache attempt; cache failure does not discard the image. */
        std::shared_ptr<const TerrainImage> TakePrivateCaptureImage();
        /** Returns a bounded same-session transient page matching stable page identity.
         * @param definition The exact transient page requested by an admitted provider.
         * @return Immutable image data when retained for this current session.
         */
        std::shared_ptr<const TerrainImage> GetTransientCaptureImage(
            const ITerrainDataProvider::CaptureDefinition& definition) const noexcept;
        /** Reports the last capture outcome independently of private native retirement progress. */
        Native::CaptureResultStatus GetPrivateCaptureResultStatus() const noexcept;
        /** Returns the retained terminal failure explanation for the last capture operation. */
        std::string GetPrivateCaptureResultReason() const;
        /** Advances existing streaming or capture work on the admitted game thread, without starting new work. */
        void AdvancePrivateStreaming();
        /** Withdraws native demand without discarding asynchronous ownership. */
        void RetirePrivateStreaming();
        /** Synchronously retires the matching private session before gameplay world cleanup. */
        bool BeforeGameplayWorldEnd(Native::WorldHandle world);
        /** Refuses shutdown while native resources, callbacks, fences or admission retirement remain outstanding. */
        bool ShutdownPrivateStreaming();
        /** Exposes positive session state only; Ready does not claim final image/visual readiness. */
        Native::PrivateStreamingStatus GetPrivateStreamingStatus() const noexcept;
        /** Exposes a logical failure/cancellation explanation separately from retirement state. */
        std::string GetPrivateStreamingReason() const;

        using CacheConfiguration = TerrainCacheConfiguration;
        using CacheStatus = TerrainCacheStatus;
        using CacheResult = TerrainCacheResult;

        /** Reports the exact persistence outcome for the most recently consumed private capture image. */
        CacheResult GetPrivateCaptureCacheResult() const noexcept;

        /** Reports logical capture-batch progress separately from private-world retirement status. */
        enum class CaptureBatchStatus { Idle, Running, Completed, Failed, Cancelled };
        /** Describes whether one exact output can be read from persistent cache, transient memory or active batch. */
        enum class CaptureOutputState { AwaitingBatchAdmission, Generating, CacheReady, Unavailable };
        /** Copies batch progress; MissingCacheImages counts persistent misses or transient pages needing capture. */
        struct CaptureBatchDelivery
        {
            CaptureBatchStatus Status = CaptureBatchStatus::Idle;
            std::size_t CompletedImages = 0;
            std::size_t TotalImages = 0;
            std::size_t MissingCacheImages = 0;
            std::size_t InvalidCacheRecords = 0;
            CacheResult Cache;
            std::string Error;
            std::shared_ptr<const TerrainImage> UnpersistedImage;
        };
        /** Admits a finite cache-first collection. Admission bindings must outlive the batch and retirement. */
        bool RequestPrivateCaptureBatch(
            const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions,
            Native::WorldHandle gameplayWorld, Native::TerrainBindings bindings);
        /** Copies batch progress without advancing cache or native work. */
        CaptureBatchDelivery GetPrivateCaptureBatchDelivery() const;
        /** Reports when an exact definition can be read from cache or may still be generated by a sequential batch in this session. */
        CaptureOutputState GetPrivateCaptureOutputState(
            const ITerrainDataProvider::CaptureDefinition& definition) const noexcept;
        /** Resolves pre-admission capture demand when the application cannot submit its one batch attempt. */
        void RejectPrivateCaptureBatchAdmission(
            const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions,
            std::string reason);
        using CacheActivity = TerrainCacheActivity;
        using CacheTrace = TerrainCacheTrace;

        /** Associates one cache at quiescent application startup, before cache callbacks are admitted.
         * CacheRoot validates the shared application identity before the plugin opens this owner.
         * Repeating identical settings closes admission for startup validation; replacing settings is rejected.
         * Session changes do not clear files.
         */
        bool ConfigureTerrainCache(const CacheConfiguration& configuration);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        /** Enables optional export after a validated capture completes; disabled by default. */
        void ConfigureCaptureDiagnosticExport(bool enabled) noexcept;
#endif
        /** Copies configured root without IO; false before configuration. */
        bool GetTerrainCacheRoot(std::filesystem::path& root) const;
        /** Drains active terrain IO and closes read/write admission until explicit post-invalidation opening.
         * Application shutdown calls this before exit clearing; does not inspect root metadata or delete files.
         */
        void CloseTerrainCache();
        /** Opens the configured cache only after CacheRoot compatibility and invalidation succeed. */
        void OpenTerrainCache();
        /** Clears only the configured subtree under service-owned exclusion, waiting for active terrain IO.
         * Does not reopen a closed cache or consult application root-cache management.
         */
        bool ClearTerrainCache();
        /** Reads one canonical tile under subtree exclusion; preserves output if this cache instance is closed. */
        CacheResult TryLoadCacheTile(const Cache::TerrainCacheIdentity& key, int chunkX, int chunkY,
            std::vector<std::uint8_t>& compressedChunk, const CacheTrace* trace = nullptr) const;
        /** Reads the validated occupancy and packed occupied bytes of an entire page. */
        CacheResult TryLoadCachePage(const Cache::TerrainCacheIdentity& key, std::vector<std::uint8_t>& occupancy,
            std::vector<std::uint8_t>& payload, const CacheTrace* trace = nullptr) const;
        /** Stores an immutable image through the existing atomic file owner. */
        CacheResult StoreCachePage(const Cache::TerrainCacheIdentity& key, const TerrainImage& image,
            const CacheTrace* trace = nullptr) const;

        /** Identifies one demanded logical pixel rectangle in the externally selected source.
         * Context must match GetSelection; RequestGeneration is application supplied and strictly
         * increases across submissions in one session. Pixel origins must be BC1-block aligned.
         * SamplePosition resolves a source; it never changes physical provider selection.
         */
        struct ImageRequestParameters
        {
            TerrainImageDelivery::Stamp Context;
            Registration Provider;
            std::string RegionId;
            ITerrainDataProvider::Position SamplePosition;
            std::uint32_t PixelX = 0;
            std::uint32_t PixelY = 0;
            std::uint32_t WidthPixels = 0;
            std::uint32_t HeightPixels = 0;
        };

        /** Shared observation handle for service-owned work, not a provider/native resource handle.
         * A copied handle observes withdrawal immediately; copied delivery snapshots remain passive.
         * Consumers and the service share immutable images. Withdraw handles no longer in demand.
         */
        class ImageRequest final
        {
        public:
            /** Creates an empty handle; observing it returns Unavailable. */
            ImageRequest() noexcept = default;
            /** Copies a passive availability snapshot without advancing native work or cache IO. */
            TerrainImageDelivery GetDelivery() const;
        private:
            friend class TerrainService;
            /** Shares the stable request owner retained by the service until withdrawal/invalidation. */
            explicit ImageRequest(std::shared_ptr<Acquisition::TerrainImageAcquisition> state)
                : _state(std::move(state)) {}
            std::shared_ptr<Acquisition::TerrainImageAcquisition> _state;
        };

        /** Queues provider-defined acquisition without source/IO operations. Invalid input returns a Failed handle.
         * Existing registration and selection identity are mandatory. No providers are constructed.
         */
        ImageRequest RequestImage(ImageRequestParameters parameters);
        /** Admits a new demand before withdrawing this service's old handle. Failed admission preserves old work. */
        ImageRequest ReplaceImageRequest(const ImageRequest& previous, ImageRequestParameters parameters);
        /** Withdraws this service's request and returns its exact Unavailable stamp/region snapshot.
         * Invalid/foreign handles are not modified. No files or GPU resources are removed.
         */
        TerrainImageDelivery WithdrawImageRequest(const ImageRequest& request);
        /** Completes available work for one request, on the application's admitted game-thread progression.
         * The application controls invocation frequency independently of Building Map Service timing.
         * No time allowance is imposed here. Synchronous native/provider and file operations are
         * non-preemptible; no hard execution-time guarantee is made.
         * No callbacks/workers are installed. Reentrant invalidation is supported; recursive advance
         * is ignored. Exceptions mark current work Failed and propagate to the application.
         */
        void AdvanceImageRequests();

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        /** Optional call-local CPU diagnostics. Callbacks are noexcept, observation-only and must not
         * reenter the service. Cache.Context is shared by all callbacks. Nothing is retained after
         * the observed advancement returns; no provider, plugin or timing implementation is required.
         */
        struct ImageRequestTrace
        {
            CacheTrace Cache;
            void (*ReadResult)(void*, const CacheResult&) noexcept = nullptr;
            void (*Extraction)(void*, bool entering) noexcept = nullptr;
            void (*Progress)(void*, bool cpuReady) noexcept = nullptr;
        };
        /** Runs the same request advancement with borrowed Debug observation; no scheduling policy changes. */
        void AdvanceImageRequests(const ImageRequestTrace& trace);
#endif

        /** Begins valid session, replacing prior registrations; repeating the current session is a no-op.
         * Returns false for invalid identity. No provider is constructed or registered automatically.
         */
        bool BeginSession(const Session& session);

        /** Stops only the matching current session and immediately releases its registration references. */
        bool StopSession(const Session& session);

        /** Copies/validates provider coverage and retains a strong shared provider reference.
         * Rejects null/duplicate providers, IDs, defaults, wrong worlds and invalid/overlapping regions.
         * Returns an invalid handle on rejection; provider/allocation exceptions propagate without admission.
         */
        Registration RegisterProvider(std::shared_ptr<ITerrainDataProvider> provider);

        /** Removes only this service's matching registration; returns false for foreign/removed handles.
         * Immediately recomputes selection; external provider owners and snapshots remain independent.
         */
        bool UnregisterProvider(const Registration& registration);

        /** Copies strong ownership only if registration currently belongs to this service; otherwise returns null. */
        std::shared_ptr<ITerrainDataProvider> GetProvider(const Registration& registration) const;

        /** Updates selection for current-session finite coordinates; invalid current coordinates withdraw it.
         * Returns false for invalid/stale samples; stale sessions leave current session/selection untouched.
         */
        bool UpdatePlayerPosition(const PhysicalPlayerSample& sample);

        /** Returns current selection, or no value until a valid physical sample selects registered coverage. */
        std::optional<Selection> GetSelection() const;
        /** Copies current identity and registered bounds, never calling a provider or progressing work.
         * Requires the same serialized calling contract as GetSelection; null means no valid selection.
         */
        std::optional<SelectionCoverage> GetSelectionCoverage() const;

    private:
        friend class Acquisition::TerrainImageAcquisition;
        /** Returns whether this Terrain service completed logger-dependent initialization. */
        bool HasLogger() const noexcept;
        /** Checks existing session, selected registration and delivery stamp before/after external operations. */
        bool IsRequestCurrent(const Acquisition::TerrainImageAcquisition& request) const noexcept;
        /** Withdraws all CPU requests and the single retained full-source image, with no IO/native calls. */
        void InvalidateImageRequests() noexcept;

        /** Borrows the retained source registration without exposing its private aggregate type. */
        const Registration& GetRetainedSourceProvider() const noexcept;
        /** Borrows the retained immutable image; no image payload is copied. */
        const std::shared_ptr<const TerrainImage>& GetRetainedSourceImage() const noexcept;
        /** Borrows the inspection value paired with the retained source. */
        const ITerrainSourceRetrieval::Inspection& GetRetainedSourceInspection() const noexcept;
        /** Replaces the bounded retained source using the same value copies as the old aggregate assignment. */
        void SetRetainedSource(const Registration& provider,
            const std::shared_ptr<const TerrainImage>& image,
            const ITerrainSourceRetrieval::Inspection& inspection);

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        /** Borrows the current call-local trace without exposing the private service state object. */
        const ImageRequestTrace* GetImageRequestTrace() const noexcept;
#endif

        /** One bounded adjacent-request reuse slot; never an open-ended resident tile cache. */
        struct RetainedSource;
        /** Owns one provider and the immutable copied coverage/identity used by the sole registry. */
        struct Entry;

        /** Finds a live local registration without treating matching provider pointers as handle identity. */
        const Entry* FindEntry(const Registration& registration) const noexcept;
        /** Checks duplicate object/ID/default and cross-registration region identity/intersection. */
        bool CanRegister(const ITerrainDataProvider* provider,
            const ITerrainDataProvider::Coverage& coverage) const noexcept;
        /** Compares alternate regions across two already internally validated coverage values. */
        static bool HasRegionConflict(const ITerrainDataProvider::Coverage& left,
            const ITerrainDataProvider::Coverage& right) noexcept;
        /** Selects the unique alternate match, otherwise default, using the last valid physical sample. */
        void RefreshSelection();
        /** Changes selection only when its registration/region changes, advancing observation revision. */
        void SetSelection(Registration registration, const std::string& regionId);
        /** Advances revision without allowing silent generation reuse at integer exhaustion. */
        void AdvanceSelectionRevision();
        /** Clears metadata and registration ownership without calling provider acquisition/lifecycle methods. */
        void ClearSession() noexcept;
        /** Builds the existing page-cache identity from stable capture output metadata. */
        bool CreateCaptureCacheIdentity(const ITerrainDataProvider::CaptureDefinition& definition,
            Cache::TerrainCacheIdentity& identity) const;
        /** Confirms every immutable image field against the definition admitted for that capture. */
        bool MatchesCaptureDefinition(const TerrainImage& image,
            const ITerrainDataProvider::CaptureDefinition& definition) const;
        /** Confirms worker cache metadata still matches the admitted output definition. */
        bool MatchesCaptureCacheIdentity(const Cache::TerrainCacheIdentity& identity,
            const ITerrainDataProvider::CaptureDefinition& definition) const;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        /** Returns the next admitted output label for copied capture-timing context. */
        std::string_view GetCurrentCaptureDiagnosticLevel() const noexcept;
        /** Skips native-resolution diagnostics when identical opaque RGBA8 already preserves them exactly. */
        static bool HasDistinctPreCompressionDiagnostic(
            const ITerrainDataProvider::CaptureDefinition& definition) noexcept;
        /** Builds the existing Diagnostics directory and safe page basename without touching the cache. */
        bool GetCaptureDiagnosticPath(const ITerrainDataProvider::CaptureDefinition& definition,
            std::filesystem::path& directory, std::wstring& baseName) const;
#endif
        /** Tracks the single finite cache-first capture collection through the existing session owner. */
        enum class CaptureBatchPhase;
        /** Owns queued definitions, native context and the bounded current-session transient page set. */
        struct CaptureBatchState;
        /** Retains the exact finite transient delivery set without exposing another cache service. */
        struct TransientCapturePage;
        /** Borrows the current logical page while its batch remains active. */
        const ITerrainDataProvider::CaptureDefinition* GetCurrentBatchPage() const noexcept;
        /** Reports every independently checkable service/session identity violation for one request. */
        bool ValidateImageRequestContext(const ImageRequestParameters& parameters) const;
        /** Reports active session and world generation mismatches separately. */
        bool ValidateImageRequestSession(const ImageRequestParameters& parameters) const;
        /** Reports selection, provider and region mismatches separately. */
        bool ValidateImageRequestSelection(const ImageRequestParameters& parameters) const;
        /** Reports every independently checkable pixel rectangle and generation violation. */
        bool ValidateImageRequestRectangle(const ImageRequestParameters& parameters) const;
        /** Logs one failed request admission, rolls back inserted queue entries and preserves propagation.
         * @param operation The allocation, insertion or commit operation that failed.
         * @param requestGeneration Scalar request identity captured before ownership transfer.
         * @param reason Available exception text, or a stable unknown-exception description.
         * @param requestOwnerInserted Whether the primary owner queue received this request.
         * @param pendingRequestInserted Whether the pending queue received this request.
         */
        void HandleRequestAdmissionFailure(const char* operation, std::uint64_t requestGeneration,
            const char* reason, bool requestOwnerInserted, bool pendingRequestInserted) noexcept;
        /** Allocates and atomically admits a request after logger availability was established. */
        ImageRequest AdmitImageRequest(ImageRequestParameters parameters);
        /** Reports finite sample position, dimensions, and each BC1 coordinate alignment requirement. */
        bool ValidateImageRequestPixelRectangle(const ImageRequestParameters& parameters) const;
        /** Reports zero or reused request generations without skipping rectangle validation. */
        bool ValidateImageRequestGeneration(const ImageRequestParameters& parameters) const;
        /** Applies one additional slab and mask, leaving inherited page settings intact. */
        static void ApplyAdditionalPass(ITerrainDataProvider::CaptureDefinition& definition,
            const ITerrainDataProvider::CaptureDefinition::CapturePass& pass);
        /** Validates all additional orthographic slabs with the same geometry gate as pass zero. */
        static bool ValidateAdditionalPasses(const ITerrainDataProvider::CaptureDefinition& definition);

        /** Returns the logical page's write permit, creating it on first worker admission. */
        std::shared_ptr<std::atomic_bool> GetPageStoreAdmission();
        /** Revokes pending page persistence and releases any retained CPU composition. */
        void DiscardCapturePageWork() noexcept;
        /** Completes a nonfinal pass or rejects unexpected pass evidence; false leaves final image handling to the caller. */
        bool HandleIntermediatePass(std::size_t resultPass, bool succeeded, const Cache::TerrainCacheIdentity& identity,
            std::unique_ptr<Processing::TerrainCaptureComposition>& composition, std::string& error);

        /** Validates every output, page filename and shared residency contract before native work. */
        bool ValidatePrivateCaptureBatch(
            const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions,
            std::string& error) const;
        /** Requires one bounded persistence policy for every definition in the batch.
         * @param definitions The page outputs admitted as one batch.
         * @param error Receives the bounded-policy rejection reason.
         * @return True when every definition uses one supported batch policy.
         */
        bool ValidateCaptureBatchPersistencePolicy(
            const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions,
            std::string& error) const;
        /** Initializes one batch after validating its storage policy and page definitions.
         * @param definitions The copied definitions that will own this batch.
         * @param bindings Native operations retained only for current work and retirement.
         * @param retainedPages Receives same-session page images from the previous batch.
         * @param sameSession Receives whether the previous batch belongs to this session.
         * @return True when this batch passed admission validation.
         */
        bool InitializePrivateCaptureBatch(
            const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions,
            Native::TerrainBindings bindings, std::vector<TransientCapturePage>& retainedPages,
            bool& sameSession);
        /** Carries all same-session transient pages across one-page batch boundaries.
         * @param retainedPages Candidate pages from the preceding batch.
         * @param definitions Current transient batch policy.
         * @param sameSession Whether the previous and current batch share the application session.
         */
        void CarryTransientCapturePages(
            std::vector<TransientCapturePage>& retainedPages,
            const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions, bool sameSession);
        /** Checks retained pages or persistent records, then submits misses through the existing session.
         * @param definitions The validated outputs to admit.
         * @param gameplayWorld The active gameplay world required for native capture misses.
         * @param bindings The current capture adapter operations.
         * @param sameSession Whether retained images can be reused.
         * @param retainedPages Candidate page images from the preceding batch.
         * @return True when the batch is admitted or all outputs are already available.
         */
        bool AdmitPrivateCaptureBatch(const std::vector<ITerrainDataProvider::CaptureDefinition>& definitions,
            Native::WorldHandle gameplayWorld, Native::TerrainBindings bindings, bool sameSession,
            std::vector<TransientCapturePage>& retainedPages);
        /** Validates one capture's supported geometry, cache identity and existing filename contract. */
        bool ValidatePrivateCaptureDefinition(
            const ITerrainDataProvider::CaptureDefinition& definition,
            Cache::TerrainCacheIdentity& identity, std::wstring& filename) const;
        /** Returns false after copying one static private-streaming admission rejection code. */
        static bool RejectPrivateStreaming(std::string* rejectionReason, const char* reason);
        /** Submits converted residency values, captures detailed rejection evidence and preserves cleanup ownership. */
        bool SubmitPrivateStreaming(Capture::PrivateStreamingDefinition definition,
            const ITerrainDataProvider::CaptureDefinition& residencyDefinition,
            Native::WorldHandle gameplayWorld, Native::TerrainBindings bindings,
            std::string* rejectionReason);
        /** Compares page filenames in the existing Windows case-insensitive namespace. */
        static bool SameCaptureCacheFilename(std::wstring left, std::wstring right);
        /** Checks each cache tile and classifies missing/corrupt records separately from IO failures. */
        CacheResult CheckPrivateCapturePage(const Cache::TerrainCacheIdentity& identity,
            bool& complete, bool& invalidRecord, double& cacheLockWaitMs) const;
        /** Returns the stable diagnostic name for a Terrain cache operation result. */
        static const char* CacheStatusName(CacheStatus status) noexcept;
        /** Checks every validated output page before permitting any private-world submission. */
        bool CheckPrivateCaptureBatchCache();
        /** Admits one completed page into the bounded in-memory delivery set.
         * @param definition The source/page identity accepted for this capture.
         * @param image The validated immutable image to retain.
         * @return True when the page is retained or replaces an existing identity.
         */
        bool RetainTransientCapturePage(const ITerrainDataProvider::CaptureDefinition& definition,
            std::shared_ptr<const TerrainImage> image);
        /** Compares stable page identity without including storage policy.
         * @param left The retained page identity.
         * @param right The requested page identity.
         * @return True when source, page, placement and output encoding match.
         */
        static bool HasSameCaptureCacheIdentity(const Cache::TerrainCacheIdentity& left,
            const Cache::TerrainCacheIdentity& right) noexcept;
        /** Logs the completed cache-first admission counts after every page was inspected. */
        void LogPrivateCaptureBatchCacheSummary() const;
        /** Completes the finite request without constructing or loading a private world. */
        void CompletePrivateCaptureBatchFromCache();
        /** Attempts to start the pending private session through the existing native admission path. */
        bool SubmitPrivateCaptureResidency();
        /** Preserves a pre-ownership transient rejection or publishes a definitive admission result. */
        bool CompletePrivateCaptureResidencyAdmission(bool accepted, std::string rejection);
        /** Advances only the current batch using existing private-streaming status and retirement. */
        void AdvancePrivateCaptureBatch();
        /** Runs the existing private-session and batch work inside its established exception boundary. */
        void AdvancePrivateStreamingCore();
        /** Reports bounded service and session advancement counts from this existing tick boundary. */
        void LogPrivateStreamingProgression(const char* reason);
        /** Waits for positive retained-session readiness before submitting the next missing capture. */
        void AdvanceCaptureBatchResidency();
        /** Consumes a ready immutable image or records the existing capture failure. */
        void AdvanceCaptureBatchImage();
        /** Validates persistence policy and retains one accepted immutable page for delivery.
         * @param definition The exact page that produced the immutable image.
         * @param image The completed image returned by the existing worker.
         * @param cache The worker's persistent storage result, unavailable for transient delivery.
         */
        void CompletePrivateCaptureBatchImage(const ITerrainDataProvider::CaptureDefinition& definition,
            std::shared_ptr<const TerrainImage> image, CacheResult cache);
        /** Transfers readback pixels into the sole worker using copied definition/cache/export values. */
        void SubmitPendingImageProcessing();
        /** Builds and admits one worker job from the current session and readback buffers. */
        bool SubmitImageProcessingJob(std::unique_ptr<std::uint16_t[]>&& pixels, std::size_t pixelCount,
            std::unique_ptr<float[]>&& sceneDepthPixels, std::size_t sceneDepthPixelCount);
        /** Admits owned color and optional scene-depth buffers to the sole CPU worker. */
        bool TrySubmitImageProcessing(std::unique_ptr<std::uint16_t[]>&& pixels, std::size_t pixelCount,
            std::unique_ptr<float[]>&& sceneDepthPixels, std::size_t sceneDepthPixelCount);
        /** Accepts a worker result only when its request and gameplay generation are still current. */
        void AcceptCompletedImageProcessing();
        /** Consumes the active worker request identity and rejects an unexpected result. */
        bool AcceptProcessingRequest(std::uint64_t requestId);
        /** Confirms one pending service capture still belongs to the worker's returned session identity. */
        bool IsCurrentImageProcessing(const std::string& worldId, std::uint64_t generation) const noexcept;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        /** Accumulates one synchronous cache-lock wait from the existing call-local CacheTrace. */
        struct CacheLockWaitObservation;
        /** Records only the existing cache-mutex wait boundary without logging from the cache callback. */
        static void ObserveCacheLockWait(void* context, CacheActivity activity, bool entering) noexcept;
        /** Logs worker measurements and outcomes only from the game-thread acceptance path. */
        void LogImageProcessingResult(const std::string& sourceId, std::size_t pass, std::size_t passCount,
            const std::string& processingError, const std::vector<std::string>& diagnosticErrors,
            double dispatchToStartMs,
            double conversionMs, double inclusionMaskMs, double outputInitializationMs,
            std::size_t mergedSpanCount,
            std::size_t includedPixelCount, double encodeAndSealMs,
            double cpuProcessingMs, double completionToAcceptanceMs, double dispatchMs,
            double acceptanceMs, double cachePersistenceMs, double cacheLockWaitMs,
            double cacheLockHeldWorkMs, double cacheFileOperationMs, double diagnosticExportMs,
            double admissionToWorkerCompletionMs,
            double workerExecutionMs, const TerrainImage* image, std::size_t candidateChunkCount) const;
#endif
        /** Submits exactly the next missing image after positive residency and prior capture retirement. */
        bool SubmitNextPrivateCapture();
        /** Submits the scheduler's resolved native view and reports rejection or temporary deferral. */
        bool SubmitPrivateCapturePass(const ITerrainDataProvider::CaptureDefinition& definition,
            const char** rejectionReason, bool* deferred);
        /** Consumes one completed image, preserves a failed-write result, and waits for native retirement. */
        void ConsumePrivateCaptureBatchImage();
        /** Completes the collection after the last capture retires, or submits the next missing definition. */
        void ContinuePrivateCaptureBatch();
        /** Ends further submissions, preserving any prior persistent pages and native owner. */
        void FailPrivateCaptureBatch(std::string reason, CacheResult cache = {},
            std::shared_ptr<const TerrainImage> unpersistedImage = nullptr);
        /** Withdraws batch progression while leaving native retirement to the existing session owner. */
        void CancelPrivateCaptureBatch(std::string reason);
        /** Compares the complete pixel-affecting output and shared residency definitions. */
        static bool HasSameCaptureOutput(const ITerrainDataProvider::CaptureDefinition& left,
            const ITerrainDataProvider::CaptureDefinition& right) noexcept;
        /** Owns service implementation state without exposing registry or capture definitions. */
        struct State;
        std::unique_ptr<State> _state;
    };
}

