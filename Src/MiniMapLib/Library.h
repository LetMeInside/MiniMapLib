// Declares the explicit owner of the integrated MiniMapLib mapping services.
#pragma once

#include <memory>
#include <filesystem>
#include <cstdint>
#include <span>
#include <MiniMapLib/Services/Log.h>
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeHandles.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapService.h>

#define MINIMAPLIB_VERSION "0.1.0"

namespace MiniMapLib::Services::Map::Buildings
{
	class BuildingMapService;
}

namespace MiniMapLib::Services::Map::Terrain
{
	class TerrainService;
}



namespace MiniMapLib
{
	/** Owns integrated mapping services and applies their shared lifecycle policy.
	 * The object is stationary and must outlive all borrowed service references.
	 * The host supplies consumer-specific values and native integration; Library owns
	 * Building construction, service progression, retirement and shared cache coordination.
	 */
	class Library final
	{
	public:
		/** Creates an inert owner with stable Terrain and CacheRoot storage. */
		Library();

		/** Releases owned services; callers must complete required native retirement first. */
		~Library();

		/** Prevents duplicate ownership of registered providers and service state. */
		Library(const Library&) = delete;

		/** Prevents replacing the composition that owns registered providers. */
		Library& operator=(const Library&) = delete;

		/** Prevents service addresses from changing through owner relocation. */
		Library(Library&&) = delete;

		/** Keeps the owner address stable for all borrowed service references. */
		Library& operator=(Library&&) = delete;

		/** Returns the Library-owned Building service; throws before optional Building initialization. */
		MiniMapLib::Services::Map::Buildings::BuildingMapService& Buildings();

		/** Returns the always-present inert or configured Terrain service. */
		MiniMapLib::Services::Map::Terrain::TerrainService& Terrain() noexcept;

		/** Initializes the Library with its one mandatory consumer logger before operational work. */
		bool Initialize(MiniMapLib::Services::ILog& logger) noexcept;

		/** Constructs, initializes, and owns the optional Building service using existing consumer dependencies. */
		MiniMapLib::Services::Map::Buildings::BuildingMapService& InitializeBuildingService(
			double sectionSizeMapUnits,
			std::uint32_t sectionResolutionPixels,
			double spriteCaptureDensityPixelsPerMapUnit,
			std::filesystem::path cacheRoot,
			std::span<const MiniMapLib::Services::Map::Buildings::SplinePolicy> splinePolicies,
			MiniMapLib::Services::Map::Buildings::BuildingMapService::CollectorFactory collectorFactory,
			MiniMapLib::Services::Map::Buildings::Capture::BuildingSpriteRendererBindings captureBindings,
			MiniMapLib::Services::ITextureBackend* textures,
			bool (*atlasExportEnabled)());

		/** Validates the shared root, clears service-owned subtrees when required, then opens Terrain IO.
		 * @param applicationRoot Host-selected shared cache root.
		 * @param executablePath Host executable used for compatibility identity.
		 * @param forceClear Existing host startup-clear decision.
		 * @param failure Receives the existing static failure description when admission is rejected.
		 */
		bool InitializeCaches(const std::filesystem::path& applicationRoot,
            const std::filesystem::path& executablePath, bool forceClear, const char*& failure);

		/** Resets shared cache admission before a new host initialization attempt. */
		void ResetCacheAdmission() noexcept;

		/** Reports whether shared compatibility and startup invalidation admitted cache use. */
		bool IsCacheAdmitted() const noexcept;

		/** Applies the live host exit-clear decision after host-confirmed owner drainage.
		 * @param clearRequested Current host setting requesting exit clearing.
		 * @param ownersDrained Confirms every owner is quiescent before Library clears owned caches.
		 * @param clearAttempted Receives whether an owner-cache clear was attempted.
		 */
        bool ClearCachesOnExit(bool clearRequested, bool ownersDrained, bool& clearAttempted);

		/** Requests the initialized Building renderer's one-time native initialization. */
		bool RequestBuildingInitialization();

		/** Starts the Library-owned Building session for host-resolved map dimensions. */
		bool StartBuildingGameplaySession(double mapWidthMapUnits, double mapHeightMapUnits);

		/** Retires the Building session after host presentation and external leases close. */
		bool StopBuildingGameplaySession(bool synchronousNativeRetirement);

		/** Advances Library-owned services once for the supplied engine tick. */
		void OnEngineTick(float engineDeltaSeconds);

		/** Records engine shutdown and attempts Library-owned terminal retirement. */
		bool OnEngineShutdown();

		/** Retires only the Terrain session matching this borrowed outgoing native world handle. */
		bool RetireTerrainWorld(MiniMapLib::Services::Map::Terrain::Native::WorldHandle world);

		/** Requests one nonblocking initialization-failure exit and releases only after acknowledgment. */
		bool RetireBuildingAfterInitializationFailure();

	private:
        /** Reports whether every configured and persisted owned cache subtree was cleared. */
        struct OwnedCacheClearResult final
        {
            bool TerrainCleared = true;
            bool BuildingsCleared = true;
            bool Succeeded() const noexcept { return TerrainCleared && BuildingsCleared; }
        };

        /** Synchronously clears live owner caches or persisted subtrees for absent services. */
        OwnedCacheClearResult ClearOwnedCaches();

        /** Adapts the synchronous CacheRoot callback to this stationary Library instance. */
        static bool ClearOwnedCachesCallback(void* context);

		/** Permanently retires the Building renderer after host consumers have closed. */
		bool RetireBuildingForShutdown();
		/** Retires Terrain native streaming and worker work during terminal shutdown. */
		bool RetireTerrainForShutdown();
		/** Closes the Terrain file cache after service-owned IO has drained. */
		void CloseTerrainCache();
		/** Advances the private renderer lifecycle once at an existing host barrier. */
		void AdvanceBuildingLifecycle();
		/** Requests and synchronously retires restartable Building stop. */
		bool RetireBuildingStopSynchronously();
		/** Requests permanent exit and completes the established synchronous retirement. */
		bool RequestBuildingExitAndRetireSynchronously();
		/** Reports whether the required consumer logger has been configured. */
		bool HasLogger() const noexcept;
		class State;
		std::unique_ptr<State> _state;
	};
}

#include <MiniMapLib/Services/CacheRoot/CacheRoot.h>
#include <MiniMapLib/Services/Log.h>
#include <MiniMapLib/Services/ServiceTypes.h>
#include <MiniMapLib/Services/Textures.h>
#include <MiniMapLib/Services/Viewport.h>
#include <MiniMapLib/Utilities/Image/PngCodec.h>
#include <MiniMapLib/Services/Map/Terrain/ITerrainDataProvider.h>
#include <MiniMapLib/Services/Map/Terrain/ITerrainSourceRetrieval.h>
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainCacheTypes.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainCellImageProvider.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainImage.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainImageDelivery.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainPageIdentity.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainProfile.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainService.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainViewport.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingCandidateData.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingCandidatePublication.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapService.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapViewport.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapGpuViewport.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapRegion.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapDiagnostics.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapPerformanceDiagnostics.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingSectionImageView.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapNativeIntegration.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingSourceGeometry.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingSpriteReadbackIntegration.h>
#include <MiniMapLib/Services/Map/Buildings/IBuildingCollector.h>
#include <MiniMapLib/Services/Map/Buildings/SplinePolicy.h>
#include <MiniMapLib/Services/Map/Buildings/SplineProfile.h>

