# MiniMapLib

![MiniMapLib Dynamic World Mapping promotional banner](Docs/Images/MiniMapLib-Banner.jpg)

MiniMapLib is source-available C++ technology for dynamic world mapping. It gives a game team control over how live buildings, infrastructure and terrain become map images or viewport geometry.

[Technical documentation](Docs/README.md) · [Source build](Docs/Build.md) · [Integration and evaluation](Docs/Integration.md) · [Commercial licensing](#commercial-and-evaluation-licensing)

## See the technology in action

These videos demonstrate the mapping technology through the MiniMap and MainMap integrations for StarRupture. They show library capabilities alongside host-provided game data, native integration, and presentation.

| MiniMap Showcase | MainMap Showcase |
| :---: | :---: |
| [![Watch the MiniMap Showcase, illustrated with a local map overlay](Docs/Images/MiniMapLib-MiniMap-Showcase.jpg)](https://www.youtube.com/watch?v=YOeobJEK2S4) | [![Watch the MainMap Showcase, illustrated with a world map interface](Docs/Images/MiniMapLib-MainMap-Showcase.jpg)](https://www.youtube.com/watch?v=c1P9LzkxvQ4) |
| [Watch MiniMap Showcase on YouTube](https://www.youtube.com/watch?v=YOeobJEK2S4) | [Watch MainMap Showcase on YouTube](https://www.youtube.com/watch?v=c1P9LzkxvQ4) |

The graphics are illustrative promotional artwork based on MiniMapLib's mapping technology and the StarRupture integrations. The technical documentation defines the verified capabilities, supported configurations, and evaluation scope.

## Mapping capabilities

- **Dynamic buildings and infrastructure.** Visualize building placement and spline networks from host-supplied world data. The library prepares map geometry, applies height-aware building occlusion to splines, and composes sprites and surface passes.
- **Incremental mapping for large worlds.** Sparse Sections organize building content around viewport demand. Preparation advances across frames and retains progress. Terrain is organized into registered logical pages with sparse image chunks.
- **CPU and GPU presentation.** Produce RGBA8 Section images for consumers that need pixels, or draw from immutable viewport geometry with revision-matched sprite-atlas bindings.
- **Orthographic terrain imagery.** Capture registered color and depth from a private streamed world through Unreal native bindings. Process ordered passes into page imagery and encode eligible pages as BC1.
- **Reuse and resource lifetime.** Cache sprite and terrain images on disk. Publish and retire presentation textures separately from native readback and capture resources.

## Architecture overview

![Conceptual overview of how game-world data becomes dynamic maps](Docs/Images/MiniMapLib-Architecture.jpg)

The infographic summarizes mapping capabilities conceptually. See the [integration contracts](Docs/Integration.md) for native binding requirements and host responsibilities.

## Source integration and current limitations

Build the Windows x64 static library with Visual Studio 2022, MSVC v143, C++20 and prepared Unreal Engine 5.6.1 inputs. Integration is through the existing C++ source contracts. A host supplies game data, native bindings, lifecycle dispatch and presentation services. Licensed source enables adaptation and maintenance within the applicable terms. [Source build](Docs/Build.md) · [Integration and evaluation](Docs/Integration.md)

MiniMap for StarRupture is the first source consumer. It supplies StarRupture and ModLoader integration, generated-SDK native callbacks, metadata resolution and lifecycle dispatch for the library-owned Building sprite renderer and readback. MainMap demonstrates consumption of MiniMap's external BuildingMap image ABI. A native Unreal reference integration and standalone SDK distribution are development targets. [Technical documentation](Docs/README.md)

Current source-build evidence covers Windows x64 with MSVC v143 and prepared Unreal Engine 5.6.1 inputs. Native capture requires host-provided operations compatible with the executable and engine build. See [known limits](Docs/Integration.md#known-limits) for evaluation scope and resource lifetime constraints.

## Commercial and evaluation licensing

The [evaluation license](LICENSE) permits private evaluation, modification, internal builds, private CI, debugging, performance testing and private integration prototypes under its terms. Commercial integration and distribution in specifically licensed products are available through separately negotiated agreements that include full source access, private customization and perpetual, paid-up rights for the products covered. [Commercial licensing and inquiries](Docs/Commercial-Licensing.md) · [Modding licensing](Docs/Modding-Licensing.md)

Standalone redistribution or resale requires separate written authorization. Applicable GitHub public viewing and in-platform forking rights are preserved.

## Contribution policy and versioning

Contributions are welcome subject to review. External copyrightable contributions require explicit agreement to the [MiniMapLib Contributor Assignment and License Agreement](CLA.md) and an appropriately executed written copyright assignment before merge. See [CONTRIBUTING.md](CONTRIBUTING.md) for the limited contribution permission, execution requirements and submission process.

See [versioning](Docs/Versioning.md) for the library's versioning policy.
