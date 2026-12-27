// Implements the single terrain cache IO owner; root identity and invalidation policy remain application-owned.
#include "TerrainFileCache.h"
#include <MiniMapLib/Services/Log.h>
#include "TerrainCacheRecord.h"
#include <windows.h>
#include <cerrno>
#include <chrono>
#include <fstream>

namespace MiniMapLib::Services::Map::Terrain::Cache
{
    /** Copies the existing Terrain root; construction performs no file IO. */
    TerrainFileCache::TerrainFileCache(const TerrainCacheConfiguration& configuration)
        : configuration_(configuration)
    {
    }

    /** Rejects configuration replacement while supporting repeated identical startup. */
    bool TerrainFileCache::HasConfiguration(const TerrainCacheConfiguration& configuration) const
    {
        return configuration_ == configuration;
    }

    /** Starts a new application run using the same immutable subtree configuration. */
    void TerrainFileCache::Open()
    {
        std::lock_guard lock(fileMutex_);
        closed_ = false;
    }

    /** Drains preceding file operations before closing admission to any queued or later IO. */
    void TerrainFileCache::Close()
    {
        std::lock_guard lock(fileMutex_);
        closed_ = true;
    }

    /** Exposes only the configured terrain subtree, independent of source/session registrations. */
    const std::filesystem::path& TerrainFileCache::GetRoot() const noexcept
    {
        return configuration_.Root;
    }

    /** Uses only subtree exclusion, including when application root clearing already holds its own lock. */
    bool TerrainFileCache::Clear(std::error_code& error)
    {
        std::lock_guard lock(fileMutex_);
        std::filesystem::remove_all(configuration_.Root, error);
        return !error;
    }

    /** Preserves lookup directory creation without consulting application root metadata or readiness. */
    TerrainCacheStatus TerrainFileCache::GetDirectory(std::filesystem::path& directory,
        std::error_code& error) const
    {
        using Status = TerrainCacheStatus;
        directory = configuration_.Root;
        std::filesystem::create_directories(directory, error);
        return error ? Status::DirectoryFailure : Status::Hit;
    }

    /** Names one complete page directly under the existing Terrain root; never creates subdirectories. */
    bool TerrainFileCache::GetFilePath(const std::filesystem::path& directory,
        const TerrainPageIdentity& page, std::filesystem::path& file) const
    {
        std::wstring filename;
        if (!TerrainCacheRecord::GetFilename(page, filename)) return false;
        file = directory / filename;
        return true;
    }

    TerrainCacheResult TerrainFileCache::TryLoadChunk(const TerrainCacheIdentity& key,
        int chunkX, int chunkY, std::vector<std::uint8_t>& chunk,
        const TerrainCacheTrace* trace) const
    {
        const auto columns = key.Width / TerrainCacheIdentity::TileDimension;
        const auto rows = key.Height / TerrainCacheIdentity::TileDimension;
        auto index = key.GetTileCount();
        if (chunkX >= 0 && chunkY >= 0 && static_cast<std::uint32_t>(chunkX) < columns &&
            static_cast<std::uint32_t>(chunkY) < rows)
            index = static_cast<std::size_t>(chunkY) * columns + static_cast<std::uint32_t>(chunkX);
        return Load(key, index, nullptr, chunk, trace);
    }

    TerrainCacheResult TerrainFileCache::TryLoadPage(const TerrainCacheIdentity& key,
        std::vector<std::uint8_t>& occupancy, std::vector<std::uint8_t>& payload,
        const TerrainCacheTrace* trace) const
    {
        return Load(key, std::nullopt, &occupancy, payload, trace);
    }

    TerrainCacheResult TerrainFileCache::CheckPage(const TerrainCacheIdentity& key,
        const TerrainCacheTrace* trace) const
    {
        std::vector<std::uint8_t> scratch;
        return Load(key, std::nullopt, nullptr, scratch, trace);
    }

    TerrainCacheResult TerrainFileCache::Load(const TerrainCacheIdentity& key,
        std::optional<std::size_t> index, std::vector<std::uint8_t>* occupancy,
        std::vector<std::uint8_t>& payload, const TerrainCacheTrace* trace) const
    {
        using Status = TerrainCacheStatus;
        Activity lockWait(trace, TerrainCacheActivity::FileLockWait);
        std::lock_guard lock(fileMutex_);
        lockWait.End();
        if (closed_) return {};
        Activity load(trace, TerrainCacheActivity::Load);
        Activity path(trace, TerrainCacheActivity::Path);
        payload.clear();
        if (occupancy) occupancy->clear();
        if (!key.IsValid() || (index && *index >= key.GetTileCount())) return {Status::InvalidInput};
        std::filesystem::path file;
        if (!GetFilePath(configuration_.Root, key.Page, file)) return {Status::InvalidInput};
        path.End();
        const auto result = ReadFile(file, key, index, occupancy, payload, trace);
        if (result.Status == Status::Hit) return result;
        std::filesystem::path directory;
        std::error_code directoryError;
        const Status status = GetDirectory(directory, directoryError);
        return status == Status::Hit ? result : TerrainCacheResult{status, directoryError};
    }

    /** Rejects malformed records without deleting, migrating or automatically rewriting them. */
    TerrainCacheResult TerrainFileCache::ReadFile(const std::filesystem::path& file,
        const TerrainCacheIdentity& key, std::optional<std::size_t> index,
        std::vector<std::uint8_t>* occupancy, std::vector<std::uint8_t>& payload,
        const TerrainCacheTrace* trace)
    {
        using Status = TerrainCacheStatus;
        Activity header(trace, TerrainCacheActivity::Header);
        std::error_code error;
        if (!std::filesystem::exists(file, error) || error)
            return {error ? Status::ExistenceFailure : Status::Miss, error};

        errno = 0;
        std::ifstream stream(file, std::ios::binary);
        if (!stream)
        {
            return {Status::OpenFailure, std::error_code(errno, std::generic_category())};
        }

        TerrainCacheRecord::Layout layout;
        errno = 0;
        const auto status = TerrainCacheRecord::ReadLayout(stream, key, layout);
        if (status != Status::Hit)
        {
            const std::error_code readError = errno != 0
                ? std::error_code(errno, std::generic_category())
                : std::error_code{};
            return {status, readError};
        }

        header.End();
        return ReadPayload(stream, key, layout.PayloadStart, layout.PayloadBytes,
            std::move(layout.Occupancy), index, occupancy, payload, trace);
    }

    /** Reads one admitted tile or page while preserving an available stream error. */
    TerrainCacheResult TerrainFileCache::ReadPayload(std::istream& stream,
        const TerrainCacheIdentity& key, std::uint64_t payloadStart, std::uint64_t payloadBytes,
        std::vector<std::uint8_t> occupancyData,
        std::optional<std::size_t> index, std::vector<std::uint8_t>* occupancy,
        std::vector<std::uint8_t>& payload, const TerrainCacheTrace* trace)
    {
        using Status = TerrainCacheStatus;
        TerrainCacheRecord::Layout layout;
        layout.PayloadStart = payloadStart;
        layout.PayloadBytes = payloadBytes;
        layout.Occupancy = std::move(occupancyData);
        Activity read(trace, TerrainCacheActivity::Read);
        errno = 0;
        bool readSucceeded = false;
        if (index)
        {
            readSucceeded = TerrainCacheRecord::ReadTile(stream, key, layout, *index, payload);
        }
        else if (occupancy)
        {
            readSucceeded = TerrainCacheRecord::ReadPage(stream, key, layout, payload);
            if (readSucceeded)
            {
                *occupancy = std::move(layout.Occupancy);
            }
        }
        else
        {
            readSucceeded = TerrainCacheRecord::CheckPayload(stream, key, layout, payload);
        }

        if (!readSucceeded)
        {
            const std::error_code readError = errno != 0
                ? std::error_code(errno, std::generic_category())
                : std::error_code{};
            return {Status::ReadFailure, readError};
        }

        return {Status::Hit};
    }

    /** Validates complete source bytes before any directory creation, preserving the original write contract. */
    TerrainCacheResult TerrainFileCache::StorePage(const TerrainCacheIdentity& key,
        const TerrainImage& image,
        const TerrainCacheTrace* trace,
        std::atomic_bool* admission
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        , StoreTiming* timing
#endif
    ) const
    {
        using Status = TerrainCacheStatus;
        const auto waitStart = std::chrono::steady_clock::now();
        std::lock_guard lock(fileMutex_);
        const auto lockStart = std::chrono::steady_clock::now();
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (timing)
            timing->LockWaitMs = std::chrono::duration<double, std::milli>(lockStart - waitStart).count();
#endif
        const auto storeLocked = [&]() -> TerrainCacheResult
        {
            if (closed_) return {};
            Activity store(trace, TerrainCacheActivity::Store);
            std::vector<std::uint8_t> metadata;
            if (!key.MatchesImage(image) ||
                !TerrainCacheRecord::Describe(key, metadata, image.GetOccupiedBytes().size()))
                return {Status::InvalidInput};
            std::filesystem::path directory;
            std::error_code directoryError;
            const Status status = GetDirectory(directory, directoryError);
            if (status != Status::Hit)
            {
                if (status != Status::Unavailable || directoryError)
                {
                    if (directoryError)
                    {
                        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                            "Terrain cache page persistence failed, operation = ResolveCacheDirectory, status = %u, filesystemError = %d, filesystemErrorAvailable = 1, filesystemReason = %s",
                            static_cast<unsigned>(status), directoryError.value(), directoryError.message().c_str());
                    }
                    else
                    {
                        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                            "Terrain cache page persistence failed, operation = ResolveCacheDirectory, status = %u, filesystemError = unavailable, filesystemErrorAvailable = 0, filesystemReason = unavailable",
                            static_cast<unsigned>(status));
                    }
                }
                return {status, directoryError};
            }
            std::filesystem::path file;
            if (!GetFilePath(directory, key.Page, file)) return {Status::InvalidInput};
            // The first successful claim starts the complete-page store under file exclusion.
            if (admission && !admission->exchange(false)) return {};
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            const auto fileStart = std::chrono::steady_clock::now();
            const auto result = WriteFile(file, metadata, image);
            if (timing)
                timing->FileOperationMs = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - fileStart).count();
            return result;
#else
            return WriteFile(file, metadata, image);
#endif
        };
        const auto result = storeLocked();
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        if (timing)
            timing->LockHeldWorkMs = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - lockStart).count();
#endif
        return result;
    }

    /** Preserves .tmp naming, close checking, Windows replacement flags and failure cleanup. */
    TerrainCacheResult TerrainFileCache::WriteFile(const std::filesystem::path& file,
        std::span<const std::uint8_t> metadata, const TerrainImage& image)
    {
        using Status = TerrainCacheStatus;
        const std::filesystem::path temporary = file.wstring() + L".tmp";
        errno = 0;
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream)
        {
            const int openErrno = errno;
            const std::error_code error(openErrno, std::generic_category());
            if (openErrno != 0)
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Terrain cache page persistence failed, operation = OpenTemporaryFile, nativeError = %d, nativeErrorAvailable = 1, filesystemReason = %s",
                    error.value(), error.message().c_str());
            }
            else
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Terrain cache page persistence failed, operation = OpenTemporaryFile, nativeError = unavailable, nativeErrorAvailable = 0, filesystemReason = unavailable");
            }
            return {Status::OpenFailure, error};
        }

        errno = 0;
        const bool written = TerrainCacheRecord::Write(stream, metadata, image);
        const int writeErrno = errno;
        const bool writeStreamGood = static_cast<bool>(stream);
        stream.close();
        const int resultErrno = errno;
        DWORD moveError = ERROR_SUCCESS;
        if (!written)
        {
            if (writeErrno != 0)
            {
                const std::error_code error(writeErrno, std::generic_category());
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Terrain cache page persistence failed, operation = WriteTemporaryFile, nativeError = %d, nativeErrorAvailable = 1, filesystemReason = %s",
                    error.value(), error.message().c_str());
            }
            else
            {
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "Terrain cache page persistence failed, operation = WriteTemporaryFile, nativeError = unavailable, nativeErrorAvailable = 0");
            }
        }
        if (writeStreamGood && !stream)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain cache page persistence failed, operation = CloseTemporaryFile, nativeError = unavailable, nativeErrorAvailable = 0, observedStreamFailure = 1");
        }

        if (written && stream)
        {
            if (MoveFileExW(temporary.c_str(), file.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                return {Status::Stored};
            }
            moveError = GetLastError();
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Terrain cache page persistence failed, operation = MoveFileEx, nativeError = %lu",
                static_cast<unsigned long>(moveError));
        }

        std::error_code writeError;
        if (written && stream)
        {
            writeError = std::error_code(static_cast<int>(moveError), std::system_category());
        }
        else if (resultErrno != 0)
        {
            writeError = std::error_code(resultErrno, std::generic_category());
        }

        std::error_code removeError;
        std::filesystem::remove(temporary, removeError);

        if (!writeError && removeError)
        {
            writeError = removeError;
        }

        if (!writeError)
        {
            writeError = std::make_error_code(std::errc::io_error);
        }

        return {Status::WriteFailure, writeError};
    }
}
