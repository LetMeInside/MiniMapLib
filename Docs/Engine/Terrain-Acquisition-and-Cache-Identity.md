# Terrain cache format and identity

## Per-page identity and naming

Each record identifies provider source, content revision, locator, dimensions, encoding, sRGB, affine registration and logical page. Hosts must revise provider identity when source data or capture configuration changes pixel output. A page uses its configured filename stem or CollectionKey_X_Y followed by .terrain. X and Y are signed decimal. Collection keys and stems must satisfy bounded ASCII filename rules. The configured stem is omitted from the serialized identity. CacheRoot admission is a separate startup gate.

[TerrainCacheIdentity](../../Src/MiniMapLib/Services/Map/Terrain/Cache/TerrainCacheIdentity.h) · [CacheRoot](../Architecture/CacheRoot-Architecture.md)

## Terrain cache v3 binary format

All integers are little-endian. The file comprises the fixed 88-byte header, identity record, occupancy bitmap and contiguous occupied payload. Offsets below are from file start.

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 8 | ASCII TRNCACHE |
| 8 | 4 | Record version, 3 |
| 12 | 4 | Header length, 88 |
| 16 | 8 | Identity byte length |
| 24 | 8 | Occupied payload byte length |
| 32 | 8 | Total file byte length |
| 40 | 4 | Image width in pixels |
| 44 | 4 | Image height in pixels |
| 48 | 4 | Chunk width, 256 |
| 52 | 4 | Chunk height, 256 |
| 56 | 4 | Grid width in chunks |
| 60 | 4 | Grid height in chunks |
| 64 | 4 | Logical chunk count |
| 68 | 4 | Encoding, 1 for BC1 and 2 for RGBA8 |
| 72 | 4 | sRGB flag, 0 or 1 |
| 76 | 4 | Chunk order, 1 for Y-major/X-minor |
| 80 | 8 | Bytes per occupied chunk |

The identity record is limited to 1 MiB. It serializes, in order, SourceId, ContentRevision and Locator strings, then width, height, encoding and sRGB as four uint32 values. Six IEEE-754 binary64 values follow in the order Origin.X, Origin.Y, U.X, U.Y, V.X, V.Y, with signed zero normalized to positive zero. The final fields are the ASCII case-folded collection key string and signed 32-bit page X and Y. Each string is a uint64 byte length followed by exactly those bytes.

For N logical chunks, the bitmap is ceil(N / 8) bytes. Logical index i = y × gridWidth + x uses bit (i mod 8), least significant bit first, in byte floor(i / 8). Padding bits must be zero. A set bit represents one occupied chunk, independent of pixel encoding. BC1 uses 32,768 bytes per chunk, and opaque RGBA8 uses 262,144 bytes per chunk. Payloads are packed in increasing logical index with no slots for absent chunks.

For an occupied chunk i, the absolute offset is 88 + identityBytes + bitmapBytes + countSetBitsBefore(i) × chunkBytes. A read of an absent chunk succeeds with empty bytes. An entirely empty page has a zero bitmap and zero payload and is a valid record. [TerrainCacheRecord](../../Src/MiniMapLib/Services/Map/Terrain/Cache/TerrainCacheRecord.cpp), [TerrainImage](../../Src/MiniMapLib/Services/Map/Terrain/TerrainImage.cpp)

## Validation and regeneration

Admission derives lengths from the expected identity and bitmap. Width and height are independently positive multiples of the 256-pixel tile dimension; square and power-of-two dimensions are not required. The exact encoded image payload must fit the existing 64 MiB image payload limit. Thus 4096 × 4096 BC1 (8 MiB) and RGBA8 (64 MiB), and rectangular tiled layouts that fit the limit, are representable. Per-axis and per-grid products use checked arithmetic before allocation or serialization. Cache v3 already stores independent width, height, grid width and grid height, with Y-major/X-minor tile indices and a variable-length occupancy bitmap; this correction does not change the format or its version. It compares the canonical identity and header byte for byte, checks bitmap length and padding, and requires exact file length. Payload reads check read success and require every read RGBA8 alpha byte to equal 255. A direct chunk read validates only the requested payload. Full-page reads and preflight check all occupied payloads. BC1 payload admission checks byte length and read success. The format has no pixel checksum.

`TerrainCacheIdentity::Validate` is the authoritative diagnostic-producing check; `IsValid` delegates to it without allocating diagnostic text. It appends each independent identity, registration, encoding, dimension, alignment and payload-size violation to one supplied string. Registration validation likewise reports every invalid coordinate and independently computable basis, inverse and image-corner issue. Invalid dimensions do not suppress independent identity or registration checks. The validator skips payload arithmetic when encoding or dimensions make that calculation meaningless.

File operations are serialized by the Terrain owner. Writes validate image identity and layout, write a sibling .tmp, check close and replace the target with MoveFileExW using REPLACE_EXISTING and WRITE_THROUGH. Reads leave rejected files in place. Older records (including v1 and v2), mismatched identities and malformed records are ineligible for reuse. Outdoor acquisition can reacquire source bytes after a failed cache read. Interior preflight schedules regeneration for Miss, InvalidFileSize and HeaderMismatch. Other failures, including ReadFailure from an RGBA8 alpha check, can fail the capture batch. Successful persistence replaces the old record. [TerrainFileCache](../../Src/MiniMapLib/Services/Map/Terrain/Cache/TerrainFileCache.cpp), [TerrainService](../../Src/MiniMapLib/Services/Map/Terrain/TerrainService.cpp)
