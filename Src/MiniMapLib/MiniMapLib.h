// Curated public entry declarations, version metadata and the static-library link check.
#pragma once

#include <MiniMapLib/Library.h>
#include <MiniMapLib/Services/CacheRoot/CacheRoot.h>
#include <MiniMapLib/Services/Log.h>
#include <MiniMapLib/Services/ServiceTypes.h>
#include <MiniMapLib/Services/Textures.h>
#include <MiniMapLib/Services/Viewport.h>
#include <MiniMapLib/Utilities/Image/PngCodec.h>
#include <MiniMapLib/Services/Map/Terrain/ITerrainDataProvider.h>
#include <MiniMapLib/Services/Map/Terrain/ITerrainSourceRetrieval.h>
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h>
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeHandles.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainCacheTypes.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainCellImageProvider.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainImage.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainImageDelivery.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainPageIdentity.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainProfile.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainService.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainViewport.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingCandidateData.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingCandidatePublication.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapService.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapViewport.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapGpuViewport.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapRegion.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapDiagnostics.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapPerformanceDiagnostics.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingSectionImageView.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapNativeIntegration.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingSourceGeometry.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingSpriteReadbackIntegration.h>
#include <MiniMapLib/Services/Map/Buildings/IBuildingCollector.h>
#include <MiniMapLib/Services/Map/Buildings/SplinePolicy.h>
#include <MiniMapLib/Services/Map/Buildings/SplineProfile.h>

#define MINIMAPLIB_VERSION "0.1.0"

// Performs no work. Call this function to verify static library linkage.
void fnMiniMapLib();
