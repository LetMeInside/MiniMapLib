# Library version

The current library version is **0.1.0**. The sole authoritative version value is the `MINIMAPLIB_VERSION` string macro in [Library.h](../Src/MiniMapLib/Library.h). The number on this page documents that value. There is no independent project setting, generated version file, or runtime version function. The canonical public entry point is `MiniMapLib/Library.h`.

Source consumers use the `Src` include root and the `MiniMapLib/` header prefix. `Library.h` exposes the version string and supported public contracts. The obsolete no-op static-link check was removed; production consumers already resolve the Library and service symbols they use. This source-level entry-point consolidation does not establish a stable binary ABI or change any MiniMap ABI, cache, graphics, or file-format contract.
