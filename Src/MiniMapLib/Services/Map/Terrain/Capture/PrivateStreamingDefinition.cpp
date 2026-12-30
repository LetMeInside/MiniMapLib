// Converts stable capture metadata to the existing private native streaming input contract.
// Name interning and transient package naming never change persistent output identity or execute streaming.
#include "PrivateStreamingDefinition.h"
#include <array>
#include <atomic>
#include <algorithm>
#include <cmath>
#include <exception>
#include <iomanip>
#include <limits>
#include <sstream>

namespace MiniMapLib::Services::Map::Terrain::Capture
{
    /** Requests a host-interned identity and retains the existing non-None comparison-index rule. */
    std::optional<StreamingName> PrivateStreamingDefinition::ResolveName(const std::string& text,
        const Native::NameIdentityAccess& names)
    {
        if (!names.Intern)
            return std::nullopt;
        StreamingName resolved;
        if (!names.Intern(names.Context, text, resolved.ComparisonIndex, resolved.Number))
            return std::nullopt;
        return resolved.IsValid() ? std::optional<StreamingName>(resolved) : std::nullopt;
    }

    /** Restricts package spelling before native package-path parsing, without choosing any game's mount. */
    bool PrivateStreamingDefinition::IsPackagePath(const std::string& text)
    {
        return text.size() > 1 && text.front() == '/' && text.back() != '/' &&
            text.find("//") == std::string::npos && text.find('\0') == std::string::npos &&
            text.find_first_of(".\\: \t\r\n\"'|?*<>%") == std::string::npos;
    }

    /** Formats a host GUID with the existing never-wrapped process counter; neither is a persistent key. */
    std::string PrivateStreamingDefinition::CreateInstanceSuffix(const Native::NameIdentityAccess& names)
    {
        static std::atomic<std::uint64_t> sequence{0};
        const auto identity = ++sequence;
        if (!identity)
            std::terminate();
        if (!names.CreateGuidWords)
            std::terminate();
        std::array<std::uint32_t, 4> guid{};
        names.CreateGuidWords(names.Context, guid);
        std::ostringstream suffix;
        suffix << "_Terrain_" << std::hex << std::setfill('0');
        for (const auto part : guid)
            suffix << std::setw(8) << part;
        suffix << '_' << identity;
        return suffix.str();
    }

    /** Encloses capture bounds and native grid loading range with outward native float rounding. */
    bool PrivateStreamingDefinition::SetStreamingRegion(
        const ITerrainDataProvider::Bounds& captureBounds)
    {
        if (!captureBounds.IsValid())
            return false;
        const auto& minimum = captureBounds.Minimum;
        const auto& maximum = captureBounds.Maximum;
        SourcePosition = {minimum.X * 0.5 + maximum.X * 0.5,
            minimum.Y * 0.5 + maximum.Y * 0.5, minimum.Z * 0.5 + maximum.Z * 0.5};
        const double extentX = (std::max)(maximum.X - SourcePosition[0], SourcePosition[0] - minimum.X);
        const double extentY = (std::max)(maximum.Y - SourcePosition[1], SourcePosition[1] - minimum.Y);
        const double extentZ = (std::max)(maximum.Z - SourcePosition[2], SourcePosition[2] - minimum.Z);
        const double radius = std::hypot(extentX, extentY, extentZ);
        if (!std::isfinite(radius) || radius > (std::numeric_limits<float>::max)())
            return false;
        // One outward native ULP also covers rounding in the double-precision distance calculation.
        Radius = std::nextafter(static_cast<float>(radius), (std::numeric_limits<float>::infinity)());
        return std::isfinite(Radius) && Radius > 0;
    }

    /** Computes and verifies the absolute native shape against horizontal coverage and Z overlap. */
    bool PrivateStreamingDefinition::SetImageStreamingRegion(
        const ITerrainDataProvider::Bounds& footprint, double highestMinimumZ,
        double lowestMaximumZ, double& horizontalRadius, double& verticalRadius)
    {
        const auto& minimum = footprint.Minimum;
        const auto& maximum = footprint.Maximum;
        if (!minimum.IsFinite() || !maximum.IsFinite() ||
            minimum.X >= maximum.X || minimum.Y >= maximum.Y ||
            !std::isfinite(highestMinimumZ) || !std::isfinite(lowestMaximumZ))
            return false;
        const std::array<double, 3> center{
            minimum.X * 0.5 + maximum.X * 0.5,
            minimum.Y * 0.5 + maximum.Y * 0.5,
            highestMinimumZ * 0.5 + lowestMaximumZ * 0.5};
        const double halfWidth = (std::max)(center[0] - minimum.X, maximum.X - center[0]);
        const double halfHeight = (std::max)(center[1] - minimum.Y, maximum.Y - center[1]);
        horizontalRadius = std::hypot(halfWidth, halfHeight);
        verticalRadius = (std::max)({0.0, highestMinimumZ - center[2], center[2] - lowestMaximumZ});
        const double requiredRadius = (std::max)(horizontalRadius, verticalRadius);
        if (!std::isfinite(requiredRadius) || requiredRadius <= 0 ||
            requiredRadius > (std::numeric_limits<float>::max)())
            return false;
        float nativeRadius = static_cast<float>(requiredRadius);
        if (nativeRadius < (std::numeric_limits<float>::max)())
            nativeRadius = std::nextafter(nativeRadius, (std::numeric_limits<float>::infinity)());
        if (static_cast<double>(nativeRadius) < requiredRadius ||
            center[2] + nativeRadius < highestMinimumZ || center[2] - nativeRadius > lowestMaximumZ)
            return false;
        SourcePosition = center;
        Radius = nativeRadius;
        return true;
    }

    /** Uses the engine's root/cell original-path-plus-same-suffix mapping, not the root's suffixed folder. */
    bool PrivateStreamingDefinition::SetWorldPackage(const ITerrainDataProvider::CaptureDefinition& definition,
        const Native::NameIdentityAccess& names, std::string suffix)
    {
        if (!IsPackagePath(definition.OriginalWorldPackage) || suffix.empty())
            return false;
        const auto source = ResolveName(definition.OriginalWorldPackage, names);
        const auto destination = ResolveName(definition.OriginalWorldPackage + suffix, names);
        if (!source || !destination)
            return false;
        SourcePackage = *source;
        DestinationPackage = *destination;
        InstanceSuffix = std::move(suffix);
        return true;
    }

    /** Stores a native cell's source/destination pair without deriving either package name. */
    bool PrivateStreamingDefinition::AddRequiredCellIdentity(StreamingName sourcePackage,
        StreamingName privatePackage)
    {
        if (!sourcePackage.IsValid() || !privatePackage.IsValid() || sourcePackage == privatePackage)
            return false;
        for (const auto& existing : RequiredCells)
        {
            if (existing.SourcePackage == sourcePackage && existing.PrivatePackage == privatePackage)
                return true;
            if (existing.PrivatePackage == privatePackage && existing.SourcePackage != sourcePackage)
                return false;
        }
        RequiredCells.push_back({sourcePackage, privatePackage});
        return true;
    }

    /** Formats an existing native name identity without loading its package. */
    std::optional<std::string> PrivateStreamingDefinition::ResolvePackagePath(StreamingName packageName,
        const Native::NameIdentityAccess& names)
    {
        if (!names.Format)
            return std::nullopt;
        std::string package;
        if (!names.Format(names.Context, packageName.ComparisonIndex, packageName.Number, package))
            return std::nullopt;
        return package;
    }

    /** Resolves an explicit asset object identity, leaving instance lookup to the loaded private manager. */
    std::optional<StreamingDataLayer> PrivateStreamingDefinition::ResolveDataLayerAsset(
        const std::string& path, const Native::NameIdentityAccess& names)
    {
        const auto separator = path.find('.');
        if (separator == std::string::npos || !IsPackagePath(path.substr(0, separator)))
            return std::nullopt;
        const auto object = path.substr(separator + 1);
        if (object.empty() || object.find_first_of("./\\: \t\r\n\"'|?*<>%") != std::string::npos)
            return std::nullopt;
        const auto packageName = ResolveName(path.substr(0, separator), names);
        const auto objectName = ResolveName(object, names);
        if (!packageName || !objectName)
            return std::nullopt;
        return StreamingDataLayer{*packageName, *objectName, 2};
    }

    /** Converts residency inputs only, deliberately ignoring output identity, capture geometry and pixel settings. */
    std::optional<PrivateStreamingDefinition> PrivateStreamingDefinition::FromCaptureDefinition(
        const ITerrainDataProvider::CaptureDefinition& definition, const Native::NameIdentityAccess& names,
        const char** rejectionReason)
    {
        if (rejectionReason)
            *rejectionReason = nullptr;
        if (!names.CanResolve)
        {
            if (rejectionReason)
                *rejectionReason = "native-api-unavailable";
            return std::nullopt;
        }
        if (!names.CanResolve(names.Context, rejectionReason))
            return std::nullopt;
        const bool resolveSpatialMetadata = definition.SpatialResolution ==
            ITerrainDataProvider::CaptureDefinition::SpatialResolutionMode::IntersectingCaptureFootprint;
        if (!resolveSpatialMetadata && definition.TargetGrids.empty())
        {
            if (rejectionReason) *rejectionReason = "capture-definition-has-no-target-grids";
            return std::nullopt;
        }
        PrivateStreamingDefinition converted;
        converted.RequiresSpatialResolution = resolveSpatialMetadata;
        if (!ConvertResidencyInputs(definition, names, converted, rejectionReason))
            return std::nullopt;
        return converted;
    }

    /** Converts only copied residency metadata and preserves the current package/name resolution rules. */
    bool PrivateStreamingDefinition::ConvertResidencyInputs(
        const ITerrainDataProvider::CaptureDefinition& definition,
        const Native::NameIdentityAccess& names, PrivateStreamingDefinition& converted,
        const char** rejectionReason)
    {
        if (!converted.RequiresSpatialResolution && !converted.SetStreamingRegion(definition.StreamingBounds))
        {
            if (rejectionReason) *rejectionReason = "invalid-streaming-bounds";
            return false;
        }
        if (!converted.SetWorldPackage(definition, names, CreateInstanceSuffix(names)))
        {
            if (rejectionReason) *rejectionReason = "invalid-world-package-identity";
            return false;
        }
        for (const auto& grid : definition.TargetGrids)
        {
            const auto name = ResolveName(grid, names);
            if (!name)
            {
                if (rejectionReason) *rejectionReason = "target-grid-name-resolution-failed";
                return false;
            }
            converted.TargetGrids.push_back(*name);
        }
        for (const auto& asset : definition.ActivatedDataLayerAssets)
        {
            const auto layer = ResolveDataLayerAsset(asset, names);
            if (!layer)
            {
                if (rejectionReason) *rejectionReason = "data-layer-asset-resolution-failed";
                return false;
            }
            converted.DataLayers.push_back(*layer);
        }
        return true;
    }
}
