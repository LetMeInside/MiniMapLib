# MiniMapLib

MiniMapLib is a C++ static library for reusable mapping functionality. Milestone 2C adds the BuildingMap service and its dependency-closed Section, viewport, scheduling, sprite processing, disk cache, PNG codec, CPU image, and sprite-atlas implementation to the numerical pipeline extracted in Milestone 2B.

MiniMap is the first source consumer. StarRupture discovery, game asset resolution, native capture execution, AlienX texture/canvas implementations, host configuration and cache-root admission, lifecycle callbacks, BuildingMap ABI v1 export, and UI remain in MiniMap. The extracted service uses the existing capture request/feedback contracts and receives texture and logging backends from MiniMap. The extracted BuildingMap pipeline has no Unreal Engine, StarRupture SDK, AlienX ModLoader or Satisfactory header dependency. Its PNG codec retains its existing Windows Imaging Component and COM dependencies. Standalone SDK publications are deferred until extraction is complete. The MiniMap source-based workflow remains a useful reference for consumers requiring unsupported Unreal Engine or compiler versions.

## Implemented functionality

The library provides the reusable BuildingMap service and numerical pipeline. Milestone 3A adds reusable Terrain image storage and delivery, page identity and source retrieval contracts, BC1 coding, page file-cache infrastructure, and viewport presentation against the shared texture and canvas interfaces. TerrainService and its coupled acquisition, worker, and private native capture lifecycle remain in MiniMap for the later native extraction. It owns sparse Sections, scheduling and frame-budget progression, CPU image publication, CPU sprite sources and processing, disk cache and PNG codec, GPU viewport snapshots, sprite atlas packing/publication and texture retirement. It accepts the existing request/feedback queues and a host-supplied capture executor. It uses injected texture and logging interfaces and retains the existing numerical, cache, ownership, cancellation and retirement contracts. The existing RGBA8 destination remains the concrete CPU image implementation.

MiniMap supplies the logger and texture backend when it constructs the service. Host-specific logger discovery, texture/canvas implementations, native capture execution, game acquisition, cache-root configuration and lifecycle remain on the MiniMap side. The library does not look up MiniMap runtime state.
## Licensing

MiniMapLib is a commercial, source-available project under a proprietary licensing model.

- The [evaluation license](LICENSE) grants free private evaluation under its terms, including full source access, private modifications, internal builds and private CI, debugging and performance testing, and private integration prototypes.
- [Commercial licensing](Docs/Commercial-Licensing.md) describes individually negotiated commercial agreements for integration and distribution in specifically licensed games. The agreements provide perpetual, paid-up rights for the products they cover.
- [Modding licensing](Docs/Modding-Licensing.md) describes individual project authorization for public mod distribution, whether a mod is free or paid. Authorization is available free of charge or under an individually negotiated license.

Standalone redistribution or resale requires separate written authorization. GitHub's applicable public viewing and in-platform forking rights are preserved. Third-party contributions are closed. See the [contribution policy](CONTRIBUTING.md).

## Source organization

In the development source tree, colocate each header, interface, and implementation in its functional directory under `Src/MiniMapLib/`. Do not maintain parallel `Include` and `Src` trees. The `Src` compiler include root preserves namespaced includes such as `<MiniMapLib/MiniMapLib.h>`. A future SDK distribution may collect approved public headers into a generated `Include` directory; SDK packaging is outside this source layout.

## Solution and version

Open `MiniMapLib.sln` in Visual Studio 2022. The existing project targets Debug x64 and Release x64 with MSVC v143, C++20 and precompiled headers disabled. Independent solution builds place the archive at `x64/Debug/MiniMapLib.lib` or `x64/Release/MiniMapLib.lib`. For source consumers, the compiler include root is `Src`. Include `<MiniMapLib/MiniMapLib.h>` for the link-check declaration. See [versioning](Docs/Versioning.md) for the version source.

## Unreal Engine build preparation

Milestone 3B adds reusable build preparation for upcoming Unreal Engine, RenderCore and RHI implementation. It does not move TerrainService, capture/readback, native rendering or other functional code into MiniMapLib. The current library C++ source remains the accepted M2C/3A implementation; Unreal headers are not injected globally into its existing translation units.

The library project imports the shared properties and targets under `Build/Unreal`. The composite action locates `Tools/Prepare-UnrealEngine.ps1` relative to its own `GITHUB_ACTION_PATH`, so it works from any checkout directory and from a future standalone MiniMapLib workflow. Set `MiniMapLibUnrealEngineRoot` to an installed or already-prepared UE 5.6.1 source root when the default `$(ProgramW6432)\Epic Games\UE_5.6\` is not suitable. The project keeps this input property intact and derives `MiniMapLibUnrealEngineRootNormalized` for include paths, prerequisite checks and generators, including roots supplied with or without a trailing backslash and paths containing spaces. Local builds do not download or install Unreal, run Git, require GitHub credentials, invoke UBT/UHT, or build the engine. Before building, prepare the bounded GitDependencies files and `UnrealGame Win64 Shipping` UHT outputs listed by the build target. Python 3.12 is required to generate the RHIGPUReadback compatibility header and UnifiedError overlay. Outputs live in the project's intermediate directory by default.

CI uses the `Prepare required Unreal Engine inputs` composite action in `.github/actions/prepare-unreal`. It checks out UE 5.6.1 at `6978b63c8951e57d97048d8424a0bebd637dde1d` with the established sparse paths, validates `Build.version`, installs only the bounded GitDependencies selection after dry-run and disk checks, and invokes UHT once for `UnrealGame Win64 Shipping`. MiniMap adds its own MassEntity output verification because that dependency belongs to StarRupture integration. Local MiniMap client builds also validate the six MassEntity generated headers; generic and Server configurations skip that host-specific target. The workflow token is passed only to the Epic checkout action with persisted credentials disabled.

The shared MSBuild properties expose narrow RHI and generated-header include lists for per-translation-unit use. They do not add Unreal includes or definitions globally. Host-only MassEntity include paths and checks remain in MiniMap. To add another engine version later, first identify and validate its exact source revision, Build.version, sparse paths, GitDependencies closure, compatibility-header inputs and generated-header requirements, then add an explicit supported version to the preparation action and generators. Do not silently float the revision.

The compatibility generators receive the normalized quoted root with a final `.` path component (`UE_5.6\.`). This keeps the Windows command-line closing quote from immediately following a trailing backslash; Python resolves it to the same engine directory.
