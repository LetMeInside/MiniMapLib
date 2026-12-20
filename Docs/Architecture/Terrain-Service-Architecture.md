# Terrain Service Architecture

## Ownership and requests

[TerrainService](../../Src/MiniMapLib/Services/Map/Terrain/TerrainService.h) owns image acquisition, the file cache, private capture progression and the CPU worker. [ITerrainDataProvider](../../Src/MiniMapLib/Services/Map/Terrain/ITerrainDataProvider.h) supplies source descriptions and retrieval capabilities. [TerrainViewport](../../Src/MiniMapLib/Services/Map/Terrain/TerrainViewport.h) consumes immutable deliveries and owns presentation through the loader-neutral texture interface.

A logical page has a collection key and signed page coordinates. An affine registration maps normalized image coordinates to world XY through an origin and U/V basis vectors. Chunks are 256 pixels square and indexed left to right, then top to bottom in image coordinates. Capture dimensions can match the output or use equal-axis integer downsampling. Processing averages linear HDR samples before output transfer. The host maps world XY to this registration. [TerrainPageIdentity](../../Src/MiniMapLib/Services/Map/Terrain/TerrainPageIdentity.h), [TerrainImage](../../Src/MiniMapLib/Services/Map/Terrain/TerrainImage.h)

## Acquisition and composition

A host provider describes the selected source and supplies a retrieval capability. The service can read a compatible cached chunk directly or acquire and split source BC1 data. For generated images the provider supplies definitions with registration, dimensions, encoding and ordered capture passes. Single-pass and multi-pass pages use the same pipeline. A compatible cached final page bypasses private-world capture. [TerrainImageAcquisition](../../Src/MiniMapLib/Services/Map/Terrain/Acquisition/TerrainImageAcquisition.cpp)

The worker receives owned readback data and copied request settings. It processes pixels and builds sparse chunks independently of Unreal objects and viewport state. Capture passes execute in provider-defined order. Earlier inclusion coverage takes precedence, even where it produces opaque black. Subsequent passes contribute only previously unclaimed coverage. Encoding and persistence occur after the final successful pass. The cache writes a sibling temporary and replaces the final file after the write closes successfully. Cancellation before write admission prevents persistence. An already admitted complete-page write can finish. [TerrainService](../../Src/MiniMapLib/Services/Map/Terrain/TerrainService.cpp), [TerrainImageProcessing](../../Src/MiniMapLib/Services/Map/Terrain/Processing/TerrainImageProcessing.cpp), [Terrain cache v3](../Engine/Terrain-Acquisition-and-Cache-Identity.md)

## Coverage and occupancy

Inclusion coverage assigns pixels to capture passes. Chunk occupancy records which chunks of the completed image have payloads. A claimed area can yield an omitted chunk if every final pixel is opaque black. For RGBA8 the generator checks the RGB bytes of each opaque pixel. For BC1 it encodes the chunk, then checks the colors selected by the compressed blocks under the generated opaque-color interpretation. Entirely black chunks leave their occupancy bits clear. Outdoor acquisition currently supplies fully occupied BC1 pages through the same TerrainImage, bitmap, cache record and presentation pipeline. [TerrainBc1Codec](../../Src/MiniMapLib/Services/Map/Terrain/Processing/TerrainBc1Codec.cpp), [TerrainImageAcquisition](../../Src/MiniMapLib/Services/Map/Terrain/Acquisition/TerrainImageAcquisition.cpp)

## Delivery and retirement

An immutable TerrainImage carries registration, identity, encoding, a logical occupancy bitmap and contiguous occupied chunks. Occupancy has the same meaning for BC1 and opaque RGBA8. Lookup checks the bit and counts earlier set bits to address the payload. A ready delivery can be empty, including an entirely empty page. The viewport can publish a complete empty result and retire stale textures without uploading placeholders.

Game-thread progression polls the single-job worker and accepts results only for the current request, capture identity and gameplay generation. The viewport stages replacement textures and retires superseded receipts asynchronously through its draw and release rules. Native capture independently owns render commands, readbacks and private-world resources. Ordinary capture retirement advances asynchronously. Matching gameplay termination drains private capture synchronously while preserving the restartable service and cache. Permanent shutdown joins the worker and closes file access after native retirement. [TerrainViewport](../../Src/MiniMapLib/Services/Map/Terrain/TerrainViewport.cpp), [Native terrain capture](../Engine/Terrain-Capture.md), [CacheRoot architecture](CacheRoot-Architecture.md)

## Service ownership and dispatch

`Library::State` owns the Terrain service. `TerrainService` and `TerrainViewport` keep mutable implementation state behind private per-instance state objects, while service and presentation contracts remain public. BC1 extraction and decoding are exposed through the narrow `TerrainImage` facade; the codec remains private. Native admission reaches the capture hook through `Native::TerrainAdmissionDispatcher`. `Library` owns service cache admission, Terrain advancement within `Library::OnEngineTick(engineDeltaSeconds)`, world-specific native retirement and terminal Terrain shutdown through `Library::OnEngineShutdown()`. The host supplies world handles, bindings, capture definitions and event registration, and forwards each applicable engine tick once without coordinating service phases.

## Acquisition implementation boundary

The acquisition implementation is the only separate friend translation unit that needs private retained-source and call-local image-trace values. It uses narrow private `TerrainService` accessors; the opaque `State` and retained-source aggregate remain defined in `TerrainService.cpp`. Diagnostic trace access follows the development-diagnostics configuration. Implementation state types are not exposed in the public service header.
