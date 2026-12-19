// Defines the GPU viewport's immutable presentation boundary and portable canvas drawing path.
#pragma once

#include "BuildingMapViewport.h"

#include <cstdint>
#include <array>
#include <memory>

#include <MiniMapLib/Services/Viewport.h>
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
#include <MiniMapLib/Services/Map/Buildings/BuildingMapPerformanceDiagnostics.h>
#endif

namespace MiniMapLib::Services::Map::Buildings
{
	class BuildingMapGpuViewportState;
	/** Publishes demanded Section presentation snapshots on the game thread and draws them on the render thread. */
	class BuildingMapGpuViewport final : public BuildingMapViewport
	{
	public:
		/** Copies the caller's current map projection and screen clip for one draw callback. */
		struct CanvasTransform
		{
			/** Callback-local affine projection coefficients derived from this transform's rotation and scales. */
			struct ProjectionCoefficients
			{
				double A = 1.0;
				double B = 0.0;
				double C = 0.0;
				double D = 1.0;
			};

			std::array<double, 2> WorldOrigin{};
			MiniMapLib::Services::Vec2 ScreenOrigin{};
			double PixelsPerWorldUnitX = 1.0;
			double PixelsPerWorldUnitY = 1.0;
			double Cosine = 1.0;
			double Sine = 0.0;
			ProjectionCoefficients Projection{};
			MiniMapLib::Services::Vec2 ClipMinimum{};
			MiniMapLib::Services::Vec2 ClipMaximum{};
		};

		/** Allows owned GPU viewports to be destroyed safely through their base pointer. */
		~BuildingMapGpuViewport() override;
		/**
		 * Draws only the latest immutable game-thread presentation snapshot on the render thread.
		 * The canvas, transform and viewport object must remain valid for this synchronous call;
		 * the method does not retain the canvas or access the service, Sections, atlas or scheduler.
		 * @param canvas Borrowed portable canvas for the current render callback.
		 * @param layer Existing canvas layer to receive drawing commands.
		 * @param transform Current map-to-canvas projection and viewport clip rectangle.
		 */
		void Draw(MiniMapLib::Services::ICanvas& canvas,
			MiniMapLib::Services::DrawLayer layer,
			const CanvasTransform& transform
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			, BuildingMapPerformanceDiagnostics::RenderWork* measurements = nullptr
#endif
			) const;
		/** Drops this viewport's snapshot and then closes the shared registration. */
		void Close() override;

	private:
		friend class BuildingMapService;
		/** Creates the specialization through the service's existing registration path. */
		BuildingMapGpuViewport(
			BuildingMapService& service,
			IBuildingCollector& buildingCollector,
			std::uint64_t viewportHandle,
			double xMapUnits,
			double yMapUnits,
			double widthMapUnits,
			double heightMapUnits);
		std::unique_ptr<BuildingMapGpuViewportState> _state;
	};
}
