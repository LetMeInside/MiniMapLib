// Declares neutral extraction of live Unreal spline buildable facts for shared Building publication.
#pragma once

#include <MiniMapLib/Services/Map/Buildings/BuildingCandidateData.h>
#include <cstdint>

namespace MiniMapLib::Adapters::Unreal::Building
{
    /** Copies only current live spline facts and never exposes Unreal types to the calling contract. */
    class UnrealBuildingSplineAdapter final
    {
    public:
        /** Copies keyed world-space points from an already begun spline buildable.
         * @param buildable Borrowed native buildable actor observed on the game thread.
         * @param output Receives owned keys, positions, tangents, interpolation and loop facts.
         * @return True when the actor exposes a live spline component with at least two points.
         */
        static bool TryCopyLiveSpline(void* buildable,
            MiniMapLib::Services::Map::Buildings::BuildingCandidateSplineSource& output);

    private:
        /** Converts one native point type to the shared keyed curve classification.
         * @param pointType Raw byte value from the live Unreal spline component enum.
         * @return The matching shared interpolation or Unsupported for an unknown value.
         */
        static MiniMapLib::Services::Map::Buildings::Visuals::KeyedSplineInterpolation
        ConvertPointInterpolation(std::uint8_t pointType);

        /** Copies one point's live world values and appends it after finite-value validation.
         * @param spline Borrowed live component pointer used only during this call.
         * @param pointIndex Zero-based spline point index in native order.
         * @param output Owned keyed curve receiving the point on success.
         * @return True when the key, position and both tangents are finite.
         */
        static bool AppendLivePoint(void* spline, std::int32_t pointIndex,
            MiniMapLib::Services::Map::Buildings::BuildingCandidateSplineSource& output);

        /** Prevents construction of this stateless adapter. */
        UnrealBuildingSplineAdapter() = delete;
    };
}
