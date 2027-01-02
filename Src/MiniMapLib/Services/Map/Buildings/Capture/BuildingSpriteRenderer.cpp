// Implements capturer lifecycle, persistent world/light ownership, sprite capture and asynchronous retirement.

#include "BuildingSpriteRenderer.h"

#include <MiniMapLib/Services/Map/Buildings/Cache/SpriteProcessing.h>
#include <MiniMapLib/Services/Map/Buildings/Scheduling/SpriteFeedbackQueue.h>
#include <MiniMapLib/Services/Map/Buildings/Scheduling/SpriteRequestQueue.h>
#include <MiniMapLib/Services/Map/Buildings/Capture/CaptureFeedback.h>
#include <MiniMapLib/Services/Map/Buildings/Capture/BuildingCaptureFieldAccess.h>
#include <MiniMapLib/Services/Log.h>

#include <Windows.h>

#include <algorithm>
#include <cstddef>
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
#include <chrono>
#endif
#include <cmath>
#include <cstdio>
#include <exception>
#include <limits>
#include <iterator>
#include <string>
#include <span>
#include <type_traits>
#include <utility>

namespace MiniMapLib::Services::Map::Buildings::Capture
{
	static CaptureFieldOffsets g_captureFieldOffsets{};

	bool BuildingSpriteRenderer::PublishCaptureFieldOffsets(const CaptureFieldOffsets& offsets) noexcept
	{
		if (!offsets.IsValid)
		{
			return false;
		}
		for (const std::int32_t offset : offsets.Properties)
		{
			if (offset < 0)
			{
				return false;
			}
		}
		for (const CaptureFieldOffsets::ResolvedBitField& field : offsets.BitFields)
		{
			if (field.Offset < 0 || field.Mask == 0 || (field.Mask & (field.Mask - 1)) != 0)
			{
				return false;
			}
		}
		g_captureFieldOffsets = offsets;
		return true;
	}

	void BuildingSpriteRenderer::ResetCaptureFieldOffsets() noexcept
	{
		g_captureFieldOffsets = {};
	}

	BuildingSpriteRenderer::BuildingSpriteRenderer(
        BuildingSpriteRendererBindings bindings,
		double spriteCaptureDensityPixelsPerMapUnit
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		, std::filesystem::path diagnosticDirectory
#endif
		)
		:
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		  _diagnosticDirectory(std::move(diagnosticDirectory)),
#endif
		  _bindings(std::move(bindings))
		, spriteCaptureDensityPixelsPerMapUnit_(spriteCaptureDensityPixelsPerMapUnit)
	{
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		ResetDiagnosticsInterval();
#endif
	}

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
	/** Starts one due-interval measurement at the existing method boundary. */
	BuildingSpriteRenderer::DurationScope::DurationScope(
		DiagnosticsSnapshot::Duration& duration) noexcept
		: duration_(duration)
		, started_(std::chrono::steady_clock::now())
	{
	}

	/** Adds elapsed steady-clock time when the measured operation exits. */
	BuildingSpriteRenderer::DurationScope::~DurationScope() noexcept
	{
		const double elapsedMs = std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now() - started_).count();
		duration_.Add(elapsedMs);
	}

	/** Hands off a due interval while leaving active request lifetime state untouched. */
	bool BuildingSpriteRenderer::TakeDiagnosticsSnapshot(DiagnosticsSnapshot& output) noexcept
	{
		const auto now = std::chrono::steady_clock::now();
		const double intervalMs = std::chrono::duration<double, std::milli>(
			now - diagnosticsIntervalStart_).count();
		if (intervalMs < 10000.0 || !HasDiagnosticsActivity())
		{
			return false;
		}
		diagnostics_.IntervalMs = intervalMs;
		output = diagnostics_;
		ResetDiagnosticsInterval();
		return true;
	}

	/** Counts an actual admission result in the existing enum's declaration order. */
	void BuildingSpriteRenderer::RecordAcceptanceStatus(CaptureResult::Acceptance::Status status) noexcept
	{
		++diagnostics_.AcceptanceStatusCounts[static_cast<std::size_t>(status)];
	}

	/** Counts and measures one existing submission for its actual caller purpose. */
	bool BuildingSpriteRenderer::SubmitCaptureSceneForPurpose(CaptureSubmissionPurpose purpose)
	{
		const std::size_t purposeIndex = static_cast<std::size_t>(purpose);
		++diagnostics_.CaptureSubmissionAttempts[purposeIndex];
		const bool submitted = SubmitCaptureScene();
		if (submitted)
		{
			++diagnostics_.CaptureSubmissionSuccesses[purposeIndex];
		}
		return submitted;
	}

	/** Counts an actual readback status in its HDR or final-color category array. */
	void BuildingSpriteRenderer::RecordReadbackStatus(
		bool hdrPass,
		BuildingSpriteReadback::Status status) noexcept
	{
		if (hdrPass)
		{
			++diagnostics_.HdrReadbackStatusCounts[static_cast<std::size_t>(status)];
			return;
		}
		++diagnostics_.FinalReadbackStatusCounts[static_cast<std::size_t>(status)];
	}

	/** Records terminal evidence only after its accepted feedback value enters the FIFO. */
	void BuildingSpriteRenderer::RecordTerminalFeedback(
		CaptureFeedback::Outcome outcome,
		CaptureResult::Completion::Failure failure) noexcept
	{
		++diagnostics_.TerminalFeedbackOutcomeCounts[static_cast<std::size_t>(outcome)];
		if (outcome == CaptureFeedback::Outcome::Failed)
		{
			++diagnostics_.TerminalFailureCounts[static_cast<std::size_t>(failure)];
		}
		if (activeRequestLifetimeActive_)
		{
			const double lifetimeMs = std::chrono::duration<double, std::milli>(
				std::chrono::steady_clock::now() - activeRequestStartedAt_).count();
			diagnostics_.AcceptedRequestLifetime.Add(lifetimeMs);
		}
		activeRequestStartedAt_ = {};
		activeRequestLifetimeActive_ = false;
	}

	/** Times one existing Start invocation without changing when it is called. */
	bool BuildingSpriteRenderer::StartReadbackForDiagnostics(
		bool hdrPass,
		BuildingSpriteReadback& readback)
	{
		DurationScope durationScope(hdrPass
			? diagnostics_.HdrReadbackStart
			: diagnostics_.FinalReadbackStart);
		return _bindings.GetRenderTargetResource && readback.Start(Invoke(_bindings.GetRenderTargetResource, renderTarget_), _bindings.Readback);
	}

	/** Times and categorizes one existing nonblocking Advance invocation. */
	BuildingSpriteReadback::Status BuildingSpriteRenderer::AdvanceReadbackForDiagnostics(
		bool hdrPass,
		BuildingSpriteReadback& readback)
	{
		DurationScope durationScope(hdrPass
			? diagnostics_.HdrReadbackAdvance
			: diagnostics_.FinalReadbackAdvance);
		const BuildingSpriteReadback::Status status = readback.Advance();
		RecordReadbackStatus(hdrPass, status);
		return status;
	}

	/** Clears interval values and starts the next renderer-owned reporting window. */
	void BuildingSpriteRenderer::ResetDiagnosticsInterval() noexcept
	{
		diagnostics_ = {};
		diagnosticsIntervalStart_ = std::chrono::steady_clock::now();
	}

	/** Reports lifecycle progress using scalar state only; it never inspects a UObject. */
	void BuildingSpriteRenderer::ReportLifecycleDiagnostic(const char* event) const noexcept
	{
		MiniMapLib::Services::Logf(
			MiniMapLib::Services::Level::Debug,
			"MiniMap: capture_lifecycle event=%s state=%u substate=%u activeRequest=%u phase=%u readbackStarted=%u readbackRetired={hdr:%u final:%u} sceneSubmitted=%u fence=%u world=%u",
			event,
			static_cast<unsigned int>(capturerState_.load()),
			static_cast<unsigned int>(capturerSubState_),
			hasActiveRequest_ ? 1u : 0u,
			static_cast<unsigned int>(phase_),
			readbackStarted_ ? 1u : 0u,
			hdrReadback_.IsRetired() ? 1u : 0u,
			finalReadback_.IsRetired() ? 1u : 0u,
			sceneWorkSubmitted_ ? 1u : 0u,
			static_cast<unsigned int>(fencePurpose_),
			privateWorld_ != nullptr ? 1u : 0u);
	}

	/** Detects numeric work without retaining request or native-object history. */
	bool BuildingSpriteRenderer::HasDiagnosticsActivity() const noexcept
	{
		if (diagnostics_.AcceptedRequestLifetime.Samples || diagnostics_.ActiveAdvance.Samples ||
			diagnostics_.PrivateWorldPreparation.Samples || diagnostics_.SubjectPreparation.Samples ||
			diagnostics_.CaptureSceneSubmission.Samples || diagnostics_.HdrReadbackStart.Samples ||
			diagnostics_.HdrReadbackAdvance.Samples || diagnostics_.FinalReadbackStart.Samples ||
			diagnostics_.FinalReadbackAdvance.Samples || diagnostics_.HdrReadbackCompletion.Samples ||
			diagnostics_.FinalReadbackCompletion.Samples || diagnostics_.FinalCaptureProcessing.Samples ||
			diagnostics_.SpriteProcessing.Samples || diagnostics_.AdvanceRetirement.Samples ||
			diagnostics_.SubmittedSceneRetirement.Samples || diagnostics_.RequestResourceRetirement.Samples)
		{
			return true;
		}
		for (const auto count : diagnostics_.AcceptanceStatusCounts)
		{
			if (count != 0) return true;
		}
		for (const auto count : diagnostics_.CaptureSubmissionAttempts)
		{
			if (count != 0) return true;
		}
		for (const auto count : diagnostics_.CaptureSubmissionSuccesses)
		{
			if (count != 0) return true;
		}
		for (const auto count : diagnostics_.HdrReadbackStatusCounts)
		{
			if (count != 0) return true;
		}
		for (const auto count : diagnostics_.FinalReadbackStatusCounts)
		{
			if (count != 0) return true;
		}
		for (const auto count : diagnostics_.SpriteProcessingStatusCounts)
		{
			if (count != 0) return true;
		}
		for (const auto count : diagnostics_.TerminalFeedbackOutcomeCounts)
		{
			if (count != 0) return true;
		}
		for (const auto count : diagnostics_.TerminalFailureCounts)
		{
			if (count != 0) return true;
		}
		return false;
	}
#endif

	/** Requests one-time renderer initialization without creating lazy native resources. */
	bool BuildingSpriteRenderer::RequestInitialization() noexcept
	{
		if (!_bindings.IsComplete())
		{
			return false;
		}
		CapturerLifecycleState expected = CapturerLifecycleState::Load;
		if (capturerState_.compare_exchange_strong(expected, CapturerLifecycleState::Init))
		{
			return true;
		}
		return expected == CapturerLifecycleState::Init || expected == CapturerLifecycleState::Start;
	}

	/** Requests Start only after initialization or when the same Start is already pending. */
	bool BuildingSpriteRenderer::RequestStart() noexcept
	{
		CapturerLifecycleState requestedState = capturerState_.load();
		while (requestedState == CapturerLifecycleState::Init ||
			requestedState == CapturerLifecycleState::Start)
		{
			if (requestedState == CapturerLifecycleState::Start)
			{
				return true;
			}
			if (capturerState_.compare_exchange_weak(requestedState, CapturerLifecycleState::Start))
			{
				return true;
			}
		}
		return false;
	}

	/** Requests Stop without advancing native retirement on the caller. */
	void BuildingSpriteRenderer::RequestStop() noexcept
	{
		CapturerLifecycleState requestedState = capturerState_.load();
		while (requestedState != CapturerLifecycleState::Exit &&
			requestedState != CapturerLifecycleState::Load &&
			requestedState != CapturerLifecycleState::Stop)
		{
			if (capturerState_.compare_exchange_weak(requestedState, CapturerLifecycleState::Stop))
			{
				return;
			}
		}
	}

	/** Permanently requests Exit, which takes priority over Start and Stop requests. */
	void BuildingSpriteRenderer::RequestExit() noexcept
	{
		capturerState_.store(CapturerLifecycleState::Exit);
	}

	/** Processes one requested lifecycle transition on the Unreal game thread. */
	void BuildingSpriteRenderer::ProcessLifecycle()
	{
		if (!IsGameThread())
		{
			return;
		}
		AdvanceLifecycleState(capturerState_.load(), false);
	}

	/** Advances the existing requested Stop or Exit state using scoped native completion waits. */
	bool BuildingSpriteRenderer::RetireLifecycleSynchronously()
	{
		if (!IsGameThread())
		{
			return false;
		}
		const CapturerLifecycleState requestedState = capturerState_.load();
		if (requestedState == CapturerLifecycleState::Exit)
		{
			return AdvanceExitLifecycle(true) && IsExitComplete();
		}
		if (requestedState == CapturerLifecycleState::Stop)
		{
			return AdvanceStopLifecycle(true) && IsStopComplete();
		}
		return IsStopComplete();
	}

	/** Reports whether the lifecycle state indicates completed Stop cleanup. */
	bool BuildingSpriteRenderer::IsStopComplete() const noexcept
	{
		const CapturerLifecycleState requestedState = capturerState_.load();
		const bool inertLoad = requestedState == CapturerLifecycleState::Load &&
			capturerSubState_ == CapturerSubState::None && !hasActiveRequest_ && !privateWorld_ &&
			fencePurpose_ == FencePurpose::None;
		const bool completedStop = requestedState == CapturerLifecycleState::Init &&
			capturerSubState_ != CapturerSubState::StopReleasing &&
			capturerSubState_ != CapturerSubState::ExitCleanup;
		return (inertLoad || completedStop) && !hasActiveRequest_ && !sceneWorkSubmitted_ &&
			!readbackStarted_ && hdrReadback_.IsRetired() && finalReadback_.IsRetired() &&
			!privateWorld_ && !directionalLights_[0] && !directionalLights_[1] && !subjectActor_ &&
			!captureComponent_ && !renderTarget_ && !actorClass_ && fencePurpose_ == FencePurpose::None;
	}

	/** Requires permanent ExitReady state and release of every renderer-owned native resource. */
	bool BuildingSpriteRenderer::IsExitComplete() const noexcept
	{
		return capturerState_.load() == CapturerLifecycleState::Exit &&
			capturerSubState_ == CapturerSubState::ExitReady && !hasActiveRequest_ &&
			!sceneWorkSubmitted_ && !readbackStarted_ && hdrReadback_.IsRetired() &&
			finalReadback_.IsRetired() && !privateWorld_ && !directionalLights_[0] &&
			!directionalLights_[1] && !subjectActor_ && !captureComponent_ && !renderTarget_ &&
			!actorClass_ && fencePurpose_ == FencePurpose::None;
	}

	/** Keeps request admission closed until the active request has safely retired. */
	bool BuildingSpriteRenderer::AdvanceLifecycleState(
		CapturerLifecycleState requestedState,
		bool synchronous)
	{
		if (requestedState == CapturerLifecycleState::Load ||
			capturerSubState_ == CapturerSubState::ExitReady)
		{
			return requestedState == CapturerLifecycleState::Load || IsExitComplete();
		}
		if (requestedState == CapturerLifecycleState::Init)
		{
			capturerSubState_ = CapturerSubState::InitCompleted;
			return true;
		}
		if (requestedState == CapturerLifecycleState::Start)
		{
			AdvanceStartLifecycle();
			return true;
		}
		if (requestedState == CapturerLifecycleState::Stop)
		{
			return AdvanceStopLifecycle(synchronous);
		}
		return AdvanceExitLifecycle(synchronous);
	}

	/** Activates the persistent renderer after its one-time initialization state. */
	void BuildingSpriteRenderer::AdvanceStartLifecycle()
	{
		const bool restartingAfterStop = capturerSubState_ == CapturerSubState::StopCompleted;
		if (capturerSubState_ == CapturerSubState::None)
		{
			capturerSubState_ = CapturerSubState::InitCompleted;
		}
		if (capturerSubState_ == CapturerSubState::InitCompleted ||
			capturerSubState_ == CapturerSubState::StopCompleted)
		{
			capturerSubState_ = CapturerSubState::Active;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			if (restartingAfterStop)
			{
				ReportLifecycleDiagnostic("restart_initiated");
			}
#endif
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			ResetDiagnosticsInterval();
#endif
		}
	}

	/** Retires request work and the private world before acknowledging restartable Stop. */
	bool BuildingSpriteRenderer::AdvanceStopLifecycle(bool synchronous)
	{
		const bool firstStopAdvance = capturerSubState_ != CapturerSubState::StopReleasing;
		if (firstStopAdvance)
		{
			capturerSubState_ = CapturerSubState::StopReleasing;
		#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			ReportLifecycleDiagnostic("stop_requested");
		#endif
			if (hasActiveRequest_)
			{
				Cancel(activeRequest_.RequestIdentity);
			}
		}
		if (!AdvanceLifecycleRetirement(synchronous))
		{
		#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			if (firstStopAdvance)
			{
				ReportLifecycleDiagnostic("stop_deferred");
			}
		#endif
			return false;
		}
		if (!CleanupPersistentWorld(synchronous))
		{
		#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			if (firstStopAdvance)
			{
				ReportLifecycleDiagnostic("stop_deferred");
			}
		#endif
			return false;
		}
		if (!hasActiveRequest_)
		{
			capturerSubState_ = CapturerSubState::StopCompleted;
			CapturerLifecycleState expected = CapturerLifecycleState::Stop;
			capturerState_.compare_exchange_strong(expected, CapturerLifecycleState::Init);
		}
		return IsStopComplete();
	}

	/** Retires request ownership and releases persistent native objects for Exit. */
	bool BuildingSpriteRenderer::AdvanceExitLifecycle(bool synchronous)
	{
		if (capturerSubState_ != CapturerSubState::ExitCleanup)
		{
			capturerSubState_ = CapturerSubState::ExitCleanup;
			if (hasActiveRequest_)
			{
				Cancel(activeRequest_.RequestIdentity);
			}
		}
		if (!AdvanceLifecycleRetirement(synchronous))
		{
			return false;
		}
		if (!hasActiveRequest_ && CleanupPersistentWorld(synchronous))
		{
			capturerSubState_ = CapturerSubState::ExitReady;
		}
		return IsExitComplete();
	}

	/** Validates one request and moves it into the renderer's existing retained request state. */
	CaptureResult::Acceptance BuildingSpriteRenderer::AcceptOwned(CaptureRequest&& request)
	{
		CaptureResult::Acceptance acceptance;
		acceptance.Correlation = request.RequestIdentity;
		const CapturerLifecycleState lifecycleState = capturerState_.load();
		if (lifecycleState != CapturerLifecycleState::Start ||
			capturerSubState_ != CapturerSubState::Active || hasActiveRequest_ ||
			!sharedWorldUsable_)
		{
			const char* reason = lifecycleState != CapturerLifecycleState::Start ?
				"capturer is not in the Start state" :
				capturerSubState_ != CapturerSubState::Active ? "capturer is not active" :
				hasActiveRequest_ ? "another request is active" : "capture world is not usable";
			ReportCaptureOperationFailure("request admission", request.SpriteRequirement.Bytes(),
				request.RequestIdentity.RequestSequence, reason);
			acceptance.Result = CaptureResult::Acceptance::Status::RejectedUnavailable;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			RecordAcceptanceStatus(acceptance.Result);
#endif
			return acceptance;
		}
		std::string spriteFileName;
		if (!request.SpriteRequirement.TryGetFileName(spriteFileName))
		{
			acceptance.Result = CaptureResult::Acceptance::Status::RejectedInvalidRequest;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			RecordAcceptanceStatus(acceptance.Result);
#endif
			return acceptance;
		}
		if (request.RequestIdentity.RequestSequence == 0)
		{
			acceptance.Result = CaptureResult::Acceptance::Status::RejectedInvalidRequest;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			RecordAcceptanceStatus(acceptance.Result);
#endif
			return acceptance;
		}
		if (request.RequestIdentity.RequestSequence <= lastAcceptedRequestSequence_)
		{
			acceptance.Result = CaptureResult::Acceptance::Status::RejectedStaleRequest;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			RecordAcceptanceStatus(acceptance.Result);
#endif
			return acceptance;
		}
		RetainAcceptedRequest(std::move(request));
		acceptance.Result = CaptureResult::Acceptance::Status::Accepted;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		RecordAcceptanceStatus(acceptance.Result);
#endif
		return acceptance;
	}

	/** Moves one validated request into the existing private active slot and resets request state. */
	void BuildingSpriteRenderer::RetainAcceptedRequest(CaptureRequest&& request)
	{
		activeRequest_ = std::move(request);
		completion_ = {};
		pendingFailure_ = CaptureResult::Completion::Failure::None;
		completion_.Correlation = activeRequest_.RequestIdentity;
		completion_.Result = CaptureResult::Completion::Status::Pending;
		phase_ = Phase::PreparingWorld;
		hasActiveRequest_ = true;
		lastAcceptedRequestSequence_ = activeRequest_.RequestIdentity.RequestSequence;
		resultEligible_ = true;
		finalColorPassSubmitted_ = false;
		readbackStarted_ = false;
		hdrReadback_.ClearGpuCompletionAcknowledgement();
		finalReadback_.ClearGpuCompletionAcknowledgement();
		requestSceneRetirementFenceComplete_ = false;
		pendingPayload_.reset();
		hdrPixels_.clear();
		preparedIteration_ = 0;
		hdrWarmupIteration_ = 0;
		requestRetirementFenceComplete_ = false;
		captureComponentRegistered_ = false;
		captureComponentDestroyed_ = false;
		subjectActorDestroyed_ = false;
		actorDestroyFailed_ = false;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		activeRequestStartedAt_ = std::chrono::steady_clock::now();
		activeRequestLifetimeActive_ = true;
#endif
	}

	/** Advances active work or admits exactly one request without holding a queue lock in capture code. */
	void BuildingSpriteRenderer::AdvanceQueueDrivenCapture(
		Scheduling::SpriteRequestQueue& requestQueue,
		Scheduling::SpriteFeedbackQueue& feedbackQueue)
	{
		lifecycleFeedbackQueue_ = &feedbackQueue;
		if (!IsGameThread())
		{
			return;
		}
		if (capturerState_.load() != CapturerLifecycleState::Start ||
			capturerSubState_ != CapturerSubState::Active)
		{
			return;
		}
		if (hasActiveRequest_)
		{
			Advance();
			EmitTerminalFeedback(feedbackQueue);
			return;
		}
		if (!CanAdmitQueuedRequest())
		{
			return;
		}

		CaptureRequest request;
		if (!requestQueue.TryDequeue(request))
		{
			return;
		}

		const CaptureResult::Acceptance acceptance = AcceptOwned(std::move(request));
		if (acceptance.Result != CaptureResult::Acceptance::Status::Accepted)
		{
			EmitRejectedRequestFeedback(std::move(request), acceptance, feedbackQueue);
		}
	}

	/** Requires idle, game-thread admission with no outstanding native request retirement. */
	bool BuildingSpriteRenderer::CanAdmitQueuedRequest() const
	{
		return !hasActiveRequest_ && phase_ == Phase::Idle &&
			sharedWorldUsable_ &&
			!sceneWorkSubmitted_ && !readbackStarted_ &&
			fencePurpose_ == FencePurpose::None && hdrReadback_.IsRetired() && finalReadback_.IsRetired() &&
			!actorClass_ && !subjectActor_ && !captureComponent_ && !renderTarget_;
	}

	/** Converts a rejected dequeued request into one terminal owned feedback value.
	 * @param request Rejected request whose owned key and correlation enter the result.
	 * @param acceptance Existing reason the renderer did not retain the request.
	 * @param feedbackQueue Queue that takes ownership of the rejection result.
	 */
	void BuildingSpriteRenderer::EmitRejectedRequestFeedback(
		CaptureRequest&& request,
		const CaptureResult::Acceptance& acceptance,
		Scheduling::SpriteFeedbackQueue& feedbackQueue)
	{
		CaptureFeedback feedback;
		feedback.SpriteRequirement = std::move(request.SpriteRequirement);
		feedback.RequestIdentity = request.RequestIdentity;
		switch (acceptance.Result)
		{
		case CaptureResult::Acceptance::Status::RejectedStaleRequest:
			feedback.Result = CaptureFeedback::Outcome::Failed;
			feedback.Error = CaptureResult::Completion::Failure::StaleRequest;
			break;
		case CaptureResult::Acceptance::Status::RejectedUnavailable:
			feedback.Result = CaptureFeedback::Outcome::Failed;
			feedback.Error = CaptureResult::Completion::Failure::EngineOperationFailed;
			break;
		case CaptureResult::Acceptance::Status::RejectedInvalidRequest:
			feedback.Result = CaptureFeedback::Outcome::Failed;
			feedback.Error = CaptureResult::Completion::Failure::InvalidCapture;
			break;
		case CaptureResult::Acceptance::Status::Accepted:
			return;
		}
		feedbackQueue.Enqueue(std::move(feedback));
	}

	/** Advances world preparation, subject setup, or one admitted capture submission. */
	void BuildingSpriteRenderer::Advance()
	{
		if (!hasActiveRequest_ || !IsGameThread() || phase_ == Phase::Terminal)
		{
			return;
		}
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		DurationScope durationScope(diagnostics_.ActiveAdvance);
#endif
		if (phase_ == Phase::RetirementRequired)
		{
			AdvanceRetirement();
			return;
		}
		if (admittedServiceIterations_ == (std::numeric_limits<std::uint64_t>::max)())
		{
			ReportCaptureOperationFailure("capture service iteration", "iteration counter exhausted");
			FailRequest(CaptureResult::Completion::Failure::EngineOperationFailed);
			return;
		}
		++admittedServiceIterations_;
		AdvanceCurrentPhase();
	}

	/** Retries pre-submission cleanup and records cancellation or failure after release. */
	bool BuildingSpriteRenderer::AdvanceRetirement(bool synchronous)
	{
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		DurationScope durationScope(diagnostics_.AdvanceRetirement);
#endif
		if (sceneWorkSubmitted_ && !RetireSubmittedSceneBehindFence(synchronous))
		{
			return false;
		}
		if (!RetireRequestResources(synchronous))
		{
			return false;
		}
		completion_.Error = pendingFailure_;
		if (pendingFailure_ != CaptureResult::Completion::Failure::None)
		{
			completion_.Result = CaptureResult::Completion::Status::Failed;
		}
		else if (resultEligible_ && pendingPayload_)
		{
			completion_.Payload = std::move(pendingPayload_);
			completion_.Result = CaptureResult::Completion::Status::Completed;
		}
		else
		{
			completion_.Result = CaptureResult::Completion::Status::Cancelled;
		}
		phase_ = Phase::Terminal;
		return true;
	}

	/** Advances the current engine setup or asynchronous capture phase. */
	void BuildingSpriteRenderer::AdvanceCurrentPhase()
	{
		if (phase_ == Phase::PreparingWorld)
		{
			PreparePrivateWorld();
			return;
		}
		if (phase_ == Phase::PreparingSubject)
		{
			PrepareSubject();
			return;
		}
		if (phase_ == Phase::WaitingForHdrWarmup)
		{
			SubmitHdrWarmupWhenAdmitted();
			return;
		}
		if (phase_ == Phase::HdrWarmupSubmitted)
		{
			SubmitHdrCaptureAfterWarmup();
			return;
		}
		if (phase_ == Phase::WaitingForFinalColor)
		{
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			if (!SubmitCaptureSceneForPurpose(CaptureSubmissionPurpose::FinalColor))
#else
			if (!SubmitCaptureScene())
#endif
			{
				FailRequest(CaptureResult::Completion::Failure::EngineOperationFailed);
				return;
			}
			finalColorPassSubmitted_ = true;
			phase_ = Phase::AwaitingFinalReadback;
			return;
		}
		if (phase_ == Phase::AwaitingHdrReadback || phase_ == Phase::AwaitingFinalReadback)
		{
			AdvanceReadbackPhase();
		}
	}

	/** Cancels only the correlated request and keeps submitted resources until BM-07 retires them. */
	void BuildingSpriteRenderer::Cancel(CaptureRequest::Correlation correlation)
	{
		if (!hasActiveRequest_ ||
			correlation.RequestSequence != activeRequest_.RequestIdentity.RequestSequence)
		{
			return;
		}
		if (phase_ == Phase::Terminal)
		{
			resultEligible_ = false;
			if (completion_.Result == CaptureResult::Completion::Status::Completed)
			{
				completion_.Payload.reset();
				completion_.Result = CaptureResult::Completion::Status::Cancelled;
			}
			return;
		}
		resultEligible_ = false;
		pendingFailure_ = CaptureResult::Completion::Failure::None;
		pendingPayload_.reset();
		if (readbackStarted_)
		{
			BuildingSpriteReadback& readback = finalColorPassSubmitted_ ? finalReadback_ : hdrReadback_;
			readback.RequestDiscard();
		}
		if (sceneWorkSubmitted_)
		{
			phase_ = Phase::RetirementRequired;
			return;
		}
		if (RetireRequestResources())
		{
			completion_.Result = CaptureResult::Completion::Status::Cancelled;
			phase_ = Phase::Terminal;
		}
		else
		{
			phase_ = Phase::RetirementRequired;
		}
	}

	/** Advances active-request cancellation and reports terminal feedback through the existing FIFO. */
	bool BuildingSpriteRenderer::AdvanceLifecycleRetirement(bool synchronous)
	{
		if (!hasActiveRequest_)
		{
			return true;
		}
		if (synchronous)
		{
			if (phase_ != Phase::Terminal && phase_ != Phase::RetirementRequired)
			{
				Cancel(activeRequest_.RequestIdentity);
			}
			if (phase_ != Phase::Terminal && !AdvanceRetirement(true))
			{
				return false;
			}
		}
		else
		{
			Advance();
		}
		if (lifecycleFeedbackQueue_ != nullptr)
		{
			EmitTerminalFeedback(*lifecycleFeedbackQueue_);
		}
		if (synchronous && hasActiveRequest_ && phase_ == Phase::Terminal)
		{
			AcknowledgeCompletion(activeRequest_.RequestIdentity);
		}
		return !hasActiveRequest_;
	}

	/** Reports whether the matching terminal request and every native owner are safely retired. */
	bool BuildingSpriteRenderer::CanAcknowledgeCompletion(CaptureRequest::Correlation correlation) const
	{
		return hasActiveRequest_ && phase_ == Phase::Terminal &&
			completion_.Result != CaptureResult::Completion::Status::Pending &&
			correlation.RequestSequence == activeRequest_.RequestIdentity.RequestSequence &&
			correlation.RequestSequence == completion_.Correlation.RequestSequence &&
			!sceneWorkSubmitted_ && !readbackStarted_ && hdrReadback_.IsRetired() && finalReadback_.IsRetired() &&
			!subjectActor_ && !captureComponent_ && !renderTarget_ && !actorClass_ &&
			fencePurpose_ == FencePurpose::None;
	}

	/** Releases a fully retired terminal result after correlation and resource checks pass. */
	void BuildingSpriteRenderer::AcknowledgeCompletion(CaptureRequest::Correlation correlation)
	{
		if (!CanAcknowledgeCompletion(correlation))
		{
			return;
		}
		hdrReadback_.Reset();
		finalReadback_.Reset();
		hdrPixels_.clear();
		pendingPayload_.reset();
		hasActiveRequest_ = false;
		activeRequest_ = {};
		completion_ = {};
		phase_ = Phase::Idle;
	}

	/** Enqueues one terminal feedback value only after native request retirement is complete. */
	void BuildingSpriteRenderer::EmitTerminalFeedback(Scheduling::SpriteFeedbackQueue& feedbackQueue)
	{
		const CaptureRequest::Correlation correlation = activeRequest_.RequestIdentity;
		if (!CanAcknowledgeCompletion(correlation))
		{
			return;
		}

		CaptureFeedback feedback;
		feedback.SpriteRequirement = std::move(activeRequest_.SpriteRequirement);
		feedback.RequestIdentity = correlation;
		if (completion_.Result == CaptureResult::Completion::Status::Cancelled)
		{
			feedback.Result = CaptureFeedback::Outcome::Cancelled;
		}
		else if (completion_.Result == CaptureResult::Completion::Status::Failed)
		{
			feedback.Result = CaptureFeedback::Outcome::Failed;
			feedback.Error = completion_.Error;
		}
		else if (completion_.Result == CaptureResult::Completion::Status::Completed && !resultEligible_)
		{
			feedback.Result = CaptureFeedback::Outcome::Cancelled;
		}
		else if (completion_.Result == CaptureResult::Completion::Status::Completed && completion_.Payload)
		{
			feedback.Result = CaptureFeedback::Outcome::Succeeded;
			feedback.Payload = std::move(completion_.Payload);
		}
		else if (completion_.Result == CaptureResult::Completion::Status::Completed)
		{
			feedback.Result = CaptureFeedback::Outcome::Failed;
			feedback.Error = CaptureResult::Completion::Failure::InvalidCapture;
		}
		else
		{
			return;
		}

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		const CaptureFeedback::Outcome terminalOutcome = feedback.Result;
		const CaptureResult::Completion::Failure terminalFailure = feedback.Error;
#endif
		feedbackQueue.Enqueue(std::move(feedback));
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		RecordTerminalFeedback(terminalOutcome, terminalFailure);
#endif
		AcknowledgeCompletion(correlation);
	}

	/** Advances HDR cancellation or final-color setup only after BM-07 confirms retirement. */
	bool BuildingSpriteRenderer::AcknowledgeHdrPassRetirement(
		bool readbackWasSubmitted,
		bool readbackAndSceneRetired)
	{
		const bool hdrReadbackExpected = phase_ == Phase::AwaitingHdrReadback;
		if (!readbackAndSceneRetired || !sceneWorkSubmitted_ || !IsGameThread() ||
			(hdrReadbackExpected && !readbackWasSubmitted) ||
			(!hdrReadbackExpected && (phase_ != Phase::RetirementRequired || resultEligible_)))
		{
			ReportCaptureOperationFailure("HDR scene retirement acknowledgement",
				!readbackAndSceneRetired ? "readback and scene retirement were not confirmed" :
				!sceneWorkSubmitted_ ? "submitted scene ownership is absent" :
				!IsGameThread() ? "caller is not on the game thread" :
				hdrReadbackExpected && !readbackWasSubmitted ? "HDR readback submission was not confirmed" :
				"request phase does not permit HDR retirement acknowledgement");
			return false;
		}
		sceneWorkSubmitted_ = false;
		if (!resultEligible_)
		{
			if (!RetireRequestResources())
			{
				return false;
			}
			completion_.Result = CaptureResult::Completion::Status::Cancelled;
			phase_ = Phase::Terminal;
			return true;
		}
		const auto* nativeApi = &_bindings;
		if (!nativeApi || !nativeApi->InitializeRenderTarget)
		{
			ReportCaptureOperationFailure("final color capture configuration",
				"render target initialization binding is unavailable");
			FailRequest(CaptureResult::Completion::Failure::EngineOperationFailed);
			return false;
		}
		if (!ConfigureCapture(true))
		{
			FailRequest(CaptureResult::Completion::Failure::EngineOperationFailed);
			return false;
		}
		Invoke(nativeApi->InitializeRenderTarget, renderTarget_, 256, 256, 10, true);
		phase_ = Phase::WaitingForFinalColor;
		return true;
	}

	/** Converts the retained center and extent into owned capture-space XYZ bounds. */
	Visuals::SpriteCaptureBounds BuildingSpriteRenderer::GetCaptureBounds() const
	{
		return {
			{boundsCenter_[0] - boundsExtent_[0], boundsCenter_[1] - boundsExtent_[1], boundsCenter_[2] - boundsExtent_[2]},
			{boundsCenter_[0] + boundsExtent_[0], boundsCenter_[1] + boundsExtent_[1], boundsCenter_[2] + boundsExtent_[2]}};
	}

	/** Resolves and roots the generated class represented by the copied object path. */
	bool BuildingSpriteRenderer::ResolveAndRetainActorClass(std::string_view objectPath)
	{
		const auto reportFailure = [this, objectPath](const char* reason, bool includePath)
		{
			if (!includePath)
			{
				MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Warn,
					"MiniMap: capture subject unavailable reason=%s", reason);
				return;
			}
			const std::size_t pathLength = (std::min)(objectPath.size(), std::size_t(240));
			MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Warn,
				"MiniMap: capture subject unavailable reason=%s classPath='%.*s'%s",
				reason, static_cast<int>(pathLength), objectPath.data(),
				objectPath.size() > pathLength ? "..." : "");
		};

		std::wstring widePath;
		if (!ConvertObjectPath(objectPath, widePath))
		{
			reportFailure("InvalidClassPath", false);
			return false;
		}
		if (!IsGameThread())
		{
			reportFailure("WrongThread", true);
			return false;
		}
		if (!_bindings.FindResidentObject)
		{
			reportFailure("BlueprintGeneratedClassMetaUnavailable", true);
			return false;
		}

		void* blueprintGeneratedClassMetaObject = nullptr;
		constexpr wchar_t blueprintGeneratedClassMetaPath[] = L"/Script/Engine.BlueprintGeneratedClass";
		if (!Invoke(_bindings.FindResidentObject, nullptr, blueprintGeneratedClassMetaPath,
			false, &blueprintGeneratedClassMetaObject))
		{
			reportFailure("BlueprintGeneratedClassMetaUnavailable", true);
			return false;
		}
		void* foundClass = nullptr;
		if (!Invoke(_bindings.FindResidentObject, blueprintGeneratedClassMetaObject,
			widePath.c_str(), true, &foundClass) || !foundClass)
		{
			reportFailure("GeneratedClassLookupMiss", true);
			return false;
		}
		actorClass_ = reinterpret_cast<UClass*>(foundClass);
		if (!_bindings.RetainObject)
		{
			actorClass_ = nullptr;
			reportFailure("NativeRetainUnavailable", true);
			return false;
		}
		Invoke(_bindings.RetainObject, actorClass_);
		void* actorBaseClass = FindResidentClass(L"/Script/Engine.Actor");
		if (!actorBaseClass || !_bindings.IsClassChildOf ||
			!Invoke(_bindings.IsClassChildOf, actorClass_, actorBaseClass))
		{
			reportFailure("ClassNotActorDerived", true);
			return false;
		}
		return true;
	}

	/** Lazily creates, initializes, and retains the shared private world through individual host operations. */
	bool BuildingSpriteRenderer::CreatePrivateWorld()
	{
		const char* unavailableReason = !_bindings.IsAvailable ? "IsAvailable binding is unavailable" :
			!Invoke(_bindings.IsAvailable) ? "capture adapter reports unavailable" :
			!_bindings.CreateWorld ? "CreateWorld binding is unavailable" :
			!_bindings.InitializeWorld ? "InitializeWorld binding is unavailable" :
			!_bindings.UpdateWorldComponents ? "UpdateWorldComponents binding is unavailable" :
			!_bindings.CleanupWorld ? "CleanupWorld binding is unavailable" :
			!_bindings.RetainObject ? "RetainObject binding is unavailable" :
			!_bindings.ReleaseObject ? "ReleaseObject binding is unavailable" :
			!_bindings.ConstructRenderFence ? "ConstructRenderFence binding is unavailable" :
			!_bindings.BeginRenderFence ? "BeginRenderFence binding is unavailable" :
			!_bindings.PollRenderFence ? "PollRenderFence binding is unavailable" :
			!_bindings.DestroyRenderFence ? "DestroyRenderFence binding is unavailable" :
			!IsGameThread() ? "caller is not on the game thread" : nullptr;
		if (unavailableReason)
		{
			ReportCaptureOperationFailure("private capture world creation", unavailableReason);
			return false;
		}
		const BuildingWorldInitialization initializationValues{};
		UWorld* world = reinterpret_cast<UWorld*>(Invoke(_bindings.CreateWorld, 5, false, true, std::uintptr_t(0), false,
			5, initializationValues, true));
		if (!world)
		{
			ReportCaptureOperationFailure("private capture world creation", "UWorld::CreateWorld returned null");
			return false;
		}
		privateWorld_ = world;
		privateWorldCleaned_ = false;
		exitCleanupFenceComplete_ = false;
		Invoke(_bindings.RetainObject, privateWorld_);
		Invoke(_bindings.InitializeWorld, privateWorld_, initializationValues);
		Invoke(_bindings.UpdateWorldComponents, privateWorld_, false, false, nullptr);
		privateWorldInitialized_ = true;
		return true;
	}
	/** Creates the two shared lights once and waits asynchronously for their render state. */
	bool BuildingSpriteRenderer::EnsureLightingRigReady()
	{
		if (lightingRigReady_)
		{
			return true;
		}
		if (!lightingRigSetupStarted_)
		{
			lightingRigSetupStarted_ = true;
			if (!CreateDirectionalLight(0) || !CreateDirectionalLight(1) ||
				!StartFence(FencePurpose::LightingReadiness))
			{
				sharedWorldUsable_ = false;
				return false;
			}
			return true;
		}
		if (fencePurpose_ != FencePurpose::LightingReadiness)
		{
			return false;
		}
		if (!PollFence(FencePurpose::LightingReadiness))
		{
			return true;
		}
		lightingRigReady_ = true;
		sharedWorldUsable_ = true;
		return true;
	}

	/** Creates the requested actor through deferred spawn, finishes construction, and records bounds. */
	bool BuildingSpriteRenderer::SpawnSubjectAndAcquireBounds()
	{
		const auto reportFailure = [this](const char* reason)
		{
			const std::string_view objectPath = activeRequest_.SpriteRequirement.Bytes();
			const std::size_t pathLength = (std::min)(objectPath.size(), std::size_t(240));
			const char* pathText = objectPath.empty() ? "" : objectPath.data();
			MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Warn,
				"MiniMap: capture subject unavailable reason=%s classPath='%.*s'%s",
				reason, static_cast<int>(pathLength), pathText,
				objectPath.size() > pathLength ? "..." : "");
		};

		if (!privateWorld_)
		{
			reportFailure("PrivateWorldUnavailable");
			return false;
		}
		if (!actorClass_)
		{
			reportFailure("ClassNotActorDerived");
			return false;
		}
		if (!IsGameThread() || !_bindings.BeginDeferredActorSpawn)
		{
			reportFailure("WrongThread");
			return false;
		}
		const BuildingActorSpawnTransform transform{};
		AActor* deferredActor = reinterpret_cast<AActor*>(Invoke(_bindings.BeginDeferredActorSpawn,
			privateWorld_, actorClass_, transform, true, true));
		if (!deferredActor)
		{
			reportFailure("DeferredSpawnFailed");
			return false;
		}
		subjectActor_ = deferredActor;
		if (!_bindings.RetainObject)
		{
			reportFailure("NativeRetainUnavailable");
			return false;
		}
		Invoke(_bindings.RetainObject, subjectActor_);
		if (!_bindings.FinishActorSpawning ||
			Invoke(_bindings.FinishActorSpawning, subjectActor_, transform, true) != subjectActor_)
		{
			reportFailure("FinishSpawnFailed");
			return false;
		}
		return AcquireSubjectBounds();
	}

	/** Stores finite subject bounds reported by the host's actual visual representation. */
	bool BuildingSpriteRenderer::AcquireSubjectBounds()
	{
		if (!_bindings.GetActorBounds)
		{
			ReportCaptureOperationFailure("subject bounds acquisition", "GetActorBounds binding is unavailable");
			return false;
		}
		double center[3]{};
		double extent[3]{};
		if (!Invoke(_bindings.GetActorBounds, subjectActor_, center, extent))
		{
			return false;
		}
		const float orthographicWidth = float(2.0 * (std::max)(extent[0], extent[1]) * 1.1);
		const bool validBounds = std::isfinite(center[0]) && std::isfinite(center[1]) && std::isfinite(center[2]) &&
			std::isfinite(extent[0]) && std::isfinite(extent[1]) && std::isfinite(extent[2]) &&
			extent[0] > 0.0 && extent[1] > 0.0 && extent[2] >= 0.0 &&
			std::isfinite(center[2] + extent[2] + 1000.0) && std::isfinite(orthographicWidth) && orthographicWidth > 0.0f;
		if (!validBounds)
		{
			char reason[256]{};
			std::snprintf(reason, sizeof(reason),
				"invalid isolated actor bounds, center = (%.9g, %.9g, %.9g), extent = (%.9g, %.9g, %.9g), orthoWidth = %.9g, expected = finite center and positive XY extents",
				center[0], center[1], center[2], extent[0], extent[1], extent[2], static_cast<double>(orthographicWidth));
			ReportCaptureOperationFailure("ValidateSubjectBounds", reason);
			return false;
		}
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			boundsCenter_[axis] = center[axis];
			boundsExtent_[axis] = extent[axis];
		}
		return true;
	}
	/** Creates request-owned capture component and 256-square float target. */
	bool BuildingSpriteRenderer::CreateCaptureResources()
	{
		if (!g_captureFieldOffsets.IsValid)
		{
			ReportCaptureOperationFailure("capture resource creation", "capture field offsets are unavailable");
			return false;
		}
		UClass* captureClass = FindResidentClass(L"/Script/Engine.SceneCaptureComponent2D");
		UClass* targetClass = FindResidentClass(L"/Script/Engine.TextureRenderTarget2D");
		if (!captureClass || !targetClass)
		{
			ReportCaptureOperationFailure("capture resource creation",
				!captureClass ? "SceneCaptureComponent2D class is unavailable" : "TextureRenderTarget2D class is unavailable");
			return false;
		}
		captureComponent_ = reinterpret_cast<USceneCaptureComponent2D*>(
			CreateRetainedObject(captureClass, privateWorld_));
		renderTarget_ = reinterpret_cast<UTextureRenderTarget2D*>(
			CreateRetainedObject(targetClass, privateWorld_));
		if (!captureComponent_ || !renderTarget_ || !ConfigureCapture(false))
		{
			return false;
		}
		const auto* nativeApi = &_bindings;
		if (!nativeApi || !nativeApi->InitializeRenderTarget || !nativeApi->RegisterComponent || !nativeApi->SetWorldLocationAndRotation)
		{
			ReportCaptureOperationFailure("capture resource creation", "required render target or component binding is unavailable");
			return false;
		}
		Invoke(nativeApi->InitializeRenderTarget, renderTarget_, 256, 256, 10, true);
		*BuildingCaptureFieldAccess::Field<UTextureRenderTarget2D*>(captureComponent_,
			g_captureFieldOffsets.Properties[static_cast<std::size_t>(CaptureFieldOffsets::Property::TextureTarget)]) =
			renderTarget_;
		const double cameraLocation[3] =
		{
			boundsCenter_[0],
			boundsCenter_[1],
			boundsCenter_[2] + boundsExtent_[2] + 1000.0
		};
		const double cameraRotation[3] = {-90.0, -90.0, 0.0};
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		std::copy(std::begin(cameraLocation), std::end(cameraLocation), _diagnosticCaptureOrigin.begin());
		std::copy(std::begin(cameraRotation), std::end(cameraRotation), _diagnosticCaptureRotation.begin());
#endif
		Invoke(nativeApi->SetWorldLocationAndRotation, captureComponent_, cameraLocation,
			cameraRotation, false, nullptr, true);
		const auto captureBounds = GetCaptureBounds();
		MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Debug,
			"Building sprite capture geometry, blueprintPath = %.*s, captureOrigin = %.17g,%.17g,%.17g, visualBoundsCenter = %.17g,%.17g,%.17g, boundsMinimum = %.17g,%.17g,%.17g, boundsMaximum = %.17g,%.17g,%.17g, orthographicExtent = %.17g",
			static_cast<int>(activeRequest_.SpriteRequirement.Bytes().size()), activeRequest_.SpriteRequirement.Bytes().data(),
			cameraLocation[0], cameraLocation[1], cameraLocation[2],
			boundsCenter_[0], boundsCenter_[1], boundsCenter_[2],
			captureBounds.Minimum[0], captureBounds.Minimum[1], captureBounds.Minimum[2],
			captureBounds.Maximum[0], captureBounds.Maximum[1], captureBounds.Maximum[2],
			2.0 * (std::max)(boundsExtent_[0], boundsExtent_[1]) * 1.1);
		Invoke(nativeApi->RegisterComponent, captureComponent_, privateWorld_, nullptr);
		captureComponentRegistered_ = true;
		return true;
	}

	/** Applies HDR inverse-opacity or final display-color capture settings and show flags. */
	bool BuildingSpriteRenderer::ConfigureCapture(bool finalColor)
	{
		if (!g_captureFieldOffsets.IsValid || !captureComponent_ || !renderTarget_)
		{
			ReportCaptureOperationFailure("capture component configuration",
				!g_captureFieldOffsets.IsValid ? "capture field offsets are unavailable" :
				!captureComponent_ ? "capture component is unavailable" : "render target is unavailable");
			return false;
		}
		ConfigureCaptureBaseSettings(finalColor);
		ConfigureCaptureViewSettings();
		return ConfigureShowFlagsAndTarget(finalColor);
	}

	/** Applies base capture values and packed flags in their established setup order. */
	void BuildingSpriteRenderer::ConfigureCaptureBaseSettings(bool finalColor)
	{
		const auto propertyOffset = [](CaptureFieldOffsets::Property property)
		{
			return g_captureFieldOffsets.Properties[static_cast<std::size_t>(property)];
		};
		const auto bit = [&](void* object,
			CaptureFieldOffsets::BitField field, bool value)
		{
			const auto& resolved = g_captureFieldOffsets.BitFields[static_cast<std::size_t>(field)];
			int32_t offset = resolved.Offset;
			if (field == CaptureFieldOffsets::BitField::TickCanEverTick)
			{
				offset += propertyOffset(CaptureFieldOffsets::Property::PrimaryComponentTick);
			}
			BuildingCaptureFieldAccess::SetBit(object, offset, resolved.Mask, value);
		};
		bit(captureComponent_, CaptureFieldOffsets::BitField::TickCanEverTick, false);
		bit(captureComponent_, CaptureFieldOffsets::BitField::Replicates, false);
		bit(captureComponent_, CaptureFieldOffsets::BitField::AutoActivate, false);
		bit(captureComponent_, CaptureFieldOffsets::BitField::CanEverAffectNavigation, false);
		bit(captureComponent_, CaptureFieldOffsets::BitField::CaptureEveryFrame, false);
		bit(captureComponent_, CaptureFieldOffsets::BitField::CaptureOnMovement, false);
		*BuildingCaptureFieldAccess::Field<bool>(captureComponent_,
			propertyOffset(CaptureFieldOffsets::Property::AlwaysPersistRenderingState)) = false;
		*BuildingCaptureFieldAccess::Field<bool>(captureComponent_,
			propertyOffset(CaptureFieldOffsets::Property::UseRayTracingIfEnabled)) = false;
		*BuildingCaptureFieldAccess::Field<std::uint8_t>(captureComponent_,
			propertyOffset(CaptureFieldOffsets::Property::ProjectionType)) = 1;
		*BuildingCaptureFieldAccess::Field<std::uint8_t>(captureComponent_,
			propertyOffset(CaptureFieldOffsets::Property::PrimitiveRenderMode)) =
			1;
		*BuildingCaptureFieldAccess::Field<std::uint8_t>(captureComponent_,
			propertyOffset(CaptureFieldOffsets::Property::CaptureSource)) = finalColor
			? 2
			: 0;
		*BuildingCaptureFieldAccess::Field<std::uint8_t>(captureComponent_,
			propertyOffset(CaptureFieldOffsets::Property::CompositeMode)) =
			0;
		*BuildingCaptureFieldAccess::Field<float>(captureComponent_, propertyOffset(CaptureFieldOffsets::Property::OrthoWidth)) =
			float(2.0 * (std::max)(boundsExtent_[0], boundsExtent_[1]) * 1.1);
		*BuildingCaptureFieldAccess::Field<bool>(captureComponent_,
			propertyOffset(CaptureFieldOffsets::Property::AutoCalculateOrthoPlanes)) = true;
		*BuildingCaptureFieldAccess::Field<bool>(captureComponent_,
			propertyOffset(CaptureFieldOffsets::Property::UpdateOrthoPlanes)) = true;
		*BuildingCaptureFieldAccess::Field<bool>(captureComponent_,
			propertyOffset(CaptureFieldOffsets::Property::UseCameraHeightAsViewTarget)) = false;
	}

	/** Applies the remaining view isolation and post-processing capture settings. */
	void BuildingSpriteRenderer::ConfigureCaptureViewSettings()
	{
		const auto propertyOffset = [](CaptureFieldOffsets::Property property)
		{
			return g_captureFieldOffsets.Properties[static_cast<std::size_t>(property)];
		};
		const auto bit = [this](CaptureFieldOffsets::BitField field, bool value)
		{
			const auto& resolved = g_captureFieldOffsets.BitFields[static_cast<std::size_t>(field)];
			BuildingCaptureFieldAccess::SetBit(captureComponent_, resolved.Offset, resolved.Mask, value);
		};
		bit(CaptureFieldOffsets::BitField::MainViewFamily, false);
		bit(CaptureFieldOffsets::BitField::MainViewResolution, false);
		bit(CaptureFieldOffsets::BitField::MainViewCamera, false);
		bit(CaptureFieldOffsets::BitField::InheritMainViewCameraPostProcessSettings, false);
		*BuildingCaptureFieldAccess::Field<bool>(captureComponent_,
			propertyOffset(CaptureFieldOffsets::Property::EnableOrthographicTiling)) = false;
		*BuildingCaptureFieldAccess::Field<bool>(captureComponent_,
			propertyOffset(CaptureFieldOffsets::Property::RenderInMainRenderer)) = false;
		*BuildingCaptureFieldAccess::Field<float>(captureComponent_,
			propertyOffset(CaptureFieldOffsets::Property::PostProcessBlendWeight)) = 0.0f;
		*BuildingCaptureFieldAccess::Field<bool>(captureComponent_,
			propertyOffset(CaptureFieldOffsets::Property::EnableClipPlane)) = false;
		*BuildingCaptureFieldAccess::Field<bool>(captureComponent_,
			propertyOffset(CaptureFieldOffsets::Property::UseCustomProjectionMatrix)) = false;
	}

	/** Keeps the existing wrapper name while retiring only request-owned resources. */
	bool BuildingSpriteRenderer::RetireWithoutSubmittedScene()
	{
		return RetireRequestResources();
	}

	/** Unregisters and destroys the actor/capture resources for the active request. */
	bool BuildingSpriteRenderer::DestroyRequestContents()
	{
		const auto* nativeApi = &_bindings;
		if (captureComponent_ && captureComponentRegistered_)
		{
			if (!nativeApi || !nativeApi->UnregisterComponent)
			{
				ReportCaptureOperationFailure("capture component unregistration",
					"UnregisterComponent binding is unavailable");
				return false;
			}
			Invoke(nativeApi->UnregisterComponent, captureComponent_);
			captureComponentRegistered_ = false;
		}
		if (captureComponent_ && !captureComponentDestroyed_)
		{
			if (!DestroyComponent(captureComponent_)) return false;
			captureComponentDestroyed_ = true;
		}
		if (subjectActor_ && !subjectActorDestroyed_)
		{
			if (!DestroyActor(subjectActor_)) return false;
			subjectActorDestroyed_ = true;
		}
		return true;
	}

	/** Retires request owners behind a fence without destroying the shared world or lights. */
	bool BuildingSpriteRenderer::RetireRequestResources(bool synchronous)
	{
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		DurationScope durationScope(diagnostics_.RequestResourceRetirement);
#endif
		if (sceneWorkSubmitted_ || !IsGameThread()) return false;
		if (fencePurpose_ == FencePurpose::LightingReadiness)
		{
			const bool fenceComplete = synchronous
				? WaitFence(FencePurpose::LightingReadiness)
				: PollFence(FencePurpose::LightingReadiness);
			if (!fenceComplete) return false;
			lightingRigReady_ = true;
		}
		if (fencePurpose_ != FencePurpose::None && fencePurpose_ != FencePurpose::RequestRetirement)
		{
			return false;
		}
		if (!DestroyRequestContents()) return false;
		const bool requestRenderResources = subjectActor_ || captureComponent_ || renderTarget_;
		if (requestRenderResources && !requestRetirementFenceComplete_)
		{
			if (fencePurpose_ == FencePurpose::None && !StartFence(FencePurpose::RequestRetirement)) return false;
			const bool fenceComplete = synchronous
				? WaitFence(FencePurpose::RequestRetirement)
				: PollFence(FencePurpose::RequestRetirement);
			if (!fenceComplete) return false;
			requestRetirementFenceComplete_ = true;
		}
		return ReleaseRequestRoots();
	}

	/** Releases request-specific retained objects after their fence and owner teardown. */
	bool BuildingSpriteRenderer::ReleaseRequestRoots()
	{
		if (!ReleaseObject(renderTarget_)) return false;
		renderTarget_ = nullptr;
		if (!ReleaseObject(captureComponent_)) return false;
		captureComponent_ = nullptr;
		if (!ReleaseObject(subjectActor_)) return false;
		subjectActor_ = nullptr;
		if (!ReleaseObject(actorClass_)) return false;
		actorClass_ = nullptr;
		return true;
	}

	/** Constructs and inserts one purpose-tagged render fence using existing host binding callbacks. */
	bool BuildingSpriteRenderer::StartFence(FencePurpose purpose)
	{
		const auto* nativeApi = &_bindings;
		if (purpose == FencePurpose::None || fencePurpose_ != FencePurpose::None || !nativeApi ||
			!nativeApi->ConstructRenderFence || !nativeApi->BeginRenderFence || !IsGameThread())
		{
			ReportCaptureOperationFailure("render fence submission",
				purpose == FencePurpose::None ? "fence purpose is not selected" :
				fencePurpose_ != FencePurpose::None ? "another render fence is still owned" :
				!nativeApi->ConstructRenderFence ? "ConstructRenderFence binding is unavailable" :
				!nativeApi->BeginRenderFence ? "BeginRenderFence binding is unavailable" :
				"caller is not on the game thread");
			return false;
		}
		fencePurpose_ = purpose;
		Invoke(nativeApi->ConstructRenderFence, retirementFenceStorage_);
		Invoke(nativeApi->BeginRenderFence, retirementFenceStorage_, 1);
		return true;
	}

	/** Polls without blocking and destroys the fence only after its ordered work completes. */
	bool BuildingSpriteRenderer::PollFence(FencePurpose purpose)
	{
		const auto* nativeApi = &_bindings;
		if (purpose == FencePurpose::None || fencePurpose_ != purpose || !nativeApi ||
			!nativeApi->PollRenderFence || !nativeApi->DestroyRenderFence || !IsGameThread())
		{
			ReportCaptureOperationFailure("render fence poll",
				purpose == FencePurpose::None ? "fence purpose is not selected" :
				fencePurpose_ != purpose ? "owned fence purpose does not match the requested purpose" :
				!nativeApi->PollRenderFence ? "PollRenderFence binding is unavailable" :
				!nativeApi->DestroyRenderFence ? "DestroyRenderFence binding is unavailable" :
				"caller is not on the game thread");
			return false;
		}
		if (!Invoke(nativeApi->PollRenderFence, retirementFenceStorage_)) return false;
		Invoke(nativeApi->DestroyRenderFence, retirementFenceStorage_);
		fencePurpose_ = FencePurpose::None;
		return true;
	}

	/** Waits for the existing RHI-thread fence and consumes its ordinary completion receipt. */
	bool BuildingSpriteRenderer::WaitFence(FencePurpose purpose)
	{
		const auto* nativeApi = &_bindings;
		if (purpose == FencePurpose::None || fencePurpose_ != purpose || !nativeApi ||
			!nativeApi->WaitRenderFence || !IsGameThread())
		{
			ReportCaptureOperationFailure("render fence wait",
				purpose == FencePurpose::None ? "fence purpose is not selected" :
				fencePurpose_ != purpose ? "owned fence purpose does not match the requested purpose" :
				!nativeApi->WaitRenderFence ? "WaitRenderFence binding is unavailable" :
				"caller is not on the game thread");
			return false;
		}
		Invoke(nativeApi->WaitRenderFence, retirementFenceStorage_, false);
		return PollFence(purpose);
	}

	/** Releases one retained UObject after its dependent Unreal operation has completed. */
	bool BuildingSpriteRenderer::ReleaseObject(void* object)
	{
		if (!object)
		{
			return true;
		}
		const auto* nativeApi = &_bindings;
		if (!nativeApi || !nativeApi->ReleaseObject || !IsGameThread())
		{
			ReportCaptureOperationFailure("native object release",
				!nativeApi ? "native binding table is unavailable" :
				!nativeApi->ReleaseObject ? "ReleaseObject binding is unavailable" :
				"caller is not on the game thread");
			return false;
		}
		Invoke(nativeApi->ReleaseObject, object);
		return true;
	}

	/** Checks that existing host bindings are initialized on the Unreal game thread. */
	bool BuildingSpriteRenderer::IsGameThread() const
	{
		const auto* nativeApi = &_bindings;
		return (_bindings.IsAvailable && Invoke(_bindings.IsAvailable)) && nativeApi && nativeApi->IsGameThread &&
			Invoke(nativeApi->IsGameThread);
	}

	/** Converts a copied UTF-8 path without retaining caller storage or accepting embedded NULs. */
	bool BuildingSpriteRenderer::ConvertObjectPath(std::string_view objectPath, std::wstring& widePath) const
	{
		if (objectPath.empty() || objectPath.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()) ||
			objectPath.find('\0') != std::string_view::npos)
		{
			return false;
		}
		const int inputLength = static_cast<int>(objectPath.size());
		const int wideLength = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, objectPath.data(), inputLength, nullptr, 0);
		if (wideLength <= 0)
		{
			return false;
		}
		widePath.resize(static_cast<std::size_t>(wideLength));
		return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, objectPath.data(), inputLength,
			widePath.data(), wideLength) == wideLength;
	}

	/** Finds a resident class through the existing typed object lookup; it never loads or scans. */
	UClass* BuildingSpriteRenderer::FindResidentClass(std::wstring_view objectPath) const
	{
		if (objectPath.empty() || !IsGameThread() || !_bindings.FindResidentObject)
		{
			return nullptr;
		}
		void* classMetaObject = nullptr;
		constexpr wchar_t classMetaPath[] = L"/Script/CoreUObject.Class";
		if (!Invoke(_bindings.FindResidentObject, nullptr, classMetaPath, false, &classMetaObject))
		{
			return nullptr;
		}
		const std::wstring ownedPath(objectPath);
		void* foundClass = nullptr;
		if (!Invoke(_bindings.FindResidentObject, classMetaObject, ownedPath.c_str(), true, &foundClass))
		{
			return nullptr;
		}
		return reinterpret_cast<UClass*>(foundClass);
	}

	/** Creates and retains an object using the existing individual native spawn and root operations. */
	UObject* BuildingSpriteRenderer::CreateRetainedObject(UClass* objectClass, void* outer)
	{
		if (!objectClass)
		{
			return nullptr;
		}
		if (!outer || !_bindings.SpawnObject || !_bindings.SetObjectFlags || !_bindings.RetainObject)
		{
			ReportCaptureOperationFailure("native object creation",
				!outer ? "native object outer is unavailable" :
				!_bindings.SpawnObject ? "SpawnObject binding is unavailable" :
				!_bindings.SetObjectFlags ? "SetObjectFlags binding is unavailable" :
				"RetainObject binding is unavailable");
			return nullptr;
		}
		void* object = Invoke(_bindings.SpawnObject, objectClass, outer);
		if (!object)
		{
			ReportCaptureOperationFailure("native object creation", "SpawnObject returned null");
			return nullptr;
		}
		Invoke(_bindings.SetObjectFlags, object, 0x40);
		Invoke(_bindings.RetainObject, object);
		return reinterpret_cast<UObject*>(object);
	}
	/** Creates one configured directional key/fill light and registers it to the private world. */
	bool BuildingSpriteRenderer::CreateDirectionalLight(std::size_t lightIndex)
	{
		if (lightIndex >= directionalLights_.size() || !privateWorld_ || !IsGameThread())
		{
			ReportCaptureOperationFailure("directional light creation",
				lightIndex >= directionalLights_.size() ? "light index is outside the configured rig" :
				!privateWorld_ ? "private capture world is unavailable" : "caller is not on the game thread");
			return false;
		}
		UClass* lightClass = FindResidentClass(L"/Script/Engine.DirectionalLightComponent");
		if (!lightClass)
		{
			ReportCaptureOperationFailure("directional light class resolution",
				"/Script/Engine.DirectionalLightComponent was not resident");
			return false;
		}
		void* object = CreateRetainedObject(lightClass, privateWorld_);
		directionalLights_[lightIndex] = reinterpret_cast<UDirectionalLightComponent*>(object);
		directionalLightRegistered_[lightIndex] = false;
		directionalLightDestroyed_[lightIndex] = false;
		if (!object)
		{
			return false;
		}
		if (!ConfigureDirectionalLight(lightIndex))
		{
			ReportCaptureOperationFailure("directional light creation", "directional light configuration failed");
			return false;
		}
		const auto* nativeApi = &_bindings;
		if (!nativeApi || !nativeApi->RegisterComponent)
		{
			ReportCaptureOperationFailure("directional light registration", "RegisterComponent binding is unavailable");
			return false;
		}
		Invoke(nativeApi->RegisterComponent, directionalLights_[lightIndex], privateWorld_, nullptr);
		directionalLightRegistered_[lightIndex] = true;
		return true;
	}

	/** Unregisters and destroys one persistent light while retaining its root for fence retirement. */
	bool BuildingSpriteRenderer::DestroyDirectionalLight(std::size_t lightIndex)
	{
		if (lightIndex >= directionalLights_.size() || !directionalLights_[lightIndex] ||
			directionalLightDestroyed_[lightIndex])
		{
			return true;
		}
		const auto* nativeApi = &_bindings;
		if (!nativeApi || !nativeApi->UnregisterComponent || !IsGameThread())
		{
			ReportCaptureOperationFailure("directional light unregistration",
				lightIndex >= directionalLights_.size() ? "light index is outside the configured rig" :
				!nativeApi ? "native binding table is unavailable" :
				!nativeApi->UnregisterComponent ? "UnregisterComponent binding is unavailable" :
				"caller is not on the game thread");
			return false;
		}
		if (directionalLightRegistered_[lightIndex])
		{
			Invoke(nativeApi->UnregisterComponent, directionalLights_[lightIndex]);
			directionalLightRegistered_[lightIndex] = false;
		}
		if (!DestroyComponent(directionalLights_[lightIndex]))
		{
			return false;
		}
		directionalLightDestroyed_[lightIndex] = true;
		return true;
	}

	/** Releases the shared lighting rig and private world only after request retirement. */
	bool BuildingSpriteRenderer::CleanupPersistentWorld(bool synchronous)
	{
		if (!IsGameThread())
		{
			ReportCaptureOperationFailure("private capture world cleanup", "caller is not on the game thread");
			return false;
		}
		for (std::size_t lightIndex = 0; lightIndex < directionalLights_.size(); ++lightIndex)
		{
			if (!DestroyDirectionalLight(lightIndex))
			{
				return false;
			}
		}
		if (privateWorld_ && !exitCleanupFenceComplete_)
		{
			if (fencePurpose_ == FencePurpose::None && !StartFence(FencePurpose::RequestRetirement))
			{
				return false;
			}
			const bool fenceComplete = synchronous
				? WaitFence(FencePurpose::RequestRetirement)
				: PollFence(FencePurpose::RequestRetirement);
			if (!fenceComplete)
			{
				return false;
			}
			exitCleanupFenceComplete_ = true;
		}
		return ReleasePersistentWorldRoots();
	}

	/** Releases retained light roots and cleans the private-world root in dependency order. */
	bool BuildingSpriteRenderer::ReleasePersistentWorldRoots()
	{
		if (!ReleaseDirectionalLightRoots())
		{
			return false;
		}
		if (privateWorld_ && !privateWorldCleaned_)
		{
			const auto* nativeApi = &_bindings;
			if (!nativeApi || !nativeApi->CleanupWorld)
			{
				return false;
			}
			Invoke(nativeApi->CleanupWorld, privateWorld_, true, true, 0);
			privateWorldCleaned_ = true;
		#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			ReportLifecycleDiagnostic("world_cleanup_requested");
		#endif
		}
		if (!ReleaseObject(privateWorld_))
		{
			return false;
		}
		privateWorld_ = nullptr;
		privateWorldInitialized_ = false;
		lightingRigSetupStarted_ = false;
		lightingRigReady_ = false;
		sharedWorldUsable_ = true;
		return true;
	}

	/** Releases each light root after component destruction has completed. */
	bool BuildingSpriteRenderer::ReleaseDirectionalLightRoots()
	{
		for (std::size_t lightIndex = 0; lightIndex < directionalLights_.size(); ++lightIndex)
		{
			if (!ReleaseObject(reinterpret_cast<UObject*>(directionalLights_[lightIndex])))
			{
				return false;
			}
			directionalLights_[lightIndex] = nullptr;
		}
		return true;
	}

	/** Applies each resolved packed flag while preserving neighboring bits. */
	void BuildingSpriteRenderer::ConfigureDirectionalLightFlags(
		UDirectionalLightComponent* light,
		bool key)
	{
		const auto setBit = [](void* object,
			CaptureFieldOffsets::BitField field, bool value)
		{
			const auto& resolved = g_captureFieldOffsets.BitFields[static_cast<std::size_t>(field)];
			int32_t offset = resolved.Offset;
			if (field == CaptureFieldOffsets::BitField::TickCanEverTick)
			{
				offset += g_captureFieldOffsets.Properties[
					static_cast<std::size_t>(CaptureFieldOffsets::Property::PrimaryComponentTick)];
			}
			BuildingCaptureFieldAccess::SetBit(object, offset, resolved.Mask, value);
		};
		setBit(light, CaptureFieldOffsets::BitField::TickCanEverTick, false);
		setBit(light, CaptureFieldOffsets::BitField::Replicates, false);
		setBit(light, CaptureFieldOffsets::BitField::AutoActivate, false);
		setBit(light, CaptureFieldOffsets::BitField::CanEverAffectNavigation, false);
		setBit(light, CaptureFieldOffsets::BitField::UseTemperature, false);
		setBit(light, CaptureFieldOffsets::BitField::AffectsWorld, true);
		setBit(light, CaptureFieldOffsets::BitField::CastShadows, key);
		setBit(light, CaptureFieldOffsets::BitField::CastStaticShadows, false);
		setBit(light, CaptureFieldOffsets::BitField::CastDynamicShadows, key);
		setBit(light, CaptureFieldOffsets::BitField::AffectTranslucentLighting, true);
		setBit(light, CaptureFieldOffsets::BitField::AtmosphereSunLight, false);
		setBit(light, CaptureFieldOffsets::BitField::PerPixelAtmosphereTransmittance, false);
		setBit(light, CaptureFieldOffsets::BitField::CastCloudShadows, false);
		setBit(light, CaptureFieldOffsets::BitField::CastShadowsOnClouds, false);
		setBit(light, CaptureFieldOffsets::BitField::CastShadowsOnAtmosphere, false);
	}

	/** Applies the demonstrated key/fill direction, intensity, color, and shadow settings. */
	bool BuildingSpriteRenderer::ConfigureDirectionalLight(std::size_t lightIndex)
	{
		if (lightIndex >= directionalLights_.size() || !directionalLights_[lightIndex])
		{
			return false;
		}
		const bool key = lightIndex == 0;
		auto* light = directionalLights_[lightIndex];
		if (!_bindings.SetWorldLocationAndRotation)
		{
			ReportCaptureOperationFailure("directional light configuration",
				"SetWorldLocationAndRotation binding is unavailable");
			return false;
		}
		if (!g_captureFieldOffsets.IsValid)
		{
			ReportCaptureOperationFailure("directional light configuration", "capture field offsets are unavailable");
			return false;
		}
		const auto propertyOffset = [](CaptureFieldOffsets::Property property)
		{
			return g_captureFieldOffsets.Properties[static_cast<std::size_t>(property)];
		};
		ConfigureDirectionalLightFlags(light, key);
		*BuildingCaptureFieldAccess::Field<std::uint8_t>(light,
			propertyOffset(CaptureFieldOffsets::Property::Mobility)) = 2;
		*BuildingCaptureFieldAccess::Field<float>(light,
			propertyOffset(CaptureFieldOffsets::Property::Intensity)) = key ? 6.0f : 2.0f;
		BuildingColor* lightColor = BuildingCaptureFieldAccess::Field<BuildingColor>(light,
			propertyOffset(CaptureFieldOffsets::Property::LightColor));
		lightColor->R = key ? 255 : 238;
		lightColor->G = key ? 248 : 245;
		lightColor->B = key ? 240 : 255;
		lightColor->A = 255;
		*BuildingCaptureFieldAccess::Field<float>(light,
			propertyOffset(CaptureFieldOffsets::Property::LightSourceAngle)) = key ? 3.0f : 6.0f;
		*BuildingCaptureFieldAccess::Field<int32_t>(light,
			propertyOffset(CaptureFieldOffsets::Property::ForwardShadingPriority)) = key ? 1 : 0;
		const double lightLocation[3] = {0.0, 0.0, 0.0};
		const double lightRotation[3] = {key ? -55.0 : -35.0, key ? -45.0 : 135.0, 0.0};
		Invoke(_bindings.SetWorldLocationAndRotation, light, lightLocation,
			lightRotation, false, nullptr, true);
		return true;
	}

	/** Submits HDR C0, which warms the capture scene before the later C10 submission. */
	void BuildingSpriteRenderer::SubmitHdrWarmupWhenAdmitted()
	{
		if (admittedServiceIterations_ <= preparedIteration_)
		{
			return;
		}
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		if (!SubmitCaptureSceneForPurpose(CaptureSubmissionPurpose::HdrWarmup))
#else
		if (!SubmitCaptureScene())
#endif
		{
			FailRequest(CaptureResult::Completion::Failure::EngineOperationFailed);
			return;
		}
		hdrWarmupIteration_ = admittedServiceIterations_;
		phase_ = Phase::HdrWarmupSubmitted;
	}

	/** Submits HDR C10 after ten later admitted service iterations and waits for asynchronous readback. */
	void BuildingSpriteRenderer::SubmitHdrCaptureAfterWarmup()
	{
		if (admittedServiceIterations_ - hdrWarmupIteration_ < 10)
		{
			return;
		}
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		if (!SubmitCaptureSceneForPurpose(CaptureSubmissionPurpose::HdrCapture))
#else
		if (!SubmitCaptureScene())
#endif
		{
			FailRequest(CaptureResult::Completion::Failure::EngineOperationFailed);
			return;
		}
		phase_ = Phase::AwaitingHdrReadback;
	}

	/** Starts or advances one readback and forwards pixels only after native retirement. */
	void BuildingSpriteRenderer::AdvanceReadbackPhase()
	{
		const bool hdrPass = phase_ == Phase::AwaitingHdrReadback;
		BuildingSpriteReadback& readback = hdrPass ? hdrReadback_ : finalReadback_;
		if (!readbackStarted_)
		{
			const char* startFailureReason = !sceneWorkSubmitted_ ? "no scene submission is owned" :
				!renderTarget_ ? "render target is unavailable" :
				!_bindings.GetRenderTargetResource ? "GetRenderTargetResource binding is unavailable" : nullptr;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			if (!sceneWorkSubmitted_ || !renderTarget_ ||
				!StartReadbackForDiagnostics(hdrPass, readback))
#else
			if (!sceneWorkSubmitted_ || !renderTarget_ || !_bindings.GetRenderTargetResource || !readback.Start(Invoke(_bindings.GetRenderTargetResource, renderTarget_), _bindings.Readback))
#endif
			{
				ReportCaptureOperationFailure(hdrPass ? "HDR readback start" : "final color readback start",
					startFailureReason ? startFailureReason : "BuildingSpriteReadback::Start returned false");
				FailRequest(CaptureResult::Completion::Failure::ReadbackFailed);
				return;
			}
			readbackStarted_ = true;
		}
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		const BuildingSpriteReadback::Status status =
			AdvanceReadbackForDiagnostics(hdrPass, readback);
#else
		const BuildingSpriteReadback::Status status = readback.Advance();
#endif
		if (status == BuildingSpriteReadback::Status::Pending || !readback.IsRetired())
		{
			return;
		}
		if (status != BuildingSpriteReadback::Status::Complete)
		{
			ReportCaptureOperationFailure(hdrPass ? "HDR readback advance" : "final color readback advance",
				"BuildingSpriteReadback returned Failed");
			RetireFailedReadback(readback);
			return;
		}
		if (hdrPass)
		{
			CompleteHdrReadback();
			return;
		}
		CompleteFinalReadback();
	}

	/** Retires an unsuccessful pass only when the backend proves its resources are safe. */
	void BuildingSpriteRenderer::RetireFailedReadback(BuildingSpriteReadback& readback)
	{
		if (!readback.HasGpuCompletionAcknowledgement() && !readback.CanRetryBeforeSubmission())
		{
			return;
		}
		if (!readback.Reset())
		{
			ReportCaptureOperationFailure("readback retirement",
				"failed readback could not reset after safe native retirement");
			return;
		}
		readbackStarted_ = false;
		FailRequest(CaptureResult::Completion::Failure::ReadbackFailed);
	}

	/** Saves HDR source pixels and reconfigures only after GPU copy and scene retirement. */
	void BuildingSpriteRenderer::CompleteHdrReadback()
	{
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		DurationScope durationScope(diagnostics_.HdrReadbackCompletion);
#endif
		try
		{
			hdrPixels_ = hdrReadback_.Pixels();
		}
		catch (const std::exception& exception)
		{
			ReportCaptureOperationFailure("HDR pixel ownership", exception.what());
			RetireFailedReadback(hdrReadback_);
			return;
		}
		catch (...)
		{
			ReportCaptureOperationFailure("HDR pixel ownership", "unknown exception while copying readback pixels");
			RetireFailedReadback(hdrReadback_);
			return;
		}
		if (!hdrReadback_.Reset())
		{
			ReportCaptureOperationFailure("HDR readback reset",
				"completed readback could not reset after native retirement");
			return;
		}
		readbackStarted_ = false;
		if (!AcknowledgeHdrPassRetirement(true, true))
		{
			FailRequest(CaptureResult::Completion::Failure::RetirementFailed);
		}
	}

	/** Converts final samples to an immutable payload before request-specific retirement. */
	void BuildingSpriteRenderer::CompleteFinalReadback()
	{
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		DurationScope durationScope(diagnostics_.FinalReadbackCompletion);
#endif
		sceneWorkSubmitted_ = false;
		ProcessFinalCapture();
		if (!finalReadback_.Reset())
		{
			ReportCaptureOperationFailure("final color readback reset",
				"completed readback could not reset after native retirement");
			return;
		}
		readbackStarted_ = false;
		phase_ = Phase::RetirementRequired;
	}

	/** Uses the independent BM-02 processor to create the only successful capture payload. */
	void BuildingSpriteRenderer::ProcessFinalCapture()
	{
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		DurationScope finalCaptureScope(diagnostics_.FinalCaptureProcessing);
#endif
		const auto& finalPixels = finalReadback_.Pixels();
		Cache::SpriteCapturePixels pixels{
			std::span<const std::uint16_t>(finalPixels.data(), finalPixels.size()),
			std::span<const std::uint16_t>(hdrPixels_.data(), hdrPixels_.size())};
		const double orthographicExtent = 2.0 * (std::max)(boundsExtent_[0], boundsExtent_[1]) * 1.1;
		Cache::SpriteCaptureMetadata metadata{
			GetCaptureBounds(),
			orthographicExtent,
			spriteCaptureDensityPixelsPerMapUnit_};
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		try
		{
			metadata.DiagnosticDirectory = _diagnosticDirectory;
			metadata.DiagnosticFileName = L"BuildingCapture_" +
				std::to_wstring(activeRequest_.RequestIdentity.RequestSequence) + L".png";
			metadata.DiagnosticExportConfigured = !metadata.DiagnosticDirectory.empty();
			metadata.BlueprintPath = activeRequest_.SpriteRequirement.Bytes();
			metadata.RequestSequence = activeRequest_.RequestIdentity.RequestSequence;
			metadata.CaptureOrigin = _diagnosticCaptureOrigin;
			metadata.CaptureRotation = _diagnosticCaptureRotation;
		}
		catch (...)
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building diagnostic PNG export failed, operation = PrepareCaptureExport, requestSequence = %llu, reason = configuration allocation failed",
				static_cast<unsigned long long>(activeRequest_.RequestIdentity.RequestSequence));
		}
#endif
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		Cache::SpriteProcessingResult result;
		{
			DurationScope spriteProcessingScope(diagnostics_.SpriteProcessing);
			result = Cache::SpriteProcessing::Process(pixels, metadata);
		}
		++diagnostics_.SpriteProcessingStatusCounts[static_cast<std::size_t>(result.Result)];
#else
		Cache::SpriteProcessingResult result = Cache::SpriteProcessing::Process(pixels, metadata);
#endif
		if (result.Result != Cache::SpriteProcessingResult::Status::Processed || !result.Payload)
		{
			if (result.Result == Cache::SpriteProcessingResult::Status::EmptyCapture)
			{
				ReportEmptyCaptureSampleEvidence();
			}
			else
			{
				const char* reason = result.Result == Cache::SpriteProcessingResult::Status::InvalidInput
					? "sprite processor rejected capture input" :
				result.Result == Cache::SpriteProcessingResult::Status::ProcessingFailure
					? "sprite processor reported processing failure" : "sprite processor returned no payload";
				ReportCaptureOperationFailure("sprite processing", reason);
			}
			pendingFailure_ = result.Result == Cache::SpriteProcessingResult::Status::EmptyCapture
				? CaptureResult::Completion::Failure::InvalidCapture
				: CaptureResult::Completion::Failure::ProcessingFailed;
			return;
		}
		const auto& payload = *result.Payload;
		const auto& payloadBounds = payload.Bounds();
		const auto& projection = payload.Projection();
		MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Debug,
			"Building sprite processed payload, blueprintPath = %.*s, payloadIdentity = %.*s, captureSize = %u,%u, processedSize = %u,%u, boundsMinimum = %.17g,%.17g,%.17g, boundsMaximum = %.17g,%.17g,%.17g, projectionRectangle = %.17g,%.17g,%.17g,%.17g",
			static_cast<int>(activeRequest_.SpriteRequirement.Bytes().size()), activeRequest_.SpriteRequirement.Bytes().data(),
			static_cast<int>(activeRequest_.SpriteRequirement.Bytes().size()), activeRequest_.SpriteRequirement.Bytes().data(),
			payload.CaptureSize().Width, payload.CaptureSize().Height, payload.Width(), payload.Height(),
			payloadBounds.Minimum[0], payloadBounds.Minimum[1], payloadBounds.Minimum[2],
			payloadBounds.Maximum[0], payloadBounds.Maximum[1], payloadBounds.Maximum[2],
			projection.Left, projection.Top, projection.Right, projection.Bottom);
		pendingPayload_ = std::move(result.Payload);
	}

	/** Reports final RGB presence and raw HDR inverse-opacity coverage for an empty sprite. */
	void BuildingSpriteRenderer::ReportEmptyCaptureSampleEvidence() const
	{
		std::uint16_t minimumInverseOpacity = (std::numeric_limits<std::uint16_t>::max)();
		std::uint16_t maximumInverseOpacity = 0;
		std::size_t inverseOpacityBelowOneCount = 0;
		std::size_t nonzeroFinalRgbBitPatternCount = 0;
		constexpr std::size_t pixelCount = 256u * 256u;
		const auto& finalPixels = finalReadback_.Pixels();
		for (std::size_t pixel = 0; pixel < pixelCount; ++pixel)
		{
			const std::size_t alphaIndex = pixel * 4 + 3;
			const std::uint16_t inverseOpacity = hdrPixels_[alphaIndex];
			minimumInverseOpacity = (std::min)(minimumInverseOpacity, inverseOpacity);
			maximumInverseOpacity = (std::max)(maximumInverseOpacity, inverseOpacity);
			inverseOpacityBelowOneCount += inverseOpacity < 0x3c00 ? 1u : 0u;
			const std::size_t colorIndex = pixel * 4;
			nonzeroFinalRgbBitPatternCount += finalPixels[colorIndex] != 0 ||
				finalPixels[colorIndex + 1] != 0 || finalPixels[colorIndex + 2] != 0 ? 1u : 0u;
		}
		char reason[192]{};
		std::snprintf(reason, sizeof(reason),
			"no opaque pixels, hdrInverseOpacityMinBits = %04X, hdrInverseOpacityMaxBits = %04X, "
			"hdrInverseOpacityBelowOnePixels = %llu, finalNonzeroRgbBitPatterns = %llu",
			static_cast<unsigned int>(minimumInverseOpacity),
			static_cast<unsigned int>(maximumInverseOpacity),
			static_cast<unsigned long long>(inverseOpacityBelowOneCount),
			static_cast<unsigned long long>(nonzeroFinalRgbBitPatternCount));
		ReportCaptureOperationFailure("empty capture sample evidence", reason);
	}

	/** Detaches submitted capture resources, orders their release fence, and waits without blocking. */
	bool BuildingSpriteRenderer::RetireSubmittedSceneBehindFence(bool synchronous)
	{
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		DurationScope durationScope(diagnostics_.SubmittedSceneRetirement);
#endif
		if (sceneWorkSubmitted_ && !RetireSubmittedReadback(synchronous))
		{
			return false;
		}
		if (!DestroyRequestContents())
		{
			return false;
		}
		if (!requestSceneRetirementFenceComplete_)
		{
			if (fencePurpose_ == FencePurpose::None && !StartFence(FencePurpose::RequestRetirement))
			{
				return false;
			}
			const bool fenceComplete = synchronous
				? WaitFence(FencePurpose::RequestRetirement)
				: PollFence(FencePurpose::RequestRetirement);
			if (!fenceComplete)
			{
				return false;
			}
			requestSceneRetirementFenceComplete_ = true;
			requestRetirementFenceComplete_ = true;
		}
		sceneWorkSubmitted_ = false;
		return true;
	}

	/** Retires pixels without mapping and proves GPU plus render-callable completion. */
	bool BuildingSpriteRenderer::RetireSubmittedReadback(bool synchronous)
	{
		BuildingSpriteReadback& readback = finalColorPassSubmitted_ ? finalReadback_ : hdrReadback_;
		if (!readbackStarted_)
		{
			// A later advancement may only need to poll the already-issued scene fence.
			if (readback.HasGpuCompletionAcknowledgement())
			{
				return true;
			}
			if (!renderTarget_ || !_bindings.GetRenderTargetResource || !readback.Start(Invoke(_bindings.GetRenderTargetResource, renderTarget_), _bindings.Readback, true))
			{
				return false;
			}
			readbackStarted_ = true;
		}
		if (synchronous)
		{
			readback.RequestSynchronousRetirement();
		}
		else
		{
			readback.RequestDiscard();
		}
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		AdvanceReadbackForDiagnostics(!finalColorPassSubmitted_, readback);
#else
		readback.Advance();
#endif
		if (synchronous && !WaitForSubmittedReadback(readback))
		{
			return false;
		}
		if (!readback.IsRetired())
		{
			return false;
		}
		const bool gpuComplete = readback.HasGpuCompletionAcknowledgement();
		if ((!gpuComplete && !readback.CanRetryBeforeSubmission()) || !readback.Reset())
		{
			return false;
		}
		readbackStarted_ = false;
		// A retired setup failure leaves the scene owned for a later advancement.
		return gpuComplete;
	}

	/** Waits for the selected readback and ordered RHI fence without retrying a failed readback job. */
	bool BuildingSpriteRenderer::WaitForSubmittedReadback(BuildingSpriteReadback& readback)
	{
		while (!readback.IsRetired() || fencePurpose_ == FencePurpose::RequestRetirement)
		{
			if (fencePurpose_ == FencePurpose::None && !StartFence(FencePurpose::RequestRetirement))
			{
				return false;
			}
			if (!WaitFence(FencePurpose::RequestRetirement) || readback.HasPendingCallbackOwner())
			{
				return false;
			}
			if (readback.IsRetired())
			{
				return true;
			}
			if (readback.Advance() != BuildingSpriteReadback::Status::Pending)
			{
				return false;
			}
		}
		return true;
	}

	/** Lazily prepares the persistent world and lighting rig for capture. */
	void BuildingSpriteRenderer::PreparePrivateWorld()
	{
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		DurationScope durationScope(diagnostics_.PrivateWorldPreparation);
#endif
		if (!privateWorld_ && !CreatePrivateWorld())
		{
			sharedWorldUsable_ = false;
			FailRequest(CaptureResult::Completion::Failure::EngineOperationFailed);
			return;
		}
		if (!privateWorldInitialized_)
		{
			ReportCaptureOperationFailure("private capture world initialization", "world initialization did not complete");
			sharedWorldUsable_ = false;
			FailRequest(CaptureResult::Completion::Failure::EngineOperationFailed);
			return;
		}
		if (!EnsureLightingRigReady())
		{
			sharedWorldUsable_ = false;
			FailRequest(CaptureResult::Completion::Failure::EngineOperationFailed);
			return;
		}
		if (!lightingRigReady_)
		{
			return;
		}
		phase_ = Phase::PreparingSubject;
	}

	/** Resolves the subject, obtains bounds, and creates its capture rig without submission. */
	void BuildingSpriteRenderer::PrepareSubject()
	{
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		DurationScope durationScope(diagnostics_.SubjectPreparation);
#endif
		if (!ResolveAndRetainActorClass(activeRequest_.SpriteRequirement.Bytes()) ||
			!SpawnSubjectAndAcquireBounds())
		{
			FailRequest(CaptureResult::Completion::Failure::SubjectUnavailable);
			return;
		}
		if (!CreateCaptureResources())
		{
			FailRequest(CaptureResult::Completion::Failure::EngineOperationFailed);
			return;
		}
		preparedIteration_ = admittedServiceIterations_;
		phase_ = Phase::WaitingForHdrWarmup;
	}

	/** Marks a failed request terminal only when no submitted scene resource remains outstanding. */
	void BuildingSpriteRenderer::FailRequest(CaptureResult::Completion::Failure failure)
	{
		resultEligible_ = false;
		pendingFailure_ = failure;
		if (sceneWorkSubmitted_)
		{
			phase_ = Phase::RetirementRequired;
			return;
		}
		if (!RetireWithoutSubmittedScene())
		{
			phase_ = Phase::RetirementRequired;
			return;
	}
		completion_.Error = failure;
		completion_.Result = CaptureResult::Completion::Status::Failed;
		phase_ = Phase::Terminal;
	}

	/** Logs the exact operation failure while the active blueprint identity is still retained. */
	void BuildingSpriteRenderer::ReportCaptureOperationFailure(const char* operation, const char* reason) const
	{
		ReportCaptureOperationFailure(operation, activeRequest_.SpriteRequirement.Bytes(),
			activeRequest_.RequestIdentity.RequestSequence, reason);
	}

	/** Logs a concrete capture failure with the identity retained at its detection site. */
	void BuildingSpriteRenderer::ReportCaptureOperationFailure(const char* operation,
		std::string_view sourceKey, std::uint64_t requestSequence, const char* reason) const
	{
		const std::size_t loggedLength = (std::min)(sourceKey.size(), std::size_t(240));
		MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Error,
			"Building sprite capture operation failed, operation = %s, sourceKey = %.*s, requestSequence = %llu, reason = %s",
			operation, static_cast<int>(loggedLength), sourceKey.empty() ? "" : sourceKey.data(),
			static_cast<unsigned long long>(requestSequence), reason);
	}

	/** Captures one scene and retains all connected resources until BM-07 retires its work. */
	bool BuildingSpriteRenderer::SubmitCaptureScene()
	{
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		DurationScope durationScope(diagnostics_.CaptureSceneSubmission);
#endif
		if (!captureComponent_ || !captureComponentRegistered_ || !_bindings.CaptureScene || !IsGameThread())
		{
			ReportCaptureOperationFailure("scene capture submission",
				!captureComponent_ ? "capture component is unavailable" :
				!captureComponentRegistered_ ? "capture component is not registered" :
				!_bindings.CaptureScene ? "CaptureScene binding is unavailable" : "caller is not on the game thread");
			return false;
		}
		if (!BuildingSpriteReadback::InitializeNativeCapture(_bindings.Readback))
		{
			ReportCaptureOperationFailure("scene capture submission", "native readback initialization failed");
			return false;
		}
		hdrReadback_.ClearGpuCompletionAcknowledgement();
		finalReadback_.ClearGpuCompletionAcknowledgement();
		sceneWorkSubmitted_ = true;
		Invoke(_bindings.CaptureScene, captureComponent_);
		return true;
	}

	/** Unregisters and destroys one capture or light component before world cleanup. */
	bool BuildingSpriteRenderer::DestroyComponent(void* component)
	{
		if (!component)
		{
			return true;
		}
		const auto* nativeApi = &_bindings;
		if (!nativeApi || !nativeApi->DestroyComponent)
		{
			ReportCaptureOperationFailure("native component destruction",
				!nativeApi ? "native binding table is unavailable" : "DestroyComponent binding is unavailable");
			return false;
		}
		Invoke(nativeApi->DestroyComponent, component, false);
		return true;
	}

	/** Destroys one actor before private-world cleanup. */
	bool BuildingSpriteRenderer::DestroyActor(AActor*& actor)
	{
		if (!actor || actorDestroyFailed_)
		{
			return !actor;
		}
		const auto* nativeApi = &_bindings;
		if (!nativeApi || !nativeApi->DestroyActor)
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite capture actor destruction failed, operation = ResolveDestroyActorBinding, actorAvailable = %u, bindingTableAvailable = %u, bindingAvailable = %u",
				actor ? 1u : 0u, nativeApi ? 1u : 0u,
				nativeApi != nullptr && nativeApi->DestroyActor != nullptr ? 1u : 0u);
			return false;
		}
		if (!Invoke(nativeApi->DestroyActor, actor, false, false))
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite capture actor destruction failed, operation = DestroyActor, actorAvailable = %u, nativeResult = false",
				actor ? 1u : 0u);
			actorDestroyFailed_ = true;
			return false;
		}
		return true;
	}

	/** Applies the established show flags, gamma, target format, and non-mipped target settings. */
	bool BuildingSpriteRenderer::ConfigureShowFlagsAndTarget(bool finalColor)
	{
		if (!g_captureFieldOffsets.IsValid || !renderTarget_ || !captureComponent_ ||
			!_bindings.SetShowFlagSettings)
		{
			ReportCaptureOperationFailure("capture show flag configuration",
				!g_captureFieldOffsets.IsValid ? "capture field offsets are unavailable" :
				!renderTarget_ ? "render target is unavailable" :
				!captureComponent_ ? "capture component is unavailable" :
				"SetShowFlagSettings binding is unavailable");
			return false;
		}
		const wchar_t* flagNames[16] =
		{
			L"Fog", L"Atmosphere", L"VolumetricFog", L"Cloud", L"MotionBlur", L"TemporalAA",
			L"AntiAliasing", L"PostProcessing", L"Bloom", L"EyeAdaptation", L"Lighting", L"DirectLighting",
			L"Diffuse", L"Specular", L"DynamicShadows", L"Tonemapper"
		};
		BuildingShowFlagSetting settings[16]{};
		for (int flagIndex = 0; flagIndex < 16; ++flagIndex)
		{
			settings[flagIndex].Name = flagNames[flagIndex];
			settings[flagIndex].Enabled = (flagIndex >= 10 && flagIndex < 15) ||
				(finalColor && (flagIndex == 7 || flagIndex == 15));
		}
		Invoke(_bindings.SetShowFlagSettings, captureComponent_, settings, std::size(settings));
		*BuildingCaptureFieldAccess::Field<float>(renderTarget_, g_captureFieldOffsets.Properties[
			static_cast<std::size_t>(CaptureFieldOffsets::Property::TargetGamma)]) =
			finalColor ? 2.2f : 1.0f;
		const auto& autoMips = g_captureFieldOffsets.BitFields[
			static_cast<std::size_t>(CaptureFieldOffsets::BitField::AutoGenerateMips)];
		BuildingCaptureFieldAccess::SetBit(renderTarget_, autoMips.Offset, autoMips.Mask, false);
		const auto& supportsUav = g_captureFieldOffsets.BitFields[
			static_cast<std::size_t>(CaptureFieldOffsets::BitField::SupportsUAV)];
		BuildingCaptureFieldAccess::SetBit(renderTarget_, supportsUav.Offset, supportsUav.Mask, false);
		*BuildingCaptureFieldAccess::Field<BuildingLinearColor>(renderTarget_, g_captureFieldOffsets.Properties[
			static_cast<std::size_t>(CaptureFieldOffsets::Property::ClearColor)]) = BuildingLinearColor{0, 0, 0, 1};
		return true;
	}
}
