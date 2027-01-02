#if defined(MINIMAP_BUILDING_PIPELINE) && MINIMAP_DEVELOPMENT_DIAGNOSTICS

// Reuses the shared PNG codec and publishes one diagnostic PNG through a sibling temporary file.
#include "DiagnosticPngExporter.h"

#include <MiniMapLib/Utilities/Image/PngCodec.h>
#include <MiniMapLib/Services/Log.h>

#include <windows.h>

#include <exception>
#include <limits>
#include <system_error>
#include <vector>

namespace MiniMapLib::Services::Map::Buildings::Cache
{
	/** Encodes, writes, closes and atomically publishes one RGBA8 diagnostic image. */
	bool DiagnosticPngExporter::Write(
		const std::filesystem::path& directory,
		const std::wstring& fileName,
		std::span<const std::uint8_t> rgba,
		std::uint32_t width,
		std::uint32_t height) noexcept
	{
		try
		{
			std::vector<std::uint8_t> png;
			if (MiniMapLib::Utilities::Image::PngCodec::Encode(rgba, width, height, png).Status !=
				MiniMapLib::Utilities::Image::PngCodec::ResultStatus::Complete || png.empty())
			{
				MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
					"Building diagnostic PNG export failed, operation = EncodePng, fileName = %ls",
					fileName.c_str());
				return false;
			}
			return PersistEncodedPng(directory, fileName, png);
		}
		catch (const std::exception& exception)
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building diagnostic PNG export failed, operation = EncodeOrPersistPng, fileName = %ls, reason = %s",
				fileName.c_str(), exception.what());
			return false;
		}
		catch (...)
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building diagnostic PNG export failed, operation = EncodeOrPersistPng, fileName = %ls, reason = unknown exception",
				fileName.c_str());
			return false;
		}
	}

	/** Creates the configured directory and atomically publishes the already encoded image. */
	bool DiagnosticPngExporter::PersistEncodedPng(
		const std::filesystem::path& directory,
		const std::wstring& fileName,
		std::span<const std::uint8_t> png)
	{
		std::error_code error;
		std::filesystem::create_directories(directory, error);
		if (error)
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building diagnostic PNG export failed, operation = CreateDirectories, fileName = %ls, filesystemError = %d, filesystemReason = %s",
				fileName.c_str(), error.value(), error.message().c_str());
			return false;
		}
		const std::filesystem::path destination = directory / std::filesystem::path(fileName).filename();
		const std::filesystem::path temporary(destination.wstring() + L".tmp");
		if (!WriteTemporaryFile(temporary, fileName, png))
		{
			return false;
		}
		if (MoveFileExW(temporary.c_str(), destination.c_str(),
			MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
		{
			return true;
		}
		const DWORD nativeError = GetLastError();
		RemoveTemporary(temporary);
		MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
			"Building diagnostic PNG export failed, operation = MoveFileEx, fileName = %ls, nativeError = %lu",
			fileName.c_str(), static_cast<unsigned long>(nativeError));
		return false;
	}

	/** Creates one temporary file and requires complete PNG bytes and successful close. */
	bool DiagnosticPngExporter::WriteTemporaryFile(
		const std::filesystem::path& temporary,
		const std::wstring& fileName,
		std::span<const std::uint8_t> png)
	{
		const HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr,
			CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building diagnostic PNG export failed, operation = CreateTemporaryFile, fileName = %ls, nativeError = %lu",
				fileName.c_str(), static_cast<unsigned long>(GetLastError()));
			return false;
		}
		DWORD written = 0;
		const BOOL writeSucceeded = png.size() <= (std::numeric_limits<DWORD>::max)() &&
			WriteFile(file, png.data(), static_cast<DWORD>(png.size()), &written, nullptr);
		const DWORD writeError = writeSucceeded ? ERROR_SUCCESS : GetLastError();
		const BOOL closeSucceeded = CloseHandle(file);
		const DWORD closeError = closeSucceeded ? ERROR_SUCCESS : GetLastError();
		if (writeSucceeded && written == png.size() && closeSucceeded)
		{
			return true;
		}
		MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
			"Building diagnostic PNG export failed, operation = WriteAndClose, fileName = %ls, writeError = %lu, expectedBytes = %llu, actualBytes = %lu, closeError = %lu",
			fileName.c_str(), static_cast<unsigned long>(writeError),
			static_cast<unsigned long long>(png.size()), static_cast<unsigned long>(written),
			static_cast<unsigned long>(closeError));
		RemoveTemporary(temporary);
		return false;
	}

	/** Removes a temporary file without replacing the original persistence failure. */
	void DiagnosticPngExporter::RemoveTemporary(const std::filesystem::path& temporary) noexcept
	{
		std::error_code error;
		std::filesystem::remove(temporary, error);
		if (error)
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"Building diagnostic PNG export cleanup failed, operation = RemoveTemporaryFile, filesystemError = %d, filesystemReason = %s",
				error.value(), error.message().c_str());
		}
	}
}

#endif
