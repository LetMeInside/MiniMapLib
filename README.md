# MiniMapLib

MiniMapLib is a C++ static library for reusable mapping functionality. Milestone 2B adds the numerical BuildingMap pipeline used by MiniMap: immutable candidate publications, region and spline values, sprite and spline geometry, clipping and occlusion, prepared geometry, CPU Section rasterization, RGBA8 destinations, and frame-budget control.

MiniMap is the first source consumer. StarRupture discovery, native capture, cache orchestration, GPU presentation, service ABI and UI remain in MiniMap. The extracted numerical pipeline has no Unreal Engine, StarRupture SDK, AlienX ModLoader or Satisfactory header dependency. Standalone SDK publications are deferred until the planned extraction is complete. The MiniMap source-based workflow remains a useful reference for consumers requiring unsupported Unreal Engine or compiler versions.

## Implemented functionality

The library currently provides the reusable numerical portion of the BuildingMap pipeline. It accepts owned candidate/source publications and prepared sprite or spline inputs, computes sprite and spline geometry, applies existing occlusion and Section clipping, prepares drawable geometry, and builds CPU Section images through `IImageDestination`. The existing RGBA8 destination remains the concrete CPU image implementation. The extracted code retains the current numerical algorithms and ownership contracts.

The library exposes the existing `MiniMap::Services::ILog` interface for diagnostics. MiniMap supplies the logger to the diagnostic reporting boundary; the library does not look up MiniMap runtime state. MiniMap still owns discovery, game asset resolution, capture, storage/cache orchestration, GPU texture and canvas integration, service lifecycle, ABI export, and presentation.
## Licensing

MiniMapLib is a commercial, source-available project under a proprietary licensing model.

- The [evaluation license](LICENSE) grants free private evaluation under its terms, including full source access, private modifications, internal builds and private CI, debugging and performance testing, and private integration prototypes.
- [Commercial licensing](Docs/Commercial-Licensing.md) describes the proposed paid license for integration and distribution in specifically licensed games.
- [Modding licensing](Docs/Modding-Licensing.md) describes individual written authorization for public mod distribution, including mods distributed free of charge.

Standalone redistribution or resale requires separate written authorization. GitHub's applicable public viewing and in-platform forking rights are preserved. Third-party contributions are closed. See the [contribution policy](CONTRIBUTING.md).

## Source organization

In the development source tree, colocate each header, interface, and implementation in its functional directory under `Src/MiniMapLib/`. Do not maintain parallel `Include` and `Src` trees. The `Src` compiler include root preserves namespaced includes such as `<MiniMapLib/MiniMapLib.h>`. A future SDK distribution may collect approved public headers into a generated `Include` directory; SDK packaging is outside this source layout.

## Solution and version

Open `MiniMapLib.sln` in Visual Studio 2022. The existing project targets Debug x64 and Release x64 with MSVC v143, C++20 and precompiled headers disabled. Independent solution builds place the archive at `x64/Debug/MiniMapLib.lib` or `x64/Release/MiniMapLib.lib`. For source consumers, the compiler include root is `Src`. Include `<MiniMapLib/MiniMapLib.h>` for the link-check declaration. See [versioning](Docs/Versioning.md) for the version source.
