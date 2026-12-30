// Orchestrates pitch-aware Terrain GPU readback through opaque consumer bindings.
// Cancellation drains genuine GPU/callback work; GPU completion remains the retirement boundary.
#include <Windows.h>
#include <strsafe.h>
#undef Yield
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#include "TerrainImageReadback.h"
#include <MiniMapLib/Services/Log.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainImage.h>
#include <MiniMapLib/Services/Map/Native/RHITextureAcquisition.h>
#include <atomic>
#include <cstring>
#include <exception>
#include <limits>
#include <utility>

namespace MiniMapLib::Services::Map::Terrain::Capture
{
    /** Callback-owned opaque RHI references and raw HDR rows; completion never releases ownership early. */
    struct TerrainImageReadback::State final
    {
        std::atomic<Status> Current{Status::Pending};
        std::atomic<bool> Outstanding{false};
        std::atomic<bool> ResourcesRetired{false};
        std::atomic<bool> Discard{false};
        std::atomic<bool> RequireGpuCompletion{false};
        std::atomic<bool> WaitForGpuCompletion{false};
        std::atomic<bool> GpuCompletionAcknowledged{false};
        Native::TerrainReadbackAccess Access{};
        void* TargetResource = nullptr;
        MiniMapLib::Services::Map::Native::NativeTextureReference Texture;
        void* Readback = nullptr;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        std::chrono::steady_clock::time_point ObservedGpuCompletion;
        double ReadbackLockMs = 0.0;
        double RowCopyMs = 0.0;
        double ReadbackUnlockMs = 0.0;
        double NativeRetirementMs = 0.0;
#endif
        bool CopySubmitted = false; // Accessed only by serialized render callbacks.
        std::uint32_t Width = 0;
        std::uint32_t Height = 0;
        bool FloatDepth = false;
        std::uint32_t CommandSpec = 0;
        std::unique_ptr<std::uint16_t[]> Rgba16f;
        std::unique_ptr<float[]> DepthFloat;
        std::size_t ElementCount = 0;
    };

    /** Never abandons native or callable ownership when retirement cannot be acknowledged. */
    TerrainImageReadback::~TerrainImageReadback()
    {
        if (!IsRetired())
            std::terminate();
    }

    /** Initializes native GPU readback support through the consumer-owned Unreal adapter. */
    bool TerrainImageReadback::InitializeNativeCapture(const Native::TerrainReadbackAccess& access)
    {
        return access.GpuReadback.IsComplete() &&
            access.GpuReadback.InitializeNativeCapture(access.GpuReadback.Context);
    }

    /** Requires all allocation/copy/map/retirement operations before admitting asynchronous work. */
    bool TerrainImageReadback::HasNativeBindings(const Native::TerrainReadbackAccess& access)
    {
        return access.IsComplete();
    }

    /** Allocates color or full-float depth storage and borrows the unchanged target on the game thread. */
    bool TerrainImageReadback::Start(Native::ObjectHandleBase target,
        const Native::TerrainReadbackAccess& access, std::uint32_t width, std::uint32_t height,
        bool floatDepth, bool drainOnly)
    {
        if (state_ || !target || !TerrainImage::IsValidSourceDimensions(width, height) ||
            !HasNativeBindings(access) || !InitializeNativeCapture(access))
            return false;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto targetAcquireStart = std::chrono::steady_clock::now();
#endif
        void* resource = access.GetTargetResource(access.Context, target);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        targetAcquireMs_ = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - targetAcquireStart).count();
#endif
        if (!resource)
            return false;
        auto state = std::make_shared<State>();
        state->Access = access;
        state->Width = width;
        state->Height = height;
        state->FloatDepth = floatDepth;
        state->Discard.store(drainOnly, std::memory_order_relaxed);
        state->RequireGpuCompletion.store(drainOnly, std::memory_order_relaxed);
        if (!drainOnly)
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            const auto allocationStart = std::chrono::steady_clock::now();
#endif
            const auto pixelCount = static_cast<std::size_t>(width) * height;
            if (floatDepth)
            {
                state->ElementCount = pixelCount;
                state->DepthFloat = std::make_unique_for_overwrite<float[]>(pixelCount);
            }
            else
            {
                if (pixelCount > (std::numeric_limits<std::size_t>::max)() / 4u)
                    return false;
                state->ElementCount = pixelCount * 4u;
                state->Rgba16f = std::make_unique_for_overwrite<std::uint16_t[]>(state->ElementCount);
            }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            cpuBufferAllocationMs_ = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - allocationStart).count();
#endif
        }
        state->TargetResource = resource;
        state_ = std::move(state);
        return true;
    }

    /** Enqueues one callback and retains all state on an uncertain native submission outcome. */
    TerrainImageReadback::Status TerrainImageReadback::Advance()
    {
        if (!state_)
            return Status::Idle;
        const auto current = state_->Current.load(std::memory_order_acquire);
        if (current != Status::Pending)
            return current;
        // A previous callable must also be destroyed before submitting another callback.
        if (state_.use_count() != 1 || state_->Outstanding.exchange(true, std::memory_order_acq_rel))
            return Status::Pending;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto submissionStart = std::chrono::steady_clock::now();
#endif
        try
        {
            const auto submissionContext = state_->Access.GpuReadback.SubmissionContext
                ? state_->Access.GpuReadback.SubmissionContext
                : state_->Access.GpuReadback.Context;
            state_->Access.GpuReadback.SubmitRenderCommand(submissionContext, L"TerrainImageReadback",
                state_->CommandSpec, std::static_pointer_cast<void>(state_), &ExecuteSubmittedCommand);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            submissionCallMs_ += std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - submissionStart).count();
#endif
        }
        catch (const std::exception& exception)
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            submissionCallMs_ += std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - submissionStart).count();
#endif
            // The callback may have been accepted: neither retry nor release uncertain native ownership.
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain image readback failed, operation = SubmitRenderCommand, reason = %s, width = %u, height = %u",
                exception.what(), state_->Width, state_->Height);
            return Status::Failed;
        }
        catch (...)
        {
            // The callback may have been accepted: neither retry nor release uncertain native ownership.
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain image readback failed, operation = SubmitRenderCommand, reason = unknown exception, width = %u, height = %u",
                state_->Width, state_->Height);
            return Status::Failed;
        }
        return Status::Pending;
    }

    /** Re-enters the retained readback state from the host-owned native render command. */
    void TerrainImageReadback::ExecuteSubmittedCommand(const std::shared_ptr<void>& owner, void* commandList)
    {
        const auto state = std::static_pointer_cast<State>(owner);
        Execute(state, commandList);
    }

    /** Handles cancellation before copy, otherwise waits for the real copy fence before releasing resources. */
    void TerrainImageReadback::Execute(const std::shared_ptr<State>& state, void* commandList)
    {
        try
        {
            if (state->WaitForGpuCompletion.load(std::memory_order_acquire))
                ExecuteSynchronousRetirement(state, commandList);
            else if (!state->CopySubmitted)
            {
                if (state->Discard.load(std::memory_order_acquire) &&
                    !state->RequireGpuCompletion.load(std::memory_order_acquire))
                    Finish(state, Status::Failed);
                else
                    SubmitCopy(state, commandList);
            }
            else
            {
                auto& readback = state->Access.GpuReadback;
                if (!readback.HasReadbackFence(readback.Context, state->Readback))
                {
                    MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                        "Terrain image readback failed, operation = HasReadbackFence, width = %u, height = %u",
                        state->Width, state->Height);
                    state->Current.store(Status::Failed, std::memory_order_release);
                }
                else if (readback.IsReadbackReady(readback.Context, state->Readback))
                {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
                    state->ObservedGpuCompletion = std::chrono::steady_clock::now();
#endif
                    state->GpuCompletionAcknowledged.store(true, std::memory_order_release);
                    if (state->Discard.load(std::memory_order_acquire))
                        Finish(state, Status::Failed);
                    else
                        CopyCompletedPixels(state);
                }
            }
        }
        catch (const std::exception& exception)
        {
            // Completion/unmapping may be uncertain; preserve native owners and report failure.
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain image readback failed, operation = ExecuteRenderCommand, reason = %s, width = %u, height = %u",
                exception.what(), state->Width, state->Height);
            state->Current.store(Status::Failed, std::memory_order_release);
        }
        catch (...)
        {
            // Completion/unmapping may be uncertain; preserve native owners and report failure.
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain image readback failed, operation = ExecuteRenderCommand, reason = unknown exception, width = %u, height = %u",
                state->Width, state->Height);
            state->Current.store(Status::Failed, std::memory_order_release);
        }
        state->Outstanding.store(false, std::memory_order_release);
    }

    /** Submits a drain-only copy if needed, waits for its GPU fence, and releases it without mapping pixels. */
    void TerrainImageReadback::ExecuteSynchronousRetirement(const std::shared_ptr<State>& state, void* commandList)
    {
        if (!state->CopySubmitted)
            SubmitCopy(state, commandList);
        if (!state->CopySubmitted)
            return;
        if (WaitForGpuCopy(state, commandList))
            Finish(state, Status::Failed);
        else
            state->Current.store(Status::Failed, std::memory_order_release);
    }

    /** Dispatches recorded RHI copy commands, waits on the GPU fence, then verifies IsReady(). */
    bool TerrainImageReadback::WaitForGpuCopy(const std::shared_ptr<State>& state, void* commandList)
    {
        if (state->GpuCompletionAcknowledged.load(std::memory_order_acquire))
            return true;
        if (!state->Readback)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain image readback retirement failed, operation = ValidateReadbackOwner");
            return false;
        }
        auto& readback = state->Access.GpuReadback;
        if (!readback.HasReadbackFence(readback.Context, state->Readback))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain image readback retirement failed, operation = HasReadbackFence");
            return false;
        }
        if (!readback.FlushImmediate(readback.Context, commandList, 2, 0))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain image readback retirement failed, operation = FlushImmediate, flushFlags = 2, waitFlags = 0");
            return false;
        }
        if (!readback.WaitForGpuCopy(readback.Context, commandList, state->Readback))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain image readback retirement failed, operation = WaitForGpuCopy");
            return false;
        }
        state->GpuCompletionAcknowledged.store(true, std::memory_order_release);
        return true;
    }

    /** Validates the requested native pixel format before allocating GPU staging storage. */
    void TerrainImageReadback::SubmitCopy(const std::shared_ptr<State>& state, void* commandList)
    {
        if (!MiniMapLib::Services::Map::Native::RHITextureAcquisition::Acquire(
            state->TargetResource, state->Access.Texture, state->Texture))
        {
            Finish(state, Status::Failed);
            return;
        }
        state->TargetResource = nullptr;
        auto& readback = state->Access.GpuReadback;
        MiniMapLib::Services::Map::Native::GpuReadbackTextureDescription description{};
        if (!readback.GetTextureDescription(readback.Context, state->Texture.Texture, description))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain image readback failed, operation = GetTextureDescription, width = %u, height = %u",
                state->Width, state->Height);
            Finish(state, Status::Failed);
            return;
        }
        const auto expectedFormat = state->FloatDepth ?
            MiniMapLib::Services::Map::Native::GpuReadbackTextureDescription::Format::R32Float :
            MiniMapLib::Services::Map::Native::GpuReadbackTextureDescription::Format::Rgba16Float;
        if (description.PixelFormat != expectedFormat || description.SampleCount != 1 ||
            description.Width != static_cast<std::int32_t>(state->Width) ||
            description.Height != static_cast<std::int32_t>(state->Height))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain image readback failed, operation = ValidateTextureDescription, observedFormat = %u, expectedFormat = %u, sampleCount = %u, width = %d, height = %d, expectedWidth = %u, expectedHeight = %u",
                static_cast<unsigned>(description.PixelFormat), static_cast<unsigned>(expectedFormat),
                description.SampleCount, description.Width, description.Height, state->Width, state->Height);
            Finish(state, Status::Failed);
            return;
        }
        void* storage = readback.Allocate(readback.Context,
            readback.ReadbackStorageSize, readback.ReadbackStorageAlignment);
        if (!storage)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain image readback failed, operation = AllocateReadbackStorage, storageSize = %llu, alignment = %llu",
                static_cast<unsigned long long>(readback.ReadbackStorageSize),
                static_cast<unsigned long long>(readback.ReadbackStorageAlignment));
            Finish(state, Status::Failed);
            return;
        }
        state->Readback = readback.ConstructReadback(readback.Context, storage);
        if (!state->Readback)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain image readback failed, operation = ConstructReadback, storageSize = %llu, alignment = %llu",
                static_cast<unsigned long long>(readback.ReadbackStorageSize),
                static_cast<unsigned long long>(readback.ReadbackStorageAlignment));
            readback.Free(readback.Context, storage);
            Finish(state, Status::Failed);
            return;
        }
        CopyWithTransitions(state, commandList);
        state->CopySubmitted = true;
    }

    /** Reuses the proven native transitions and copy binding with this image's complete extent. */
    void TerrainImageReadback::CopyWithTransitions(const std::shared_ptr<State>& state, void* commandList)
    {
        auto& readback = state->Access.GpuReadback;
        void* texture = state->Texture.Texture;
        readback.TransitionTexture(readback.Context, commandList, texture,
            MiniMapLib::Services::Map::Native::GpuReadbackTransition::ShaderResourceToCopySource);
        readback.CopyReadback(readback.Context, state->Readback,
            commandList, texture, 0, 0, 0, 0,
            static_cast<std::int32_t>(state->Width), static_cast<std::int32_t>(state->Height), 1);
        readback.TransitionTexture(readback.Context, commandList, texture,
            MiniMapLib::Services::Map::Native::GpuReadbackTransition::CopySourceToShaderResource);
    }

    /** Locks only a GPU-completed copy and performs pitched row memcpy while staging is mapped. */
    void TerrainImageReadback::CopyCompletedPixels(const std::shared_ptr<State>& state)
    {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        auto callStart = std::chrono::steady_clock::now();
#endif
        std::int32_t pitch = 0;
        std::int32_t height = 0;
        const auto* mapped = static_cast<const std::uint8_t*>(state->Access.GpuReadback.LockReadback(
            state->Access.GpuReadback.Context, state->Readback, pitch, &height));
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        state->ReadbackLockMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - callStart).count();
#endif
        if (!mapped)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain image readback failed, operation = LockReadback, width = %u, height = %u",
                state->Width, state->Height);
            Finish(state, Status::Failed);
            return;
        }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        callStart = std::chrono::steady_clock::now();
#endif
        const bool copied = CopyRows(state, mapped, pitch, height);
        if (!copied)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain image readback failed, operation = CopyRows, pitchPixels = %d, bufferHeight = %d, expectedWidth = %u, expectedHeight = %u, elementCount = %llu, floatDepth = %u",
                pitch, height, state->Width, state->Height,
                static_cast<unsigned long long>(state->ElementCount), state->FloatDepth ? 1u : 0u);
        }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        state->RowCopyMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - callStart).count();
        callStart = std::chrono::steady_clock::now();
#endif
        state->Access.GpuReadback.UnlockReadback(state->Access.GpuReadback.Context, state->Readback);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        state->ReadbackUnlockMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - callStart).count();
#endif
        Finish(state, copied ? Status::Complete : Status::Failed);
    }

    /** Copies pitch-aware float depth or RGBA16F rows into tightly packed worker-owned storage. */
    bool TerrainImageReadback::CopyRows(const std::shared_ptr<State>& state, const std::uint8_t* mapped,
        std::int32_t pitchPixels, std::int32_t bufferHeight)
    {
        if (pitchPixels < static_cast<std::int32_t>(state->Width) ||
            bufferHeight < static_cast<std::int32_t>(state->Height) ||
            (state->FloatDepth ? !state->DepthFloat : !state->Rgba16f) ||
            state->ElementCount != static_cast<std::size_t>(state->Width) * state->Height *
                (state->FloatDepth ? 1u : 4u))
            return false;
        const auto bytesPerPixel = state->FloatDepth ? sizeof(float) : 4u * sizeof(std::uint16_t);
        const auto pitchBytes = static_cast<std::size_t>(pitchPixels) * bytesPerPixel;
        if (pitchBytes > (std::numeric_limits<std::size_t>::max)() / state->Height)
            return false;
        for (std::size_t row = 0; row < state->Height; ++row)
        {
            const auto* source = mapped + row * pitchBytes;
            if (state->FloatDepth)
            {
                std::memcpy(state->DepthFloat.get() + row * state->Width, source,
                    static_cast<std::size_t>(state->Width) * sizeof(float));
            }
            else
            {
                auto* destination = state->Rgba16f.get() + row * state->Width * 4u;
                std::memcpy(destination, source,
                    static_cast<std::size_t>(state->Width) * 4u * sizeof(std::uint16_t));
            }
        }
        return true;
    }

    /** Called only before a copy or after genuine GPU completion and unmapping, on the render thread. */
    void TerrainImageReadback::Finish(const std::shared_ptr<State>& state, Status result)
    {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto retirementStart = std::chrono::steady_clock::now();
#endif
        if (state->Readback)
        {
            state->Access.GpuReadback.DestroyReadback(state->Access.GpuReadback.Context, state->Readback);
            state->Access.GpuReadback.Free(state->Access.GpuReadback.Context, state->Readback);
            state->Readback = nullptr;
        }
        MiniMapLib::Services::Map::Native::RHITextureAcquisition::Release(
            state->Access.Texture, state->Texture);
        state->TargetResource = nullptr;
        state->ResourcesRetired.store(true, std::memory_order_release);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        state->NativeRetirementMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - retirementStart).count();
#endif
        state->Current.store(result, std::memory_order_release);
    }

    /** Signals cancellation without releasing native ownership or stopping completion polls. */
    void TerrainImageReadback::Cancel() noexcept
    {
        if (state_)
            state_->Discard.store(true, std::memory_order_release);
    }

    /** Requests actual GPU-copy completion before readback native owners can be released. */
    void TerrainImageReadback::RequestSynchronousRetirement() noexcept
    {
        RequestGpuCompletionRetirement();
        if (state_)
            state_->WaitForGpuCompletion.store(true, std::memory_order_release);
    }

    /** Keeps cancellation from treating a pre-copy resource release as GPU completion. */
    void TerrainImageReadback::RequestGpuCompletionRetirement() noexcept
    {
        if (!state_)
            return;
        state_->Discard.store(true, std::memory_order_release);
        state_->RequireGpuCompletion.store(true, std::memory_order_release);
    }

    /** Returns positive copy completion evidence, including evidence preserved across Reset. */
    bool TerrainImageReadback::HasGpuCompletionAcknowledgement() const noexcept
    {
        return gpuCompletionAcknowledged_ || (state_ &&
            state_->GpuCompletionAcknowledged.load(std::memory_order_acquire));
    }

    /** Includes callable destruction: callback-local completion flags alone do not establish this boundary. */
    bool TerrainImageReadback::IsRetired() const noexcept
    {
        return !state_ || (state_->ResourcesRetired.load(std::memory_order_acquire) &&
            !state_->Outstanding.load(std::memory_order_acquire) && state_.use_count() == 1);
    }

    /** Reports a definitive pre-copy failure only after callback and native owners have retired. */
    bool TerrainImageReadback::IsTerminalWithoutGpuCopy() const noexcept
    {
        return state_ && IsRetired() &&
            state_->Current.load(std::memory_order_acquire) == Status::Failed && !state_->CopySubmitted;
    }

    /** Detects callback copies that remain alive after an ordered render-fence acknowledgement. */
    bool TerrainImageReadback::HasPendingCallbackOwner() const noexcept
    {
        return state_ && (state_->Outstanding.load(std::memory_order_acquire) || state_.use_count() != 1);
    }

    /** Returns the current immutable observation of asynchronous readback state. */
    TerrainImageReadback::Status TerrainImageReadback::GetStatus() const noexcept
    {
        return state_ ? state_->Current.load(std::memory_order_acquire) : Status::Idle;
    }

    /** Moves packed RGBA16F storage only after completion and native retirement are both acknowledged. */
    std::unique_ptr<std::uint16_t[]> TerrainImageReadback::TakePixels(std::size_t& elementCount) noexcept
    {
        elementCount = 0;
        if (!state_ || !IsRetired() || state_->Current.load(std::memory_order_acquire) != Status::Complete)
            return nullptr;
        elementCount = std::exchange(state_->ElementCount, 0);
        return std::move(state_->Rgba16f);
    }

    /** Transfers native float device depth only after completion and retirement are acknowledged. */
    std::unique_ptr<float[]> TerrainImageReadback::TakeDepthPixels(std::size_t& pixelCount) noexcept
    {
        pixelCount = 0;
        if (!state_ || !IsRetired() || state_->Current.load(std::memory_order_acquire) != Status::Complete ||
            !state_->FloatDepth)
            return nullptr;
        pixelCount = std::exchange(state_->ElementCount, 0);
        return std::move(state_->DepthFloat);
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Returns the timestamp of the successful GPU poll after the caller observes Complete and IsRetired. */
    std::chrono::steady_clock::time_point TerrainImageReadback::GetObservedGpuCompletion() const noexcept
    {
        return state_->ObservedGpuCompletion;
    }

    /** Reads callback-owned lock time after the result's release/acquire publication. */
    double TerrainImageReadback::GetReadbackLockMs() const noexcept
    {
        if (!state_)
            return 0.0;
        static_cast<void>(state_->Current.load(std::memory_order_acquire));
        return state_->ReadbackLockMs;
    }

    /** Reads callback-owned row-copy time after the result's release/acquire publication. */
    double TerrainImageReadback::GetRowCopyMs() const noexcept
    {
        if (!state_)
            return 0.0;
        static_cast<void>(state_->Current.load(std::memory_order_acquire));
        return state_->RowCopyMs;
    }

    /** Reads callback-owned unlock time after the result's release/acquire publication. */
    double TerrainImageReadback::GetReadbackUnlockMs() const noexcept
    {
        if (!state_)
            return 0.0;
        static_cast<void>(state_->Current.load(std::memory_order_acquire));
        return state_->ReadbackUnlockMs;
    }

    /** Reads callback-owned native release time after the result's release/acquire publication. */
    double TerrainImageReadback::GetNativeRetirementMs() const noexcept
    {
        if (!state_)
            return 0.0;
        static_cast<void>(state_->Current.load(std::memory_order_acquire));
        return state_->NativeRetirementMs;
    }
#endif

    /** Drops retired storage and optionally preserves this submission's completion acknowledgement. */
    bool TerrainImageReadback::Reset(bool preserveGpuCompletionAcknowledgement) noexcept
    {
        if (!IsRetired())
            return false;
        if (preserveGpuCompletionAcknowledgement && state_ &&
            state_->GpuCompletionAcknowledged.load(std::memory_order_acquire))
            gpuCompletionAcknowledged_ = true;
        else if (!preserveGpuCompletionAcknowledgement)
            gpuCompletionAcknowledged_ = false;
        state_.reset();
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        submissionCallMs_ = 0.0;
        targetAcquireMs_ = 0.0;
        cpuBufferAllocationMs_ = 0.0;
#endif
        return true;
    }
}


