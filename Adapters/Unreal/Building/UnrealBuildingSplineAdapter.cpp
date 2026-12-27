// Copies live Satisfactory spline facts into MiniMapLib's existing neutral keyed curve contract.
#include "UnrealBuildingSplineAdapter.h"

#include <Buildables/FGBuildable.h>
#include <Components/SplineComponent.h>
#include <FGSplineBuildableInterface.h>
#include <MiniMapLib/Services/Log.h>
#include <cmath>

namespace MiniMapLib::Adapters::Unreal::Building
{
    /** Converts one native point type into the matching shared interpolation classification. */
    MiniMapLib::Services::Map::Buildings::Visuals::KeyedSplineInterpolation
    UnrealBuildingSplineAdapter::ConvertPointInterpolation(std::uint8_t rawPointType)
    {
        using Interpolation = MiniMapLib::Services::Map::Buildings::Visuals::KeyedSplineInterpolation;
        switch (static_cast<ESplinePointType::Type>(rawPointType))
        {
        case ESplinePointType::Linear:
            return Interpolation::Linear;
        case ESplinePointType::Constant:
            return Interpolation::Constant;
        case ESplinePointType::Curve:
        case ESplinePointType::CurveClamped:
        case ESplinePointType::CurveCustomTangent:
            return Interpolation::Cubic;
        default:
            return Interpolation::Unsupported;
        }
    }

    /** Copies one point's live world values and appends it after finite-value validation. */
    bool UnrealBuildingSplineAdapter::AppendLivePoint(void* splinePointer, std::int32_t pointIndex,
        MiniMapLib::Services::Map::Buildings::BuildingCandidateSplineSource& output)
    {
        auto* spline = static_cast<USplineComponent*>(splinePointer);
        const FVector position = spline->GetLocationAtSplinePoint(pointIndex, ESplineCoordinateSpace::World);
        const FVector arriveTangent = spline->GetArriveTangentAtSplinePoint(pointIndex, ESplineCoordinateSpace::World);
        const FVector leaveTangent = spline->GetLeaveTangentAtSplinePoint(pointIndex, ESplineCoordinateSpace::World);
        MiniMapLib::Services::Map::Buildings::Visuals::KeyedSplinePoint point;
        point.Key = spline->GetInputKeyValueAtSplinePoint(pointIndex);
        point.Position = {position.X, position.Y, position.Z};
        point.ArriveTangent = {arriveTangent.X, arriveTangent.Y, arriveTangent.Z};
        point.LeaveTangent = {leaveTangent.X, leaveTangent.Y, leaveTangent.Z};
        point.Interpolation = ConvertPointInterpolation(static_cast<std::uint8_t>(spline->GetSplinePointType(pointIndex)));
        if (!std::isfinite(point.Key) || !std::isfinite(position.X) || !std::isfinite(position.Y) ||
            !std::isfinite(position.Z) || !std::isfinite(arriveTangent.X) ||
            !std::isfinite(arriveTangent.Y) || !std::isfinite(arriveTangent.Z) ||
            !std::isfinite(leaveTangent.X) || !std::isfinite(leaveTangent.Y) ||
            !std::isfinite(leaveTangent.Z))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "MiniMap building spline point copy failed, component = %p, pointIndex = %d, invalidKey = %s, invalidPosition = %s, invalidArriveTangent = %s, invalidLeaveTangent = %s",
                static_cast<void*>(spline), pointIndex,
                std::isfinite(point.Key) ? "false" : "true",
                std::isfinite(position.X) && std::isfinite(position.Y) && std::isfinite(position.Z) ? "false" : "true",
                std::isfinite(arriveTangent.X) && std::isfinite(arriveTangent.Y) &&
                    std::isfinite(arriveTangent.Z) ? "false" : "true",
                std::isfinite(leaveTangent.X) && std::isfinite(leaveTangent.Y) &&
                    std::isfinite(leaveTangent.Z) ? "false" : "true");
            return false;
        }
        output.points.push_back(point);
        return true;
    }

    /** Copies all live component point values without retaining the component or actor. */
    bool UnrealBuildingSplineAdapter::TryCopyLiveSpline(void* buildable,
        MiniMapLib::Services::Map::Buildings::BuildingCandidateSplineSource& output)
    {
        output = {};
        AFGBuildable* actor = static_cast<AFGBuildable*>(buildable);
        if (!IsValid(actor))
        {
            return false;
        }
        IFGSplineBuildableInterface* splineBuildable = Cast<IFGSplineBuildableInterface>(actor);
        USplineComponent* spline = splineBuildable ? splineBuildable->GetSplineComponent() : nullptr;
        if (!IsValid(spline))
        {
            return false;
        }
        const int32 pointCount = spline->GetNumberOfSplinePoints();
        if (pointCount < 2)
        {
            return false;
        }
        output.provenance = MiniMapLib::Services::Map::Buildings::BuildingCandidateSplineProvenance::InitializedCurve;
        output.coordinateSpace = MiniMapLib::Services::Map::Buildings::BuildingCandidateSplineCoordinateSpace::WorldSpace;
        output.isLooped = spline->IsClosedLoop();
        output.hasKeyedCurve = true;
        output.points.reserve(static_cast<std::size_t>(pointCount));
        for (int32 pointIndex = 0; pointIndex < pointCount; ++pointIndex)
        {
            if (!AppendLivePoint(spline, pointIndex, output))
            {
                output = {};
                return false;
            }
        }
        return true;
    }
}
