// Implements the opaque integrated service owner and its lifecycle contract.
#include "Library.h"

#include <MiniMapLib/Services/CacheRoot/CacheRoot.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapService.h>
#include <MiniMapLib/Services/Map/Buildings/Cache/SpriteDiskCache.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainService.h>

#include <stdexcept>
#include <exception>
#include <utility>

namespace MiniMapLib
{
	/** Stores integrated owners in stable storage without exposing implementation fields. */
	class Library::State final
	{
	public:
		// Reverse member destruction releases Building, then Terrain, then shared cache identity.
		MiniMapLib::Services::CacheRoot::CacheRoot _cacheRoot;
		MiniMapLib::Services::Map::Terrain::TerrainService _terrain;
		MiniMapLib::Services::ILog* _logger = nullptr;
		std::unique_ptr<MiniMapLib::Services::Map::Buildings::BuildingMapService> _buildings;
		std::filesystem::path _applicationCacheRoot;
		bool _buildingInitializationAccepted = false;
		bool _engineShutdownRequested = false;
	};

	/** Allocates the opaque owner state once for this Library lifetime. */
	Library::Library()
		: _state(std::make_unique<State>())
	{
	}

	/** Retires the opaque owner state after its services' host barriers are complete. */
	Library::~Library() = default;

	/** Returns the installed Building service or reports its not-yet-installed state. */
	MiniMapLib::Services::Map::Buildings::BuildingMapService& Library::Buildings()
	{
		if (!_state->_buildings)
		{
			throw std::logic_error("BuildingMapService is not installed");
		}

		return *_state->_buildings;
	}

	/** Returns the stable Terrain service object. */
	MiniMapLib::Services::Map::Terrain::TerrainService& Library::Terrain() noexcept
	{
		return _state->_terrain;
	}

	/** Initializes the shared logger once and propagates it to the always-present Terrain service. */
	bool Library::Initialize(MiniMapLib::Services::ILog& logger) noexcept
	{
		if (_state->_logger != nullptr)
		{
			const bool sameLogger = _state->_logger == &logger;
			if (!sameLogger)
			{
				Services::Logf(logger, Services::Level::Error,
					"MiniMap Library initialization failed, reason = a different logger is already configured");
			}
			return sameLogger;
		}
		if (!_state->_terrain.SetLogger(logger))
		{
			Services::Logf(logger, Services::Level::Error,
				"MiniMap Library initialization failed, reason = Terrain logger configuration rejected");
			return false;
		}

		_state->_logger = &logger;
		return true;
	}

	/** Checks the one immutable Library logger binding without changing lifecycle state. */
	bool Library::HasLogger() const noexcept
	{
		return _state->_logger != nullptr;
	}

	/** Constructs and initializes the optional Building service before admitting Library ownership. */
	MiniMapLib::Services::Map::Buildings::BuildingMapService& Library::InitializeBuildingService(
		double sectionSizeMapUnits,
		std::uint32_t sectionResolutionPixels,
		double spriteCaptureDensityPixelsPerMapUnit,
		std::filesystem::path cacheRoot,
		std::span<const MiniMapLib::Services::Map::Buildings::SplinePolicy> splinePolicies,
		MiniMapLib::Services::Map::Buildings::BuildingMapService::CollectorFactory collectorFactory,
		MiniMapLib::Services::Map::Buildings::Capture::BuildingSpriteRendererBindings captureBindings,
		MiniMapLib::Services::ITextureBackend* textures,
		bool (*atlasExportEnabled)())
	{
		if (!HasLogger())
		{
			throw std::logic_error("Library requires Initialize before Building service admission");
		}
		if (_state->_buildings)
		{
			Services::Logf(*_state->_logger, Services::Level::Error,
				"MiniMap Building service initialization failed, reason = this Library already owns a Building service");
			throw std::logic_error("Library already owns its Building service");
		}
		try
		{
			auto service = std::unique_ptr<Services::Map::Buildings::BuildingMapService>(
				new Services::Map::Buildings::BuildingMapService(
				sectionSizeMapUnits, sectionResolutionPixels, spriteCaptureDensityPixelsPerMapUnit,
				std::move(cacheRoot), splinePolicies, collectorFactory, std::move(captureBindings),
				textures, atlasExportEnabled));
			if (!service->Initialize(*_state->_logger))
			{
				throw std::runtime_error("Building service component initialization was rejected");
			}
			_state->_buildings = std::move(service);
			_state->_buildingInitializationAccepted = false;
			return *_state->_buildings;
		}
		catch (const std::exception& exception)
		{
			Services::Logf(*_state->_logger, Services::Level::Error,
				"MiniMap Building service initialization failed, reason = %s", exception.what());
			throw;
		}
		catch (...)
		{
			Services::Logf(*_state->_logger, Services::Level::Error,
				"MiniMap Building service initialization failed, reason = unknown exception");
			throw;
		}
	}

	/** Configures generic Terrain and Building cache ownership, invalidates as required, then opens Terrain IO.
	 */
	bool Library::InitializeCaches(const std::filesystem::path& applicationRoot,
		const std::filesystem::path& executablePath, bool forceClear, const char*& failure)
	{
		if (!HasLogger())
		{
			failure = "required operational logger was not configured";
			return false;
		}
		if (applicationRoot.empty() || !applicationRoot.is_absolute())
		{
			failure = "absolute application cache root required";
			Services::Logf(*_state->_logger, Services::Level::Error,
				"MiniMap cache initialization failed, reason = %s", failure);
			return false;
		}
		const auto normalizedRoot = applicationRoot.lexically_normal();
		const auto terrainRoot = normalizedRoot / L"Terrain";
		if (!_state->_terrain.ConfigureTerrainCache({terrainRoot}))
		{
			failure = "terrain cache configuration rejected";
			Services::Logf(*_state->_logger, Services::Level::Error,
				"MiniMap Terrain cache configuration failed, reason = %s", failure);
			return false;
		}
		_state->_applicationCacheRoot = normalizedRoot;
		if (!_state->_cacheRoot.Initialize(normalizedRoot, executablePath, forceClear,
			this, &Library::ClearOwnedCachesCallback, failure))
		{
			Services::Logf(*_state->_logger, Services::Level::Error,
				"MiniMap shared cache admission failed, reason = %s",
				failure != nullptr ? failure : "cache root returned no failure reason");
			return false;
		}

		_state->_terrain.OpenTerrainCache();
		return true;
	}

	/** Resets shared cache admission for the next plugin initialization attempt. */
	void Library::ResetCacheAdmission() noexcept
	{
		_state->_cacheRoot.Reset();
		_state->_engineShutdownRequested = false;
	}

	/** Reports shared cache compatibility admission. */
	bool Library::IsCacheAdmitted() const noexcept
	{
		return _state->_cacheRoot.IsAdmitted();
	}

	/** Delegates the live exit-clear request to the shared cache lifecycle coordinator. */
	bool Library::ClearCachesOnExit(bool clearRequested, bool ownersDrained, bool& clearAttempted)
	{
		if (!HasLogger())
		{
			clearAttempted = false;
			return false;
		}
		return _state->_cacheRoot.ClearOnExit(clearRequested, ownersDrained,
			this, &Library::ClearOwnedCachesCallback, clearAttempted);
	}

	/** Requests native initialization after synchronous service component initialization. */
	bool Library::RequestBuildingInitialization()
	{
		if (!HasLogger())
		{
			return false;
		}
		if (!_state->_buildings)
		{
			Services::Logf(*_state->_logger, Services::Level::Error,
				"MiniMap Building initialization request failed, reason = Building service is not initialized");
			return false;
		}

		const bool accepted = _state->_buildings->RequestInitialization();
		_state->_buildingInitializationAccepted =
			_state->_buildingInitializationAccepted || accepted;
		if (!accepted)
		{
			Services::Logf(*_state->_logger, Services::Level::Error,
				"MiniMap Building initialization request failed, reason = native renderer rejected initialization");
		}
		return accepted;
	}

	/** Starts capture only after the host has resolved consumer-specific dimensions and prerequisites. */
	bool Library::StartBuildingGameplaySession(double mapWidthMapUnits, double mapHeightMapUnits)
	{
		return HasLogger() && _state->_buildings &&
			_state->_buildings->StartGameSession(mapWidthMapUnits, mapHeightMapUnits);
	}

	/** Preserves service stop before renderer retirement and reports every owner acknowledgment. */
	bool Library::StopBuildingGameplaySession(bool synchronousNativeRetirement)
	{
		if (!HasLogger())
		{
			return false;
		}
		if (!_state->_buildings)
		{
			return true;
		}

		const bool serviceStopComplete = _state->_buildings->StopGameSession();
		if (synchronousNativeRetirement)
		{
			if (!RetireBuildingStopSynchronously())
			{
				return false;
			}
		}
		else
		{
			AdvanceBuildingLifecycle();
		}

		return serviceStopComplete && _state->_buildings->IsStopComplete();
	}

	/** Retires the Building service and its native renderer after external host leases close. */
	bool Library::RetireBuildingForShutdown()
	{
		if (!_state->_buildings)
		{
			return true;
		}

		bool serviceStopComplete = false;
		try
		{
			serviceStopComplete = _state->_buildings->StopGameSession();
		}
		catch (const std::exception& exception)
		{
			Services::Logf(*_state->_logger, Services::Level::Error,
				"MiniMap Building gameplay retirement failed, operation = stop session, reason = %s", exception.what());
			serviceStopComplete = false;
		}
		catch (...)
		{
			Services::Logf(*_state->_logger, Services::Level::Error,
				"MiniMap Building gameplay retirement failed, operation = stop session, reason = unknown exception");
			serviceStopComplete = false;
		}

		bool rendererRetired = false;
		try
		{
			rendererRetired = RequestBuildingExitAndRetireSynchronously();
		}
		catch (const std::exception& exception)
		{
			Services::Logf(*_state->_logger, Services::Level::Error,
				"MiniMap Building gameplay retirement failed, operation = renderer exit, reason = %s", exception.what());
			rendererRetired = false;
		}
		catch (...)
		{
			Services::Logf(*_state->_logger, Services::Level::Error,
				"MiniMap Building gameplay retirement failed, operation = renderer exit, reason = unknown exception");
			rendererRetired = false;
		}

		return serviceStopComplete && rendererRetired;
	}

	/** Clears each installed owner's cache and the qualified subtree of any absent optional owner. */
	Library::OwnedCacheClearResult Library::ClearOwnedCaches()
	{
		OwnedCacheClearResult result;
		if (_state->_applicationCacheRoot.empty())
		{
			return result;
		}
		result.TerrainCleared = _state->_terrain.ClearTerrainCache();
		if (_state->_buildings)
		{
			result.BuildingsCleared = _state->_buildings->ClearCache();
		}
		else
		{
			Services::Map::Buildings::Cache::SpriteDiskCache absentBuildingCache(
				_state->_applicationCacheRoot / L"Buildings");
			result.BuildingsCleared = absentBuildingCache.ClearCache();
		}
		if (!result.Succeeded())
		{
			Services::Logf(*_state->_logger, Services::Level::Error,
				"MiniMap owned cache clearing failed, terrainCleared = %d, buildingsCleared = %d",
				result.TerrainCleared ? 1 : 0, result.BuildingsCleared ? 1 : 0);
		}
		return result;
	}

	/** Runs Library-owned cache clearing synchronously through an opaque borrowed instance context. */
	bool Library::ClearOwnedCachesCallback(void* context)
	{
		if (!context)
		{
			return false;
		}
		auto* library = static_cast<Library*>(context);
		return library->ClearOwnedCaches().Succeeded();
	}

	/** Advances Library-owned services in their established Terrain-then-Building order. */
	void Library::OnEngineTick(float engineDeltaSeconds)
	{
		if (!HasLogger())
		{
			throw std::logic_error("Library requires SetLogger before ticking");
		}
		try
		{
			if (_state->_engineShutdownRequested)
			{
				_state->_terrain.RetirePrivateStreaming();
			}
			_state->_terrain.AdvancePrivateStreaming();
			_state->_terrain.ReportOperationalRecovery("LibraryTerrainTick", "private-streaming");
		}
		catch (const std::exception& exception)
		{
			_state->_terrain.ReportOperationalFailure("LibraryTerrainTick", "private-streaming", exception.what());
		}
		catch (...)
		{
			_state->_terrain.ReportOperationalFailure("LibraryTerrainTick", "private-streaming",
				"unknown exception while advancing private Terrain streaming");
		}
		try
		{
			_state->_terrain.AdvanceImageRequests();
		}
		catch (...)
		{
			// TerrainService reports the original acquisition reason before preserving independent Building advancement.
		}
		if (_state->_buildings)
		{
			_state->_buildings->AdvanceLifecycle();
			_state->_buildings->OnGameTick(engineDeltaSeconds);
		}
	}

	/** Retires the native Terrain session matching the supplied outgoing world. */
	bool Library::RetireTerrainWorld(MiniMapLib::Services::Map::Terrain::Native::WorldHandle world)
	{
		(void)world;
		return _state->_terrain.BeforeGameplayWorldEnd(world);
	}

	/** Completes Terrain streaming retirement while native bindings remain available. */
	bool Library::RetireTerrainForShutdown()
	{
		return _state->_terrain.ShutdownPrivateStreaming();
	}

	/** Closes the Terrain file cache after service-owned IO has drained. */
	void Library::CloseTerrainCache()
	{
		_state->_terrain.CloseTerrainCache();
	}

	/** Records terminal shutdown and retains each owner until its retirement acknowledgment. */
	bool Library::OnEngineShutdown()
	{
		if (!HasLogger())
		{
			return false;
		}
		_state->_engineShutdownRequested = true;
		const bool buildingsRetired = RetireBuildingForShutdown();
		bool terrainRetired = false;
		try
		{
			terrainRetired = RetireTerrainForShutdown();
			if (terrainRetired)
			{
				CloseTerrainCache();
			}
		}
		catch (const std::exception& exception)
		{
			_state->_terrain.ReportOperationalFailure("LibraryShutdown", "terrain-retirement", exception.what());
			terrainRetired = false;
		}
		catch (...)
		{
			_state->_terrain.ReportOperationalFailure("LibraryShutdown", "terrain-retirement",
				"unknown exception while retiring Terrain services");
			terrainRetired = false;
		}
		const bool shutdownComplete = buildingsRetired && terrainRetired;
		if (shutdownComplete)
		{
			_state->_buildings.reset();
			_state->_buildingInitializationAccepted = false;
		}
		return shutdownComplete;
	}

	/** Advances renderer lifecycle once at the established nonblocking retirement callsite. */
	void Library::AdvanceBuildingLifecycle()
	{
		Buildings().AdvanceLifecycle();
	}

	/** Retires an already requested Stop through the renderer's established synchronous operation. */
	bool Library::RetireBuildingStopSynchronously()
	{
		Buildings().RequestStop();
		return Buildings().RetireStopSynchronously() && Buildings().IsStopComplete();
	}

	/** Requests Exit and keeps the existing terminal synchronous retirement policy. */
	bool Library::RequestBuildingExitAndRetireSynchronously()
	{
		return Buildings().RequestExitAndRetireSynchronously();
	}

	/** Advances one rollback slice and destroys the owned service only after exit acknowledgment. */
	bool Library::RetireBuildingAfterInitializationFailure()
	{
		if (!_state->_buildings)
		{
			return true;
		}

		_state->_buildings->RequestExit();
		_state->_buildings->AdvanceLifecycle();
		if (!_state->_buildings->IsExitComplete())
		{
			return false;
		}

		_state->_buildings.reset();
		_state->_buildingInitializationAccepted = false;
		return true;
	}
}
