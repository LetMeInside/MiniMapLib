// Owns canonical immutable sprite sources, persistent incremental CPU atlas storage,
// deterministic packing state, the published sprite registry and shared GPU textures.
#pragma once

#include <MiniMapLib/Services/Map/Buildings/Cache/OwnedSpriteKey.h>
#include <MiniMapLib/Services/Map/Buildings/Cache/ProcessedSpritePayload.h>

#include <cstdint>
#include <chrono>
#include <memory>
#include <list>
#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <MiniMapLib/Services/Textures.h>
#include <MiniMapLib/Services/Log.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapDiagnostics.h>

namespace MiniMapLib::Services::Map::Buildings
{
	class BuildingMapService;
}

namespace MiniMapLib::Services::Map::Buildings::Scheduling
{
	class BuildingScheduler;
}

namespace MiniMapLib::Services::Map::Buildings::Cache
{
	class SpriteDiskCache;
	#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
	/** Aggregates source admission, atlas publication and retirement work for periodic diagnostics. */
	using SpriteAtlasDiagnosticsSnapshot = ::MiniMapLib::Services::Map::Buildings::BuildingSpriteAtlasDiagnosticsSnapshot;
	#endif
	/** Owns immutable CPU payloads, persistent atlas storage, published sprite metadata, its GPU texture and the solid white batch texture.
	 * All calls are serialized on the designated game thread. Shared results remain valid
	 * after an entry is replaced, withdrawn or cleared.
	 */
	class SpriteSourceManager final
	{
	public:
		/** Distinguishes resident/loaded sprites, confirmed cache misses, and uncertain access. */
		enum class Status
		{
			Ready,
			CaptureRequired,
			Unavailable
		};

		/** Returns status and shared access to a resident payload when ready. */
		struct SpriteResult
		{
			Status Result = Status::Unavailable;
			std::shared_ptr<const ProcessedSpritePayload> Payload;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
			/** Records the actual resident or disk retrieval outcome and elapsed lookup time. */
			struct LookupEvidence
			{
				/** Identifies the retrieval path observed by one GetSprite call. */
				enum class LookupRoute : std::uint8_t
				{
					Unknown,
					ResidentPayloadFound,
					NoDiskCacheProvider,
					DiskLoadedAndPayloadAdopted,
					DiskEntryMissing,
					DiskEntryInvalid,
					DiskReadIOError,
					DiskReadUnavailable,
					LoadedPayloadCouldNotBeAdopted,
					AdoptedPayloadNotFound,
					OtherDiskLoadFailure
				};

				LookupRoute Route = LookupRoute::Unknown;
				double TotalMs = 0.0;
				double DiskLoadMs = 0.0;
			};
			LookupEvidence Diagnostics{};
#endif
		};

		/** Describes one sprite's atlas pixels and source geometry for GPU drawing. */
		struct AtlasSpriteEntry
		{
			/** Stores an upper-left-origin half-open atlas rectangle in pixels. */
			struct Rectangle
			{
				std::uint32_t X = 0;
				std::uint32_t Y = 0;
				std::uint32_t Width = 0;
				std::uint32_t Height = 0;
			};
			Rectangle Allocated;
			Rectangle Content;
			std::array<float, 4> Uv{};
			Visuals::SpriteSourceSize CaptureSize{};
			Visuals::SpriteCaptureBounds Bounds{};
			Visuals::SpriteProjectionRectangle Projection{};
			/** Separates retained allocation pixels from a current canonical-key source. */
			bool DrawingEligible = true;
		};

		/** Reports CPU residency and atlas capacity separately from GPU publication. */
		enum class AtlasAdmission { Pending, Admitted, CapacityExceeded, InvalidPayload };

		/** Creates the owned lazy disk cache, atlas image and service-bound texture publisher.
		 * @param buildingsCacheDirectory Absolute directory used for compatible sprite files.
		 * @param textures Backend used for game-thread atlas submission and explicit release.
		 */
		SpriteSourceManager(std::filesystem::path buildingsCacheDirectory,
			MiniMapLib::Services::ITextureBackend* textures, bool (*atlasExportEnabled)());
		/** Releases CPU owners without issuing backend operations. */
		~SpriteSourceManager();
		/** Prevents copies from duplicating resident payload ownership. */
		SpriteSourceManager(const SpriteSourceManager&) = delete;
		/** Prevents copies from duplicating resident payload ownership. */
		SpriteSourceManager& operator=(const SpriteSourceManager&) = delete;
		/** Prevents moving the manager while borrowers may hold payload pointers. */
		SpriteSourceManager(SpriteSourceManager&&) = delete;
		/** Prevents moving the manager while borrowers may hold payload pointers. */
		SpriteSourceManager& operator=(SpriteSourceManager&&) = delete;

		/** Returns a resident payload or loads and adopts one through the disk cache.
		 * @param key Canonical owned sprite identity to retrieve.
		 * @return Ready with shared payload ownership, CaptureRequired for Missing/Invalid, or Unavailable.
		 */
		SpriteResult GetSprite(const OwnedSpriteKey& key);

		/** Packs pending CPU sources, ensures the solid white texture, and publishes due atlas batches. */
		MiniMapLib::Services::UploadState FlushAtlasToGPU();
		/** Retires atlas and solid white textures after their presentation snapshot leases expire. */
		MiniMapLib::Services::ReleaseState ReleaseAtlasTexture();
		/** Returns the published atlas texture identity without transferring ownership. */
		MiniMapLib::Services::Texture PublishedTexture() const noexcept;
		/** Returns dimensions and metadata from the currently published GPU atlas. */
		bool TryGetPublishedSprite(const OwnedSpriteKey& key, AtlasSpriteEntry& output) const noexcept;
		/** Returns the published texture dimensions, or empty before the first upload. */
		MiniMapLib::Services::TextureSize PublishedAtlasSize() const noexcept;
		/** Returns the service-owned opaque white texel texture used by batched solid drawing. */
		MiniMapLib::Services::Texture SolidWhiteTexture() const noexcept;
		/** Returns a lease that keeps the white texture valid for immutable render snapshots. */
		std::shared_ptr<const void> SolidWhiteTextureLease() const noexcept;
		/** Returns the identity of the currently published texture and drawable sprite registry. */
		std::uint64_t PublishedDrawingRevision() const noexcept;
		/** Returns a token that keeps the matching published texture owner alive for snapshots. */
		std::shared_ptr<const void> PublishedTextureLease() const noexcept;
		/** Releases retired owners whose presentation snapshots no longer reference them. */
		void DrainRetiredTextures() noexcept;
		/** Reports whether any texture receipt still needs this manager to retain its owner. */
		bool HasPendingTextureRetirement() const noexcept;
		/** Consumes an event set when published drawable atlas bindings have changed. */
		bool ConsumePublishedDrawingChange() noexcept;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		/** Resets Debug atlas-export sequence attribution for a new gameplay session. */
		void BeginAtlasExportSession() noexcept;
#endif
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		/** Transfers and resets counters accumulated since the caller's periodic report. */
		bool TakeDiagnosticsSnapshot(SpriteAtlasDiagnosticsSnapshot& output) noexcept;
		/** Resets atlas performance counters when a gameplay session starts. */
		void BeginDiagnosticsSession() noexcept;
#endif

		/** Adopts a captured immutable payload without copying its pixel vector.
		 * Existing shared owners keep the previous payload alive after replacement.
		 * @param key Canonical owned sprite identity for the payload.
		 * @param payload Exclusive payload ownership transferred into the resident map.
		 * @return True when the payload is retained under a valid nonempty key.
		 */
		bool Adopt(const OwnedSpriteKey& key, std::unique_ptr<const ProcessedSpritePayload>&& payload);
		/** Returns the current admission result for a canonical sprite key. */
		AtlasAdmission GetAtlasAdmission(const OwnedSpriteKey& key) const noexcept;
		/** Returns the cache owned alongside this manager for capture persistence. */
		SpriteDiskCache* DiskCache() const noexcept;

		/** Removes one CPU resident and invalidates drawing while retaining allocated atlas pixels.
		 * Outstanding shared payload owners remain valid; no texture upload is requested.
		 * @param key Canonical owned sprite identity to withdraw.
		 * @return True when a resident entry was removed.
		 */
		bool Withdraw(const OwnedSpriteKey& key) noexcept;

		/** Clears CPU residency and drawing metadata, resets allocation state, and retains atlas bytes and texture ownership.
		 * Outstanding shared payload owners remain valid; this performs no backend operation or upload.
		 */
		void Clear() noexcept;

	private:
		friend class ::MiniMapLib::Services::Map::Buildings::BuildingMapService;
		friend class ::MiniMapLib::Services::Map::Buildings::Scheduling::BuildingScheduler;
		static constexpr std::uint32_t PublicationBatchSourceThreshold = 8;
		static constexpr std::chrono::milliseconds PublicationMaximumLatency{250};
		/** Packs newly admitted sources in deterministic order and grows once if required. */
		bool PackPendingSprites();
		/** Copies one processed sprite and its edge-extruded gutter into the persistent image. */
		void CopySpriteToAtlas(const ProcessedSpritePayload& payload, AtlasSpriteEntry& entry) noexcept;
		/** Grows the CPU image while preserving pixel coordinates and existing allocations. */
		bool GrowAtlas();
		/** Recomputes normalized coordinates for all candidate entries at current dimensions. */
		void RecalculateAtlasUvs() noexcept;
		/** Finds the best persistent free rectangle for one padded sprite. */
		bool TryAllocateRectangle(std::uint32_t width, std::uint32_t height, AtlasSpriteEntry::Rectangle& output);
		/** Splits and prunes maximal free rectangles after one allocation. */
		void UpdateFreeRectangles(const AtlasSpriteEntry::Rectangle& allocation);
		/** Removes a key from the pending batch when a retained allocation becomes reusable. */
		void RemovePendingKey(const std::string& key) noexcept;
		/** Submits candidate pixels and adopts their registry only after receipt validation. */
		MiniMapLib::Services::UploadState UploadAtlasCandidate(
			std::unordered_map<std::string, AtlasSpriteEntry>&& candidateEntries);
		/** Uploads one shared opaque white texel on the established game-thread flush path. */
		MiniMapLib::Services::UploadState EnsureSolidWhiteTexture();
		/** Uploads persistent atlas pixels and records the backend-call duration in Debug. */
		MiniMapLib::Services::UploadState UploadAtlasPixels(
			MiniMapLib::Services::TextureSize size,
			MiniMapLib::Services::OwnedTexture& candidate);
		/** Validates a whole-atlas upload receipt against its requested dimensions. */
		bool IsValidAtlasUpload(
			MiniMapLib::Services::UploadState upload,
			const MiniMapLib::Services::OwnedTexture& candidate,
			MiniMapLib::Services::TextureSize expectedSize) const noexcept;
		/** Preserves existing ownership rules after a failed or invalid atlas upload. */
		MiniMapLib::Services::UploadState HandleFailedAtlasUpload(
			MiniMapLib::Services::UploadState upload,
			MiniMapLib::Services::OwnedTexture& candidate);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		/** Numbers and exports the just-committed CPU pixels in Debug. */
		void RecordPublishedAtlasDiagnostics();
#endif
		/** Moves an old texture owner into retirement tied to its immutable snapshot lease. */
		void RetireTexture(
			MiniMapLib::Services::OwnedTexture& texture,
			std::weak_ptr<const void> lease);
		/** Reports one non-miss disk read failure with its key and native status details. */
		void ReportDiskLoadFailure(const OwnedSpriteKey& key, const char* status,
			std::uint32_t win32Error, long codecError, const std::error_code& filesystemError) const;
		/** Resolves the resident-first path before entering disk retrieval. */
		SpriteResult GetSpriteCore(const OwnedSpriteKey& key);
		/** Loads one missing key, adopts valid data and records exact Debug lookup evidence. */
		SpriteResult LoadSpriteFromDisk(const OwnedSpriteKey& key);
		/** Retains a loaded payload without copying its pixels and returns its shared owner. */
		SpriteResult AdoptDiskPayload(const OwnedSpriteKey& key, std::unique_ptr<const ProcessedSpritePayload>&& payload);
		/** Applies the existing cache miss, invalid-entry and retrieval-error mapping. */
		SpriteResult BuildDiskLoadFailure(bool captureRequired, std::uint8_t lookupRoute) const noexcept;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		/** Records one scalar duration without allocating or retaining an operation record. */
		static void AddDiagnosticDuration(SpriteAtlasDiagnosticsSnapshot::Duration& aggregate, double elapsedMs) noexcept;
#endif

		std::unique_ptr<SpriteDiskCache> spriteDiskCache_;
		MiniMapLib::Services::ITextureBackend* textures_ = nullptr;
		bool (*atlasExportEnabled_)() = nullptr;
		std::unordered_map<std::string, std::shared_ptr<const ProcessedSpritePayload>> payloadsByKey_;
		std::unordered_map<std::string, AtlasSpriteEntry> atlasEntriesByKey_;
		std::unordered_map<std::string, AtlasSpriteEntry> publishedEntriesByKey_;
		std::unordered_map<std::string, AtlasAdmission> admissionByKey_;
		std::vector<std::string> pendingKeys_;
		std::unordered_set<std::string> pendingKeySet_;
		std::unordered_set<std::string> spatialReceiptKeys_;
		bool spatialReceiptLimitReported_ = false;
		/** Stores one persistent unallocated maximal rectangle in the CPU atlas. */
		struct FreeRectangle
		{
			std::uint32_t X = 0;
			std::uint32_t Y = 0;
			std::uint32_t Width = 0;
			std::uint32_t Height = 0;
		};
		std::vector<FreeRectangle> freeRectangles_;
		std::vector<std::uint8_t> atlasPixels_;
		MiniMapLib::Services::OwnedTexture publishedTexture_;
		std::shared_ptr<const void> publishedTextureLease_;
		MiniMapLib::Services::OwnedTexture solidWhiteTexture_;
		std::shared_ptr<const void> solidWhiteTextureLease_;
		struct RetiredTexture
		{
			MiniMapLib::Services::OwnedTexture Owner;
			std::weak_ptr<const void> Lease;
			bool OwnershipUncertain = false;
		MiniMapLib::Services::ReleaseState _reportedFailure = MiniMapLib::Services::ReleaseState::Empty;
		};
		std::list<RetiredTexture> retiredTextures_;
		MiniMapLib::Services::OwnedTexture unresolvedTexture_;
		MiniMapLib::Services::TextureSize publishedSize_{512, 512};
		std::uint64_t publishedDrawingRevision_ = 0;
		std::uint32_t atlasWidth_ = 512;
		std::uint32_t atlasHeight_ = 512;
		bool atlasDirty_ = false;
		std::chrono::steady_clock::time_point firstUnpublishedChange_{};
		std::uint32_t admittedSourcesSincePublication_ = 0;
		bool publishedDrawingChanged_ = false;
		bool ownershipUncertain_ = false;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		SpriteAtlasDiagnosticsSnapshot diagnostics_{};
#endif
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
		std::uint64_t sessionPublicationSequence_ = 0;
#endif
	};
}
