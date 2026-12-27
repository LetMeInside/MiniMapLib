// Coordinates cache-aware sprite retrieval, per-key status, FIFO capture and renderer retirement.
#pragma once

#include "../Cache/SpriteSourceManager.h"
#include "../Capture/CaptureFeedback.h"
#include "../Capture/CaptureRequest.h"
#include "../Capture/ICaptureExecutor.h"
#include "SpriteFeedbackQueue.h"
#include "SpriteRequestQueue.h"
#include "SpriteStatus.h"

#include <MiniMapLib/Services/Map/Buildings/BuildingMapDiagnostics.h>
#include <MiniMapLib/Services/Log.h>
#include <cstdint>
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
#include <array>
#include <chrono>
#endif
#include <memory>
#include <string>
#include <unordered_map>

namespace MiniMapLib::Services::Map::Buildings::Cache
{
	class SpriteDiskCache;
}
namespace MiniMapLib::Services::Map::Buildings::Capture
{
	class ICaptureExecutor;
}

namespace MiniMapLib::Services::Map::Buildings::Scheduling
{
	/** Owns session status and request queues plus the host-supplied capture executor and existing request/feedback queues.
	 * It borrows the CPU source manager and disk cache, which must outlive this scheduler.
	 * The host-owned executor survives gameplay sessions; acquisition and payload borrowing are
	 * serialized on the designated game thread.
	 */
	class BuildingScheduler final
	{
	public:
		/** Reports per-key acquisition readiness without exposing SpriteStatus storage. */
		enum class RequirementStatus
		{
			Ready,
			Pending,
			Failed,
			Unavailable
		};
	#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		/** Fixed-size numeric observations for one ten-second acquisition interval. */
		using DiagnosticsSnapshot = ::MiniMapLib::Services::Map::Buildings::BuildingSpriteAcquisitionDiagnosticsSnapshot;
	#endif

		/** Borrows the host capture executor and sibling cache/source manager.
		 * @param spriteSourceManager Owner of resident processed sprites.
		 * @param spriteDiskCache Cache used for capture persistence and by CPU source retrieval.
		 * @param captureExecutor Host-owned implementation of the existing request/feedback queue contract.
		 */
		BuildingScheduler(
			Cache::SpriteSourceManager* spriteSourceManager,
			Cache::SpriteDiskCache* spriteDiskCache,
			Capture::ICaptureExecutor* captureExecutor);
		/** Releases scheduler state without implicitly cleaning up host-native resources. */
		~BuildingScheduler();

		/** Resolves one requirement and returns the exact resident payload owner when ready.
		 * A current-session pending or terminal failure suppresses repeat cache work. Temporary
		 * unavailability may be retried on a later call. A missing/invalid disk entry enqueues at
		 * most one owned request for this key in the current session.
		 * @param key Validated owned canonical Blueprint key.
		 * @param payload Receives the immutable CPU payload owner only when readiness is Ready.
		 * @return Ready, Pending, Failed for a session-local terminal failure, or Unavailable.
		 */
		RequirementStatus EnsureSpriteReady(
			const Cache::OwnedSpriteKey& key,
			std::shared_ptr<const Cache::ProcessedSpritePayload>& payload);

		/** Requests Start and begins scheduling against the existing plugin-lifetime renderer.
		 * @return True when this scheduler transitions into an active gameplay session.
		 */
		bool BeginSession();

		/** Ends gameplay admission and requests renderer-owned Stop processing. */
		void StopSession();
		/** Returns the persistent capturer used by the plugin's direct engine callback. */


		/** Advances one ordinary capture operation and drains terminal feedback. */
		void AdvanceSpriteAcquisition();
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		/** Hands off and resets one due interval without advancing functional work. */
		bool TakeDiagnosticsSnapshot(DiagnosticsSnapshot& output) noexcept;
#endif

	private:
		friend class SectionScheduler;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		/** Adds elapsed time to one scheduler-owned aggregate when a scope exits. */
		struct DiagnosticsDurationScope final
		{
			explicit DiagnosticsDurationScope(DiagnosticsSnapshot::Duration& aggregate) noexcept;
			~DiagnosticsDurationScope() noexcept;
			void Finish() noexcept;

		private:
			DiagnosticsSnapshot::Duration& aggregate_;
			std::chrono::steady_clock::time_point started_;
			bool active_ = true;
		};

		/** Counts one actual EnsureSpriteReady result category. */
		void RecordRequirementStatus(RequirementStatus status) noexcept;
		/** Consumes one demand-side GetSprite route and its existing timing evidence. */
		void RecordDemandSpriteLookup(const Cache::SpriteSourceManager::SpriteResult& result) noexcept;
		/** Resets only scheduler diagnostic observations and restarts their interval. */
		void ResetDiagnostics() noexcept;
#endif

		/** Enqueues one owned correlated request after a confirmed cache miss or invalid entry. */
		RequirementStatus EnqueueCaptureRequest(const Cache::OwnedSpriteKey& key);
		/** Drains feedback after request values have left the independently locked FIFO. */
		void ProcessCaptureFeedback();
		/** Clears queued requests, feedback and session-local status without resetting correlation. */
		void ClearSessionState() noexcept;

		/** Finds status only when feedback exactly matches its pending request in the active session.
		 * @param feedback Dequeued terminal message to correlate by request sequence and canonical key.
		 * @return Mutable status entry, or null when the message is stale or unrelated.
		 */
		SpriteStatus* FindMatchingPendingStatus(
			const Capture::CaptureFeedback& feedback) noexcept;

		/** Applies one validated terminal message without retaining it in a second collection.
		 * @param feedback Owned message removed from the feedback FIFO.
		 */
		void ProcessOneCaptureFeedback(Capture::CaptureFeedback&& feedback);

		/** Adopts a validated payload, marks readiness, then attempts independent persistence.
		 * @param feedback Matching successful message whose payload ownership transfers to the CPU manager.
		 * @param status Matching pending per-key status updated after publication eligibility is confirmed.
		 */
		void ProcessSuccessfulCapture(
			Capture::CaptureFeedback&& feedback,
			SpriteStatus& status);
		/** Logs one failed captured payload publication with its canonical source identity. */
		void ReportCapturePublicationFailure(
			const Cache::OwnedSpriteKey& key,
			const char* reason) const noexcept;
		/** Logs one terminal renderer failure with its key and failure category. */
		void ReportCaptureFailure(const Capture::CaptureFeedback& feedback) const noexcept;
		/** Persists one ready payload and reports all non-success outcomes in every build. */
		void PersistReadySprite(
			const Cache::OwnedSpriteKey& key,
			const Cache::ProcessedSpritePayload& payload);

		Cache::SpriteSourceManager* spriteSourceManager_ = nullptr;
		Cache::SpriteDiskCache* spriteDiskCache_ = nullptr;
		std::uint64_t nextRequestSequence_ = 1;
		bool sessionActive_ = false;
		std::unordered_map<std::string, SpriteStatus> spriteStatusesByKey_;
		SpriteRequestQueue spriteRequestQueue_;
		SpriteFeedbackQueue spriteFeedbackQueue_;
		Capture::ICaptureExecutor* captureExecutor_ = nullptr;
		MiniMapLib::Services::ILog* _logger = nullptr;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		DiagnosticsSnapshot diagnostics_{};
		std::chrono::steady_clock::time_point diagnosticsIntervalStart_{};
#endif
	};
}
