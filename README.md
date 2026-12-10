# MiniMapLib

MiniMapLib is source-available C++ technology for dynamic world mapping. It gives a game team control over how live buildings, infrastructure and terrain become map images or viewport geometry.

- **Dynamic buildings and infrastructure.** Visualize building placement and spline networks from host-supplied world data. The library prepares map geometry, applies height-aware building occlusion to splines, and composes sprites and surface passes.
- **Incremental mapping for large worlds.** Sparse Sections organize building content around viewport demand. Preparation advances across frames and retains progress. Terrain is organized into registered logical pages with sparse image chunks.
- **CPU and GPU presentation.** Produce RGBA8 Section images for consumers that need pixels, or draw from immutable viewport geometry with revision-matched sprite-atlas bindings.
- **Orthographic terrain imagery.** Capture registered color and depth from a private streamed world through Unreal native bindings. Process ordered passes into page imagery and encode eligible pages as BC1.
- **Reuse and resource lifetime.** Cache sprite and terrain images on disk. Publish and retire presentation textures separately from native readback and capture resources.

## Source integration

Build the Windows x64 static library with Visual Studio 2022, MSVC v143, C++20 and prepared Unreal Engine 5.6.1 inputs. Integration is through the existing C++ source contracts. A host supplies game data, native bindings, lifecycle dispatch and presentation services. Licensed source enables adaptation and maintenance within the applicable terms. [Source build](Docs/Build.md) · [Integration and evaluation](Docs/Integration.md)

MiniMap for StarRupture is the first source consumer. It supplies StarRupture and ModLoader integration, including the Building sprite capture executor. MainMap demonstrates consumption of MiniMap's external BuildingMap image ABI. A native Unreal reference integration and standalone SDK distribution are development targets. [Technical documentation](Docs/README.md)

## Licensing

The [evaluation license](LICENSE) permits private evaluation, modification, internal builds, private CI, debugging, performance testing and private integration prototypes under its terms. Commercial integration and distribution in specifically licensed products are available through separately negotiated agreements that include full source access, private customization and perpetual, paid-up rights for the products covered. [Commercial licensing and inquiries](Docs/Commercial-Licensing.md) · [Modding licensing](Docs/Modding-Licensing.md)

Standalone redistribution or resale requires separate written authorization. Applicable GitHub public viewing and in-platform forking rights are preserved. See the [contribution policy](CONTRIBUTING.md) and [versioning](Docs/Versioning.md).
