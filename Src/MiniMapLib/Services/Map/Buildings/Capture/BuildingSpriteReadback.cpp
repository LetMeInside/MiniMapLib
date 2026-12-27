// Orchestrates nonblocking GPU readback through opaque consumer bindings and packed CPU rows.

#include <Windows.h>
#include <strsafe.h>
#undef Yield
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

#include "BuildingSpriteReadback.h"
#include "BuildingSpriteReadbackPixelRows.h"
#include <MiniMapLib/Services/Log.h>
#include <MiniMapLib/Services/Map/Native/RHITextureAcquisition.h>

#include <atomic>
#include <exception>

namespace MiniMapLib::Services::Map::Buildings::Capture
{
	/** Owns callback readback state while borrowing the target resource until RHI acquisition.
	 * The renderer keeps the target rooted and unreinitialized through callback retirement.
	 */
	struct BuildingSpriteReadback::State final
	{
		std::atomic<Status> Current{Status::Pending};
		std::atomic<bool> CommandOutstanding{false};
		/** Tracks entry into native transitions separately from normal completion of copy submission. */
		enum class CopySubmission : std::uint8_t
		{
			NotAttempted,
			Attempted,
			Submitted
		};
		std::atomic<CopySubmission> Submission{CopySubmission::NotAttempted};
		std::atomic<bool> CallbackRetired{true};
		std::atomic<bool> ResourcesRetired{false};
		std::atomic<bool> Discard{false};
		std::atomic<bool> WaitForGpuCompletion{false};
		std::atomic<bool> GpuCompletionAcknowledged{false};
		BuildingSpriteReadbackBindings Bindings;
		void* RenderTargetResource = nullptr;
		MiniMapLib::Services::Map::Native::NativeTextureReference Texture;
		void* Readback = nullptr;
		std::vector<std::uint16_t> PackedPixels;
		std::uint32_t CommandSpec = 0;
	};

	/** Validates and snapshots the immutable native GPU count before BM-07 RHI work. */
	bool BuildingSpriteReadback::InitializeNativeCapture(const BuildingSpriteReadbackBindings& bindings)
	{
		return bindings.IsComplete() && bindings.Readback.InitializeNativeCapture(bindings.Readback.Context);
	}

	/** Gets the borrowed resource on the game thread while the renderer retains the target. */
	bool BuildingSpriteReadback::Start(void* borrowedRenderTargetResource,
		const BuildingSpriteReadbackBindings& bindings, bool discardOnly)
	{
		if (state_ || !borrowedRenderTargetResource)
		{
			return false;
		}
		gpuCompletionAcknowledged_ = false;
		if (!InitializeNativeCapture(bindings))
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback failed, operation = InitializeNativeCapture, discardOnly = %u",
				discardOnly ? 1u : 0u);
			return false;
		}
		try
		{
			state_ = std::make_shared<State>();
			state_->Bindings = bindings;
			state_->RenderTargetResource = borrowedRenderTargetResource;
			state_->Discard.store(discardOnly, std::memory_order_relaxed);
			if (!discardOnly)
			{
				state_->PackedPixels.reserve(256u * 256u * 4u);
			}
		}
		catch (const std::exception& exception)
		{
			state_.reset();
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback failed, operation = AllocateReadbackState, reason = %s",
				exception.what());
			return false;
		}
		catch (...)
		{
			state_.reset();
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback failed, operation = AllocateReadbackState, reason = unknown exception");
			return false;
		}
		return true;
	}

	/** Submits one render callback that copies, polls, maps, packs, and retires the GPU data. */
	BuildingSpriteReadback::Status BuildingSpriteReadback::Advance()
	{
		if (!state_)
		{
			return Status::Idle;
		}
		if (state_->Current.load(std::memory_order_acquire) != Status::Pending)
		{
			return state_->Current.load(std::memory_order_acquire);
		}
		if (state_.use_count() != 1)
		{
			return Status::Pending;
		}
		bool expected = false;
		if (!state_->CommandOutstanding.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
		{
			return Status::Pending;
		}
		state_->CallbackRetired.store(false, std::memory_order_release);
		const BuildingSpriteReadbackBindings& bindings = state_->Bindings;
		if (!bindings.IsComplete())
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback failed, operation = ValidateReadbackBindings");
			state_->RenderTargetResource = nullptr;
			state_->CommandOutstanding.store(false, std::memory_order_release);
			state_->CallbackRetired.store(true, std::memory_order_release);
			state_->ResourcesRetired.store(true, std::memory_order_release);
			state_->Current.store(Status::Failed, std::memory_order_release);
			return Status::Failed;
		}
		const std::shared_ptr<State> callbackState = state_;
		try
		{
			bindings.Readback.SubmitRenderCommand(
				bindings.Readback.SubmissionContext
					? bindings.Readback.SubmissionContext
					: bindings.Readback.Context,
				L"BuildingMapReadback",
				state_->CommandSpec,
				callbackState,
				&BuildingSpriteReadback::ExecuteSubmittedReadbackCommand);
		}
		catch (const std::exception& exception)
		{
			// Acceptance is uncertain, so keep the outstanding state and every native owner.
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback failed, operation = SubmitRenderCommand, reason = %s",
				exception.what());
			return Status::Failed;
		}
		catch (...)
		{
			// Acceptance is uncertain, so keep the outstanding state and every native owner.
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback failed, operation = SubmitRenderCommand, reason = unknown exception");
			return Status::Failed;
		}
		return Status::Pending;
	}

	/** Restores typed callback state from the host-neutral owner and executes on the render thread. */
	void BuildingSpriteReadback::ExecuteSubmittedReadbackCommand(
		const std::shared_ptr<void>& owner, void* commandList)
	{
		const std::shared_ptr<State> state = std::static_pointer_cast<State>(owner);
		ExecuteReadbackCommand(state, commandList);
	}

	/** Runs the initial copy or one later completion poll on the render thread. */
	void BuildingSpriteReadback::ExecuteReadbackCommand(
		const std::shared_ptr<BuildingSpriteReadback::State>& state,
		void* commandList)
	{
		if (!state->Bindings.IsComplete())
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback failed, operation = ValidateReadbackBindingsInCallback");
			state->Current.store(Status::Failed, std::memory_order_release);
			RetireCallback(state);
			return;
		}
		try
		{
			if (state->WaitForGpuCompletion.load(std::memory_order_acquire))
			{
				ExecuteSynchronousRetirement(state, commandList);
			}
			else if (state->Submission.load(std::memory_order_acquire) == State::CopySubmission::NotAttempted)
			{
				SubmitTextureCopy(state, commandList);
			}
			else if (state->Submission.load(std::memory_order_acquire) == State::CopySubmission::Submitted &&
				state->Readback)
			{
				if (!state->Bindings.Readback.HasReadbackFence(
					state->Bindings.Readback.Context, state->Readback))
				{
					// An absent fence cannot prove copy completion; retain both native owners in failed state.
					MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
						"Building sprite readback failed, operation = HasReadbackFence, submissionState = Submitted");
					state->Current.store(Status::Failed, std::memory_order_release);
				}
				else if (state->Bindings.Readback.IsReadbackReady(
					state->Bindings.Readback.Context, state->Readback))
				{
					state->GpuCompletionAcknowledged.store(true, std::memory_order_release);
					if (state->Discard.load(std::memory_order_acquire))
					{
						RetireReadbackObjects(state);
						state->ResourcesRetired.store(true, std::memory_order_release);
						state->Current.store(Status::Failed, std::memory_order_release);
					}
					else
					{
						PollAndCopyPixels(state);
					}
				}
			}
		}
		catch (const std::exception& exception)
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback failed, operation = ExecuteReadbackCommand, reason = %s",
				exception.what());
			state->Current.store(Status::Failed, std::memory_order_release);
		}
		catch (...)
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback failed, operation = ExecuteReadbackCommand, reason = unknown exception");
			state->Current.store(Status::Failed, std::memory_order_release);
		}
		RetireCallback(state);
	}

	/** Submits a drain-only copy if needed, waits for its real GPU fence, and releases without mapping. */
	void BuildingSpriteReadback::ExecuteSynchronousRetirement(
		const std::shared_ptr<State>& state,
		void* commandList)
	{
		state->Discard.store(true, std::memory_order_release);
		if (state->Submission.load(std::memory_order_acquire) == State::CopySubmission::NotAttempted)
		{
			SubmitTextureCopy(state, commandList);
		}
		if (state->Submission.load(std::memory_order_acquire) != State::CopySubmission::Submitted)
		{
			return;
		}
		if (!WaitForGpuCopy(state, commandList))
		{
			state->Current.store(Status::Failed, std::memory_order_release);
			return;
		}
		state->GpuCompletionAcknowledged.store(true, std::memory_order_release);
		RetireReadbackObjects(state);
		state->ResourcesRetired.store(true, std::memory_order_release);
		state->Current.store(Status::Failed, std::memory_order_release);
	}

	/** Acquires the handed-off resource's opaque RHI reference and issues its fenced copy. */
	void BuildingSpriteReadback::SubmitTextureCopy(
		const std::shared_ptr<State>& state,
		void* commandList)
	{
		if (!MiniMapLib::Services::Map::Native::RHITextureAcquisition::Acquire(
			state->RenderTargetResource, state->Bindings.Texture, state->Texture))
		{
			state->RenderTargetResource = nullptr;
			RetireReadbackObjects(state);
			state->ResourcesRetired.store(true, std::memory_order_release);
			state->Current.store(Status::Failed, std::memory_order_release);
			return;
		}
		state->RenderTargetResource = nullptr;
		auto& readback = state->Bindings.Readback;
		MiniMapLib::Services::Map::Native::GpuReadbackTextureDescription description{};
		if (!readback.GetTextureDescription(readback.Context, state->Texture.Texture, description) ||
			description.PixelFormat != MiniMapLib::Services::Map::Native::GpuReadbackTextureDescription::Format::Rgba16Float ||
			description.SampleCount != 1 || description.Width != 256 || description.Height != 256)
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback failed, operation = ValidateTextureDescription, pixelFormat = %u, sampleCount = %u, width = %d, height = %d",
				static_cast<unsigned>(description.PixelFormat), description.SampleCount,
				description.Width, description.Height);
			RetireReadbackObjects(state);
			state->ResourcesRetired.store(true, std::memory_order_release);
			state->Current.store(Status::Failed, std::memory_order_release);
			return;
		}
		void* storage = readback.Allocate(readback.Context,
			readback.ReadbackStorageSize, readback.ReadbackStorageAlignment);
		if (!storage)
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback failed, operation = AllocateReadbackStorage, storageSize = %llu, alignment = %llu",
				static_cast<unsigned long long>(readback.ReadbackStorageSize),
				static_cast<unsigned long long>(readback.ReadbackStorageAlignment));
			RetireReadbackObjects(state);
			state->ResourcesRetired.store(true, std::memory_order_release);
			state->Current.store(Status::Failed, std::memory_order_release);
			return;
		}
		state->Readback = readback.ConstructReadback(readback.Context, storage);
		if (!state->Readback)
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback failed, operation = ConstructReadback, storageSize = %llu, alignment = %llu",
				static_cast<unsigned long long>(readback.ReadbackStorageSize),
				static_cast<unsigned long long>(readback.ReadbackStorageAlignment));
			readback.Free(readback.Context, storage);
			RetireReadbackObjects(state);
			state->ResourcesRetired.store(true, std::memory_order_release);
			state->Current.store(Status::Failed, std::memory_order_release);
			return;
		}
		SubmitCopyWithTransitions(state, commandList, state->Texture.Texture);
		state->Submission.store(State::CopySubmission::Submitted, std::memory_order_release);
	}

	/** Applies the demonstrated shader-resource/copy-source transitions around the GPU copy. */
	void BuildingSpriteReadback::SubmitCopyWithTransitions(
		const std::shared_ptr<State>& state,
		void* commandList,
		void* texture)
	{
		auto& readback = state->Bindings.Readback;
		// A transition or copy may have been recorded even if the native call fails to return normally.
		state->Submission.store(State::CopySubmission::Attempted, std::memory_order_release);
		readback.TransitionTexture(readback.Context, commandList, texture,
			MiniMapLib::Services::Map::Native::GpuReadbackTransition::ShaderResourceToCopySource);
		readback.CopyReadback(readback.Context, state->Readback, commandList, texture,
			0, 0, 0, 0, 256, 256, 1);
		readback.TransitionTexture(readback.Context, commandList, texture,
			MiniMapLib::Services::Map::Native::GpuReadbackTransition::CopySourceToShaderResource);
	}

	/** Dispatches recorded RHI copy commands, waits on UE's GPU fence, then verifies IsReady(). */
	bool BuildingSpriteReadback::WaitForGpuCopy(
		const std::shared_ptr<State>& state,
		void* commandList)
	{
		auto& readback = state->Bindings.Readback;
		if (!state->Readback || !readback.HasReadbackFence(readback.Context, state->Readback))
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback retirement failed, operation = ValidateReadbackFence, readbackAvailable = %u",
				state->Readback ? 1u : 0u);
			return false;
		}
		if (!readback.FlushImmediate(readback.Context, commandList, 2, 0))
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback retirement failed, operation = FlushImmediate, flushFlags = 2, waitFlags = 0");
			return false;
		}
		const bool waitSucceeded = readback.WaitForGpuCopy(readback.Context, commandList, state->Readback);
		if (!waitSucceeded)
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback retirement failed, operation = WaitForGpuCopy");
		}
		return waitSucceeded;
	}

	/** Locks completed staging data, validates row geometry, copies pixels, and unmaps before retirement. */
	void BuildingSpriteReadback::PollAndCopyPixels(const std::shared_ptr<State>& state)
	{
		int32_t rowPitchPixels = 0;
		int32_t bufferHeight = 0;
		const auto* mapped = static_cast<const std::uint8_t*>(
			state->Bindings.Readback.LockReadback(state->Bindings.Readback.Context,
				state->Readback, rowPitchPixels, &bufferHeight));
		if (!mapped)
		{
			// IsReady proved GPU copy completion; a null Lock result established that no mapping was acquired.
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback failed, operation = LockReadback, rowPitchPixels = %d, bufferHeight = %d",
				rowPitchPixels, bufferHeight);
			RetireReadbackObjects(state);
			state->ResourcesRetired.store(true, std::memory_order_release);
			state->Current.store(Status::Failed, std::memory_order_release);
			return;
		}
		if (!CopyPackedRows(state, mapped, rowPitchPixels, bufferHeight))
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building sprite readback failed, operation = CopyPackedRows, rowPitchPixels = %d, bufferHeight = %d, expectedWidth = 256, expectedHeight = 256",
				rowPitchPixels, bufferHeight);
			state->Bindings.Readback.UnlockReadback(state->Bindings.Readback.Context, state->Readback);
			RetireReadbackObjects(state);
			state->ResourcesRetired.store(true, std::memory_order_release);
			state->Current.store(Status::Failed, std::memory_order_release);
			return;
		}
		state->Bindings.Readback.UnlockReadback(state->Bindings.Readback.Context, state->Readback);
		CompleteReadback(state);
	}

	/** Copies only the validated image rectangle from pitch-aware mapped storage. */
	bool BuildingSpriteReadback::CopyPackedRows(
		const std::shared_ptr<State>& state,
		const std::uint8_t* mapped,
		std::int32_t rowPitchPixels,
		std::int32_t bufferHeight)
	{
		return BuildingSpriteReadbackPixelRows::CopyPackedRows(
			state->PackedPixels, mapped, rowPitchPixels, bufferHeight);
	}

	/** Retires completed GPU objects after unlock and publishes packed pixels to the game thread. */
	void BuildingSpriteReadback::CompleteReadback(const std::shared_ptr<State>& state)
	{
		RetireReadbackObjects(state);
		state->ResourcesRetired.store(true, std::memory_order_release);
		state->Current.store(Status::Complete, std::memory_order_release);
	}

	/** Destroys a mapped or completed readback and releases its retained RHI texture on the render thread. */
	void BuildingSpriteReadback::RetireReadbackObjects(const std::shared_ptr<State>& state)
	{
		if (state->Readback)
		{
			void* storage = state->Readback;
			state->Bindings.Readback.DestroyReadback(state->Bindings.Readback.Context, state->Readback);
			state->Bindings.Readback.Free(state->Bindings.Readback.Context, storage);
			state->Readback = nullptr;
		}
		MiniMapLib::Services::Map::Native::RHITextureAcquisition::Release(
			state->Bindings.Texture, state->Texture);
	}

	/** Publishes callback completion after all callback reads and writes have ended. */
	void BuildingSpriteReadback::RetireCallback(const std::shared_ptr<State>& state)
	{
		state->CommandOutstanding.store(false, std::memory_order_release);
		state->CallbackRetired.store(true, std::memory_order_release);
	}

	/** Returns the owned packed samples only after the callback release-publishes completion. */
	const std::vector<std::uint16_t>& BuildingSpriteReadback::Pixels() const noexcept
	{
		static const std::vector<std::uint16_t> empty;
		return state_ ? state_->PackedPixels : empty;
	}

	/** Marks existing native readback work discard-only without changing callback progress. */
	void BuildingSpriteReadback::RequestDiscard() noexcept
	{
		if (state_)
		{
			state_->Discard.store(true, std::memory_order_release);
		}
	}

	/** Requests the callback to finish at the actual GPU fence without mapping its pixels. */
	void BuildingSpriteReadback::RequestSynchronousRetirement() noexcept
	{
		RequestDiscard();
		if (state_)
		{
			state_->WaitForGpuCompletion.store(true, std::memory_order_release);
		}
	}

	/** Reports native retirement only after callback destruction and GPU object release. */
	bool BuildingSpriteReadback::IsRetired() const noexcept
	{
		return !state_ || (state_->ResourcesRetired.load(std::memory_order_acquire) &&
			state_->CallbackRetired.load(std::memory_order_acquire) &&
			!state_->CommandOutstanding.load(std::memory_order_acquire) && state_.use_count() == 1);
	}

	/** Checks both callback-body state and destruction of the callable retaining its shared state. */
	bool BuildingSpriteReadback::HasPendingCallbackOwner() const noexcept
	{
		return state_ && (state_->CommandOutstanding.load(std::memory_order_acquire) ||
			state_.use_count() != 1);
	}

	/** Preserves GPU completion evidence after the callback state is released. */
	bool BuildingSpriteReadback::HasGpuCompletionAcknowledgement() const noexcept
	{
		return gpuCompletionAcknowledged_ || (state_ &&
			state_->GpuCompletionAcknowledged.load(std::memory_order_acquire));
	}

	/** Clears only the game-thread receipt after the preceding readback state has been reset. */
	void BuildingSpriteReadback::ClearGpuCompletionAcknowledgement() noexcept
	{
		gpuCompletionAcknowledged_ = false;
	}

	/** Requires a retired failed job and positive evidence that no RHI submission was attempted. */
	bool BuildingSpriteReadback::CanRetryBeforeSubmission() const noexcept
	{
		return state_ && IsRetired() &&
			state_->Current.load(std::memory_order_acquire) == Status::Failed &&
			state_->Submission.load(std::memory_order_acquire) == State::CopySubmission::NotAttempted;
	}

	/** Drops the completed per-pass job only after all native resource ownership is retired. */
	bool BuildingSpriteReadback::Reset() noexcept
	{
		if (!IsRetired())
		{
			return false;
		}
		if (state_)
		{
			gpuCompletionAcknowledged_ = gpuCompletionAcknowledged_ ||
				state_->GpuCompletionAcknowledged.load(std::memory_order_acquire);
		}
		state_.reset();
		return true;
	}
}

