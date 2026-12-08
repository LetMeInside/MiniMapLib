# MiniMapLib

MiniMapLib is a C++ static library for reusable mapping functionality. Milestone 2C adds the BuildingMap service and its dependency-closed Section, viewport, scheduling, sprite processing, disk cache, PNG codec, CPU image, and sprite-atlas implementation to the numerical pipeline extracted in Milestone 2B.

MiniMap is the first source consumer. StarRupture discovery, game asset resolution, native capture execution, AlienX texture/canvas implementations, host configuration and cache-root admission, lifecycle callbacks, BuildingMap ABI v1 export, and UI remain in MiniMap. The extracted service uses the existing capture request/feedback contracts and receives texture and logging backends from MiniMap. The extracted BuildingMap pipeline has no Unreal Engine, StarRupture SDK, AlienX ModLoader or Satisfactory header dependency. Its PNG codec retains its existing Windows Imaging Component and COM dependencies. Standalone SDK publications are deferred until extraction is complete. The MiniMap source-based workflow remains a useful reference for consumers requiring unsupported Unreal Engine or compiler versions.

## Implemented functionality

The library provides the reusable BuildingMap service and numerical pipeline. Milestone 3A adds reusable Terrain image storage and delivery, page identity and source retrieval contracts, BC1 coding, page file-cache infrastructure, and viewport presentation against the shared texture and canvas interfaces. TerrainService and its coupled acquisition, worker, and private native capture lifecycle remain in MiniMap for the later native extraction. It owns sparse Sections, scheduling and frame-budget progression, CPU image publication, CPU sprite sources and processing, disk cache and PNG codec, GPU viewport snapshots, sprite atlas packing/publication and texture retirement. It accepts the existing request/feedback queues and a host-supplied capture executor. It uses injected texture and logging interfaces and retains the existing numerical, cache, ownership, cancellation and retirement contracts. The existing RGBA8 destination remains the concrete CPU image implementation.

MiniMap supplies the logger and texture backend when it constructs the service. Host-specific logger discovery, texture/canvas implementations, native capture execution, game acquisition, cache-root configuration and lifecycle remain on the MiniMap side. The library does not look up MiniMap runtime state.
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
