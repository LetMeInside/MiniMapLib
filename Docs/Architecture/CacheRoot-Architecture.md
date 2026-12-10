# CacheRoot Architecture

## Ownership and compatibility

[CacheRoot](../../Src/MiniMapLib/Services/CacheRoot/CacheRoot.cpp) owns root compatibility admission, the graphics revision and the exit-clear attempt/result. The host supplies the cache root, executable path and clear callback. Terrain and Building independently own their cache paths, I/O and clearing. [TerrainFileCache](../../Src/MiniMapLib/Services/Map/Terrain/Cache/TerrainFileCache.cpp), [SpriteSourceManager](../../Src/MiniMapLib/Services/Map/Buildings/Cache/SpriteSourceManager.cpp)

CacheRoot maps the supplied executable read-only and validates its PE RT_VERSION resources. It sorts entries by numeric/named resource identity and language, rejects duplicates, and computes SHA-256 over the version-info domain and a little-endian uint32 resource count. Each resource contributes uint32 named flag, numeric ID and name length in UTF-16 code units, the UTF-16LE name bytes for a named resource, then uint32 language, code page and payload size, followed by the exact resource bytes. The domain MiniMap VERSIONINFO includes its terminating NUL. The digest covers this resource stream. Individual terrain identity is checked at the page record. [Terrain cache v3](../Engine/Terrain-Acquisition-and-Cache-Identity.md)

CacheInfo is a packed 48-byte record on Windows.

| Offset | Bytes | Value |
| ---: | ---: | --- |
| 0 | 8 | ASCII MMCACHE1 |
| 8 | 4 | Little-endian format version 1 |
| 12 | 32 | Executable version-resource SHA-256 |
| 44 | 4 | Little-endian service graphics revision, currently 2 |

Missing or invalid metadata, an executable digest mismatch, a graphics revision mismatch or configured startup clearing requests both owners to clear their caches before replacement metadata is published. Clear and metadata publication must succeed for admission. If fingerprint calculation fails, successful clearing and removal of stale metadata permit admission for the run without a persisted compatibility record. Metadata replacement uses a sibling temporary and Windows replace/write-through flags. [CacheRoot layout](../../Src/MiniMapLib/Services/CacheRoot/CacheRoot.h)

## Exit clearing

After the host establishes quiescence it can request exit clearing. CacheRoot retains the result of the first actual attempt, including failure, for its lifetime. The host owns callback drainage and application shutdown ordering.
