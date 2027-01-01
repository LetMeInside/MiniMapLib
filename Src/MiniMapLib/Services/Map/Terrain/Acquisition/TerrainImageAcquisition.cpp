    // Implements demand-driven terrain source inspection, private page cache coordination and immutable delivery.
// Each advancement completes available work for one request; native/provider calls remain synchronous and application-admitted.
#include "TerrainImageAcquisition.h"
#include <MiniMapLib/Services/Map/Terrain/Processing/TerrainBc1Codec.h>
#include <algorithm>
#include <limits>
#include <utility>

namespace MiniMapLib::Services::Map::Terrain::Acquisition
{
    /** Call-local sink. Owns canonical terrain before returning to the provider; never retains borrowed spans. */
    class TerrainImageAcquisition::SourceIngestion final : public ITerrainSourceRetrieval::Ingestion
    {
    public:
        /** Copies the successfully inspected contract and affine registration for one retrieval operation. */
        SourceIngestion(ITerrainSourceRetrieval::Inspection expected, TerrainImage::Registration registration)
            : _expected(std::move(expected)), _registration(registration) {}
        /** Validates exactly one submission, copies its bytes and delegates canonical admission to M2b. */
        bool AcceptBc1(const ITerrainSourceRetrieval::Inspection& source,
            std::span<const std::uint8_t> blocks) override
        {
            if (_submitted)
            {
                Reject("Terrain retrieval submitted more than one image.");
                return false;
            }
            if (!SameInspection(source, _expected))
            {
                Reject("Terrain retrieval image does not match inspected source metadata.");
                return false;
            }
            if (!TerrainImage::IsValidSourceDimensions(source.WidthPixels, source.HeightPixels))
            {
                Reject("Terrain retrieval supplied invalid BC1 source dimensions.");
                return false;
            }
            if (!Processing::TerrainBc1Codec::Validate(blocks, source.WidthPixels, source.HeightPixels))
            {
                Reject("Terrain retrieval supplied invalid BC1 block bytes.");
                return false;
            }
            _submitted = true;
            std::vector<std::uint8_t> owned(blocks.begin(), blocks.end());
            auto image = TerrainService::IngestBc1(source.Source, source.WidthPixels, source.HeightPixels,
                _registration, source.SRgb, std::move(owned));
            if (!image)
            {
                Reject("Canonical BC1 image processing rejected inspected source bytes.");
                return false;
            }
            _image = std::make_shared<const TerrainImage>(*image);
            return true;
        }
        /** Converts borrowed RGB source rows into canonical BC1 before returning to the provider. */
        bool AcceptRgb(const ITerrainSourceRetrieval::Inspection& source,
            std::span<const std::uint8_t> pixels) override
        {
            const auto rowBytes = static_cast<std::size_t>(source.WidthPixels) * 3u;
            const auto rowCount = source.HeightPixels == 0 ? 0u :
                static_cast<std::size_t>(source.HeightPixels - 1u);
            if (_submitted)
            {
                Reject("Terrain retrieval submitted more than one image.");
                return false;
            }
            if (!SameInspection(source, _expected))
            {
                Reject("Terrain retrieval image does not match inspected source metadata.");
                return false;
            }
            if (source.Encoding != ITerrainSourceRetrieval::SourceEncoding::Rgb)
            {
                Reject("Terrain retrieval supplied RGB rows for a non-RGB source.");
                return false;
            }
            if (source.RowStrideBytes < rowBytes ||
                (rowCount > 0 && source.RowStrideBytes >
                    (std::numeric_limits<std::size_t>::max() - rowBytes) / rowCount))
            {
                Reject("Terrain retrieval supplied an invalid RGB row stride.");
                return false;
            }
            const auto requiredBytes = rowCount * source.RowStrideBytes + rowBytes;
            if (pixels.size() < requiredBytes)
            {
                Reject("Terrain retrieval supplied fewer RGB bytes than its inspected layout requires.");
                return false;
            }
            _submitted = true;
            auto image = TerrainService::IngestRgb(source.Source, source.WidthPixels, source.HeightPixels,
                _registration, source.SRgb, pixels, source.RowStrideBytes);
            if (!image)
            {
                Reject("Canonical RGB image processing rejected inspected source bytes.");
                return false;
            }
            _image = std::make_shared<const TerrainImage>(*image);
            return true;
        }
        /** Returns the sole immutable submission only if the complete sink interaction was valid. */
        std::shared_ptr<const TerrainImage> GetImage() const noexcept
        {
            return _invalid ? nullptr : _image;
        }

        /** Returns the first precise reason the ingestion contract rejected source data. */
        const std::string& FailureReason() const noexcept
        {
            return _failureReason;
        }

    private:
        /** Marks the sole failed sink interaction and preserves its first cause. */
        void Reject(std::string reason)
        {
            _invalid = true;
            if (_failureReason.empty())
            {
                _failureReason = std::move(reason);
            }
        }

        ITerrainSourceRetrieval::Inspection _expected;
        TerrainImage::Registration _registration;
        std::shared_ptr<const TerrainImage> _image;
        std::string _failureReason;
        bool _submitted = false;
        bool _invalid = false;
    };

    /** Captures physical selection evidence separately from the requested source sample. */
    TerrainImageAcquisition::TerrainImageAcquisition(TerrainService::ImageRequestParameters parameters,
        std::shared_ptr<ITerrainDataProvider> provider, ITerrainDataProvider::Position physicalPosition)
        : _parameters(std::move(parameters)), _provider(std::move(provider))
    {
        _query = {_parameters.Context.WorldId, _parameters.RegionId, physicalPosition, _parameters.SamplePosition};
        _delivery.Context = _parameters.Context;
        _delivery.RegionId = _parameters.RegionId;
        _delivery.State = TerrainImageDelivery::Availability::Pending;
    }

    /** Borrows only CPU result state; service/public handles copy it for passive observation. */
    const TerrainImageDelivery& TerrainImageAcquisition::GetDelivery() const noexcept { return _delivery; }

    /** Pending source availability remains explicitly advanced, never a hidden asynchronous provider job. */
    bool TerrainImageAcquisition::IsPending() const noexcept
    {
        return _phase != Phase::Done && _delivery.State == TerrainImageDelivery::Availability::Pending;
    }

    /** Completes immediately available work for one request; unavailable/backward transitions yield.
     * Each successful transition moves forward through the finite acquisition graph. Synchronous
     * provider and filesystem calls are non-preemptible; this is not an execution-time guarantee.
     */
    void TerrainImageAcquisition::Advance(TerrainService& service)
    {
        while (service.IsRequestCurrent(*this))
        {
            const auto previous = _phase;
            try
            {
                AdvancePhase(service);
            }
            catch (const std::exception& exception)
            {
                Fail(std::string("Terrain acquisition operation threw: ") + exception.what());
            }
            catch (...)
            {
                Fail("Terrain acquisition operation threw an unknown exception.");
            }

            if (_delivery.State == TerrainImageDelivery::Availability::Failed)
            {
                break;
            }
            if (_phase <= previous) return;
        }
        if (_delivery.State == TerrainImageDelivery::Availability::Failed && !_failureReported)
        {
            service.ReportOperationalFailure("TerrainImageAcquisition", FailureIdentity(),
                _delivery.Error.empty() ? "Terrain request failed without a reason" : _delivery.Error);
            _failureReported = true;
        }
    }

    /** Builds a stable world, generation, source and chunk identity for repeated failure suppression. */
    std::string TerrainImageAcquisition::FailureIdentity() const
    {
        return _parameters.Context.WorldId + "/" + std::to_string(_parameters.Context.SessionGeneration) + "/" +
            _parameters.RegionId + "/" + std::to_string(_parameters.PixelX) + "/" +
            std::to_string(_parameters.PixelY) + "/" + std::to_string(_parameters.WidthPixels) + "/" +
            std::to_string(_parameters.HeightPixels);
    }

    /** Names cache outcomes so logs distinguish misses from genuine cache failures. */
    const char* TerrainImageAcquisition::CacheStatusName(TerrainService::CacheStatus status) noexcept
    {
        switch (status)
        {
        case TerrainService::CacheStatus::Unavailable: return "Unavailable";
        case TerrainService::CacheStatus::InvalidInput: return "InvalidInput";
        case TerrainService::CacheStatus::DirectoryFailure: return "DirectoryFailure";
        case TerrainService::CacheStatus::Miss: return "Miss";
        case TerrainService::CacheStatus::ExistenceFailure: return "ExistenceFailure";
        case TerrainService::CacheStatus::InvalidFileSize: return "InvalidFileSize";
        case TerrainService::CacheStatus::OpenFailure: return "OpenFailure";
        case TerrainService::CacheStatus::HeaderMismatch: return "HeaderMismatch";
        case TerrainService::CacheStatus::ReadFailure: return "ReadFailure";
        case TerrainService::CacheStatus::WriteFailure: return "WriteFailure";
        case TerrainService::CacheStatus::Hit: return "Hit";
        case TerrainService::CacheStatus::Stored: return "Stored";
        }
        return "Unknown";
    }

    /** Keeps filesystem detail alongside the stable cache status used for suppression identity. */
    std::string TerrainImageAcquisition::CacheFailureReason(const TerrainService::CacheResult& result)
    {
        std::string reason(CacheStatusName(result.Status));
        if (result.Error)
        {
            reason += ": ";
            reason += result.Error.message();
        }

        return reason;
    }

    /** Dispatches one phase; the caller rechecks admission and yields on unavailable readiness. */
    void TerrainImageAcquisition::AdvancePhase(TerrainService& service)
    {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto* trace = service.GetImageRequestTrace();
        if (trace && trace->Progress)
            trace->Progress(trace->Cache.Context, false);
#endif
        switch (_phase)
        {
        case Phase::Describe:
            Describe(service);
            break;
        case Phase::Inspect:
            Inspect(service);
            break;
        case Phase::AssociateCache:
            AssociateCache(service);
            break;
        case Phase::WaitForCaptureBatch:
            WaitForCaptureBatch(service);
            break;
        case Phase::ReadCache:
            ReadCache(service);
            break;
        case Phase::Retrieve:
            Retrieve(service);
            break;
        case Phase::Store:
            Store(service);
            break;
        case Phase::Admit:
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            AdmitObserved(service);
#else
            Admit();
#endif
            break;
        case Phase::ValidateDelivery:
            ValidateDelivery(service);
            break;
        case Phase::Done:
            break;
        }
    }

    /** Drops capability/full-source owners after the final native call has retained its local shares. */
    void TerrainImageAcquisition::ReleaseSource() noexcept
    {
        _provider.reset();
        _description.Acquisition = std::monostate{};
        _sourceImage.reset();
        _preparedImage.reset();
    }

    /** Preserves the original stamp/region/source as withdrawal evidence, with no allocation or native cleanup. */
    void TerrainImageAcquisition::Withdraw() noexcept
    {
        _phase = Phase::Done;
        _delivery.State = TerrainImageDelivery::Availability::Unavailable;
        _delivery.Image.reset();
        _delivery.Error.clear();
        ReleaseSource();
    }

    /** Makes validation/provider exceptions visible without retrying an interrupted operation. */
    void TerrainImageAcquisition::Fail(std::string error)
    {
        _phase = Phase::Done;
        _delivery.State = TerrainImageDelivery::Availability::Failed;
        _delivery.Image.reset();
        _delivery.Error = std::move(error);
        ReleaseSource();
    }

    /** Keeps source resolution behind the selected strong registration and checks reentrant invalidation. */
    void TerrainImageAcquisition::Describe(TerrainService& service)
    {
        const auto provider = _provider;
        auto description = provider->DescribeSource(_query);
        if (!service.IsRequestCurrent(*this)) return;
        if (std::holds_alternative<std::monostate>(description.Acquisition))
        {
            Withdraw();
            _delivery.Error = "Terrain source unavailable.";
            return;
        }
        auto* capture = std::get_if<ITerrainDataProvider::CaptureDefinition>(&description.Acquisition);
        if (capture && !TerrainImage::IsValidSourceDimensions(capture->WidthPixels, capture->HeightPixels))
        {
            Fail("Terrain source dimensions must be positive multiples of 256 within image limits.");
            return;
        }
        if (capture)
        {
            if (description.Source != capture->Source || description.Page != capture->Page ||
                !capture->ImageRegistration.IsValid() ||
                _parameters.PixelX >= capture->WidthPixels || _parameters.PixelY >= capture->HeightPixels ||
                _parameters.WidthPixels > capture->WidthPixels - _parameters.PixelX ||
                _parameters.HeightPixels > capture->HeightPixels - _parameters.PixelY ||
                _parameters.PixelX % 4u || _parameters.PixelY % 4u)
            {
                Fail("Terrain capture definition does not match the admitted source or requested rectangle.");
                return;
            }
            capture->ApplySpatialResolutionIdentity();
            description.Source = capture->Source;
            _delivery.Source = description.Source;
            _description = std::move(description);
            _provider.reset();
            _phase = Phase::AssociateCache;
            return;
        }
        const auto* retrieval = std::get_if<ITerrainDataProvider::RetrievalSource>(&description.Acquisition);
        if (!description.Source.IsValid() || !retrieval || !retrieval->Capability ||
            retrieval->Locator.Value.empty() || !retrieval->ImageRegistration.IsValid())
        {
            Fail("A valid terrain retrieval source is required.");
            return;
        }
        _delivery.Source = description.Source;
        _description = std::move(description);
        _provider.reset();
        _phase = Phase::Inspect;
    }

    /** Preserves Pending for unavailable readiness, and distinguishes changed/failed source evidence. */
    bool TerrainImageAcquisition::AcceptStatus(ITerrainSourceRetrieval::Status status)
    {
        using Status = ITerrainSourceRetrieval::Status;
        if (status == Status::Available) return true;
        if (status == Status::Unavailable)
        {
            _phase = Phase::Inspect;
            _delivery.Error = "Terrain source not yet available.";
        }
        else if (status == Status::SourceChanged)
        {
            Withdraw();
            _delivery.Error = "Terrain source changed; replace the request.";
        }
        else Fail(_phase == Phase::Inspect
            ? "Terrain source inspection returned status = Failed."
            : "Terrain source retrieval returned status = Failed.");
        return false;
    }

    /** Source inspection always precedes disk lookup or retained-source reuse for this request. */
    void TerrainImageAcquisition::Inspect(TerrainService& service)
    {
        const auto retrieval = std::get<ITerrainDataProvider::RetrievalSource>(_description.Acquisition);
        auto inspection = retrieval.Capability->Inspect(retrieval.Locator);
        if (!service.IsRequestCurrent(*this) || !AcceptStatus(inspection.State)) return;
        _inspection = std::move(inspection);
        if (!IsValidInspection())
        {
            Fail("Terrain inspection does not match the source or its pixel layout.");
            return;
        }
        _delivery.Error.clear();
        _phase = Phase::AssociateCache;
    }

    /** Checks metadata without interpreting application source-state or tile indices. */
    bool TerrainImageAcquisition::IsValidInspection() const noexcept
    {
        const auto& retrieval = std::get<ITerrainDataProvider::RetrievalSource>(_description.Acquisition);
        const auto size = TerrainImage::CalculateByteCount(_inspection.WidthPixels, _inspection.HeightPixels);
        const auto minimumRgbStride = static_cast<std::size_t>(_inspection.WidthPixels) * 3u;
        const bool validStride = _inspection.Encoding == ITerrainSourceRetrieval::SourceEncoding::Bc1
            ? _inspection.RowStrideBytes ==
                ((static_cast<std::size_t>(_inspection.WidthPixels) + 3u) / 4u) * 8u
            : _inspection.Encoding == ITerrainSourceRetrieval::SourceEncoding::Rgb &&
                _inspection.RowStrideBytes >= minimumRgbStride;
        return size && TerrainImage::IsValidSourceDimensions(_inspection.WidthPixels, _inspection.HeightPixels) &&
            _inspection.Source == _description.Source && _inspection.Page == _description.Page &&
            _inspection.Locator.Value == retrieval.Locator.Value &&
            validStride &&
            _parameters.PixelX < _inspection.WidthPixels && _parameters.PixelY < _inspection.HeightPixels &&
            _parameters.WidthPixels <= _inspection.WidthPixels - _parameters.PixelX &&
            _parameters.HeightPixels <= _inspection.HeightPixels - _parameters.PixelY &&
            GetRequestedRegistration().IsValid();
    }

    /** Derives private cache evidence without another provider/native call; preserves this explicit phase. */
    void TerrainImageAcquisition::AssociateCache(TerrainService& service)
    {
        Cache::TerrainCacheIdentity identity;
        if (const auto* capture = std::get_if<ITerrainDataProvider::CaptureDefinition>(&_description.Acquisition))
        {
            if (service.CreateCaptureCacheIdentity(*capture, identity)) _cacheKey = std::move(identity);
        }
        else
        {
            const auto& retrieval = std::get<ITerrainDataProvider::RetrievalSource>(_description.Acquisition);
            identity = {_inspection.Source, _inspection.Locator.Value,
                _inspection.WidthPixels, _inspection.HeightPixels, TerrainImage::Encoding::Bc1,
                _inspection.SRgb, retrieval.ImageRegistration, _inspection.Page};
            std::string validationFailures;
            if (identity.Validate(&validationFailures))
            {
                _cacheKey = std::move(identity);
            }
            else
            {
                service.ReportOperationalFailure("TerrainCacheAssociation", FailureIdentity(),
                    validationFailures);
            }
        }
        _phase = Phase::ReadCache;
    }

    /** Shares cache admission while keeping retrieval and capture-batch recovery policies distinct. */
    void TerrainImageAcquisition::ReadCache(TerrainService& service)
    {
        const auto* capture = std::get_if<ITerrainDataProvider::CaptureDefinition>(&_description.Acquisition);
        if (capture && capture->Persistence ==
            ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient)
        {
            const auto image = service.GetTransientCaptureImage(*capture);
            if (image)
            {
                if (!PrepareTransientCaptureImage(*image))
                {
                    Fail("Transient captured terrain page failed canonical image extraction.");
                    return;
                }
                _phase = Phase::ValidateDelivery;
                return;
            }
            WaitForCaptureOutputOrReportUnavailable(service, *capture,
                "Transient capture output is not retained yet.");
            return;
        }
        if (_cacheKey)
        {
            const auto result = ReadCachedImage(service);
            if (result.Status != TerrainService::CacheStatus::Hit &&
                result.Status != TerrainService::CacheStatus::Miss)
            {
                const std::string reason = CacheFailureReason(result);
                service.ReportOperationalFailure("TerrainCacheRead", FailureIdentity(), reason);
            }
            else if (result.Status == TerrainService::CacheStatus::Hit || result.Status == TerrainService::CacheStatus::Miss)
            {
                service.ReportOperationalRecovery("TerrainCacheRead", FailureIdentity());
            }
            if (!service.IsRequestCurrent(*this) || result.Status == TerrainService::CacheStatus::Hit)
                return;
            if (capture)
            {
                auto reason = result.Status == TerrainService::CacheStatus::Miss ?
                    std::string("Capture cache miss.") :
                    "Capture cache read unavailable; status " + std::to_string(static_cast<int>(result.Status)) + ".";
                WaitForCaptureOutputOrReportUnavailable(service, *capture, std::move(reason));
                return;
            }
        }
        if (capture)
        {
            ReportCaptureCacheUnavailable("Capture cache identity is incompatible with the existing page cache.");
            return;
        }
        _phase = Phase::Retrieve;
    }

    /** Extracts exact image demand without consulting or writing the persistent page cache. */
    bool TerrainImageAcquisition::PrepareTransientCaptureImage(const TerrainImage& page)
    {
        auto image = TerrainService::ExtractImage(page, _parameters.PixelX, _parameters.PixelY,
            _parameters.WidthPixels, _parameters.HeightPixels);
        if (!image || image->GetIdentity() != _description.Source ||
            image->GetRegistration().Origin.X != GetRequestedRegistration().Origin.X ||
            image->GetRegistration().Origin.Y != GetRequestedRegistration().Origin.Y ||
            image->GetRegistration().U.X != GetRequestedRegistration().U.X ||
            image->GetRegistration().U.Y != GetRequestedRegistration().U.Y ||
            image->GetRegistration().V.X != GetRequestedRegistration().V.X ||
            image->GetRegistration().V.Y != GetRequestedRegistration().V.Y)
            return false;
        _preparedImage = std::make_shared<const TerrainImage>(*image);
        return true;
    }

    TerrainService::CacheResult TerrainImageAcquisition::ReadCachedImage(TerrainService& service)
    {
        const TerrainService::CacheTrace* trace = nullptr;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (const auto* imageTrace = service.GetImageRequestTrace()) trace = &imageTrace->Cache;
#endif
        const auto& key = *_cacheKey;
        const auto alignedTile = IsCacheChunk();
        std::vector<std::uint8_t> bitmap;
        std::vector<std::uint8_t> payload;
        const auto result = alignedTile ?
            service.TryLoadCacheTile(key, _parameters.PixelX / Cache::TerrainCacheIdentity::TileDimension,
                _parameters.PixelY / Cache::TerrainCacheIdentity::TileDimension, payload, trace) :
            service.TryLoadCachePage(key, bitmap, payload, trace);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (const auto* imageTrace = service.GetImageRequestTrace(); imageTrace && imageTrace->ReadResult)
            imageTrace->ReadResult(imageTrace->Cache.Context, result);
#endif
        if (!service.IsRequestCurrent(*this) || result.Status != TerrainService::CacheStatus::Hit)
            return result;
        if (alignedTile)
        {
            bitmap.push_back(payload.empty() ? 0u : 1u);
            _preparedImage = std::make_shared<const TerrainImage>(key.Source, _parameters.WidthPixels,
                _parameters.HeightPixels, GetRequestedRegistration(), key.SRgb, key.Encoding,
                std::move(bitmap), std::move(payload));
        }
        else
        {
            const TerrainImage page(key.Source, key.Width, key.Height, key.Registration, key.SRgb, key.Encoding,
                std::move(bitmap), std::move(payload));
            auto image = TerrainService::ExtractImage(page, _parameters.PixelX, _parameters.PixelY,
                _parameters.WidthPixels, _parameters.HeightPixels);
            if (!image)
            {
                Fail("Cached terrain page failed canonical image extraction.");
                return result;
            }
            _preparedImage = std::make_shared<const TerrainImage>(*image);
        }
        _phase = Phase::ValidateDelivery;
        return result;
    }

    /** Ends capture image demand as an explicit unavailable cache-only request. */
    void TerrainImageAcquisition::ReportCaptureCacheUnavailable(std::string reason)
    {
        _delivery.State = TerrainImageDelivery::Availability::Unavailable;
        _delivery.Error = std::move(reason);
        _phase = Phase::Done;
        ReleaseSource();
    }

    /** Keeps a miss pending only while this session's exact output is awaiting admission or generation. */
    void TerrainImageAcquisition::WaitForCaptureOutputOrReportUnavailable(TerrainService& service,
        const ITerrainDataProvider::CaptureDefinition& definition, std::string reason)
    {
        const auto state = service.GetPrivateCaptureOutputState(definition);
        if (state == TerrainService::CaptureOutputState::AwaitingBatchAdmission ||
            state == TerrainService::CaptureOutputState::Generating)
        {
            _delivery.Error = std::move(reason);
            _phase = Phase::WaitForCaptureBatch;
            return;
        }
        ReportCaptureCacheUnavailable(std::move(reason));
    }

    /** Advances through the existing pending request queue without touching the filesystem. */
    void TerrainImageAcquisition::WaitForCaptureBatch(TerrainService& service)
    {
        const auto* definition = std::get_if<ITerrainDataProvider::CaptureDefinition>(
            &_description.Acquisition);
        if (!definition)
        {
            Fail("Capture batch wait lost its capture definition.");
            return;
        }
        const auto state = service.GetPrivateCaptureOutputState(*definition);
        if (state == TerrainService::CaptureOutputState::AwaitingBatchAdmission ||
            state == TerrainService::CaptureOutputState::Generating)
            return;
        if (state == TerrainService::CaptureOutputState::CacheReady)
        {
            _delivery.Error.clear();
            _phase = Phase::ReadCache;
            return;
        }
        std::string reason = "Capture batch ended before the requested image became available.";
        if (!_delivery.Error.empty()) reason = std::move(_delivery.Error);
        ReportCaptureCacheUnavailable(std::move(reason));
    }

    /** Exact metadata equality makes a sink submission evidence of the inspected source, not a new source. */
    bool TerrainImageAcquisition::SameInspection(const ITerrainSourceRetrieval::Inspection& left,
        const ITerrainSourceRetrieval::Inspection& right) noexcept
    {
        return left.State == right.State && left.Locator.Value == right.Locator.Value &&
            left.Source == right.Source && left.Encoding == right.Encoding &&
            left.WidthPixels == right.WidthPixels && left.HeightPixels == right.HeightPixels &&
            left.RowStrideBytes == right.RowStrideBytes && left.SRgb == right.SRgb && left.Page == right.Page;
    }

    /** Reuses one full image only for the issuing registration and all inspected source/placement evidence. */
    bool TerrainImageAcquisition::CanReuseSource(const TerrainService& service) const noexcept
    {
        const auto& retainedImage = service.GetRetainedSourceImage();
        if (service.GetRetainedSourceProvider() != _parameters.Provider || !retainedImage ||
            !SameInspection(service.GetRetainedSourceInspection(), _inspection)) return false;
        const auto& image = *retainedImage;
        const auto& actual = image.GetRegistration();
        const auto& expected = std::get<ITerrainDataProvider::RetrievalSource>(_description.Acquisition).ImageRegistration;
        return image.GetIdentity() == _inspection.Source && image.GetWidthPixels() == _inspection.WidthPixels &&
            image.GetHeightPixels() == _inspection.HeightPixels && image.IsSRgb() == _inspection.SRgb &&
            actual.Origin.X == expected.Origin.X && actual.Origin.Y == expected.Origin.Y &&
            actual.U.X == expected.U.X && actual.U.Y == expected.U.Y &&
            actual.V.X == expected.V.X && actual.V.Y == expected.V.Y;
    }

    /** Copies borrowed native bytes into canonical immutable storage before Retrieve returns. */
    void TerrainImageAcquisition::Retrieve(TerrainService& service)
    {
        if (CanReuseSource(service))
        {
            _sourceImage = service.GetRetainedSourceImage();
            _phase = _cacheKey ? Phase::Store : Phase::Admit;
            return;
        }
        const auto retrieval = std::get<ITerrainDataProvider::RetrievalSource>(_description.Acquisition);
        const auto inspection = _inspection;
        SourceIngestion ingestion(inspection, retrieval.ImageRegistration);
        const auto status = retrieval.Capability->Retrieve(inspection, ingestion);
        if (!service.IsRequestCurrent(*this) || !AcceptStatus(status)) return;
        _sourceImage = ingestion.GetImage();
        if (!_sourceImage)
        {
            const std::string reason = ingestion.FailureReason().empty()
                ? "Successful terrain retrieval did not supply exactly one valid terrain image."
                : ingestion.FailureReason();
            Fail(reason);
            return;
        }
        service.SetRetainedSource(_parameters.Provider, _sourceImage, _inspection);
        _phase = Phase::Store;
    }

    /** Service cache ownership handles complete page persistence; usable data survives write failure. */
    void TerrainImageAcquisition::Store(TerrainService& service)
    {
        if (_cacheKey)
        {
            const auto image = _sourceImage;
            const TerrainService::CacheTrace* trace = nullptr;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            if (const auto* imageTrace = service.GetImageRequestTrace()) trace = &imageTrace->Cache;
#endif
            const auto result = service.StoreCachePage(*_cacheKey, *image, trace);
            if (!service.IsRequestCurrent(*this)) return;
            if (result.Status != TerrainService::CacheStatus::Stored)
            {
                _cacheWarning = "Terrain cache persistence did not complete; reason = " +
                    CacheFailureReason(result) + ".";
                service.ReportOperationalFailure("TerrainCacheWrite", FailureIdentity(),
                    CacheFailureReason(result));
            }
            else
            {
                service.ReportOperationalRecovery("TerrainCacheWrite", FailureIdentity());
            }
        }
        _phase = Phase::Admit;
    }

    /** Reuses M2b extraction: compressed block copies preserve exact logical registration and extent. */
    void TerrainImageAcquisition::Admit()
    {
        auto image = TerrainService::ExtractImage(*_sourceImage, _parameters.PixelX, _parameters.PixelY,
            _parameters.WidthPixels, _parameters.HeightPixels);
        if (!image) Fail("Retrieved terrain rectangle failed canonical BC1 extraction.");
        else
        {
            _preparedImage = std::make_shared<const TerrainImage>(*image);
            _sourceImage.reset();
            _phase = Phase::ValidateDelivery;
        }
    }

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
    /** Observation spans this phase only; staged work in other callbacks is not charged again. */
    void TerrainImageAcquisition::AdmitObserved(TerrainService& service)
    {
        const auto* trace = service.GetImageRequestTrace();
        if (trace && trace->Extraction) trace->Extraction(trace->Cache.Context, true);
        try
        {
            Admit();
        }
        catch (...)
        {
            if (trace && trace->Extraction) trace->Extraction(trace->Cache.Context, false);
            throw;
        }
        if (trace && trace->Extraction) trace->Extraction(trace->Cache.Context, false);
    }
#endif

    /** A cache hit or retrieval from an earlier callback cannot authorize publication of a changed source. */
    void TerrainImageAcquisition::ValidateDelivery(TerrainService& service)
    {
        if (const auto* capture = std::get_if<ITerrainDataProvider::CaptureDefinition>(&_description.Acquisition))
        {
            if (!service.IsRequestCurrent(*this)) return;
            const auto& image = *_preparedImage;
            const auto& registration = image.GetRegistration();
            const auto expectedRegistration = GetRequestedRegistration();
            if (image.GetIdentity() != capture->Source ||
                image.GetWidthPixels() != _parameters.WidthPixels ||
                image.GetHeightPixels() != _parameters.HeightPixels || image.GetEncoding() != capture->OutputEncoding ||
                image.IsSRgb() != capture->SRgb ||
                registration.Origin.X != expectedRegistration.Origin.X ||
                registration.Origin.Y != expectedRegistration.Origin.Y ||
                registration.U.X != expectedRegistration.U.X ||
                registration.U.Y != expectedRegistration.U.Y ||
                registration.V.X != expectedRegistration.V.X ||
                registration.V.Y != expectedRegistration.V.Y)
            {
                Fail("Cached capture image no longer matches its admitted definition or encoding.");
                return;
            }
            Publish(service, _preparedImage);
            return;
        }
        const auto retrieval = std::get<ITerrainDataProvider::RetrievalSource>(_description.Acquisition);
        const auto current = retrieval.Capability->Inspect(retrieval.Locator);
        if (!service.IsRequestCurrent(*this)) return;
        if (current.State == ITerrainSourceRetrieval::Status::Unavailable)
        {
            _delivery.Error = "Terrain source not yet available for publication.";
            return;
        }
        if (!AcceptStatus(current.State)) return;
        if (!SameInspection(_inspection, current))
        {
            Withdraw();
            _delivery.Error = "Terrain source changed before publication.";
            return;
        }
        Publish(service, _preparedImage);
    }

    /** Final service stamp check separates CPU image ownership from later viewport GPU receipt ownership. */
    void TerrainImageAcquisition::Publish(TerrainService& service, std::shared_ptr<const TerrainImage> image)
    {
        if (!service.IsRequestCurrent(*this)) return;
        _delivery.Image = std::move(image);
        _delivery.Error = std::move(_cacheWarning);
        _delivery.State = TerrainImageDelivery::Availability::Ready;
        const auto occupiedChunks = TerrainImage::CountOccupied(
            _delivery.Image->GetOccupancy(), _delivery.Image->GetChunkCount());
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Debug,
            "Terrain requested chunk ready, source = %s, region = %s, world = %s, sessionGeneration = %llu, selectionRevision = %llu, requestGeneration = %llu, pixelX = %u, pixelY = %u, chunkX = %u, chunkY = %u, width = %u, height = %u, occupiedChunks = %zu, chunkCount = %zu",
            _delivery.Source.SourceId.c_str(), _delivery.RegionId.c_str(), _parameters.Context.WorldId.c_str(),
            static_cast<unsigned long long>(_parameters.Context.SessionGeneration),
            static_cast<unsigned long long>(_parameters.Context.SelectionRevision),
            static_cast<unsigned long long>(_parameters.Context.RequestGeneration), _parameters.PixelX,
            _parameters.PixelY, _parameters.PixelX / TerrainImage::ChunkDimension,
            _parameters.PixelY / TerrainImage::ChunkDimension, _delivery.Image->GetWidthPixels(),
            _delivery.Image->GetHeightPixels(), occupiedChunks, _delivery.Image->GetChunkCount());
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        const auto* trace = service.GetImageRequestTrace();
        if (trace && trace->Progress)
            trace->Progress(trace->Cache.Context, true);
#endif
        _phase = Phase::Done;
        ReleaseSource();
    }

    /** Affine subimage coverage is derived from logical pixels, excluding BC1 block padding. */
    TerrainImage::Registration TerrainImageAcquisition::GetRequestedRegistration() const noexcept
    {
        const auto* capture = std::get_if<ITerrainDataProvider::CaptureDefinition>(&_description.Acquisition);
        const auto& original = capture ? capture->ImageRegistration :
            std::get<ITerrainDataProvider::RetrievalSource>(_description.Acquisition).ImageRegistration;
        const double width = capture ? capture->WidthPixels : _inspection.WidthPixels;
        const double height = capture ? capture->HeightPixels : _inspection.HeightPixels;
        const double u = _parameters.WidthPixels / width;
        const double v = _parameters.HeightPixels / height;
        return {original.ImageToWorld(_parameters.PixelX / width, _parameters.PixelY / height),
            {original.U.X * u, original.U.Y * u}, {original.V.X * v, original.V.Y * v}};
    }

    /** A compatible record supplies one 256-square image at a chunk-aligned pixel origin. */
    bool TerrainImageAcquisition::IsCacheChunk() const noexcept
    {
        return _parameters.WidthPixels == Cache::TerrainCacheIdentity::TileDimension &&
            _parameters.HeightPixels == Cache::TerrainCacheIdentity::TileDimension &&
            _parameters.PixelX % Cache::TerrainCacheIdentity::TileDimension == 0 &&
            _parameters.PixelY % Cache::TerrainCacheIdentity::TileDimension == 0;
    }
}
