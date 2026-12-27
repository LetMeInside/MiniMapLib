// Declares portable Terrain cache identity, record and rectangular image regressions.
#pragma once

#include <MiniMapLib/Services/Map/Terrain/Cache/TerrainCacheIdentity.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainImage.h>

/** Verifies tiled cache validation and row-major behavior without file or engine dependencies. */
class TerrainCacheLayoutTests final
{
public:
    /** Runs dimension, validation aggregation, record compatibility and image extraction cases. */
    static int Run();

private:
    /** Creates one otherwise valid identity with the requested dimensions and encoding. */
    static MiniMapLib::Services::Map::Terrain::Cache::TerrainCacheIdentity MakeIdentity(
        std::uint32_t width, std::uint32_t height,
        MiniMapLib::Services::Map::Terrain::TerrainImage::Encoding encoding);

    /** Checks square, rectangular and non-power-of-two tile-aligned dimensions. */
    static bool VerifyDimensions();

    /** Checks zero, misaligned, oversized, unsupported and simultaneous invalid fields. */
    static bool VerifyValidationFailures();

    /** Checks v3 record metadata and occupancy layout for a rectangular page. */
    static bool VerifyRectangularRecordLayout();

    /** Checks tile ordering, extraction and reconstruction for a 16 by 8 image grid. */
    static bool VerifyRectangularImageOperations();

    /** Reports one failed portable assertion. */
    static bool Check(bool condition, const char* message);
};
