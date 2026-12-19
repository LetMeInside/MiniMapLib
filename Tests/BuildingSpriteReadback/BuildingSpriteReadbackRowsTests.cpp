// Exercises the production RGBA16F row packer without an Unreal runtime.
#include <MiniMapLib/Services/Map/Buildings/Capture/BuildingSpriteReadbackPixelRows.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <vector>

class BuildingSpriteReadbackRowsTests final
{
	public:
	using PixelRows = MiniMapLib::Services::Map::Buildings::Capture::BuildingSpriteReadbackPixelRows;

	static bool Check(bool condition, const char* message)
	{
		if (!condition)
		{
			std::cerr << message << '\n';
		}
		return condition;
	}

	static void WritePixel(std::vector<std::uint8_t>& source, std::size_t row, std::size_t column,
		std::size_t pitchPixels)
	{
		const std::size_t offset = (row * pitchPixels + column) * 8u;
		for (std::size_t channel = 0; channel < 4; ++channel)
		{
			const std::uint16_t value = static_cast<std::uint16_t>(row * 1024u + column * 4u + channel);
			source[offset + channel * 2u] = static_cast<std::uint8_t>(value & 0xFFu);
			source[offset + channel * 2u + 1u] = static_cast<std::uint8_t>(value >> 8u);
		}
	}

	static std::uint16_t ExpectedPixel(std::size_t row, std::size_t column, std::size_t channel)
	{
		return static_cast<std::uint16_t>(row * 1024u + column * 4u + channel);
	}

	static bool VerifyPackedRows(std::int32_t pitchPixels)
	{
		const std::size_t bufferBytes = static_cast<std::size_t>(pitchPixels) * 256u * 8u;
		std::vector<std::uint8_t> source(bufferBytes, 0xA5u);
		for (std::size_t row = 0; row < 256; ++row)
		{
			for (std::size_t column = 0; column < 256; ++column)
			{
				WritePixel(source, row, column, static_cast<std::size_t>(pitchPixels));
			}
		}
		std::vector<std::uint16_t> output;
		if (!Check(PixelRows::CopyPackedRows(output, source.data(), pitchPixels, 256),
			"Expected valid pitched rows to copy."))
		{
			return false;
		}
		if (!Check(output.size() == 256u * 256u * 4u, "Packed output must contain exactly 256x256 RGBA16F words."))
		{
			return false;
		}
		if (!Check(output.size() * sizeof(std::uint16_t) == 256u * 256u * 8u,
			"Packed output must contain exactly 524288 bytes."))
		{
			return false;
		}
		for (const std::size_t row : {0u, 37u, 255u})
		{
			for (const std::size_t column : {0u, 113u, 255u})
			{
				for (std::size_t channel = 0; channel < 4; ++channel)
				{
					const std::size_t index = (row * 256u + column) * 4u + channel;
					if (!Check(output[index] == ExpectedPixel(row, column, channel),
						"Packed row, pixel, or channel order changed."))
					{
						return false;
					}
				}
			}
		}
		return true;
	}

	static bool VerifyInvalidDimensions()
	{
		std::vector<std::uint8_t> source(256u * 256u * 8u);
		std::vector<std::uint16_t> output;
		return Check(!PixelRows::CopyPackedRows(output, source.data(), 255, 256),
			"Insufficient row pitch must be rejected.") &&
			Check(!PixelRows::CopyPackedRows(output, source.data(), 256, 255),
				"Insufficient buffer height must be rejected.") &&
			Check(!PixelRows::CopyPackedRows(output, source.data(), 16385, 256),
				"Oversized row pitch must be rejected.") &&
			Check(!PixelRows::CopyPackedRows(output, source.data(), 256, 16385),
				"Oversized buffer height must be rejected.");
	}
private:
	/** The test harness owns no runtime state. */
	BuildingSpriteReadbackRowsTests() = delete;
};

int main()
{
	if (!BuildingSpriteReadbackRowsTests::VerifyPackedRows(256) ||
		!BuildingSpriteReadbackRowsTests::VerifyPackedRows(263) ||
		!BuildingSpriteReadbackRowsTests::VerifyInvalidDimensions())
	{
		return 1;
	}
	std::cout << "Building sprite row extraction|PASS\n";
	return 0;
}
