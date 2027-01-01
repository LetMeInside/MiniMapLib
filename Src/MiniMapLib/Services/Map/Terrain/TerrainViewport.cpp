// Implements generic multi-image BC1/RGBA8 presentation using existing texture receipts and canvas contracts.
// BC1 decoding is temporary; backend resource retirement remains entirely with the supplied ledger.
#include "TerrainViewport.h"
#include <MiniMapLib/Services/Log.h>
#include <MiniMapLib/Services/Textures.h>
#include "Processing/TerrainBc1Codec.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <exception>
#include <list>
#include <limits>
#include <memory>
#include <utility>

namespace MiniMapLib::Services::Map::Terrain
{
    struct TerrainViewport::Presentation
    {
        std::shared_ptr<const TerrainImage> Image;
        std::size_t ChunkIndex = 0;
        Presentation* Next = nullptr;
        MiniMapLib::Services::OwnedTexture Owner;
        bool Retired = false;
        bool Uncertain = false;
        std::uint64_t RetireAfterRenderFrame = 0;
    };

    struct TerrainViewport::PresentationGroup
    {
        Presentation* First = nullptr;
        Presentation* Last = nullptr;
    };

    struct TerrainViewport::ImageSlot
    {
        std::string Id;
        TerrainImageDelivery::Stamp Context;
        std::string RegionId;
        std::int64_t Order = 0;
        std::shared_ptr<const TerrainImage> DesiredImage;
        bool UploadAttempted = false;
        PresentationGroup Current;
        PresentationGroup Staged;
        bool UploadOutcomeObserved = false;
        UploadResult LastUploadOutcome = UploadResult::NoImage;
        mutable bool _drawOutcomeObserved = false;
        mutable std::size_t _lastDrawSubmissionCount = 0;
        mutable std::size_t _lastUnvalidatedTextureCount = 0;
        mutable std::size_t _lastInvalidQuadCount = 0;
    };

    struct TerrainViewport::State
    {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const PresentationTrace* presentationTrace_ = nullptr;
#endif
        explicit State(MiniMapLib::Services::ITextureBackend& textures) noexcept : textures_(textures) {}
        MiniMapLib::Services::ITextureBackend& textures_;
        std::optional<TerrainImageDelivery::Stamp> demand_;
        View view_;
        bool nativeOperationInProgress_ = false;
        std::atomic<std::uint64_t> completedRenderFrames_{0};
        std::list<std::shared_ptr<ImageSlot>> slots_;
        std::list<Presentation> presentations_;
    };

    /** Validates finite pixel endpoints in double precision before converting to canvas coordinates. */
    bool TerrainViewport::View::IsValid() const noexcept
    {
        const double right = static_cast<double>(X) + Width;
        const double bottom = static_cast<double>(Y) + Height;
        const double maximum = (std::numeric_limits<float>::max)();
        return WorldFromViewport.IsValid() && std::isfinite(X) && std::isfinite(Y) &&
            std::isfinite(Width) && std::isfinite(Height) && Width > 0.0f && Height > 0.0f &&
            std::abs(right) <= maximum && std::abs(bottom) <= maximum &&
            static_cast<float>(right) > X && static_cast<float>(bottom) > Y;
    }

    /** Retains only the generic application capability; construction is inert. */
    TerrainViewport::TerrainViewport(MiniMapLib::Services::ITextureBackend& textures)
        : state_(std::make_unique<State>(textures)) {}

    /** Fails explicitly on a violated lifetime precondition rather than discarding unresolved debt. */
    TerrainViewport::~TerrainViewport()
    {
        if (state_->nativeOperationInProgress_ || HasReceipts()) std::terminate();
    }

    /** Uses existing service observation identity verbatim. */
    bool TerrainViewport::SameStamp(const TerrainImageDelivery::Stamp& left,
        const TerrainImageDelivery::Stamp& right) noexcept
    {
        return left.WorldId == right.WorldId && left.SessionGeneration == right.SessionGeneration &&
            left.SelectionRevision == right.SelectionRevision && left.RequestGeneration == right.RequestGeneration;
    }

    /** Allows immutable content reuse while treating changed placement or color as a replacement. */
    bool TerrainViewport::SameImage(const TerrainImage& left, const TerrainImage& right) noexcept
    {
        const auto& a = left.GetRegistration();
        const auto& b = right.GetRegistration();
        return left.GetIdentity() == right.GetIdentity() && left.GetWidthPixels() == right.GetWidthPixels() &&
            left.GetHeightPixels() == right.GetHeightPixels() && left.GetEncoding() == right.GetEncoding() &&
            left.IsSRgb() == right.IsSRgb() &&
            std::ranges::equal(left.GetOccupancy(), right.GetOccupancy()) &&
            a.Origin.X == b.Origin.X && a.Origin.Y == b.Origin.Y && a.U.X == b.U.X && a.U.Y == b.U.Y &&
            a.V.X == b.V.X && a.V.Y == b.V.Y;
    }

    /** Uses only the existing authoritative selection fields; requests remain independent per slot. */
    bool TerrainViewport::SameSelection(const TerrainImageDelivery::Stamp& left,
        const TerrainImageDelivery::Stamp& right) noexcept
    {
        return left.WorldId == right.WorldId && left.SessionGeneration == right.SessionGeneration &&
            left.SelectionRevision == right.SelectionRevision;
    }

    /** Keeps presentation order independent of upload completion and delivery arrival. */
    bool TerrainViewport::SlotPrecedes(const std::shared_ptr<ImageSlot>& left,
        const std::shared_ptr<ImageSlot>& right) noexcept
    {
        return left->Order != right->Order ? left->Order < right->Order : left->Id < right->Id;
    }

    /** Returns only currently declared demand, without allocating or resurrecting a slot. */
    std::shared_ptr<TerrainViewport::ImageSlot> TerrainViewport::FindSlot(const std::string& slotId) const noexcept
    {
        for (const auto& slot : state_->slots_)
            if (slot->Id == slotId) return slot;
        return {};
    }

    /** Counts nonowning links without changing their receipt ownership. */
    std::size_t TerrainViewport::CountPresentations(const PresentationGroup& group) noexcept
    {
        std::size_t count = 0;
        for (const Presentation* presentation = group.First; presentation; presentation = presentation->Next)
        {
            ++count;
        }
        return count;
    }

    /** Names each viewport upload result without exposing unstable numeric values. */
    const char* TerrainViewport::UploadResultName(UploadResult result) noexcept
    {
        switch (result)
        {
        case UploadResult::NoImage: return "NoImage";
        case UploadResult::Unchanged: return "Unchanged";
        case UploadResult::AlreadyAttempted: return "AlreadyAttempted";
        case UploadResult::Busy: return "Busy";
        case UploadResult::Unavailable: return "Unavailable";
        case UploadResult::Rejected: return "Rejected";
        case UploadResult::Retained: return "Retained";
        case UploadResult::Superseded: return "Superseded";
        case UploadResult::Progress: return "Progress";
        case UploadResult::Published: return "Published";
        }
        return "Unknown";
    }

    /** Emits one Warning receipt only when this slot's upload outcome changes. */
    void TerrainViewport::LogUploadOutcomeIfChanged(const std::shared_ptr<ImageSlot>& slot,
        UploadResult result) noexcept
    {
        if (slot->UploadOutcomeObserved && slot->LastUploadOutcome == result) return;
        slot->UploadOutcomeObserved = true;
        slot->LastUploadOutcome = result;
        const auto image = slot->DesiredImage;
        const auto occupiedChunks = image
            ? TerrainImage::CountOccupied(image->GetOccupancy(), image->GetChunkCount()) : 0u;
        const auto severity = result == UploadResult::Rejected
            ? MiniMapLib::Services::Level::Warn
            : MiniMapLib::Services::Level::Debug;
        MiniMapLib::Services::Logf(severity,
            "Terrain viewport upload outcome changed, slot = %s, region = %s, world = %s, sessionGeneration = %llu, selectionRevision = %llu, requestGeneration = %llu, outcome = %s, occupiedChunks = %zu, currentTextures = %zu, stagedTextures = %zu",
            slot->Id.c_str(), slot->RegionId.c_str(), slot->Context.WorldId.c_str(),
            static_cast<unsigned long long>(slot->Context.SessionGeneration),
            static_cast<unsigned long long>(slot->Context.SelectionRevision),
            static_cast<unsigned long long>(slot->Context.RequestGeneration), UploadResultName(result),
            occupiedChunks, CountPresentations(slot->Current), CountPresentations(slot->Staged));
    }

    /** Geometry updates never invalidate same-selection images or initiate uploads. */
    bool TerrainViewport::SetDemand(const TerrainImageDelivery::Stamp& selection, const View& view)
    {
        if (selection.WorldId.empty() || !selection.SessionGeneration || !selection.SelectionRevision ||
            !view.IsValid()) return false;
        auto nextSelection = selection;
        nextSelection.RequestGeneration = 0;
        if (!state_->demand_ || !SameSelection(*state_->demand_, selection)) WithdrawAll("selectionChanged");
        state_->demand_ = std::move(nextSelection);
        state_->view_ = view;
        return true;
    }

    /** Updates one exact request while preserving unrelated slots and same-region completed imagery. */
    bool TerrainViewport::DeclareSlot(std::string slotId, const TerrainImageDelivery::Stamp& context,
        std::string regionId, std::int64_t order)
    {
        if (slotId.empty() || !state_->demand_ || !SameSelection(*state_->demand_, context) ||
            !context.RequestGeneration) return false;
        auto nextContext = context;
        auto slot = FindSlot(slotId);
        const bool orderChanged = !slot || slot->Order != order;
        if (!slot)
        {
            slot = std::make_shared<ImageSlot>();
            slot->Id = std::move(slotId);
            state_->slots_.push_back(slot);
        }
        if (!SameStamp(slot->Context, context) || slot->RegionId != regionId)
        {
            if (slot->RegionId != regionId)
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Debug,
                    "Terrain viewport presentation withdrawn, slot = %s, world = %s, sessionGeneration = %llu, selectionRevision = %llu, requestGeneration = %llu, reason = regionChanged, currentTextures = %zu, stagedTextures = %zu",
                    slot->Id.c_str(), slot->Context.WorldId.c_str(),
                    static_cast<unsigned long long>(slot->Context.SessionGeneration),
                    static_cast<unsigned long long>(slot->Context.SelectionRevision),
                    static_cast<unsigned long long>(slot->Context.RequestGeneration),
                    CountPresentations(slot->Current), CountPresentations(slot->Staged));
                RetirePresentations(slot->Current);
            }
            else if (CountPresentations(slot->Staged) != 0)
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Warn,
                    "Terrain viewport staged ownership withdrawn, slot = %s, world = %s, sessionGeneration = %llu, selectionRevision = %llu, requestGeneration = %llu, reason = requestReplaced, currentTextures = %zu, stagedTextures = %zu",
                    slot->Id.c_str(), slot->Context.WorldId.c_str(),
                    static_cast<unsigned long long>(slot->Context.SessionGeneration),
                    static_cast<unsigned long long>(slot->Context.SelectionRevision),
                    static_cast<unsigned long long>(slot->Context.RequestGeneration),
                    CountPresentations(slot->Current), CountPresentations(slot->Staged));
            }
            RetirePresentations(slot->Staged);
            slot->DesiredImage.reset();
            slot->UploadAttempted = false;
            slot->UploadOutcomeObserved = false;
        }
        slot->Context = std::move(nextContext);
        slot->RegionId = std::move(regionId);
        slot->Order = order;
        if (orderChanged) state_->slots_.sort(SlotPrecedes);
        return true;
    }

    /** Rejects stale snapshots before interpreting availability or retaining an image. */
    TerrainViewport::DeliveryResult TerrainViewport::AcceptDelivery(
        const std::string& slotId, const TerrainImageDelivery& delivery)
    {
        const auto slot = FindSlot(slotId);
        if (!slot || !SameStamp(slot->Context, delivery.Context) || delivery.RegionId != slot->RegionId)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Warn,
                "Terrain image delivery rejected, slot = %s, region = %s, deliveryWorld = %s, sessionGeneration = %llu, selectionRevision = %llu, requestGeneration = %llu, reason = staleOrUndeclared, declared = %u",
                slotId.c_str(), delivery.RegionId.c_str(), delivery.Context.WorldId.c_str(),
                static_cast<unsigned long long>(delivery.Context.SessionGeneration),
                static_cast<unsigned long long>(delivery.Context.SelectionRevision),
                static_cast<unsigned long long>(delivery.Context.RequestGeneration), slot ? 1u : 0u);
            return DeliveryResult::Stale;
        }
        switch (delivery.State)
        {
        case TerrainImageDelivery::Availability::Pending:
            return DeliveryResult::Pending;
        case TerrainImageDelivery::Availability::Failed:
            return DeliveryResult::Failed;
        case TerrainImageDelivery::Availability::Unavailable:
            WithdrawSlotWithReason(slotId, "deliveryUnavailable");
            return DeliveryResult::Withdrawn;
        case TerrainImageDelivery::Availability::Ready:
            if (!delivery.HasReadyImage())
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Terrain image delivery rejected, operation = ValidateReadyImage, slot = %s, region = %s, world = %s, sessionGeneration = %llu, selectionRevision = %llu, requestGeneration = %llu, reason = missingOrInvalidReadyImage",
                    slot->Id.c_str(), delivery.RegionId.c_str(), delivery.Context.WorldId.c_str(),
                    static_cast<unsigned long long>(delivery.Context.SessionGeneration),
                    static_cast<unsigned long long>(delivery.Context.SelectionRevision),
                    static_cast<unsigned long long>(delivery.Context.RequestGeneration));
                return DeliveryResult::Invalid;
            }
            const bool imageChanged = !slot->DesiredImage || !SameImage(*slot->DesiredImage, *delivery.Image);
            if (imageChanged)
            {
                RetirePresentations(slot->Staged);
                slot->UploadAttempted = false;
                slot->DesiredImage = delivery.Image;
            }
            if (delivery.Image->IsEmpty())
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Warn,
                    "Terrain viewport presentation withdrawn, slot = %s, world = %s, sessionGeneration = %llu, selectionRevision = %llu, requestGeneration = %llu, reason = readyImageEmpty, currentTextures = %zu, stagedTextures = %zu",
                    slot->Id.c_str(), delivery.Context.WorldId.c_str(),
                    static_cast<unsigned long long>(delivery.Context.SessionGeneration),
                    static_cast<unsigned long long>(delivery.Context.SelectionRevision),
                    static_cast<unsigned long long>(delivery.Context.RequestGeneration),
                    CountPresentations(slot->Current), CountPresentations(slot->Staged));
                RetirePresentations(slot->Current);
            }
            if (imageChanged)
            {
                slot->UploadOutcomeObserved = false;
                const auto occupiedChunks = TerrainImage::CountOccupied(
                    delivery.Image->GetOccupancy(), delivery.Image->GetChunkCount());
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Debug,
                    "Terrain image delivery accepted, source = %s, slot = %s, region = %s, world = %s, sessionGeneration = %llu, selectionRevision = %llu, requestGeneration = %llu, width = %u, height = %u, occupiedChunks = %zu, empty = %u, currentTextures = %zu, stagedTextures = %zu",
                    delivery.Source.SourceId.c_str(), slot->Id.c_str(), delivery.RegionId.c_str(),
                    delivery.Context.WorldId.c_str(),
                    static_cast<unsigned long long>(delivery.Context.SessionGeneration),
                    static_cast<unsigned long long>(delivery.Context.SelectionRevision),
                    static_cast<unsigned long long>(delivery.Context.RequestGeneration),
                    delivery.Image->GetWidthPixels(), delivery.Image->GetHeightPixels(), occupiedChunks,
                    delivery.Image->IsEmpty() ? 1u : 0u, CountPresentations(slot->Current),
                    CountPresentations(slot->Staged));
            }
            return DeliveryResult::Accepted;
        }
        return DeliveryResult::Invalid;
    }

    /** Finds the next set occupancy bit without reading or decoding payloads. */
    std::size_t TerrainViewport::FindOccupiedChunk(const TerrainImage& image, std::size_t start) noexcept
    {
        const auto occupancy = image.GetOccupancy();
        while (start < image.GetChunkCount() && !(occupancy[start / 8u] & (1u << (start % 8u))))
            ++start;
        return start;
    }

    /** Admits at most one occupied chunk and preserves the previous publication during replacement. */
    TerrainViewport::UploadResult TerrainViewport::Upload(const std::string& slotId)
    {
        if (state_->nativeOperationInProgress_) return UploadResult::Busy;
        const auto slot = FindSlot(slotId);
        if (!slot || !slot->DesiredImage || slot->DesiredImage->IsEmpty()) return UploadResult::NoImage;
        const auto& image = *slot->DesiredImage;
        if (slot->Current.First && SameImage(*slot->Current.First->Image, image))
            return UploadResult::Unchanged;
        if (slot->UploadAttempted) return UploadResult::AlreadyAttempted;
        if (!state_->textures_.Available())
        {
            LogUploadOutcomeIfChanged(slot, UploadResult::Unavailable);
            return UploadResult::Unavailable;
        }
        const auto start = slot->Staged.Last ? slot->Staged.Last->ChunkIndex + 1u : 0u;
        const auto result = UploadChunk(slot, FindOccupiedChunk(image, start));
        LogUploadOutcomeIfChanged(slot, result);
        return result;
    }

    /** Acquires exactly one occupied chunk and retains its inputs across native reentrancy. */
    TerrainViewport::UploadResult TerrainViewport::UploadChunk(
        const std::shared_ptr<ImageSlot>& slot, std::size_t chunkIndex)
    {
        const auto context = slot->Context;
        const auto regionId = slot->RegionId;
        const auto image = slot->DesiredImage;
        const auto dimension = TerrainImage::ChunkDimension;
        auto uploadPixels = image->GetChunkBytes(chunkIndex);
        if (uploadPixels.empty()) return UploadResult::NoImage;
        std::vector<std::uint8_t> decodedPixels;
        if (image->GetEncoding() == TerrainImage::Encoding::Bc1)
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            PresentationTrace::Scope decoding(state_->presentationTrace_, PresentationTrace::Activity::Decode);
#endif
            if (!Processing::TerrainBc1Codec::Decode(uploadPixels, dimension, dimension, decodedPixels, true))
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Terrain viewport upload failed, operation = DecodeBc1Chunk, regionId = %s, generation = %llu, chunkIndex = %llu, imageWidth = %u, imageHeight = %u",
                    regionId.c_str(), static_cast<unsigned long long>(context.RequestGeneration),
                    static_cast<unsigned long long>(chunkIndex), image->GetWidthPixels(), image->GetHeightPixels());
                slot->UploadAttempted = true;
                RetirePresentations(slot->Staged);
                return UploadResult::Rejected;
            }
            uploadPixels = decodedPixels;
        }
        state_->presentations_.emplace_back();
        auto& candidate = state_->presentations_.back();
        candidate.Image = image;
        candidate.ChunkIndex = chunkIndex;
        slot->UploadAttempted = true;
        const MiniMapLib::Services::TextureSize size{dimension, dimension};
        state_->nativeOperationInProgress_ = true;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        PresentationTrace::Scope uploading(state_->presentationTrace_, PresentationTrace::Activity::Upload);
#endif
        const auto result = state_->textures_.UploadRGBA(uploadPixels, size, {{}, size}, candidate.Owner);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        uploading.End();
#endif
        state_->nativeOperationInProgress_ = false;
        return FinishUpload(candidate, result, slot, context, regionId);
    }

    /** Native completion alone does not authorize publication after a reentrant withdrawal/replacement. */
    TerrainViewport::UploadResult TerrainViewport::FinishUpload(Presentation& candidate,
        MiniMapLib::Services::UploadState result, const std::shared_ptr<ImageSlot>& slot,
        const TerrainImageDelivery::Stamp& context,
        const std::string& regionId) noexcept
    {
        const auto actualSize = candidate.Owner.Size();
        const bool validated = result == MiniMapLib::Services::UploadState::Complete &&
            candidate.Owner.IsValidated() && actualSize &&
            actualSize->width == TerrainImage::ChunkDimension &&
            actualSize->height == TerrainImage::ChunkDimension;
        const bool current = FindSlot(slot->Id) == slot && SameStamp(slot->Context, context) &&
            slot->RegionId == regionId &&
            slot->DesiredImage == candidate.Image;
        const char* validationFailure = result != MiniMapLib::Services::UploadState::Complete
            ? result == MiniMapLib::Services::UploadState::Rejected ? "backendRejected" :
                result == MiniMapLib::Services::UploadState::Unavailable ? "backendUnavailable" :
                "backendOwnershipUncertain"
            : !candidate.Owner.IsValidated() ? "textureOwnershipUnvalidated" :
                !actualSize ? "textureSizeUnavailable" : "textureSizeMismatch";
        if (validated && current)
        {
            if (slot->Staged.Last)
                slot->Staged.Last->Next = &candidate;
            else
                slot->Staged.First = &candidate;
            slot->Staged.Last = &candidate;
            const auto occupiedChunks = TerrainImage::CountOccupied(
                candidate.Image->GetOccupancy(), candidate.Image->GetChunkCount());
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Debug,
                "Terrain texture chunk upload validated, slot = %s, region = %s, world = %s, sessionGeneration = %llu, selectionRevision = %llu, requestGeneration = %llu, chunkIndex = %zu, occupiedChunks = %zu, currentTextures = %zu, stagedTextures = %zu",
                slot->Id.c_str(), regionId.c_str(), context.WorldId.c_str(),
                static_cast<unsigned long long>(context.SessionGeneration),
                static_cast<unsigned long long>(context.SelectionRevision),
                static_cast<unsigned long long>(context.RequestGeneration), candidate.ChunkIndex,
                occupiedChunks, CountPresentations(slot->Current), CountPresentations(slot->Staged));
            if (FindOccupiedChunk(*candidate.Image, candidate.ChunkIndex + 1u) < candidate.Image->GetChunkCount())
            {
                slot->UploadAttempted = false;
                return UploadResult::Progress;
            }
            RetirePresentations(slot->Current);
            slot->Current = std::exchange(slot->Staged, {});
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Debug,
                "Terrain image published, source = %s, slot = %s, region = %s, world = %s, sessionGeneration = %llu, selectionRevision = %llu, requestGeneration = %llu, width = %u, height = %u, occupiedChunks = %zu, currentTextures = %zu, stagedTextures = %zu",
                candidate.Image->GetIdentity().SourceId.c_str(), slot->Id.c_str(), regionId.c_str(),
                context.WorldId.c_str(), static_cast<unsigned long long>(context.SessionGeneration),
                static_cast<unsigned long long>(context.SelectionRevision),
                static_cast<unsigned long long>(context.RequestGeneration),
                candidate.Image->GetWidthPixels(), candidate.Image->GetHeightPixels(), occupiedChunks,
                CountPresentations(slot->Current), CountPresentations(slot->Staged));
            return UploadResult::Published;
        }
        if (!validated && (result != MiniMapLib::Services::UploadState::Unavailable || candidate.Owner.HasRecord()))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain texture upload validation failed, operation = ValidateUploadedChunk, slot = %s, region = %s, world = %s, sessionGeneration = %llu, selectionRevision = %llu, requestGeneration = %llu, chunkIndex = %zu, reason = %s, uploadState = %d, ownerValidated = %u, ownerHasRecord = %u, actualWidth = %u, actualHeight = %u, expectedWidth = %u, expectedHeight = %u, requestStillCurrent = %u",
                slot->Id.c_str(), regionId.c_str(), context.WorldId.c_str(),
                static_cast<unsigned long long>(context.SessionGeneration),
                static_cast<unsigned long long>(context.SelectionRevision),
                static_cast<unsigned long long>(context.RequestGeneration), candidate.ChunkIndex,
                validationFailure, static_cast<int>(result), candidate.Owner.IsValidated() ? 1u : 0u,
                candidate.Owner.HasRecord() ? 1u : 0u, actualSize ? actualSize->width : 0u,
                actualSize ? actualSize->height : 0u, TerrainImage::ChunkDimension,
                TerrainImage::ChunkDimension, current ? 1u : 0u);
        }
        // Retry only when the backend reports unavailability with no ownership obligation.
        if (result == MiniMapLib::Services::UploadState::Unavailable && !candidate.Owner.HasRecord())
        {
            state_->presentations_.pop_back();
            if (!current) return UploadResult::Superseded;
            slot->UploadAttempted = false;
            return UploadResult::Unavailable;
        }
        if (current) RetirePresentations(slot->Staged);
        candidate.Retired = true;
        candidate.Uncertain = !validated && candidate.Owner.HasRecord();
        if (candidate.Uncertain) return UploadResult::Retained;
        if (candidate.Owner.HasRecord()) return UploadResult::Superseded;
        state_->presentations_.pop_back();
        return UploadResult::Rejected;
    }

    /** Removes publication immediately while retaining receipt ownership through CPU draw grace. */
    void TerrainViewport::RetirePresentations(PresentationGroup& group) noexcept
    {
        const auto retireAfter = state_->completedRenderFrames_.load(std::memory_order_relaxed) + 3;
        auto* presentation = std::exchange(group, {}).First;
        while (presentation)
        {
            presentation->Retired = true;
            presentation->RetireAfterRenderFrame = retireAfter;
            presentation = std::exchange(presentation->Next, nullptr);
        }
    }

    /** Projects the occupied tile's original image-edge coordinates through viewport registration. */
    bool TerrainViewport::BuildQuad(const Presentation& presentation,
        MiniMapLib::Services::Quad& positions) const noexcept
    {
        if (!state_->view_.IsValid()) return false;
        const auto& image = *presentation.Image;
        const auto& registration = image.GetRegistration();
        const auto tileX = presentation.ChunkIndex % image.GetChunkColumns();
        const auto tileY = presentation.ChunkIndex / image.GetChunkColumns();
        const double tileU = static_cast<double>(TerrainImage::ChunkDimension) / image.GetWidthPixels();
        const double tileV = static_cast<double>(TerrainImage::ChunkDimension) / image.GetHeightPixels();
        constexpr std::array<TerrainImage::Point, 4> corners{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
        const double maximum = (std::numeric_limits<float>::max)();
        for (std::size_t index = 0; index < corners.size(); ++index)
        {
            const auto world = registration.ImageToWorld((static_cast<double>(tileX) + corners[index].X) * tileU,
                (static_cast<double>(tileY) + corners[index].Y) * tileV);
            const auto local = state_->view_.WorldFromViewport.WorldToImage(world);
            if (!local) return false;
            const double x = state_->view_.X + local->X * state_->view_.Width;
            const double y = state_->view_.Y + local->Y * state_->view_.Height;
            if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > maximum || std::abs(y) > maximum)
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Terrain viewport tile projection failed, operation = ValidateProjectedCoordinate, chunkIndex = %llu, cornerIndex = %llu, x = %.17g, y = %.17g, maximumFloatMagnitude = %.17g",
                    static_cast<unsigned long long>(presentation.ChunkIndex),
                    static_cast<unsigned long long>(index), x, y, maximum);
                return false;
            }
            positions[index] = {static_cast<float>(x), static_cast<float>(y)};
        }
        return true;
    }

    /** Draws each independently registered image under one shared, exception-balanced canvas clip. */
    bool TerrainViewport::Draw(MiniMapLib::Services::ICanvas& canvas) const
    {
        if (state_->nativeOperationInProgress_ || !state_->demand_ || state_->slots_.empty()) return false;
        bool drawn = false;
        const auto layer = MiniMapLib::Services::DrawLayer::Window;
        const MiniMapLib::Services::Quad uv{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
        canvas.PushClip(layer, {state_->view_.X, state_->view_.Y}, {state_->view_.X + state_->view_.Width, state_->view_.Y + state_->view_.Height}, true);
        try
        {
            for (const auto& slot : state_->slots_)
            {
                std::size_t submittedCount = 0;
                std::size_t unvalidatedTextureCount = 0;
                std::size_t invalidQuadCount = 0;
                for (const auto* presentation = slot->Current.First; presentation;
                    presentation = presentation->Next)
                {
                    if (!presentation->Owner.IsValidated())
                    {
                        ++unvalidatedTextureCount;
                        continue;
                    }
                    MiniMapLib::Services::Quad positions{};
                    if (!BuildQuad(*presentation, positions))
                    {
                        ++invalidQuadCount;
                        continue;
                    }
                    canvas.ImageQuad(layer, presentation->Owner.View(), positions, uv, 0xFFFFFFFFu);
                    drawn = true;
                    ++submittedCount;
                }
                if (!slot->_drawOutcomeObserved || slot->_lastDrawSubmissionCount != submittedCount ||
                    slot->_lastUnvalidatedTextureCount != unvalidatedTextureCount ||
                    slot->_lastInvalidQuadCount != invalidQuadCount)
                {
                    slot->_drawOutcomeObserved = true;
                    slot->_lastDrawSubmissionCount = submittedCount;
                    slot->_lastUnvalidatedTextureCount = unvalidatedTextureCount;
                    slot->_lastInvalidQuadCount = invalidQuadCount;
                    const char* reason = submittedCount != 0 ? "submitted" :
                        unvalidatedTextureCount != 0 ? "textureUnvalidated" :
                        invalidQuadCount != 0 ? "invalidQuad" : "noCurrentTexture";
                    const auto severity = std::strcmp(reason, "submitted") == 0 ||
                        std::strcmp(reason, "noCurrentTexture") == 0
                        ? MiniMapLib::Services::Level::Debug
                        : MiniMapLib::Services::Level::Warn;
                    MiniMapLib::Services::Logf(severity,
                        "Terrain viewport draw submission changed, slot = %s, region = %s, world = %s, sessionGeneration = %llu, selectionRevision = %llu, requestGeneration = %llu, result = %s, submittedImages = %zu, currentTextures = %zu, stagedTextures = %zu, unvalidatedTextures = %zu, invalidQuads = %zu",
                        slot->Id.c_str(), slot->RegionId.c_str(), slot->Context.WorldId.c_str(),
                        static_cast<unsigned long long>(slot->Context.SessionGeneration),
                        static_cast<unsigned long long>(slot->Context.SelectionRevision),
                        static_cast<unsigned long long>(slot->Context.RequestGeneration), reason,
                        submittedCount, CountPresentations(slot->Current), CountPresentations(slot->Staged),
                        unvalidatedTextureCount, invalidQuadCount);
                }
            }
        }
        catch (...)
        {
            canvas.PopClip(layer);
            throw;
        }
        canvas.PopClip(layer);
        return drawn;
    }

    /** Counts completed CPU render callbacks only; the texture backend owns actual GPU fences. */
    void TerrainViewport::CompleteRenderFrame() noexcept
    {
        state_->completedRenderFrames_.fetch_add(1, std::memory_order_relaxed);
    }

    /** Removes demand before any later delivery can recreate the withdrawn presentation. */
    void TerrainViewport::WithdrawSlot(const std::string& slotId) noexcept
    {
        WithdrawSlotWithReason(slotId, "applicationWithdrawal");
    }

    /** Retires one exact slot and records the last current and staged presentation ownership. */
    void TerrainViewport::WithdrawSlotWithReason(const std::string& slotId, const char* reason) noexcept
    {
        for (auto entry = state_->slots_.begin(); entry != state_->slots_.end(); ++entry)
        {
            if ((*entry)->Id != slotId) continue;
            const auto& slot = *entry;
            const auto severity = reason && std::strcmp(reason, "applicationWithdrawal") == 0
                ? MiniMapLib::Services::Level::Debug
                : MiniMapLib::Services::Level::Warn;
            MiniMapLib::Services::Logf(severity,
                "Terrain viewport slot withdrawn, slot = %s, region = %s, world = %s, sessionGeneration = %llu, selectionRevision = %llu, requestGeneration = %llu, reason = %s, currentTextures = %zu, stagedTextures = %zu",
                slot->Id.c_str(), slot->RegionId.c_str(), slot->Context.WorldId.c_str(),
                static_cast<unsigned long long>(slot->Context.SessionGeneration),
                static_cast<unsigned long long>(slot->Context.SelectionRevision),
                static_cast<unsigned long long>(slot->Context.RequestGeneration), reason,
                CountPresentations(slot->Current), CountPresentations(slot->Staged));
            RetirePresentations((*entry)->Current);
            RetirePresentations((*entry)->Staged);
            state_->slots_.erase(entry);
            return;
        }
    }

    /** Invalidates every slot while retaining the single existing receipt ledger for draining. */
    void TerrainViewport::Withdraw() noexcept
    {
        WithdrawAll("applicationWithdrawal");
    }

    /** Withdraws every slot while reporting the selection or application transition. */
    void TerrainViewport::WithdrawAll(const char* reason) noexcept
    {
        state_->demand_.reset();
        for (const auto& slot : state_->slots_)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Debug,
                "Terrain viewport slot withdrawn, slot = %s, region = %s, world = %s, sessionGeneration = %llu, selectionRevision = %llu, requestGeneration = %llu, reason = %s, currentTextures = %zu, stagedTextures = %zu",
                slot->Id.c_str(), slot->RegionId.c_str(), slot->Context.WorldId.c_str(),
                static_cast<unsigned long long>(slot->Context.SessionGeneration),
                static_cast<unsigned long long>(slot->Context.SelectionRevision),
                static_cast<unsigned long long>(slot->Context.RequestGeneration), reason,
                CountPresentations(slot->Current), CountPresentations(slot->Staged));
            RetirePresentations(slot->Current);
            RetirePresentations(slot->Staged);
        }
        state_->slots_.clear();
    }

    /** Retains unavailable receipts; blocks replay of uncertain ownership and erases only returned debt. */
    bool TerrainViewport::DrainRetirements(bool drawsDetached) noexcept
    {
        if (state_->nativeOperationInProgress_) return false;
        state_->nativeOperationInProgress_ = true;
        for (auto entry = state_->presentations_.begin(); entry != state_->presentations_.end();)
        {
            if (!entry->Retired || entry->Uncertain || (!drawsDetached &&
                state_->completedRenderFrames_.load(std::memory_order_relaxed) < entry->RetireAfterRenderFrame))
            {
                ++entry;
                continue;
            }
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            PresentationTrace::Scope releasing(state_->presentationTrace_, PresentationTrace::Activity::Release);
#endif
            const auto result = state_->textures_.Release(entry->Owner);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            releasing.End();
            if (state_->presentationTrace_ && state_->presentationTrace_->Released)
                state_->presentationTrace_->Released(state_->presentationTrace_->Context, result,
                    (result == MiniMapLib::Services::ReleaseState::Returned ||
                        result == MiniMapLib::Services::ReleaseState::Empty) && !entry->Owner.HasRecord());
#endif
            if ((result == MiniMapLib::Services::ReleaseState::Returned ||
                result == MiniMapLib::Services::ReleaseState::Empty) && !entry->Owner.HasRecord())
                entry = state_->presentations_.erase(entry);
            else
            {
                entry->Uncertain = result == MiniMapLib::Services::ReleaseState::OwnershipUncertain;
                ++entry;
            }
        }
        state_->nativeOperationInProgress_ = false;
        return !HasReceipts();
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Keeps observer lifetime outside the same upload/reentrancy contract used by ordinary callers. */
    TerrainViewport::UploadResult TerrainViewport::Upload(const std::string& slotId, const PresentationTrace& trace)
    {
        if (state_->nativeOperationInProgress_) return UploadResult::Busy;
        state_->presentationTrace_ = &trace;
        try
        {
            const auto result = Upload(slotId);
            state_->presentationTrace_ = nullptr;
            return result;
        }
        catch (...)
        {
            state_->presentationTrace_ = nullptr;
            throw;
        }
    }

    /** Observes the same release loop without changing grace, receipt retention or uncertainty handling. */
    bool TerrainViewport::DrainRetirements(bool drawsDetached, const PresentationTrace& trace) noexcept
    {
        if (state_->nativeOperationInProgress_) return false;
        state_->presentationTrace_ = &trace;
        const bool result = DrainRetirements(drawsDetached);
        state_->presentationTrace_ = nullptr;
        return result;
    }
#endif

    /** Includes unresolved debt even after explicit withdrawal or backend draw-identity invalidation. */
    bool TerrainViewport::HasReceipts() const noexcept
    {
        for (const auto& presentation : state_->presentations_)
            if (presentation.Owner.HasRecord()) return true;
        return false;
    }
}
