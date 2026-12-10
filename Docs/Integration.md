# Integration and evaluation

MiniMapLib builds as a static library from this source tree. Use the existing C++ declarations under `Src/MiniMapLib` to assess the integration cost. These are source-level contracts used by MiniMap. A standalone SDK distribution and a native Unreal Engine reference integration remain development targets.

| Area | Library contract | Host responsibility |
|---|---|---|
| Building acquisition | [IBuildingCollector](../Src/MiniMapLib/Services/Map/Buildings/IBuildingCollector.h), [BuildingMapService](../Src/MiniMapLib/Services/Map/Buildings/BuildingMapService.h) | Supply owned Section publications, per-world settings, capture density and authored policies. Drive game-thread updates and keep the collector alive through its viewport association. |
| Building sprite capture | [ICaptureExecutor](../Src/MiniMapLib/Services/Map/Buildings/Capture/ICaptureExecutor.h) | Supply an executor and handle native asset lookup, preview-world execution and retirement. MiniMap implements these in its Building capture code. The MiniMap executor calls the library’s pixel processor before returning feedback. The library schedules requests and manages the resulting sprite assets. |
| Terrain source and capture | [TerrainService](../Src/MiniMapLib/Services/Map/Terrain/TerrainService.h), [ITerrainDataProvider](../Src/MiniMapLib/Services/Map/Terrain/ITerrainDataProvider.h), [TerrainBindings](../Src/MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h) | Supply page registrations, identities, retrieval and capture definitions. Bind required native world, object, World Partition, render, Niagara, readback and hook operations for the supported engine build. Keep the binding contexts alive through native retirement. |
| Presentation and logging | [ITextures](../Src/MiniMapLib/Services/Textures.h), [ICanvas](../Src/MiniMapLib/Services/Viewport.h), [logging](../Src/MiniMapLib/Services/Log.h) | Implement texture creation/release and GPU reclamation, draw submission and logging. Supply the live map transform and screen clipping. |
| Persistence | [CacheRoot](../Src/MiniMapLib/Services/CacheRoot/CacheRoot.h) | Choose cache directory and executable, coordinate owner quiescence and invoke clear operations at the application boundary. |
| Lifetime | [Building architecture](Architecture/Map-Service-Architecture.md), [native capture](Engine/Terrain-Capture.md) | Dispatch gameplay and shutdown on the admitted game thread. Close clients and keep backends and native bindings available until their owners acknowledge retirement. |

In MiniMap, StarRupture-specific MassEntity discovery, generated Game-SDK layouts, fingerprints and address resolution, native Building sprite execution, terrain/asset definitions, configuration, UI, and AlienX texture/canvas adaptation remain host-owned. The [MiniMap documentation](https://github.com/LetMeInside/StarRupture-Plugin-MiniMap/blob/develop/Docs/README.md) describes these boundaries. MainMap resolves MiniMap's [BuildingMap ABI v1](https://github.com/LetMeInside/StarRupture-Plugin-MiniMap/blob/develop/Src/Services/Map/Buildings/BuildingMapServiceABI.h) and copies completed Section images through that export. Its image integration has no direct static-library dependency.

## Evaluate the source

1. Review the [evaluation license](../LICENSE) and [supported build inputs](Build.md). Use a private environment for builds, CI, debugging, performance testing and integration prototypes under those terms.
2. Build the archive and run the [CacheRoot suite](../Tests/CacheRoot/README.md) against that exact configuration. It covers compatibility admission and persistent restart behavior.
3. Trace the existing MiniMap service construction and shutdown in [plugin.cpp](https://github.com/LetMeInside/StarRupture-Plugin-MiniMap/blob/develop/Src/plugin.cpp). Check your project's source acquisition, content identities, render bindings and retirement support against the table above before planning a private prototype.
4. For production integration or distribution, use the [commercial inquiry route](Commercial-Licensing.md#commercial-inquiries) to discuss the products and engine environments involved.

## Known limits

Current source-build evidence covers Windows x64, MSVC v143 and prepared UE 5.6.1 inputs. Native capture depends on host-provided operations compatible with the executable and engine build. The test suite linked here exercises CacheRoot. Capture fidelity, GPU resource behavior and integration performance require evaluation in the intended environment. The current materials provide no published benchmark or broader platform/version qualification. The existing shutdown contracts coordinate resource retirement and do not establish safe arbitrary DLL hot unload.
