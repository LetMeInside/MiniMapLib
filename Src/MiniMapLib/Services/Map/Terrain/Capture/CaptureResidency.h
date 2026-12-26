// Owns the exact stable inputs that define reusable private-world residency.
#pragma once
#include <MiniMapLib/Services/Map/Terrain/ITerrainDataProvider.h>
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeHandles.h>
#include <string>
#include <vector>

namespace MiniMapLib::Services::Map::Terrain::Capture
{
    /** Owns stable private residency facts and applies their single exact comparison contract. */
    struct CaptureResidency final
    {
        std::string OriginalWorldPackage;
        std::vector<std::string> TargetGrids;
        std::vector<std::string> ActivatedDataLayerAssets;
        std::vector<Native::ClassHandle> AdditionalPrivateWorldSubsystemClasses;
        float AtmosphericSunlightIntensityMultiplier = 1.0f;
        ITerrainDataProvider::CaptureDefinition::SpatialResolutionMode SpatialResolution =
            ITerrainDataProvider::CaptureDefinition::SpatialResolutionMode::Explicit;
        ITerrainDataProvider::Bounds StreamingBounds;

        /** Creates an inert residency value for an inactive streaming session. */
        CaptureResidency() = default;

        /** Copies only persistent residency facts, excluding output and generated destination identity. */
        explicit CaptureResidency(const ITerrainDataProvider::CaptureDefinition& definition)
            : OriginalWorldPackage(definition.OriginalWorldPackage),
              TargetGrids(definition.TargetGrids),
              ActivatedDataLayerAssets(definition.ActivatedDataLayerAssets),
              AdditionalPrivateWorldSubsystemClasses(definition.AdditionalPrivateWorldSubsystemClasses),
              AtmosphericSunlightIntensityMultiplier(definition.AtmosphericSunlightIntensityMultiplier),
              SpatialResolution(definition.SpatialResolution),
              StreamingBounds(definition.StreamingBounds)
        {
        }

        /** Compares complete stable residency identity using exact existing equality semantics. */
        bool Matches(const ITerrainDataProvider::CaptureDefinition& definition) const noexcept
        {
            const auto& left = StreamingBounds;
            const auto& right = definition.StreamingBounds;
            return OriginalWorldPackage == definition.OriginalWorldPackage &&
                TargetGrids == definition.TargetGrids &&
                ActivatedDataLayerAssets == definition.ActivatedDataLayerAssets &&
                AdditionalPrivateWorldSubsystemClasses == definition.AdditionalPrivateWorldSubsystemClasses &&
                AtmosphericSunlightIntensityMultiplier == definition.AtmosphericSunlightIntensityMultiplier &&
                SpatialResolution == definition.SpatialResolution &&
                left.Minimum.X == right.Minimum.X && left.Minimum.Y == right.Minimum.Y &&
                left.Minimum.Z == right.Minimum.Z && left.Maximum.X == right.Maximum.X &&
                left.Maximum.Y == right.Maximum.Y && left.Maximum.Z == right.Maximum.Z;
        }

        /** Applies the same residency predicate to two batch definitions. */
        static bool AreEquivalent(const ITerrainDataProvider::CaptureDefinition& left,
            const ITerrainDataProvider::CaptureDefinition& right) noexcept
        {
            return CaptureResidency(left).Matches(right);
        }
    };
}
