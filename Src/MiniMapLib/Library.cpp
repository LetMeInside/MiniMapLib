// Implements the opaque integrated service owner and its lifecycle contract.
#include "Library.h"

#include <MiniMapLib/Services/CacheRoot/CacheRoot.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapService.h>
#include <MiniMapLib/Services/Map/Buildings/Cache/SpriteDiskCache.h>
#include <MiniMapLib/Services/Map/Terrain/TerrainService.h>

#include <stdexcept>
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

	/** Transfers the single Building owner into Library and returns its stable service address. */
	MiniMapLib::Services::Map::Buildings::BuildingMapService& Library::InstallBuildingService(
		std::unique_ptr<MiniMapLib::Services::Map::Buildings::BuildingMapService> service)
	{
		if (!service || _state->_buildings)
		{
			throw std::logic_error("BuildingMapService installation requires one empty owner slot");
		}

		_state->_buildings = std::move(service);
		_state->_buildingInitializationAccepted = false;
		return *_state->_buildings;
	}

	/** Releases the named service when it is uninitialized or permanent renderer exit is acknowledged. */
	bool Library::RemoveBuildingService(MiniMapLib::Services::Map::Buildings::BuildingMapService* expected) noexcept
	{
		if (_state->_buildings.get() != expected)
		{
			return false;
		}
		if (_state->_buildingInitializationAccepted && !_state->_buildings->IsExitComplete())
		{
			return false;
		}

		_state->_buildings.reset();
		_state->_buildingInitializationAccepted = false;
		return true;
	}

	/** Configures generic Terrain and Building cache ownership, invalidates as required, then opens Terrain IO.
	 */
	bool Library::InitializeCaches(const std::filesystem::path& applicationRoot,
		const std::filesystem::path& executablePath, bool forceClear, const char*& failure)
	{
		if (applicationRoot.empty() || !applicationRoot.is_absolute())
		{
			failure = "absolute application cache root required";
			return false;
		}
		const auto normalizedRoot = applicationRoot.lexically_normal();
		const auto terrainRoot = normalizedRoot / L"Terrain";
		if (!_state->_terrain.ConfigureTerrainCache({terrainRoot}))
		{
			failure = "terrain cache configuration rejected";
			return false;
		}
		_state->_applicationCacheRoot = normalizedRoot;
		if (!_state->_cacheRoot.Initialize(normalizedRoot, executablePath, forceClear,
			this, &Library::ClearOwnedCachesCallback, failure))
		{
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
		return _state->_cacheRoot.ClearOnExit(clearRequested, ownersDrained,
			this, &Library::ClearOwnedCachesCallback, clearAttempted);
	}

	/** Requests initialization without exposing the private renderer owner. */
	bool Library::RequestBuildingInitialization()
	{
		if (!_state->_buildings)
		{
			return false;
		}

		const bool accepted = _state->_buildings->RequestInitialization();
		_state->_buildingInitializationAccepted =
			_state->_buildingInitializationAccepted || accepted;
		return accepted;
	}

	/** Starts capture only after the host has resolved consumer-specific dimensions and prerequisites. */
	bool Library::StartBuildingGameplaySession(double mapWidthMapUnits, double mapHeightMapUnits)
	{
		return _state->_buildings &&
			_state->_buildings->StartGameSession(mapWidthMapUnits, mapHeightMapUnits);
	}

	/** Preserves service stop before renderer retirement and reports every owner acknowledgment. */
	bool Library::StopBuildingGameplaySession(bool synchronousNativeRetirement)
	{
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
		catch (...)
		{
			serviceStopComplete = false;
		}

		bool rendererRetired = false;
		try
		{
			rendererRetired = RequestBuildingExitAndRetireSynchronously();
		}
		catch (...)
		{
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
		try
		{
			if (_state->_engineShutdownRequested)
			{
				_state->_terrain.RetirePrivateStreaming();
			}
			_state->_terrain.AdvancePrivateStreaming();
		}
		catch (...)
		{
			// Keep an independent Terrain failure from preventing Building advancement.
		}
		try
		{
			_state->_terrain.AdvanceImageRequests();
		}
		catch (...)
		{
			// Keep image acquisition failure from preventing later Library-owned advancement.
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
		catch (...)
		{
			terrainRetired = false;
		}
		return buildingsRetired && terrainRetired;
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

	/** Advances one rollback slice and retains the service owner when exit remains incomplete. */
	bool Library::RetireBuildingAfterInitializationFailure(
		MiniMapLib::Services::Map::Buildings::BuildingMapService* expected)
	{
		if (_state->_buildings.get() != expected)
		{
			return false;
		}

		_state->_buildings->RequestExit();
		_state->_buildings->AdvanceLifecycle();
		if (!_state->_buildings->IsExitComplete())
		{
			return false;
		}

		return RemoveBuildingService(expected);
	}
}
