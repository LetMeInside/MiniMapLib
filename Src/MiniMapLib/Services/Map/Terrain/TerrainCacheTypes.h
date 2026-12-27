// Defines the public values shared by Terrain cache clients and file-cache infrastructure.
// These types contain configuration and diagnostics only; TerrainService retains cache policy and ownership.
#pragma once
#include <filesystem>
#include <system_error>

namespace MiniMapLib::Services::Map::Terrain
{
    /** Supplies an absolute Terrain subtree whose naming and deletion remain owned by its service. */
    struct TerrainCacheConfiguration final
    {
        std::filesystem::path Root;
        /** Allows idempotent startup association without changing an active cache. */
        bool operator==(const TerrainCacheConfiguration&) const = default;
    };

    /** Distinguishes ordinary misses/admission failures from existing file-validation failures. */
    enum class TerrainCacheStatus
    {
        Unavailable, InvalidInput, DirectoryFailure, Miss, ExistenceFailure,
        InvalidFileSize, OpenFailure, HeaderMismatch, ReadFailure, WriteFailure, Hit, Stored
    };

    /** Contains no image ownership or jobs; error preserves filesystem diagnostics when supplied by an operation. */
    struct TerrainCacheResult final
    {
        TerrainCacheStatus Status = TerrainCacheStatus::Unavailable;
        std::error_code Error;
    };

    /** Names synchronous cache diagnostic phases without participating in cache policy or IO. */
    enum class TerrainCacheActivity { Load, Store, Path, Header, Read, Extraction, FileLockWait };

    /** Borrows call-local diagnostic state only until the cache method returns; callbacks must not reenter.
     * Notification must be noexcept. No pointer is retained by the service or private cache owner.
     */
    struct TerrainCacheTrace final
    {
        void* Context = nullptr;
        void (*Notify)(void* context, TerrainCacheActivity activity, bool entering) noexcept = nullptr;
    };
}
