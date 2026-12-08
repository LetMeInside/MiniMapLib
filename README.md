# MiniMapLib

MiniMapLib is an early-stage C++ static library intended to provide reusable mapping capabilities for games and game mods. Milestone 0 contains an empty library foundation and a single no-op function reserved for a static-link check in the next milestone. Mapping functionality is planned.

Planned integrations include the StarRupture MiniMap and MainMap mods, a Satisfactory integration, and a native Unreal Engine demonstration. These are development targets. The current library depends only on the existing Visual Studio C++ toolchain.

## Licensing

MiniMapLib is a commercial, source-available project under a proprietary licensing model.

- The [evaluation license](LICENSE) grants free private evaluation under its terms, including full source access, private modifications, internal builds and private CI, debugging and performance testing, and private integration prototypes.
- [Commercial licensing](Docs/Commercial-Licensing.md) describes individually negotiated commercial agreements for integration and distribution in specifically licensed games. The agreements provide perpetual, paid-up rights for the products they cover.
- [Modding licensing](Docs/Modding-Licensing.md) describes individual project authorization for public mod distribution, whether a mod is free or paid. Authorization is available free of charge or under an individually negotiated license.

Standalone redistribution or resale requires separate written authorization. GitHub's applicable public viewing and in-platform forking rights are preserved. Third-party contributions are closed. See the [contribution policy](CONTRIBUTING.md).

## Solution and version

Open `MiniMapLib.sln` in Visual Studio 2022. The existing project targets Debug x64 and Release x64 with MSVC v143, C++20 and precompiled headers disabled. For future consumers, the public include root is `Include`. Include `<MiniMapLib/MiniMapLib.h>` for the link-check declaration. See [versioning](Docs/Versioning.md) for the version source.
