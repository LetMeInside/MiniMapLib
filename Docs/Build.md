# Windows source build

Build the canonical MiniMapLib static library with Visual Studio 2022, the Desktop development with C++ workload, MSVC v143, a Windows 10 SDK and C++20. Select Debug x64 or Release x64 in [MiniMapLib.sln](../MiniMapLib.sln), then build. The [C++ project](../Src/MiniMapLib.vcxproj) can also be built directly with the same configuration and platform.

The canonical build does not select a game, engine profile or Unreal target and does not require Unreal Engine sources, generated Unreal headers, Python, UBT or UHT. It builds one archive per configuration:

- `bin/x64/Debug/MiniMapLib.lib`
- `bin/x64/Release/MiniMapLib.lib`

Intermediates are isolated by project, platform and configuration under `obj/MiniMapLib/x64/<configuration>/`. The output locations are anchored to this repository through [MiniMapLib.OutputPaths.props](../Build/MiniMapLib.OutputPaths.props). The normal Visual Studio per-user property sheet remains available.

## Compiler and link contract

The supported toolchain uses MSVC directory `14.38.33130`, compiler and backend `19.38.33145.0`, and librarian `14.38.33145.0`. Consumers must use the matching toolchain, runtime library and C++ ABI settings. Debug uses `/MDd`, `_DEBUG`, and `_ITERATOR_DEBUG_LEVEL=2`, with the original Visual Studio Debug runtime checks, disabled optimization, debug symbols and active assertions. It defines `MINIMAP_DEVELOPMENT_DIAGNOSTICS=1`, including Building performance instrumentation and diagnostic image exports. Release uses `/MD`, defines `NDEBUG`, uses iterator level `0`, sets diagnostics to `0`, and retains `/O2`, `/Oi`, `/Gy` and `/GL`, along with the existing per-translation-unit whole-program-optimization exceptions. Release requires compatible LTCG processing at final link. Both use C++20, synchronous exception handling and RTTI.

Consumers must match the selected archive's CRT and iterator ABI. The Debug archive keeps normal linker mismatch directives; do not suppress them. The diagnostic macro must match the selected archive because it conditions public service declarations and state.

The archive contains portable orchestration, processing and native binding contracts. Its native operations still depend on consumer-supplied addresses, callbacks and native storage/layout information where declared by those contracts. Source-level independence from Unreal compilation does not remove compiler ABI, CRT/STL, native contract, final-link or runtime compatibility requirements.

## Consumer Unreal adapters

Unreal adapter implementations are owned by MiniMapLib and compiled into a consuming Unreal integration through [MiniMapLib.UnrealAdapter.targets](../Build/Unreal/MiniMapLib.UnrealAdapter.targets). The generic target is opt-in through `MiniMapLibUnrealAdapterEnabled`; consumers provide the engine root, Unreal definitions and include directories through its generic properties. It registers the shared texture, GPU readback, private-world and orthographic-renderer sources in the consumer module, not in the canonical archive.

When that consumer target is enabled, the consuming environment must provide its matching Unreal source and generated-header inputs. The target uses the centrally maintained RHIGPUReadback compatibility-header and UnifiedError declaration-overlay generators, which verify supported engine identity and native declaration digests. These consumer adapter prerequisites do not apply to building `MiniMapLib.lib`.

Use `Src` as the include root when linking the archive. Consumers select the matching Debug or Release archive and retain the documented runtime-library, C++ ABI and LTCG requirements. The standalone [CacheRoot regression suite](../Tests/CacheRoot/README.md) and [Building sprite pixel-row test](../Tests/BuildingSpriteReadback/README.md) have their own Visual Studio projects and are not part of the canonical library build.
