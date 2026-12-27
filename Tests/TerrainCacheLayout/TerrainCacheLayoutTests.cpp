// Exercises the provider-neutral tiled Terrain cache and image-layout contract.
#include "TerrainCacheLayoutTests.h"

#include <MiniMapLib/Services/Map/Terrain/Cache/TerrainCacheRecord.h>
#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace Terrain = MiniMapLib::Services::Map::Terrain;
namespace TerrainCache = MiniMapLib::Services::Map::Terrain::Cache;

/** Creates complete content and page identity around one tested pixel layout. */
TerrainCache::TerrainCacheIdentity TerrainCacheLayoutTests::MakeIdentity(
    std::uint32_t width, std::uint32_t height, Terrain::TerrainImage::Encoding encoding)
{
    TerrainCache::TerrainCacheIdentity identity;
    identity.Source = {"test-source", "test-revision"};
    identity.Locator = "test-locator";
    identity.Width = width;
    identity.Height = height;
    identity.Encoding = encoding;
    identity.Registration = {{0.0, 0.0}, {1.0, 0.0}, {0.0, 1.0}};
    identity.Page = {"TestPage", 0, 0, {}};
    return identity;
}

/** Reports one failed portable assertion without a test framework dependency. */
bool TerrainCacheLayoutTests::Check(bool condition, const char* message)
{
    if (!condition)
    {
        std::cerr << message << '\n';
    }
    return condition;
}

/** Checks documented square and rectangular tile grids, including non-power-of-two dimensions. */
bool TerrainCacheLayoutTests::VerifyDimensions()
{
    constexpr std::array<std::array<std::uint32_t, 2>, 15> dimensions{{
        {256, 256}, {512, 512}, {768, 768}, {1024, 1024}, {1280, 1280},
        {1536, 1536}, {2048, 2048}, {3072, 3072}, {4096, 4096}, {8192, 8192},
        {256, 512}, {768, 1024}, {2048, 4096}, {4096, 2048}, {3072, 1536}}};
    for (const auto& dimension : dimensions)
    {
        auto identity = MakeIdentity(dimension[0], dimension[1], Terrain::TerrainImage::Encoding::Bc1);
        std::string failures;
        if (!identity.IsValid() || !identity.Validate(&failures) || !failures.empty())
        {
            return Check(false, "Positive tile-aligned BC1 dimensions must validate without violations.");
        }
    }
    auto cartography = MakeIdentity(4096, 4096, Terrain::TerrainImage::Encoding::Bc1);
    auto maximumHeightBand = MakeIdentity(16384, 256, Terrain::TerrainImage::Encoding::Bc1);
    auto maximumRgba = MakeIdentity(4096, 4096, Terrain::TerrainImage::Encoding::Rgba8);
    const bool expectedTileCounts = cartography.GetTileCount() == 256 &&
        MakeIdentity(4096, 2048, Terrain::TerrainImage::Encoding::Bc1).GetTileCount() == 128;
    return Check(cartography.IsValid() && maximumHeightBand.IsValid() && maximumRgba.IsValid() &&
        expectedTileCounts, "Cartography, rectangular layouts and payload-bounded grids must remain valid.");
}

/** Checks representational failures and verifies one pass reports independent violations together. */
bool TerrainCacheLayoutTests::VerifyValidationFailures()
{
    auto zero = MakeIdentity(0, 256, Terrain::TerrainImage::Encoding::Bc1);
    auto misaligned = MakeIdentity(768, 257, Terrain::TerrainImage::Encoding::Bc1);
    auto oversized = MakeIdentity(8192, 8192, Terrain::TerrainImage::Encoding::Rgba8);
    auto invalidEncoding = MakeIdentity(256, 256, static_cast<Terrain::TerrainImage::Encoding>(99));
    const bool arithmeticRejected = !Terrain::TerrainImage::CalculateByteCount(
        (std::numeric_limits<std::uint32_t>::max)(), (std::numeric_limits<std::uint32_t>::max)(),
        Terrain::TerrainImage::Encoding::Rgba8);
    if (!Check(!zero.IsValid() && !misaligned.IsValid() && !oversized.IsValid() &&
        !invalidEncoding.IsValid() && arithmeticRejected,
        "Zero, misaligned, payload-overflow, arithmetic-overflow and unsupported encoding inputs must be rejected."))
    {
        return false;
    }
    auto multiple = MakeIdentity(0, 257, static_cast<Terrain::TerrainImage::Encoding>(99));
    multiple.Source = {};
    multiple.Locator.clear();
    multiple.Registration.Origin.X = (std::numeric_limits<double>::quiet_NaN)();
    multiple.Registration.U = {};
    multiple.Registration.V = {};
    std::string failures;
    const bool rejected = !multiple.Validate(&failures);
    const bool reportsAll = failures.find("sourceId") != std::string::npos &&
        failures.find("contentRevision") != std::string::npos && failures.find("locator") != std::string::npos &&
        failures.find("originX") != std::string::npos && failures.find("determinant") != std::string::npos &&
        failures.find("encoding") != std::string::npos && failures.find("width") != std::string::npos &&
        failures.find("height") != std::string::npos;
    return Check(rejected && reportsAll,
        "One validation pass must report every independent identity and registration violation.");
}

/** Reads a sparse v3 record for a 16 by 8 page grid without changing its serialized version. */
bool TerrainCacheLayoutTests::VerifyRectangularRecordLayout()
{
    const auto identity = MakeIdentity(4096, 2048, Terrain::TerrainImage::Encoding::Bc1);
    std::vector<std::uint8_t> metadata;
    if (!TerrainCache::TerrainCacheRecord::Describe(identity, metadata))
    {
        return Check(false, "A valid rectangular cache identity must produce v3 metadata.");
    }
    std::string record(metadata.begin(), metadata.end());
    record.resize(record.size() + (identity.GetTileCount() + 7u) / 8u, '\0');
    std::istringstream input(record, std::ios::binary);
    TerrainCache::TerrainCacheRecord::Layout layout;
    const auto status = TerrainCache::TerrainCacheRecord::ReadLayout(input, identity, layout);
    const bool v3 = metadata.size() >= 88 && metadata[8] == 3;
    return Check(status == TerrainCache::TerrainCacheStatus::Hit && layout.Occupancy.size() == 16 && v3,
        "Rectangular v3 metadata must retain its 16 by 8 occupancy layout and existing version.");
}

/** Checks the last tile of a rectangular image through packed indexing and extracted reconstruction. */
bool TerrainCacheLayoutTests::VerifyRectangularImageOperations()
{
    const std::uint32_t width = 4096;
    const std::uint32_t height = 2048;
    const auto byteCount = Terrain::TerrainImage::CalculateByteCount(width, height);
    if (!byteCount)
    {
        return Check(false, "The bounded rectangular BC1 image must have a representable byte count.");
    }
    std::vector<std::uint8_t> rows(*byteCount, 0x5a);
    Terrain::TerrainImage image({"test-source", "test-revision"}, width, height,
        {{0.0, 0.0}, {4096.0, 0.0}, {0.0, 2048.0}}, false,
        Terrain::TerrainImage::Encoding::Bc1, std::move(rows));
    const auto lastTile = image.GetChunkBytes(127);
    auto extracted = image.Extract(3840, 1792, 256, 256,
        {{3840.0, 1792.0}, {256.0, 0.0}, {0.0, 256.0}});
    return Check(image.GetChunkColumns() == 16 && image.GetChunkCount() == 128 && lastTile.size() == 32768 &&
        extracted.GetChunkCount() == 1 && extracted.ReconstructRows().size() == 32768,
        "Rectangular tile indexing, last-tile extraction and reconstruction must preserve the grid.");
}

/** Runs all portable dimension, validation, record and extraction regressions. */
int TerrainCacheLayoutTests::Run()
{
    return VerifyDimensions() && VerifyValidationFailures() && VerifyRectangularRecordLayout() &&
        VerifyRectangularImageOperations() ? 0 : 1;
}

/** Dispatches the standalone portable cache layout regression executable. */
int main()
{
    return TerrainCacheLayoutTests::Run();
}
