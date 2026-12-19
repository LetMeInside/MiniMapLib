// Declares the explicit owner of the integrated MiniMapLib mapping services.
#pragma once

#include <memory>
#include <filesystem>
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeHandles.h>
#include <MiniMapLib/MiniMapLibExport.h>

#define MINIMAPLIB_VERSION "0.1.0"

namespace MiniMapLib::Services::Map::Buildings
{
	class BuildingMapService;
}

namespace MiniMapLib::Services::Map::Terrain
{
	class TerrainService;
}



namespace MiniMapLib::Services::CacheRoot
{
	class CacheRoot;
}

namespace MiniMapLib
{
	/** Owns integrated mapping services and applies their shared lifecycle policy.
	 * The object is stationary and must outlive all borrowed service references.
	 * The host supplies game-specific values and native integration; Library owns
	 * service installation, progression, retirement and shared cache coordination.
	 */
	class MINIMAPLIBRUNTIME_API Library final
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

		/** Returns the installed Building service; throws if host initialization has not installed it. */
		MiniMapLib::Services::Map::Buildings::BuildingMapService& Buildings();

		/** Returns the always-present inert or configured Terrain service. */
		MiniMapLib::Services::Map::Terrain::TerrainService& Terrain() noexcept;

		/** Transfers the single constructed Building service into stable Library ownership. */
		MiniMapLib::Services::Map::Buildings::BuildingMapService& InstallBuildingService(
			std::unique_ptr<MiniMapLib::Services::Map::Buildings::BuildingMapService> service);

		/** Releases the named Building service only if initialization was rejected or exit is acknowledged. */
		bool RemoveBuildingService(MiniMapLib::Services::Map::Buildings::BuildingMapService* expected) noexcept;

		/** Returns the Library-owned shared cache identity and admission coordinator. */
		MiniMapLib::Services::CacheRoot::CacheRoot& CacheRootService() noexcept;

		/** Validates the shared root, clears service-owned subtrees when required, then opens Terrain IO.
		 * @param applicationRoot Host-selected shared cache root.
		 * @param executablePath Host executable used for compatibility identity.
		 * @param forceClear Existing host startup-clear decision.
		 * @param clearOwnedCaches Synchronous callback asking Library-owned services to clear their subtrees.
		 * @param failure Receives the existing static failure description when admission is rejected.
		 */
		bool InitializeCaches(const std::filesystem::path& applicationRoot,
			const std::filesystem::path& executablePath, bool forceClear,
			bool (*clearOwnedCaches)(), const char*& failure);

		/** Resets shared cache admission before a new host initialization attempt. */
		void ResetCacheAdmission() noexcept;

		/** Reports whether shared compatibility and startup invalidation admitted cache use. */
		bool IsCacheAdmitted() const noexcept;

		/** Applies the live host exit-clear decision after callback and owner drainage.
		 * @param clearRequested Current host setting requesting exit clearing.
		 * @param ownersDrained Confirms every owner is quiescent before the shared clear callback runs.
		 * @param clearOwnedCaches Synchronous callback asking Library-owned services to clear their subtrees.
		 * @param clearAttempted Receives whether the clear callback was invoked.
		 */
		bool ClearCachesOnExit(bool clearRequested, bool ownersDrained,
			bool (*clearOwnedCaches)(), bool& clearAttempted);

		/** Requests the installed Building renderer's one-time initialization. */
		bool RequestBuildingInitialization();

		/** Starts the Library-owned Building session for host-resolved map dimensions. */
		bool StartBuildingGameplaySession(double mapWidthMapUnits, double mapHeightMapUnits);

		/** Retires the Building session after host presentation and external leases close. */
		bool StopBuildingGameplaySession(bool synchronousNativeRetirement);

		/** Advances Library-owned services once for the supplied engine tick. */
		void OnEngineTick(float engineDeltaSeconds);

		/** Records engine shutdown and attempts Library-owned terminal retirement. */
		bool OnEngineShutdown();

		/** Reports per-owner outcomes from clearing service-owned cache subtrees. */
		struct OwnedCacheClearResult final
		{
			/** Terrain cache subtree clear result. */
			bool TerrainCleared = false;
			/** Building cache subtree clear result. */
			bool BuildingsCleared = false;
			/** Returns true only when each installed cache owner reported success. */
			bool Succeeded() const noexcept { return TerrainCleared && BuildingsCleared; }
		};
		/** Clears Terrain and then the installed Building cache through their service-owned file owners. */
		OwnedCacheClearResult ClearOwnedCaches();

		/** Retires only the Terrain session matching this borrowed outgoing native world handle. */
		bool RetireTerrainWorld(MiniMapLib::Services::Map::Terrain::Native::WorldHandle world);

		/** Requests one nonblocking initialization-failure exit and releases only after acknowledgment. */
		bool RetireBuildingAfterInitializationFailure(
			MiniMapLib::Services::Map::Buildings::BuildingMapService* expected);

	private:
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
