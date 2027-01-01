// Holds the private Building Section presentation and immutable GPU viewport snapshot state.
#pragma once

#include "BuildingMapGpuViewport.h"
#include "BuildingMapSection.h"
#include "Cache/SpriteSourceManager.h"
#include <MiniMapLib/Services/Map/Buildings/Visuals/PreparedBuildingGeometry.h>

#include <atomic>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

namespace MiniMapLib::Services::Map::Buildings
{
	/** Owns implementation-only Section assembly and atomically published draw snapshots. */
	class BuildingMapGpuViewportState final
	{
	public:
		using CanvasTransform = BuildingMapGpuViewport::CanvasTransform;
		/** Creates state for one already registered facade and preserves its service identity. */
		BuildingMapGpuViewportState(BuildingMapGpuViewport& viewport);
		/** Draws from one retained immutable snapshot without accessing mutable service state. */
		void Draw(
			MiniMapLib::Services::ICanvas& canvas,
			MiniMapLib::Services::DrawLayer layer,
			const BuildingMapGpuViewport::CanvasTransform& transform
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			, BuildingMapPerformanceDiagnostics::RenderWork* measurements = nullptr
#endif
			) const;

	private:
		friend class BuildingMapService;
		friend class BuildingMapGpuViewport;
		/** Visits service-owned prepared geometry synchronously for this viewport's Draw path only. */
		using DrawableSectionHandler = std::function<void(
			std::int64_t,
			std::int64_t,
			const Visuals::PreparedBuildingGeometry&,
			bool)>;
		void EnumerateDrawableSections(const DrawableSectionHandler& handler) const;
		/** Atomically published render-thread value paired with atlas and shared-white texture leases. */
		struct PresentationSnapshot
		{
			MiniMapLib::Services::Texture AtlasTexture{};
			MiniMapLib::Services::TextureSize AtlasSize{};
			std::uint64_t AtlasDrawingRevision = 0;
			std::shared_ptr<const void> AtlasLease;
			MiniMapLib::Services::Texture SplineWhiteTexture{};
			std::shared_ptr<const void> SplineWhiteTextureLease;
			std::vector<std::shared_ptr<const BuildingMapSectionPresentation>> Sections;
		};


		/** Rebuilds only on a queued Section, range or atlas publication transition. */
		void RefreshPresentationSnapshot(Cache::SpriteSourceManager& atlas);
		/** Observes every retained texture identity before this exact snapshot submits any batch. */
		MiniMapLib::Services::TextureReadiness ObserveSnapshotReadiness(
			const PresentationSnapshot& snapshot) const noexcept;
		/** Keeps the last ready snapshot drawable while one complete replacement is pending. */
		std::shared_ptr<const PresentationSnapshot> GetReadyPresentationSnapshot(
			const std::shared_ptr<const PresentationSnapshot>& snapshot) const noexcept;
		/** Submits one batch and logs exceptions with its texture, geometry sizes, and draw context. */
		MiniMapLib::Services::TexturedTriangleResult SubmitCanvasBatch(
			MiniMapLib::Services::ICanvas& canvas,
			MiniMapLib::Services::DrawLayer layer,
			MiniMapLib::Services::Texture texture,
			std::span<const MiniMapLib::Services::TexturedTriangleVertex> vertices,
			std::span<const std::uint16_t> indices,
			const char* context) const;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		/** Records snapshot adoption once for each sampled presentation owned by the new snapshot. */
		static void RecordSnapshotAdoption(const PresentationSnapshot& snapshot) noexcept;
		/** Borrows the last sealed draw buffer only if it belongs to this exact assembly generation. */
		static const BuildingMapSectionPresentation::Geometry* PreviousAssemblyGeometry(
			const BuildingMapSection& section) noexcept;
#endif
		/** Appends the currently selected Section's immutable presentation if one has been published. */
		void AppendCurrentSection(
			std::shared_ptr<PresentationSnapshot>& next,
			const std::shared_ptr<const PresentationSnapshot>& previous,
			std::int64_t gridX,
			std::int64_t gridY,
			std::size_t& sectionIndex,
			Cache::SpriteSourceManager& atlas,
			MiniMapLib::Services::Texture atlasTexture,
			MiniMapLib::Services::TextureSize atlasSize,
			std::uint64_t atlasDrawingRevision,
			const std::shared_ptr<const void>& atlasLease,
			MiniMapLib::Services::Texture splineWhiteTexture,
			const std::shared_ptr<const void>& splineWhiteTextureLease);
		/** Reuses the last immutable geometry and binds keys against this snapshot's atlas revision.
		 * @param section Section whose published presentation may need atlas-only replacement.
		 * @param atlas Manager providing the published sprite registry.
		 * @param atlasDrawingRevision Revision already captured for this immutable viewport snapshot.
		 * @return The current immutable Section presentation, or null when none is published.
		 */
		std::shared_ptr<const BuildingMapSectionPresentation> GetOrBuildSectionPresentation(
			BuildingMapSection& section,
			Cache::SpriteSourceManager& atlas,
			std::uint64_t atlasDrawingRevision);
		/** Appends one Section while lazily creating a replacement only after observable change. */
		void AppendSnapshotSection(
			std::shared_ptr<PresentationSnapshot>& next,
			const std::shared_ptr<const PresentationSnapshot>& previous,
			const std::shared_ptr<const BuildingMapSectionPresentation>& section,
			std::size_t sectionIndex,
			MiniMapLib::Services::Texture atlasTexture,
			MiniMapLib::Services::TextureSize atlasSize,
			std::uint64_t atlasDrawingRevision,
			const std::shared_ptr<const void>& atlasLease,
			MiniMapLib::Services::Texture splineWhiteTexture,
			const std::shared_ptr<const void>& splineWhiteTextureLease) const;
		/** Rebinds retained keys and counts formerly valid bindings lost in the current revision.
		 * @param invalidatedBindingCount Accumulates prior valid bindings that are no longer drawable.
		 */
		void RebindSpriteBindings(
			const std::vector<BuildingMapSectionPresentation::SpriteBinding>& source,
			Cache::SpriteSourceManager& atlas,
			std::vector<BuildingMapSectionPresentation::SpriteBinding>& output,
			std::size_t& invalidatedBindingCount) const;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		/** Records first appearance, reappearance, or a sealed replacement that loses triangles.
		 * @param section Section whose immutable GPU geometry is being sealed.
		 * @param geometry New nonempty immutable geometry prepared for publication.
		 * @param sourceContentHash Content hash captured by the GPU assembly.
		 */
		static void ReportSectionGeometrySeal(
			const BuildingMapSection& section,
			const BuildingMapSectionPresentation::Geometry& geometry,
			std::uint64_t sourceContentHash) noexcept;
		/** Reports first spline publication or first ordinary geometry appearance. */
		static void ReportGeometryAppearance(const BuildingMapSection& section,
			const BuildingMapSectionPresentation::Geometry& geometry,
			std::uint64_t sourceContentHash, bool splineAppearance) noexcept;
		/** Reports a sealed replacement that contains fewer published triangles. */
		static void ReportGeometryReplacement(const BuildingMapSection& section,
			const BuildingMapSectionPresentation::Geometry& previousGeometry,
			const BuildingMapSectionPresentation::Geometry& geometry,
			std::uint64_t sourceContentHash) noexcept;
#endif
		/** Advances one admitted Section draw-layout assembly until its shared deadline. */
		static bool AdvanceSectionGeometryPublication(
			BuildingMapSection& section,
			const Visuals::PreparedBuildingGeometry& geometry,
			Cache::SpriteSourceManager& atlas,
			std::chrono::steady_clock::time_point deadline);
		/** Starts a fresh private assembly for the selected Section source generation. */
		static void BeginSectionGeometryAssembly(
			BuildingMapSection& section,
			const Visuals::PreparedBuildingGeometry& geometry);
		/** Appends one painter-ordered sprite pass using retained per-contribution draw values. */
		static bool AdvanceSpritePassAssembly(
			BuildingMapSection& section,
			const Visuals::PreparedBuildingGeometry& geometry,
			bool overlayLast,
			std::chrono::steady_clock::time_point deadline);
		/** Appends retained spline triangles and contiguous binding ranges in surface order. */
		static bool AdvanceSplineTriangleAssembly(
			BuildingMapSection& section,
			const Visuals::PreparedBuildingGeometry& geometry,
			std::chrono::steady_clock::time_point deadline);
		/** Applies atlas rectangles to staged occurrence bindings without rebuilding geometry. */
		static bool AdvanceBindingAssembly(
			BuildingMapSection& section,
			Cache::SpriteSourceManager& atlas,
			std::chrono::steady_clock::time_point deadline);
		/** Transfers a complete staged value into the Section's immutable presentation owner. */
		static void PublishSectionGeometryAssembly(BuildingMapSection& section);
		/** Holds float UV operands shared by all triangles in one atlas binding. */
		struct SpriteUvOperands
		{
			float AtlasWidth = 0.0f;
			float AtlasHeight = 0.0f;
			float RectangleX = 0.0f;
			float RectangleY = 0.0f;
			float RectangleWidth = 0.0f;
			float RectangleHeight = 0.0f;
		};
		/** Applies the current published atlas rectangle to one staged binding. */
		static void UpdateSpriteBindingRectangle(
			BuildingMapSectionPresentation::SpriteBinding& binding,
			Cache::SpriteSourceManager& atlas);
		/** Converts one world-space point using the caller's existing map projection. */
		static MiniMapLib::Services::Vec2 TransformWorldPoint(
			const std::array<double, 3>& world,
			const BuildingMapGpuViewport::CanvasTransform& transform) noexcept;
		/** Draws one sprite category using per-occurrence atlas bindings and stable triangle ranges. */
		void DrawSpriteCategory(
			MiniMapLib::Services::ICanvas& canvas,
			MiniMapLib::Services::DrawLayer layer,
			const BuildingMapGpuViewport::CanvasTransform& transform,
			MiniMapLib::Services::Texture texture,
			MiniMapLib::Services::TextureSize atlasSize,
			const std::vector<std::shared_ptr<const BuildingMapSectionPresentation>>& sections,
			bool overlayLast) const;
		/** Logs each distinct generic sprite triangle and viewport transform once per viewport. */
		void LogSpatialTriangle(
			const BuildingMapSectionPresentation::SpriteBinding& binding,
			std::size_t triangleIndex,
			const BuildingMapSectionPresentation::SpriteTriangle& triangle,
			const CanvasTransform& transform) const;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		/** Records vertex vector growth and high-water marks after one existing insertion. */
		static void RecordVertexBatchInsertion(
			BuildingMapPerformanceDiagnostics::DrawPass* measurements,
			std::size_t previousCapacity,
			const std::vector<MiniMapLib::Services::TexturedTriangleVertex>& vertices) noexcept;
		/** Records index vector growth and high-water marks after one existing insertion. */
		static void RecordIndexBatchInsertion(
			BuildingMapPerformanceDiagnostics::DrawPass* measurements,
			std::size_t previousCapacity,
			const std::vector<std::uint16_t>& indices) noexcept;
#endif
		/** Appends an ordinary triangle using converted UV operands and existing batch index order. */
		void AppendOrdinarySpriteTriangle(
			const BuildingMapGpuViewport::CanvasTransform& transform,
			const BuildingMapSectionPresentation::SpriteTriangle& triangle,
			const SpriteUvOperands& uvOperands,
			std::vector<MiniMapLib::Services::TexturedTriangleVertex>& vertices,
			std::vector<std::uint16_t>& indices
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			, BuildingMapPerformanceDiagnostics::DrawPass* sampledPass
#if MINIMAP_ORDINARY_BATCH_CAPACITY_DIAGNOSTICS
			, BuildingMapPerformanceDiagnostics::DrawPass* batchDiagnostics
#endif
#endif
			) const;
		/** Appends one projected triangle as three vertices and batch-local sequential indices. */
		void AppendSpriteTriangle(
			const BuildingMapGpuViewport::CanvasTransform& transform,
			MiniMapLib::Services::TextureSize atlasSize,
			const BuildingMapSectionPresentation::SpriteBinding& binding,
			const BuildingMapSectionPresentation::SpriteTriangle& triangle,
			std::vector<MiniMapLib::Services::TexturedTriangleVertex>& vertices,
			std::vector<std::uint16_t>& indices
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			, BuildingMapPerformanceDiagnostics::DrawPass* sampledPass
#if MINIMAP_ORDINARY_BATCH_CAPACITY_DIAGNOSTICS
			, BuildingMapPerformanceDiagnostics::DrawPass* batchDiagnostics
#endif
#endif
			) const;
		/** Rejects invalid clip bounds before preparing spline draw work. */
		static bool IsValidSplineClip(const BuildingMapGpuViewport::CanvasTransform& transform) noexcept;
		/** Draws prepared spline ranges in Section and triangle order. */
		void DrawSplineTriangles(
			MiniMapLib::Services::ICanvas& canvas,
			MiniMapLib::Services::DrawLayer layer,
			const BuildingMapGpuViewport::CanvasTransform& transform,
			MiniMapLib::Services::Texture splineWhiteTexture,
			const std::shared_ptr<const void>& splineWhiteTextureLease,
			const std::vector<std::shared_ptr<const BuildingMapSectionPresentation>>& sections) const;
		/** Draws one Section while sharing spline batching state with adjacent Sections. */
		void DrawSplineSection(
			MiniMapLib::Services::ICanvas& canvas,
			MiniMapLib::Services::DrawLayer layer,
			const BuildingMapGpuViewport::CanvasTransform& transform,
			const BuildingMapSectionPresentation& section
			, MiniMapLib::Services::Texture splineWhiteTexture,
			const std::shared_ptr<const void>& splineWhiteTextureLease,
			MiniMapLib::Services::Texture& activeTexture,
			bool& hasActiveTexture,
			std::vector<MiniMapLib::Services::TexturedTriangleVertex>& vertices,
			std::vector<std::uint16_t>& indices
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			, BuildingMapPerformanceDiagnostics::DrawPass* pass
#endif
			) const;
		/** Projects and validates finite, nondegenerate, visible spline positions. */
		bool TryProjectSplinePositions(
			const BuildingMapSectionPresentation::SplineTriangle& triangle,
			const BuildingMapGpuViewport::CanvasTransform& transform,
			std::array<MiniMapLib::Services::Vec2, 3>& positions,
			bool& reverseWinding
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			, BuildingMapPerformanceDiagnostics::DrawPass* pass
#endif
			) const;
		/** Clears and retains the existing bounded render-thread spline batch scratch. */
		static void PrepareSplineBatchScratch(
			std::vector<MiniMapLib::Services::TexturedTriangleVertex>& vertices,
			std::vector<std::uint16_t>& indices);
		/** Returns true only when the projected range or group bounds prove it misses the callback clip. */
		static bool IsSplineBoundsOutsideClip(
			const BuildingMapSectionPresentation::SplineWorldBounds& bounds,
			const BuildingMapGpuViewport::CanvasTransform& transform) noexcept;
		/** Traverses one binding interval while retaining the active cross-range batch. */
		void DrawSplineBindingRange(
			MiniMapLib::Services::ICanvas& canvas,
			MiniMapLib::Services::DrawLayer layer,
			const BuildingMapGpuViewport::CanvasTransform& transform,
			const BuildingMapSectionPresentation::Geometry& geometry,
			const BuildingMapSectionPresentation::SplineBindingRange& range,
			MiniMapLib::Services::Texture splineWhiteTexture,
			const std::shared_ptr<const void>& splineWhiteTextureLease,
			MiniMapLib::Services::Texture& activeTexture,
			bool& hasActiveTexture,
			std::vector<MiniMapLib::Services::TexturedTriangleVertex>& vertices,
			std::vector<std::uint16_t>& indices
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			, BuildingMapPerformanceDiagnostics::DrawPass* pass
#endif
			) const;
		/** Draws admitted child intervals of a validated range using the existing active batch. */
		void DrawSplineTriangleGroups(
			MiniMapLib::Services::ICanvas& canvas,
			MiniMapLib::Services::DrawLayer layer,
			const BuildingMapGpuViewport::CanvasTransform& transform,
			const BuildingMapSectionPresentation::Geometry& geometry,
			const BuildingMapSectionPresentation::SplineBindingRange& range,
			MiniMapLib::Services::Texture texture,
			MiniMapLib::Services::Texture& activeTexture,
			bool& hasActiveTexture,
			std::vector<MiniMapLib::Services::TexturedTriangleVertex>& vertices,
			std::vector<std::uint16_t>& indices
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			, BuildingMapPerformanceDiagnostics::DrawPass* pass
#endif
			) const;
		/** Converts one validated triangle into the active batch with paired UV permutation. */
		bool TryAppendSplineTriangle(
			MiniMapLib::Services::ICanvas& canvas,
			MiniMapLib::Services::DrawLayer layer,
			MiniMapLib::Services::Texture texture,
			const BuildingMapSectionPresentation::SplineTriangle& triangle,
			const BuildingMapGpuViewport::CanvasTransform& transform,
			MiniMapLib::Services::Texture& activeTexture,
			bool& hasActiveTexture,
			std::vector<MiniMapLib::Services::TexturedTriangleVertex>& vertices,
			std::vector<std::uint16_t>& indices
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			, BuildingMapPerformanceDiagnostics::DrawPass* pass
#endif
			) const;
		/** Projects, validates, clips and winding-normalizes one paired UV triangle. */
		bool TryProjectSplineTriangle(
			const BuildingMapSectionPresentation::SplineTriangle& triangle,
			const BuildingMapGpuViewport::CanvasTransform& transform,
			std::array<MiniMapLib::Services::TexturedTriangleVertex, 3>& vertices
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			, BuildingMapPerformanceDiagnostics::DrawPass* pass
#endif
			) const;
		/** Resolves only explicitly supported immutable spline binding slots. */
		static MiniMapLib::Services::Texture ResolveSplineTextureBinding(
			Visuals::SplineTextureBindingSlot bindingSlot,
			MiniMapLib::Services::Texture splineWhiteTexture,
			const std::shared_ptr<const void>& splineWhiteTextureLease) noexcept;
		/** Submits one nonempty spline batch through the existing bulk canvas operation. */
		void SubmitSplineTriangleBatch(
			MiniMapLib::Services::ICanvas& canvas,
			MiniMapLib::Services::DrawLayer layer,
			MiniMapLib::Services::Texture texture,
			std::vector<MiniMapLib::Services::TexturedTriangleVertex>& vertices,
			std::vector<std::uint16_t>& indices
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			, BuildingMapPerformanceDiagnostics::DrawPass* pass
#endif
			) const;
		/** Clears renderer snapshots before service invalidation or viewport closure. */
		void ClearPresentationSnapshot() noexcept;

		std::atomic<std::shared_ptr<const PresentationSnapshot>> _presentationSnapshot;
		mutable std::atomic<std::shared_ptr<const PresentationSnapshot>> _lastDrawableSnapshot;
		BuildingMapGpuViewport& _viewport;
		mutable std::mutex _spatialReceiptMutex;
		mutable std::unordered_set<std::string> _spatialReceiptKeys;
		mutable bool _spatialReceiptLimitReported = false;
	};
}
