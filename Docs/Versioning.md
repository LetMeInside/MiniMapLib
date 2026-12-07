# Library version

The initial library version is **0.1.0**. The sole authoritative version value is the `MINIMAPLIB_VERSION` string macro in [MiniMapLib.h](../Include/MiniMapLib/MiniMapLib.h). The number on this page documents that value. There is no independent project setting, generated version file, or runtime version function.

Consumers use the `Include` include root and the `MiniMapLib/` header prefix. The header exposes the version string and the existing global C++ declaration `void fnMiniMapLib();`. The no-op function is reserved for verifying static library linking in the next milestone. This milestone establishes no stable mapping API or binary compatibility commitment.
