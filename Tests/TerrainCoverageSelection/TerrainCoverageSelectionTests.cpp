// Exercises the portable shared provider coverage geometry contract.
#include "TerrainCoverageSelectionTests.h"

#include <MiniMapLib/Services/Map/Terrain/ITerrainDataProvider.h>
#include <cmath>
#include <iostream>
#include <limits>

namespace Terrain = MiniMapLib::Services::Map::Terrain;

/** Reports one failed portable assertion without a test framework dependency. */
bool TerrainCoverageSelectionTests::Check(bool condition, const char* message)
{
    if (!condition)
        std::cerr << message << '\n';
    return condition;
}

/** Checks horizontal half-open membership independently of finite player elevation. */
bool TerrainCoverageSelectionTests::VerifyHorizontalSelection()
{
    const Terrain::ITerrainDataProvider::HorizontalBounds bounds{-20.0, 10.0, 20.0, 50.0};
    const bool lowerElevation = bounds.Contains({-20.0, 10.0, -1000000.0});
    const bool higherElevation = bounds.Contains({19.999, 49.999, 1000000.0});
    const bool excludesRightEdge = !bounds.Contains({20.0, 20.0, 0.0});
    const bool excludesBottomEdge = !bounds.Contains({0.0, 50.0, 0.0});
    const bool rejectsZeroArea = !Terrain::ITerrainDataProvider::HorizontalBounds{4.0, 2.0, 4.0, 8.0}.IsValid();
    const bool rejectsNonfinite = !Terrain::ITerrainDataProvider::HorizontalBounds{
        0.0, 0.0, (std::numeric_limits<double>::infinity)(), 4.0}.IsValid();
    return Check(lowerElevation && higherElevation && excludesRightEdge && excludesBottomEdge &&
        rejectsZeroArea && rejectsNonfinite, "Horizontal coverage must remain finite, positive-area and half-open.");
}

/** Checks existing XYZ selection still requires a contained finite Z coordinate. */
bool TerrainCoverageSelectionTests::VerifyXyzSelection()
{
    Terrain::ITerrainDataProvider::Region region{"xyz", {{0.0, 0.0, 5.0}, {10.0, 10.0, 15.0}}};
    const bool includesMinimum = region.Contains({0.0, 0.0, 5.0});
    const bool excludesMaximum = !region.Contains({9.0, 9.0, 15.0});
    const bool excludesOutsideZ = !region.Contains({5.0, 5.0, 4.999});
    return Check(includesMinimum && excludesMaximum && excludesOutsideZ,
        "XYZ coverage must retain its existing half-open vertical selection.");
}

/** Checks XY overlap is ambiguous even when the XYZ region occupies another elevation. */
bool TerrainCoverageSelectionTests::VerifyMixedRegionOverlap()
{
    Terrain::ITerrainDataProvider::Region horizontal;
    horizontal.Id = "horizontal";
    horizontal.HorizontalSelectionBounds = Terrain::ITerrainDataProvider::HorizontalBounds{0.0, 0.0, 10.0, 10.0};
    Terrain::ITerrainDataProvider::Region vertical{"vertical", {{5.0, 5.0, 100.0}, {15.0, 15.0, 110.0}}};
    Terrain::ITerrainDataProvider::Region adjacent{"adjacent", {{10.0, 0.0, 100.0}, {15.0, 10.0, 110.0}}};
    const bool mixedOverlap = horizontal.Overlaps(vertical);
    const bool touchingDoesNotOverlap = !horizontal.Overlaps(adjacent);
    Terrain::ITerrainDataProvider::Coverage conflicting{"provider", "world",
        Terrain::ITerrainDataProvider::CoverageRole::Alternate, {horizontal, vertical}};
    auto dormantVertical = vertical;
    dormantVertical.SelectionEnabled = false;
    Terrain::ITerrainDataProvider::Coverage dormant{"provider", "world",
        Terrain::ITerrainDataProvider::CoverageRole::Alternate, {horizontal, dormantVertical}};
    return Check(mixedOverlap && touchingDoesNotOverlap && !conflicting.IsValid() && dormant.IsValid(),
        "Mixed coverage must reject selectable XY overlap and preserve dormant alternate registration.");
}

/** Checks existing integrations retain persistent storage unless they explicitly select transient delivery. */
bool TerrainCoverageSelectionTests::VerifyCapturePersistenceDefault()
{
    Terrain::ITerrainDataProvider::CaptureDefinition persistentDefinition;
    persistentDefinition.Source = {"test-source", "test-revision"};
    persistentDefinition.OriginalWorldPackage = "/Game/Test/Persistent_Level";
    persistentDefinition.SpatialResolution =
        Terrain::ITerrainDataProvider::CaptureDefinition::SpatialResolutionMode::IntersectingCaptureFootprint;
    const bool persistentDefault = persistentDefinition.Persistence ==
        Terrain::ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Persistent;
    auto transientDefinition = persistentDefinition;
    transientDefinition.Persistence = Terrain::ITerrainDataProvider::CaptureDefinition::PersistencePolicy::Transient;
    persistentDefinition.ApplySpatialResolutionIdentity();
    transientDefinition.ApplySpatialResolutionIdentity();
    const bool storageIndependentFromIdentity = persistentDefinition.Source == transientDefinition.Source;
    return Check(persistentDefault && storageIndependentFromIdentity,
        "Capture storage must default to persistent and stay outside pixel-affecting identity.");
}

/** Runs all portable coverage-selection regressions. */
int TerrainCoverageSelectionTests::Run()
{
    return VerifyHorizontalSelection() && VerifyXyzSelection() && VerifyMixedRegionOverlap() &&
        VerifyCapturePersistenceDefault() ? 0 : 1;
}

/** Dispatches the coverage-selection checks as a standalone console test executable. */
int main()
{
    return TerrainCoverageSelectionTests::Run();
}
