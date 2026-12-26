// Declares portable regression cases for XYZ and horizontal Terrain coverage.
#pragma once

/** Verifies selection geometry and overlap rules without native or renderer dependencies. */
class TerrainCoverageSelectionTests final
{
public:
    /** Runs horizontal, XYZ and mixed-region coverage cases. */
    static int Run();

private:
    /** Checks finite positive-area horizontal coverage and half-open selection at varied elevations. */
    static bool VerifyHorizontalSelection();

    /** Checks that existing XYZ selection retains its vertical and half-open behavior. */
    static bool VerifyXyzSelection();

    /** Checks overlap validation between horizontal and vertically separated XYZ regions. */
    static bool VerifyMixedRegionOverlap();

    /** Checks capture persistence defaults to persistent and remains independent from spatial identity. */
    static bool VerifyCapturePersistenceDefault();

    /** Reports one failed portable assertion. */
    static bool Check(bool condition, const char* message);
};
