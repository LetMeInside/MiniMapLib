// Defines the internal development-only PNG export operation shared by Building diagnostics.
#pragma once

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

namespace MiniMapLib::Services::Map::Buildings::Cache
{
	/** Encodes and atomically publishes one diagnostic RGBA8 image without owning its pixels. */
	class DiagnosticPngExporter final
	{
	public:
		/** Writes one PNG beneath the supplied existing diagnostics directory.
		 * @param directory Existing configured Buildings diagnostics directory.
		 * @param fileName Caller-owned diagnostic filename without a directory component.
		 * @param rgba Row-major, straight-alpha RGBA8 source pixels; never modified or retained.
		 * @param width Source image width in pixels.
		 * @param height Source image height in pixels.
		 * @return True only after the complete encoded PNG is atomically published.
		 */
		static bool Write(
			const std::filesystem::path& directory,
			const std::wstring& fileName,
			std::span<const std::uint8_t> rgba,
			std::uint32_t width,
			std::uint32_t height) noexcept;

	private:
		/** Persists encoded PNG bytes through a sibling temporary and atomic replacement. */
		static bool PersistEncodedPng(
			const std::filesystem::path& directory,
			const std::wstring& fileName,
			std::span<const std::uint8_t> png);
		/** Creates, writes and closes one sibling temporary file. */
		static bool WriteTemporaryFile(
			const std::filesystem::path& temporary,
			const std::wstring& fileName,
			std::span<const std::uint8_t> png);
		/** Removes only the temporary file created by this export operation. */
		static void RemoveTemporary(const std::filesystem::path& temporary) noexcept;
	};
}

#endif
