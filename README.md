# MiniMapLib

![MiniMapLib Dynamic World Mapping promotional banner](Docs/Images/MiniMapLib-Banner.jpg)

MiniMapLib is source-available C++ technology for dynamic world mapping. It gives Unreal Engine teams control over how live building, infrastructure and terrain data become map images or viewport geometry.

[Technical documentation](Docs/README.md) · [Source build](Docs/Build.md) · [Integration and evaluation](Docs/Integration.md) · [Commercial licensing](#commercial-and-evaluation-licensing)

## See the technology in action

These videos show example consumer integrations of the mapping technology. They combine library capabilities with host-provided world data, native integration, and presentation.

| Local Map Showcase | World Map Showcase |
| :---: | :---: |
| [![Watch the local map showcase, illustrated with a minimap overlay](Docs/Images/MiniMapLib-MiniMap-Showcase.jpg)](https://www.youtube.com/watch?v=YOeobJEK2S4) | [![Watch the world map showcase, illustrated with a map interface](Docs/Images/MiniMapLib-MainMap-Showcase.jpg)](https://www.youtube.com/watch?v=c1P9LzkxvQ4) |
| [Watch local map showcase on YouTube](https://www.youtube.com/watch?v=YOeobJEK2S4) | [Watch world map showcase on YouTube](https://www.youtube.com/watch?v=c1P9LzkxvQ4) |

The graphics are illustrative promotional artwork based on MiniMapLib's mapping technology and example consumer integrations. The technical documentation defines the verified capabilities, supported configurations, and evaluation scope.

## Mapping capabilities

- **Dynamic buildings and infrastructure.** Visualize building placement and spline networks from host-supplied world data. The library prepares map geometry, applies height-aware building occlusion to splines, and composes sprites and surface passes.
- **Incremental mapping for large worlds.** Sparse Sections organize building content around viewport demand. Preparation advances across frames and retains progress. Terrain is organized into registered logical pages with sparse image chunks.
- **CPU and GPU presentation.** Produce RGBA8 Section images for consumers that need pixels, or draw from immutable viewport geometry with revision-matched sprite-atlas bindings.
- **Orthographic terrain imagery.** Capture registered color and depth from a private streamed world through Unreal native bindings. Process ordered passes into page imagery and encode eligible pages as BC1.
- **Reuse and resource lifetime.** Cache sprite and terrain images on disk. Publish and retire presentation textures separately from native readback and capture resources.

## Architecture overview

![Conceptual overview of how game-world data becomes dynamic maps](Docs/Images/MiniMapLib-Architecture.jpg)

The infographic summarizes mapping capabilities conceptually. See the [integration contracts](Docs/Integration.md) for native binding requirements and host responsibilities.

## Source integration

Build the Windows x64 static library with Visual Studio 2022, MSVC v143 and C++20; building the canonical archive does not require Unreal Engine inputs. MiniMapLib provides reusable Building rendering and readback, Terrain capture, and host-facing C++ contracts. Consumers supply world data, native bindings, capture metadata, lifecycle dispatch and presentation adapters compatible with their executable and Unreal Engine distribution. MiniMapLib-owned Unreal adapter sources are compiled in the consumer's Unreal environment through the shared integration target. Licensed source enables adaptation and maintenance under the applicable terms. See the [source build](Docs/Build.md), [integration requirements](Docs/Integration.md), and [technical documentation](Docs/README.md).

## Commercial and evaluation licensing

The [evaluation license](LICENSE) permits private evaluation, modification, internal builds, private CI, debugging, performance testing and private integration prototypes under its terms. Commercial integration and distribution in specifically licensed products are available through separately negotiated agreements that include full source access, private customization and perpetual, paid-up rights for the products covered. [Commercial licensing and inquiries](Docs/Commercial-Licensing.md) · [Modding licensing](Docs/Modding-Licensing.md)

Standalone redistribution or resale requires separate written authorization. Applicable GitHub public viewing and in-platform forking rights are preserved.

## Contribution policy and versioning

Contributions are welcome subject to review. External copyrightable contributions require explicit agreement to the [MiniMapLib Contributor Assignment and License Agreement](CLA.md) and an appropriately executed written copyright assignment before merge. See [CONTRIBUTING.md](CONTRIBUTING.md) for the limited contribution permission, execution requirements and submission process.

See [versioning](Docs/Versioning.md) for the library's versioning policy.

## Discord Community

Join the [MiniMapLib & Mods Discord community](https://discord.gg/ah4ezwnW97) for technical support, development discussions, feature suggestions and project announcements.
