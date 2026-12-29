// Retains one private GamePreview residency set and serializes fresh captures through its native lifecycle.
#pragma once
#include <MiniMapLib/Services/Map/Terrain/Capture/PrivateStreamingDefinition.h>
#include <MiniMapLib/Services/Map/Terrain/Capture/CaptureResidency.h>
#include <MiniMapLib/Services/Map/Terrain/Capture/PrivateStreamingLevels.h>
#include <MiniMapLib/Services/Map/Terrain/Capture/PrivateWorldNative.h>
#include <MiniMapLib/Services/Map/Terrain/Capture/PrivateWorldNiagara.h>
#include "TerrainImageCapture.h"
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeHandles.h>
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h>
#include <MiniMapLib/Services/Log.h>
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
#include <array>
#include <chrono>
#include <string_view>
#endif
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
namespace MiniMapLib::Services::Map::Terrain::Capture
{
    /** Owns one private residency session and at most one fresh image capture at a time.
     * All methods run on the serialized game thread; a Ready session stays resident until explicit retirement.
     */
    class PrivateStreamingSession final
    {
    public:
        /** Describes native progression; logical cancellation/failure is reported separately in the reason. */
        using Status = Native::PrivateStreamingStatus;
        /** Reports the last admitted capture's outcome independently from its native retirement state. */
        using CaptureResultStatus = Native::CaptureResultStatus;
        /** Constructs an inert session without performing a native operation. */
        PrivateStreamingSession();
        /** Requires acknowledged admission and native resource retirement before releasing owners. */
        ~PrivateStreamingSession();
        /** Keeps callbacks, fences and hook ownership stationary. */
        PrivateStreamingSession(const PrivateStreamingSession&) = delete;
        /** Prevents replacing native ownership. */
        PrivateStreamingSession& operator=(const PrivateStreamingSession&) = delete;
        /** Starts a configured asynchronous root load; false can leave retirement debt and reports its rejection code. */
        bool Submit(PrivateStreamingDefinition definition, Native::WorldHandle gameplayWorld,
            std::uint64_t generation, const ITerrainDataProvider::CaptureDefinition& residencyDefinition,
            Native::TerrainBindings bindings, const char** rejectionReason = nullptr);
        /** Admits one fresh image over ready residency; reports a stable rejection and transient deferral when supplied. */
        bool RequestCapture(const ITerrainDataProvider::CaptureDefinition& definition,
            std::uint64_t generation, const char** rejectionReason = nullptr, bool* deferred = nullptr);
        /** Copies this session's resolved native spatial values into a capture-local page definition. */
        bool ApplyResolvedSpatialConfiguration(ITerrainDataProvider::CaptureDefinition& definition) const;
        /** Moves completed retired RGBA16F pixels out of the capture owner once. */
        std::unique_ptr<std::uint16_t[]> TakeProcessingPixels(std::size_t& elementCount) noexcept;
        /** Moves matching depth samples out of the same retired capture operation. */
        std::unique_ptr<float[]> TakeProcessingDepthPixels(std::size_t& pixelCount) noexcept;
        /** Publishes one worker result while this admitted capture remains eligible. */
        bool CompleteImageProcessing(std::shared_ptr<const TerrainImage> image, std::string failureReason);
        /** Acknowledges CPU completion of a pass whose pixels stay in the batch, without issuing an image. */
        bool CompleteIntermediatePass() noexcept;
        /** Transfers completed immutable image ownership while capture issuance remains open. */
        std::shared_ptr<const TerrainImage> TakeCompletedImage();
        /** Reports pending work, available output, completed delivery or terminal capture failure. */
        CaptureResultStatus GetCaptureResultStatus() const noexcept { return captureResultStatus_; }
        /** Reports whether the prior capture's native owner has reached its retirement boundary. */
        bool IsCaptureRetired() const noexcept { return capture_ == nullptr; }
        /** Returns the retained terminal capture failure explanation, if any. */
        const std::string& GetCaptureResultReason() const noexcept { return captureResultReason_; }
        /** Advances streaming or one capture step; never runs gameplay Tick/BeginPlay or progresses both together. */
        void Advance();
        /** Cancels logical demand; owners remain until native retirement. */
        void RequestRetirement();
        /** Synchronously retires the matching gameplay world's private session before world cleanup. */
        bool BeforeGameplayWorldEnd(Native::WorldHandle world);
        /** Performs only request-specific waits at explicit shutdown; false preserves all outstanding debt. */
        bool TryShutdown();
        /** Reports a passive state without progressing native work. */
        Status GetStatus() const noexcept { return status_; }
        /** Matches only the gameplay-world identity that owns this private session. */
        bool IsForGameplayWorld(Native::WorldHandle world) const noexcept
        {
            return world == gameplayWorld_;
        }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        /** Returns the current lifecycle phase label for copied development timing context. */
        const char* GetDiagnosticPhaseName() const noexcept;
        /** Returns the active capture's page key for generic service timing context. */
        std::string_view GetDiagnosticCaptureLevel() const noexcept;
#endif
        /** Describes a logical failure/cancellation without implying successful resource retirement. */
        const std::string& GetReason() const noexcept { return reason_; }
        /** Recognizes only GC and purge guards that may clear before the next scheduled advancement. */
        static bool IsTemporaryAdmissionBlock(const char* reason) noexcept;
    private:
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        /** Holds only copied package evidence from one changed residency observation. */
        struct ResidencyIdentitySample final
        {
            RequiredStreamingCell Expected;
            StreamingName ObservedSource;
            StreamingName ObservedPrivate;
            bool HasObservedPrivate = false;
            bool operator==(const ResidencyIdentitySample&) const = default;
        };
#endif
        /** Holds validated borrowed identities for one root package graph before ownership transfer. */
        struct RootObjects final
        {
            Native::PackageHandle Package{};
            Native::WorldHandle World{};
            Native::ObjectHandleBase Level{};
            Native::ObjectHandleBase Settings{};
            Native::WorldPartitionHandle Partition{};
            Native::ObjectHandleBase RuntimeHash{};
        };
        /** Captures all positive residency gates without retaining native cell or streaming pointers. */
        struct ResidencyDiagnostics final
        {
            const char* BlockingPredicate = "unknown";
            bool SourceAvailable = false;
            bool SourceComplete = false;
            std::size_t OutstandingLevelRequests = 0;
            bool DataLayersReady = false;
            bool DataLayersChecked = false;
            bool CellsEvaluated = false;
            std::size_t RequiredCells = 0;
            std::size_t MatchedCells = 0;
            std::size_t LoadedCells = 0;
            std::size_t VisibleCells = 0;
            std::size_t ReadyCells = 0;
            std::size_t MissingSourceIdentities = 0;
            std::size_t PrivateIdentityMismatches = 0;
            std::size_t PendingTransitions = 0;
            bool DeferredWorkChecked = false;
            bool DeferredWorkReady = false;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            std::array<ResidencyIdentitySample, 3> IdentitySamples{};
            std::size_t IdentitySampleCount = 0;
#endif
            bool operator==(const ResidencyDiagnostics&) const = default;
        };
        /** Writes one static rejection code without allocating and always returns false. */
        static bool RejectAdmission(const char** rejectionReason, const char* reason) noexcept;
        /** Checks stable session identity and temporary native guards before allocating a capture owner. */
        bool CheckCaptureRequest(const ITerrainDataProvider::CaptureDefinition& definition,
            std::uint64_t generation, const char** rejectionReason, bool* deferred);
        /** Submits one admitted capture and retains native retirement debt on interrupted setup. */
        bool SubmitCapture(const ITerrainDataProvider::CaptureDefinition& definition,
            const char** rejectionReason, bool* deferred);
        /** Requires complete bindings, the native game thread and no native GC/purge; optionally reports the first blocker. */
        bool CanAdvance(const Native::RuntimeStateAccess& runtime,
            const char** rejectionReason = nullptr) const;
        /** Dispatches exactly one retained lifecycle phase during a scheduled advancement. */
        void AdvanceCurrentPhase();
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        /** Maps the retained lifecycle state to a stable diagnostic label without touching native state. */
        static const char* StatusName(Status status) noexcept;
#endif
        /** Submits under reentrancy exclusion and converts interrupted native submission into retirement debt. */
        bool SubmitRoot();
        /** Excludes reentrant shutdown while request-specific waits execute native callbacks. */
        bool DrainOwnedRequests();
        /** Waits for owned package and visibility transitions before private world cleanup. */
        bool DrainStreamingRequests();
        /** Validates external values before any hook/load/ownership is admitted. */
        static bool IsDefinitionValid(const PrivateStreamingDefinition& definition,
            bool allowUnresolvedSpatial = false);
        /** Acquires a native object reference before any operation that may progress teardown. */
        /** Retains one opaque native object before any operation may progress teardown. */
        void Retain(Native::ObjectHandleBase object);
        /** Observes current stream lists and the full retained level union through host bindings. */
        bool ObservePrivateStreamingLevels();
        /** Consumes a fully retired root callback and validates a separate private graph. */
        bool AdoptRoot();
        /** Validates the retained root graph through host accessors before any ownership transfer. */
        bool InspectRootObjects(RootObjects& objects) const;
        /** Validates world classification, package ownership and isolation for a resolved root. */
        bool InspectRootWorld(Native::WorldHandle world, Native::PackageHandle package) const;
        /** Resolves dependent level, settings and partition objects and verifies their ownership. */
        bool InspectRootLevel(RootObjects& objects) const;
        /** Reports an identity or required-object mismatch with the observed and expected handles. */
        bool CheckRootObject(const char* operation, void* observed, void* expected, bool mustExist = false) const;
        /** Reports a classification or lifecycle mismatch with the observed and expected values. */
        bool CheckRootFlag(const char* operation, bool observed, bool expected) const;
        /** Initializes the original cooked graph once under exact-world selective admission. */
        bool InitializeWorld();
        /** Resolves native grids and cell bounds after initialization and before source setup. */
        bool ResolveSpatialConfiguration();
        /** Revalidates the initialized world and persistent-level ownership graph through host queries. */
        bool ValidateInitializedWorldGraph() const;
        /** Resolves, validates and retains the private World Partition subsystem. */
        bool ResolveAndRetainWorldPartitionSubsystem();
        /** Resolves, validates and retains the initialized partition's streaming policy. */
        bool ResolveAndRetainStreamingPolicy();
        /** Discovers the session-owned required package set once before enabling its streaming source. */
        bool DiscoverRequiredCells();
        /** Applies explicit per-private-world Data Layer requirements and observes effective values. */
        bool ConfigureDataLayers();
        /** Finds an asset's instance only through this private partition's manager and owned layer graph. */
        Native::ObjectHandleBase ResolveDataLayer(const StreamingDataLayer& requirement) const;
        /** Creates a generic source actor/root/component and uses native component registration. */
        bool CreateSource();
        /** Creates, retains, registers and positions the root owned by the private source actor. */
        bool CreateSourceRoot(Native::ObjectHandleBase actor);
        /** Configures the unregistered native source before enabling its registration lifecycle. */
        bool ConfigureSource(Native::ObjectHandleBase actor);
        /** Advances package loading asynchronously, then initializes and establishes regional demand. */
        void AdvanceRoot();
        /** Advances native policy/levels and checks positive required-cell and completed-registration evidence. */
        void AdvanceStreaming();
        /** Routes registered actors and fences deferred work once the required residency is ready. */
        void AdvanceResidencyReadiness();
        /** Routes visible, registered private levels and reports native completion or interruption. */
        bool AdvanceResidentLevelActorInitialization();
        /** Copies the current full SDK-side private-world level inventory for one synchronous native operation. */
        std::vector<Native::ObjectHandleBase> GetResidentLevels() const;
        /** Appends one non-null borrowed world level to a caller-owned snapshot. */
        static bool AppendResidentLevel(void* context, Native::ObjectHandleBase level);
        /** Applies configured sun intensity after deferred residency work and before capture warm-up. */
        bool ConfigureAtmosphericSunlight();
        /** Revalidates the unique private sun and its configured value before final rendering. */
        bool IsAtmosphericSunlightCurrent();
        /** Emits one concise configuration or unexpected-change record. */
        void LogAtmosphericSunlightConfiguration(std::size_t candidateCount, float originalIntensity,
            float requestedIntensity, float observedIntensity, bool visible, const char* result) const;
        /** Advances eligible Niagara systems and submits render updates when complete. */
        void AdvanceNiagaraPreparation();
        /** Advances one GPU/mixed simulation round through the active capture's native view and ordering fence. */
        void AdvanceGpuNiagaraPreparation();
        /** Revalidates and advances all pending GPU-containing systems before submitting one shared view. */
        void AdvanceGpuNiagaraRound();
        /** Submits private-world end-of-frame work and begins the existing render fence. */
        void SubmitDeferredWorldWork();
        /** Polls deferred render work and establishes final capture readiness after the fence. */
        void AdvanceDeferredWorldWork();
        /** Revalidates capture readiness and resubmits native deferred work if needed. */
        void AdvanceReadyPhase();
        /** Advances one registered level and reports whether its native routing is complete. */
        bool AdvanceLevelActorInitialization(Native::ObjectHandleBase level);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        /** Reports copied native grid settings and derived bounds once after successful resolution. */
        void LogSpatialResolution(const PrivateWorldNative::ResolvedSpatialConfiguration& result) const;
        /** Logs provider bounds, native query totals, exclusion counts and observational duration. */
        void LogCellDiscovery(const PrivateWorldNative::CellDiscoveryResult& result,
            std::chrono::steady_clock::duration duration) const;
        /** Runs and logs the one-time routing census before its existing capture synchronization boundary. */
        void LogActorInitializationDiagnostics() const;
        /** Emits one aggregate Niagara preparation summary for this private-world session. */
        void LogNiagaraPreparationSummary() const;
        /** Logs the discovered and eligible Niagara inventory when preparation starts. */
        void LogNiagaraPreparationStart() const;
        /** Records one aggregate cancellation reason and work totals for an interrupted Niagara pass. */
        void LogNiagaraPreparationCancellation(const char* reason) const;
        /** Logs why a Niagara/readiness phase returned to streaming. */
        void LogNiagaraPhaseFallback(const char* phase, const char* reason);
        /** Reports phase changes promptly and throttles repeated observations of the same phase. */
        void ReportProgress(std::string_view phase);
        /** Adds one private level's initialization and directional-light observations to the totals. */
        void AccumulateActorInitializationDiagnostics(Native::ObjectHandleBase level,
            Native::WorldHandle privateWorld,
            PrivateWorldNative::ActorInitializationDiagnostics& totals) const;
#endif
        /** Requires all nonempty configured cells to be activated, privately owned and registered. */
        bool HasRequiredCells();
        /** Checks cell ownership, package requests and layer state without deferred render-work conditions. */
        bool HasRequiredCellResidency();
        /** Checks world-partition visibility and queued end-of-frame component updates. */
        bool HasPendingDeferredWorldWork();
        /** Checks the visibility transition serviced by native streaming advancement. */
        bool HasPendingWorldPartitionVisibility() const;
        /** Validates one loaded private cell package/world/level and completed native registration. */
        bool HasCellEvidence(const RequiredStreamingCell& cell, Native::ObjectHandleBase stream) const;
        /** Carries one required-cell scan through the existing synchronous world-stream visitor. */
        struct RequiredCellObservation final
        {
            const PrivateStreamingSession* Session = nullptr;
            const RequiredStreamingCell* Cell = nullptr;
            ResidencyDiagnostics* Diagnostics = nullptr;
            bool SourceMatched = false;
            bool Loaded = false;
            bool Visible = false;
            bool Pending = false;
            bool PrivateMismatch = false;
            bool Ready = false;
        };
        /** Visits source streams until one exact private destination has completed residency. */
        static bool ObserveRequiredStream(void* context, Native::ObjectHandleBase stream);
        /** Checks every configured Data Layer owner and effective state once per residency observation. */
        bool AreDataLayersReady() const;
        /** Observes one required package pair using the existing streaming and ownership checks. */
        bool ObserveRequiredCell(const RequiredStreamingCell& cell, ResidencyDiagnostics& diagnostics) const;
        /** Accounts for one stream matched by source name and verifies its paired private destination. */
        bool ObserveRequiredStreamingObject(const RequiredStreamingCell& cell, Native::ObjectHandleBase stream,
            ResidencyDiagnostics& diagnostics, bool& loaded, bool& visible, bool& pending,
            bool& privateMismatch) const;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        /** Selects the first unsatisfied positive residency predicate from one copied observation. */
        static const char* GetResidencyCellBlocker(const ResidencyDiagnostics& diagnostics) noexcept;
#endif
        /** Compares stable residency inputs without resolving native names or generated private identities. */
        bool HasCompatibleResidency(const ITerrainDataProvider::CaptureDefinition& definition) const noexcept;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        /** Emits aggregate readiness and bounded package samples only when the observation changes. */
        void ReportResidencyDiagnostics(const ResidencyDiagnostics& diagnostics);
        /** Formats one complete current-process FName identity as a bounded package path for diagnostics. */
        std::string FormatResidencyIdentity(StreamingName identity) const;
        /** Emits one bounded expected/observed identity sample as a separate log record. */
        void LogResidencyIdentitySample(const ResidencyIdentitySample& sample, std::size_t sampleIndex) const;
        /** Adds one expected/observed identity sample while the fixed diagnostic sample has room. */
        void AddResidencyIdentitySample(const RequiredStreamingCell& expected,
            Native::ObjectHandleBase stream, Native::ObjectHandleBase level,
            ResidencyDiagnostics& diagnostics) const;
#endif
        /** Advances the sole active capture and retains its immutable output before asynchronous retirement. */
        void AdvanceCapture();
        /** Retires capture ownership asynchronously and reports whether native debt is fully gone. */
        bool RetireCapture();
        /** Attempts synchronous retirement at a safe before-EndPlay or explicit shutdown boundary. */
        bool RetireCaptureSynchronously();
        /** Unregisters the source/partitions after retaining all currently observable private levels. */
        bool CloseRegistration();
        /** Drains level transitions, deferred work, cleanup and the final native fence. */
        void AdvanceRetirement();
        /** Releases retained objects and the retired package operation only after native acknowledgements. */
        void FinishRetirement();
        /** Records logical failure while preserving native ownership for retirement. */
        void Fail(const char* reason);

        PrivateStreamingDefinition definition_;
        CaptureResidency residency_;
        /** Retains the original consumer residency for exact later request matching. */
        CaptureResidency _inputResidency;
        /** Retains the admitted page or batch XY envelope used for native cell selection. */
        ITerrainDataProvider::Bounds _resolutionFootprintBounds;
        /** Owns copied native grid and bounds facts resolved before streaming setup. */
        PrivateWorldNative::ResolvedSpatialConfiguration _resolvedSpatialConfiguration;
        float _atmosphericSunlightIntensityMultiplier = 1.0f;
        float _originalAtmosphericSunlightIntensity = 0.0f;
        float _configuredAtmosphericSunlightIntensity = 0.0f;
        bool _atmosphericSunlightConfigured = false;
        Native::TerrainBindings _bindings{};
        std::unique_ptr<Native::IPackageLoadRequest> rootLoad_;
        std::unique_ptr<TerrainImageCapture> capture_;
        std::shared_ptr<const TerrainImage> completedImage_;
        std::unique_ptr<std::uint16_t[]> processingPixels_;
        std::size_t processingPixelCount_ = 0;
        std::unique_ptr<float[]> processingDepthPixels_;
        std::size_t processingDepthPixelCount_ = 0;
        CaptureResultStatus captureResultStatus_ = CaptureResultStatus::None;
        std::string captureResultReason_;
        bool admissionNeedsRetirement_ = false;
        PrivateStreamingLevels levels_;
        PrivateWorldNative native_;
        PrivateWorldNiagara niagara_;
        std::vector<Native::ObjectHandleBase> owners_;
        std::vector<Native::ObjectHandleBase> dataLayers_; // Borrowed from owners_, in definition order.
        Native::WorldHandle gameplayWorld_{}; // Identity only; no gameplay object is attached to the private world.
        Native::WorldHandle world_{};
        Native::PackageHandle package_{}; // Native reference is owned solely by owners_ after callback transfer.
        Native::WorldPartitionHandle partition_{};
        Native::WorldPartitionSubsystemHandle subsystem_{};
        Native::ObjectHandleBase source_{};
        std::uint64_t generation_ = 0;
        Status status_ = Status::Inactive;
        std::string reason_;
        bool initialized_ = false;
        bool unregistered_ = true;
        bool cleaned_ = false;
        bool advancing_ = false;
        bool retirementRequested_ = false;
        bool _niagaraCpuPreparationCompleted = false;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        std::chrono::steady_clock::time_point cellStreamingStart_{};
        std::chrono::steady_clock::time_point actorInitializationStarted_{};
        std::chrono::steady_clock::time_point lastProgressReport_{};
        std::string_view lastProgressPhase_; // Borrows static phase names.
        std::uint64_t actorRoutingCalls_ = 0;
        std::chrono::steady_clock::duration actorRoutingDuration_{};
        bool actorInitializationStartedValid_ = false;
        bool actorInitializationReported_ = false;
        std::string_view lastNiagaraFallbackPhase_;
        std::string_view lastNiagaraFallbackReason_;
        ResidencyDiagnostics lastResidencyDiagnostics_{};
        bool hasResidencyDiagnostics_ = false;
#endif
    };
}
