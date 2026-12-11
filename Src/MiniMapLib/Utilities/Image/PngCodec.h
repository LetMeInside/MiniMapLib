// General-purpose PNG encoding and decoding over straight RGBA8 pixel buffers.
#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace MiniMapLib::Utilities::Image
{
	/** Converts PNG byte sequences and straight RGBA8 images using the platform codec. */
	class PngCodec final
	{
	public:
		/** Distinguishes malformed inputs from an unavailable codec or platform operation. */
		enum class ResultStatus { Complete, Invalid, Unavailable };

		/** Carries the original signed 32-bit HRESULT value without exposing Windows types. */
		struct Result
		{
			ResultStatus Status = ResultStatus::Invalid;
			std::int32_t Error = 0;
		};

		/** Decodes one PNG to exact-size straight RGBA8 pixels. Output is unchanged on failure. */
		static Result Decode(std::span<const std::uint8_t> png, std::uint32_t expectedWidth,
			std::uint32_t expectedHeight, std::vector<std::uint8_t>& rgba);

		/** Encodes straight RGBA8 pixels without mutating the caller's source allocation. */
		static Result Encode(std::span<const std::uint8_t> rgba, std::uint32_t width,
			std::uint32_t height, std::vector<std::uint8_t>& png);
	};
}
