// Defines authored Building geometry values accepted from game-specific providers.
#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace MiniMapLib::Services::Map::Buildings::Visuals
{
	/** Holds source-image dimensions used to validate projected starts and map pixels to world space. */
	struct SpriteSourceSize
	{
		std::uint32_t Width = 0;
		std::uint32_t Height = 0;
	};
	/** Holds the 3D position, signed scale, and quaternion rotation of one sprite placement. */
	struct SpritePlacement
	{
		std::array<double, 3> Position{};
		std::array<double, 3> SignedScale{};
		std::array<double, 4> Rotation{};
	};
	/** Holds capture-space bounds used to map sprite pixels into world space. */
	struct SpriteCaptureBounds
	{
		std::array<double, 3> Minimum{};
		std::array<double, 3> Maximum{};
	};
	/** Holds half-open output-image edges mapped into original capture-pixel coordinates. */
	struct SpriteProjectionRectangle
	{
		double Left = 0.0;
		double Top = 0.0;
		double Right = 0.0;
		double Bottom = 0.0;
	};
	/** Stores the four world-space sprite corners in top-left, top-right, bottom-right, bottom-left order. */
	struct SpriteWorldQuad
	{
		std::array<std::array<double, 3>, 4> Corners{};
	};
	/** Represents supported neutral keyed semantics or an explicit unrecognized-mode marker. */
	enum class KeyedSplineInterpolation : std::uint8_t
	{
		Linear,
		Constant,
		Cubic,
		Unsupported
	};
	/** Supplies one neutral XYZ key with endpoint derivatives and its outgoing interpolation rule. */
	struct KeyedSplinePoint
	{
		double Key = 0.0;
		std::array<double, 3> Position{};
		std::array<double, 3> ArriveTangent{};
		std::array<double, 3> LeaveTangent{};
		KeyedSplineInterpolation Interpolation = KeyedSplineInterpolation::Linear;
	};
	/** Borrows an ordered keyed curve for one conversion call and records loop state explicitly. */
	struct KeyedSplineCurve
	{
		std::span<const KeyedSplinePoint> Points;
		bool IsLooped = false;
	};
}
