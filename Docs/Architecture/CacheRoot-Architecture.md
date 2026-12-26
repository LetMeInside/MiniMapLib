# CacheRoot Architecture

## Ownership and compatibility

[CacheRoot](../../Src/MiniMapLib/Services/CacheRoot/CacheRoot.cpp) owns root compatibility admission, the graphics revision and the exit-clear attempt/result. The host supplies only the application cache root, executable path, force-clear policy and shutdown quiescence. `Library` owns internal cache orchestration and invokes CacheRoot's synchronous callback with a borrowed instance context; the context is not retained. Terrain and Building cache owners retain their own IO, synchronization and subtree removal rules. [Library](../../Src/MiniMapLib/Library.cpp), [TerrainFileCache](../../Src/MiniMapLib/Services/Map/Terrain/Cache/TerrainFileCache.cpp), [SpriteDiskCache](../../Src/MiniMapLib/Services/Map/Buildings/Cache/SpriteDiskCache.cpp)

`Library` derives the existing `Terrain` and `Buildings` subtrees from the application root. A live Terrain or Building owner clears through its service so existing IO exclusion remains active. If the optional Building service is absent, `Library` uses the existing `SpriteDiskCache` filesystem owner for the qualified `Buildings` subtree; old Building data is therefore cleared during required invalidation without constructing a renderer or deleting the application root. Missing subtrees count as successfully clear. An actual removal error fails the combined result. Unrelated root contents are preserved.

## Library orchestration correction

Previously, `Library::InitializeCaches` and `Library::ClearCachesOnExit` required a consumer-supplied clear callback. The consumer had to know the internal service layout and aggregate owner results. The old combined result also treated a missing optional Building service as `BuildingsCleared = false`, so a valid Terrain-only installation could not complete required invalidation. Persisted Building files were left behind when that service was absent.

The public Library signatures now take only the application root, executable identity, startup clear policy, and host-confirmed exit quiescence. Library invokes CacheRoot through an internal synchronous function pointer plus a borrowed Library instance context. CacheRoot does not retain the context. Library owns subtree derivation and aggregates the live or filesystem-owner clear results. A missing optional service with no removal error succeeds; failed removal prevents admission and replacement CacheInfo publication. Consumers do not traverse or clear internal cache paths.

CacheRoot maps the supplied executable read-only and validates its PE RT_VERSION resources. It sorts entries by numeric/named resource identity and language, rejects duplicates, and computes SHA-256 over the version-info domain and a little-endian uint32 resource count. Each resource contributes uint32 named flag, numeric ID and name length in UTF-16 code units, the UTF-16LE name bytes for a named resource, then uint32 language, code page and payload size, followed by the exact resource bytes. The domain MiniMap VERSIONINFO includes its terminating NUL. The digest covers this resource stream. Individual terrain identity is checked at the page record. [Terrain cache v3](../Engine/Terrain-Acquisition-and-Cache-Identity.md)

CacheInfo is a packed 48-byte record on Windows.

| Offset | Bytes | Value |
| ---: | ---: | --- |
| 0 | 8 | ASCII MMCACHE1 |
| 8 | 4 | Little-endian format version 1 |
| 12 | 32 | Executable version-resource SHA-256 |
| 44 | 4 | Little-endian service graphics revision, currently 2 |

Missing or invalid metadata, an executable digest mismatch, a graphics revision mismatch or configured startup clearing asks `Library` to clear each qualified owned subtree before replacement metadata is published. A failed required clear keeps admission closed and prevents `CacheInfo` publication. A removed optional service's persisted subtree is still cleared from its established path on invalidation. If fingerprint calculation fails, successful owner clearing and removal of stale metadata permit admission for the run without a persisted compatibility record. Metadata replacement uses a sibling temporary and Windows replace/write-through flags. The `CacheInfo` layout remains 48 bytes with `MMCACHE1`, format version 1 and graphics revision 2.

## Exit clearing

After the host establishes quiescence it can request exit clearing through `Library::ClearCachesOnExit`. `Library` performs the owner-specific work; CacheRoot retains the result of the first actual attempt, including failure, for its lifetime. The host remains responsible for callback drainage and application shutdown ordering.
