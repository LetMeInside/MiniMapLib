# Library version

The current library version is **0.1.0**. The sole authoritative version value is the `MINIMAPLIB_VERSION` string macro in [MiniMapLib.h](../Src/MiniMapLib/MiniMapLib.h). The number on this page documents that value. There is no independent project setting, generated version file, or runtime version function. Milestone 2B adds source functionality without changing this identifier.

Source consumers use the `Src` include root and the `MiniMapLib/` header prefix. The header exposes the version string and the existing global C++ declaration `void fnMiniMapLib();`, retained as a static-link check. The library now contains the source-level BuildingMap numerical pipeline described in the README. This does not establish a stable binary ABI or change any MiniMap ABI, cache, graphics, or file-format contract.
