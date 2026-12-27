# BuildingMap service

The service manages sparse Sections, acquisition demand, incremental preparation, image rendering and sprite resources.

```text
Host collector -> immutable Section publications
  -> BuildingMapService -> Section scheduling and prepared scenes
     -> CPU Section images
     -> immutable GPU viewport snapshot -> ICanvas -> host adapter
```

| Owner | Responsibility |
|---|---|
| [BuildingMapService](../../Src/MiniMapLib/Services/Map/Buildings/BuildingMapService.h) | Sections, scheduling, shared frame budget, sprite manager and non-owning viewport registrations. |
| [BuildingMapViewport](../../Src/MiniMapLib/Services/Map/Buildings/BuildingMapViewport.h) | Caller-owned demand rectangle. One collector can be associated with only one open viewport and must outlive the association. |
| [BuildingMapSection](../../Src/MiniMapLib/Services/Map/Buildings/BuildingMapSection.h) | Preparing/completed scenes, retained geometry, numerical images and GPU presentation state. |
| [SpriteSourceManager](../../Src/MiniMapLib/Services/Map/Buildings/Cache/SpriteSourceManager.h) | Immutable CPU sprite payloads, disk-cache access, atlas storage and texture receipts. |

`Library` owns the installed `BuildingMapService`, requests its initialization, starts and stops its gameplay session, and retires the renderer before releasing ownership. One `Library::OnEngineTick(engineDeltaSeconds)` call advances Library-owned Terrain then Building work; the host does not select service phases. `Library::OnEngineShutdown()` records shutdown and coordinates terminal retirement after host consumers close. The host resolves dimensions, constructs the service with its [collector](../../Src/MiniMapLib/Services/Map/Buildings/IBuildingCollector.h), concrete [capture executor](../../Src/MiniMapLib/Services/Map/Buildings/Capture/ICaptureExecutor.h), native bindings, sprite metadata, texture backend, canvas and logger. It retains a borrowed functional service reference for UI viewport use and diagnostics. The library's concrete `BuildingSpriteRenderer` and its `BuildingSpriteReadback` implementation are library implementations. `BuildingMapService` owns the injected executor through a unique pointer. Requests and feedback continue through the established queues. Host callbacks perform consumer-provided native operations; the library owns capture request progression and the readback state machine. Service destruction invalidates viewport associations. See [integration](../Integration.md).

## Acquisition and immutable publication

`SetAcquisitionRegion` receives the exact rectangle covered by demanded Sections. Discovery of contributors whose origins lie outside that rectangle belongs to the collector. The service adds no consumer-specific acquisition padding.

Consumer-specific discovery and native mutation tracking are host responsibilities. Feed the service committed regional facts with stable numerical ownership.

`AcquisitionHash()` reads committed regional content without advancing acquisition. It prompts the service to compare demanded Section content. `AcquireSectionPublications()` performs no native acquisition and returns one non-null immutable publication per exact requested Section, in input order. Empty Sections are valid results. Unavailable committed data throws `SectionPublicationUnavailable`; invalid requests and construction failures remain distinct from empty content.

[BuildingCandidatePublication](../../Src/MiniMapLib/Services/Map/Buildings/BuildingCandidatePublication.h) owns aligned candidate/source vectors. Publication-local ordinal N identifies source record N; it is not a game entity ID. Borrowed spans and pointers require the publication owner to remain alive. Every 64-bit hash, including zero, is valid. Equal Section content can retain its selected owner and preparation progress; a different publication address alone does not require reconstruction.

## Coordinates and transforms

Service rectangles use an upper-left origin, positive X rightward and positive Y downward. Bounds are half-open: `[x, x + width)` and `[y, y + height)`. Local cell `(0, 0)` is the top-left cell. Signed global grid coordinates support negative positions; cells are aligned to the configured Section size.

The host supplies map units, Section size, numerical image resolution, and the world-to-canvas transform. Sprite capture density is independent of Section image resolution.

## Scheduling and Section state

[SectionSchedulingCoordinator](../../Src/MiniMapLib/Services/Map/Buildings/Scheduling/SectionSchedulingCoordinator.h) owns the Section scheduler and sprite acquisition scheduler. The shared [FrameBudgetController](../../Src/MiniMapLib/Services/Map/Buildings/Coordination/FrameBudgetController.h) establishes an adaptive tick allowance capped at 10 ms ordinarily and 15 ms during interactive work. Section preparation and GPU assembly share an absolute deadline and retain cursors across yields. Repeated advancements do not replenish that tick's allowance. The deadline is cooperative: indivisible operations can exceed it, and native acquisition, publication construction and atlas upload have separate synchronous costs.

[SectionScheduler](../../Src/MiniMapLib/Services/Map/Buildings/Scheduling/SectionScheduler.h) establishes sprite painter order once per stable source generation: valid placement in ascending world Z/Y/X, then publication ordinal; unresolved placements retain source order after valid placements. Ready occurrences append into storage with direct ordinal lookup. Late sprite readiness fills its existing painter position; it does not cause a new sort. Required ordinary occluder evidence precedes dependent spline preparation.

The Section retains preparing and completed numerical scenes. First appearance can publish eligible partial geometry. Completed scenes take precedence over preparing replacements. Routine dirty GPU publication opportunities are spaced by one second; admitted assembly continues across deadline yields. Assembly gathers the ready subset in painter order into contiguous pass arrays and seals them through immutable ownership transfer. Growth after an assembly's input boundary is handled by a later batch. Unchanged Sections share existing geometry owners.

A completed nonempty replacement keeps its GPU predecessor until a matching replacement owner is sealed. A completed empty result withdraws presentation; an invalidated incomplete result loses eligibility. Already borrowed immutable snapshots remain valid for the borrowing callback. Section rendering state outside every viewport's one-cell residency margin can be released independently of the sparse cell's existence.

## Rendering boundaries

[BuildingMapGpuViewport](../../Src/MiniMapLib/Services/Map/Buildings/BuildingMapGpuViewport.h) is the GPU presentation route. Its game-thread publication pairs immutable Section geometry with the exact atlas bindings, texture identity, dimensions, drawing revision and leases. Atlas-only changes rebind the existing geometry. A range change refreshes membership in Y-then-X grid order without preparing geometry during Draw.

Draw acquires one immutable snapshot and submits **ordinary sprites, spline surfaces, then overlay-last sprites** across the viewport. Overlay-last classification comes from the source records. Draw applies the live transform and intersecting screen clip; it does not access game entities, the service, Sections, scheduler or mutable atlas state.

[ICanvas::TexturedTriangles](../../Src/MiniMapLib/Services/Viewport.h) is a synchronous neutral drawing contract. Batches preserve pass order and split at texture changes or index capacity. Solid spline surfaces use a shared opaque-white texture with vertex tint.

The existing `OpenViewport` route requests numerical Section images. [SectionRendering](../../Src/MiniMapLib/Services/Map/Buildings/Rendering/SectionRendering.h) draws the same prepared numerical scene through [IImageDestination](../../Src/MiniMapLib/Services/Map/Buildings/IImageDestination.h), whose implementation is [Rgba8ImageDestination](../../Src/MiniMapLib/Services/Map/Buildings/Rendering/Rgba8ImageDestination.h). Completed pixels are Section-owned and commit only against current source/demand evidence. This route is independent of atlas bindings and GPU snapshot adoption; GPU viewport integrations do not request these images through this route. GPU presentation and numerical image completion are separate states, and the contracts do not guarantee pixel equivalence between them.

## Sprite processing and disk cache

The capture executor borrows its pixel spans through [SpriteProcessing](../../Src/MiniMapLib/Services/Map/Buildings/Cache/SpriteProcessing.h). The reusable processor combines capture channels, crops and filters the image, and produces an immutable RGBA8 payload with projection metadata for a 256×256 target footprint. The library renderer calls this processor before returning feedback. The library scheduler consumes that feedback and the sprite manager resolves memory, disk and capture demand.

[OwnedSpriteKey](../../Src/MiniMapLib/Services/Map/Buildings/Cache/OwnedSpriteKey.h) identifies a sprite. [SpriteDiskCache](../../Src/MiniMapLib/Services/Map/Buildings/Cache/SpriteDiskCache.cpp) validates its version-1 `MMBSPRT1` container, which holds an 84-byte header and WIC PNG payload. The header includes spatial and sampling metadata. Successful writes replace the target after closing a temporary file. CacheRoot checks root compatibility separately.

Shared PNG byte encoding and decoding are exposed through [PngCodec](../../Src/MiniMapLib/Utilities/Image/PngCodec.h) in `MiniMapLib::Utilities::Image`. Its public header uses standard C++ values only; the implementation privately owns the WIC and per-operation COM details. Building cache persistence, Building diagnostics, Terrain diagnostics and the registered Terrain source use this utility. Terrain-specific BC1 extraction and decoding remain in `TerrainBc1Codec` and are outside the PNG utility.

## Texture and native resource lifetimes

The sprite manager packs processed CPU payloads into a persistent RGBA atlas with two-pixel extruded gutters, starting at 512×512 and growing to 1024×1024. GPU publication uploads a complete replacement and adopts its matching metadata only after validating the upload. Failure preserves the prior valid publication. Atlas publication batching is separate from Section geometry publication.

[ITextures](../../Src/MiniMapLib/Services/Textures.h) separates the non-owning `Texture` drawing identity from an `OwnedTexture` receipt. Receipt destruction does not call the backend. Explicit release distinguishes returned ownership, unavailable retained ownership and uncertain ownership. Snapshot leases defer owner release while CPU draw callbacks can still use it; backend retirement protects already recorded GPU work. Neither mechanism retires Unreal capture resources.

Capture/readback uses separate UObject, RHI, readback-job and fence ownership. The native render callable retains its shared owner through actual callable destruction. Readback submission, HDR and final-color completion, pixel copying, scene render-fence retirement, UObject release and private-world cleanup remain distinct transitions. Cancellation does not stand in for retirement, and UI texture leases and CPU publication generations cannot replace native retirement fences. The host must keep native callback context and binding storage available through retirement acknowledgement. Consumers must implement texture publication and native binding lifetimes according to their compatible Unreal Engine integration. These contracts do not provide arbitrary DLL hot-unload safety.

## CPU viewport image lifetime

The service exposes completed CPU Section images through its C++ viewport contract. A consumer can wrap that route in a copy-out ABI. For a valid CPU viewport lifetime, a completed image's pixels, dimensions, row stride, byte count, world bounds and global Section coordinate remain unchanged. The service retains completed images when their Sections leave the visible range, so returning to a completed coordinate exposes the same image. Sections that have no completed image may become available on a later poll;

The service releases completed CPU images when the last CPU image viewport closes. Closing another CPU viewport or changing the visible range does not remove them while a CPU image viewport remains active. Gameplay-session termination, viewport invalidation and service shutdown end the image guarantee. Reopening a viewport starts a new consumer identity scope, regardless of whether provider storage happens to survive.

This immutability applies only to completed CPU Section image storage. It does not constrain later game-world freshness, GPU scene preparation, texture publication or atlas resources; those retain their independent update and lifetime rules.

## Threading and failure contracts

Service, viewport mutation, collector, sprite-manager and scheduling operations are serialized on the game thread. These objects do not provide a general concurrent mutation API. Render-thread Draw uses atomic immutable snapshot publication. This permits local snapshot borrowing, not concurrent mutation of the service.

Image-change handlers are synchronous coordinate-only callbacks. They must not destroy the service, change registrations or recursively advance scheduling. Drawable enumeration likewise borrows geometry only for its callback; it is not the render-thread snapshot API.

Unavailable acquisition is not an empty Section, a pending sprite is not a completed image, and failed upload is not a new atlas revision. Cleanup preserves uncertain ownership instead of retrying ambiguous backend operations blindly.

## Mandatory operational logging

Every operational service that can reject admission, fail acquisition, lose a native receipt, or retire owned work must have access to the consumer's existing `MiniMapLib::Services::ILog`. Consumers must create their logger before service initialization and keep it alive until all service workers, callbacks, receipts, and retirement acknowledgments have drained. A null callback, absent logger, or no-op logger is an integration defect.

Operational failures and recoveries must be reported in Debug and Release. Development-only timing and trace output may remain conditional. Expected pending readiness, cache misses, cancellation, optional capability absence, and normal no-op results must remain distinguishable from failures. Existing host callbacks may bridge the same `ILog` facility; they must not create a second diagnostic system.

Initialize the one real `MiniMapLib::Services::ILog` through `Library::Initialize(ILog&)` before any operational work. Library propagates it to its owned services. Independently constructed services may use the same `Initialize(ILog&)` contract. Keep the logger alive through initialization, asynchronous work, callbacks, retirement, and destruction. Services report directly through that logger; service diagnostics are not routed through native callback fields. Operational reporting is unconditional in Debug and Release. The no-argument `Library()` constructor remains intact; logger-backed initialization is mandatory. A consumer reports rejection through its native logger before shared initialization succeeds.
# Operational logging ownership

`Library::Initialize(ILog&)` is the one consumer-facing Library initialization entry point. Library-owned Terrain and Building services receive the same borrowed logger before operational admission. The consumer owns the logger and keeps it alive through initialization, asynchronous work, callbacks, retirement, and service destruction. Independently constructed services use the same `ILog` instance through their existing initialization contract. Services log their own operational failures directly; native bindings do not forward diagnostics back into the consumer logger. Library constructs and initializes at most one optional Building service per instance from existing consumer dependencies and retains its ownership until acknowledged retirement.

The removal of logger callback members from Terrain and Building bindings and Terrain profiling state is an intentional public source and ABI change. Consumers must rebuild against both canonical MiniMapLib archives. The `ILog` abstraction, severity levels, `Logf` helper, build configurations, and version identifiers are unchanged.
