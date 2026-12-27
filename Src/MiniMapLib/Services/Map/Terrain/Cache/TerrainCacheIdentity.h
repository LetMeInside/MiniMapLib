// Defines complete, provider-neutral evidence for one privately persisted terrain page.
#pragma once
#include "../TerrainImage.h"
#include "../TerrainPageIdentity.h"

namespace MiniMapLib::Services::Map::Terrain::Cache
{
    /** Value-only page identity; contains no provider capability, native pointer or request lifetime. */
    struct TerrainCacheIdentity final
    {
        static constexpr std::uint32_t TileDimension = TerrainImage::ChunkDimension;
        static constexpr std::uint64_t TileBytes = TileDimension / 4u * (TileDimension / 4u) * 8u;

        TerrainImage::Identity Source;
        std::string Locator;
        std::uint32_t Width = 0;
        std::uint32_t Height = 0;
        TerrainImage::Encoding Encoding = TerrainImage::Encoding::Bc1;
        bool SRgb = false;
        TerrainImage::Registration Registration;
        TerrainPageIdentity Page;

        /** Checks every identity requirement and optionally appends all independent failures. */
        bool IsValid() const noexcept
        {
            return Validate(nullptr);
        }

        /** Appends every independently testable field violation without allocating for Boolean-only queries.
         * @param failures Receives all invalid source, locator, registration, encoding, dimension and payload requirements.
         * @return True when the identity is representable by the current tiled Terrain cache contract.
         */
        bool Validate(std::string* failures) const
        {
            bool valid = true;
            if (!ValidateStringFields(failures)) valid = false;
            if (!Registration.Validate(failures)) valid = false;
            if (!ValidateEncoding(failures)) valid = false;
            if (!ValidateDimensions(failures)) valid = false;
            return valid;
        }

        /** Returns the logical grid count for validated cache dimensions. */
        std::size_t GetTileCount() const noexcept
        {
            return static_cast<std::size_t>(Width / TileDimension) * (Height / TileDimension);
        }

        /** Matches immutable image metadata to this record's source identity. */
        bool MatchesImage(const TerrainImage& image) const noexcept
        {
            const auto& placement = image.GetRegistration();
            return Source == image.GetIdentity() && Width == image.GetWidthPixels() &&
                Height == image.GetHeightPixels() && Encoding == image.GetEncoding() &&
                SRgb == image.IsSRgb() && Registration.Origin.X == placement.Origin.X &&
                Registration.Origin.Y == placement.Origin.Y && Registration.U.X == placement.U.X &&
                Registration.U.Y == placement.U.Y && Registration.V.X == placement.V.X &&
                Registration.V.Y == placement.V.Y;
        }

        /** Returns the exact packed byte count for one 256-square tile. */
        std::uint64_t GetTileBytes() const noexcept
        {
            return Encoding == TerrainImage::Encoding::Rgba8
                ? static_cast<std::uint64_t>(TileDimension) * TileDimension * 4u : TileBytes;
        }

    private:
        /** Appends one diagnostic while preserving existing caller text. */
        static void AppendFailure(std::string* failures, const std::string& failure)
        {
            if (!failures) return;
            if (!failures->empty()) failures->append("; ");
            failures->append(failure);
        }

        /** Checks source, revision and locator independently. */
        bool ValidateStringFields(std::string* failures) const
        {
            bool valid = true;
            if (Source.SourceId.empty())
            {
                valid = false;
                if (failures) AppendFailure(failures, "sourceId is empty, expected = nonempty");
            }
            if (Source.ContentRevision.empty())
            {
                valid = false;
                if (failures) AppendFailure(failures, "contentRevision is empty, expected = nonempty");
            }
            if (Locator.empty())
            {
                valid = false;
                if (failures) AppendFailure(failures, "locator is empty, expected = nonempty");
            }
            return valid;
        }

        /** Reports unsupported encoded byte representation without suppressing dimensions. */
        bool ValidateEncoding(std::string* failures) const
        {
            if (Encoding == TerrainImage::Encoding::Bc1 || Encoding == TerrainImage::Encoding::Rgba8)
            {
                return true;
            }
            if (failures)
            {
                AppendFailure(failures, "encoding = " + std::to_string(static_cast<std::uint32_t>(Encoding)) +
                    ", expected = BC1 or RGBA8");
            }
            return false;
        }

        /** Checks both tile axes and independently meaningful encoded payload size. */
        bool ValidateDimensions(std::string* failures) const
        {
            bool valid = ValidateDimension("width", Width, failures);
            if (!ValidateDimension("height", Height, failures)) valid = false;
            const bool dimensionsAligned = Width > 0 && Height > 0 &&
                Width % TileDimension == 0 && Height % TileDimension == 0;
            const bool supportedEncoding = Encoding == TerrainImage::Encoding::Bc1 ||
                Encoding == TerrainImage::Encoding::Rgba8;
            if (dimensionsAligned && supportedEncoding &&
                !TerrainImage::CalculateByteCount(Width, Height, Encoding))
            {
                valid = false;
                if (failures)
                {
                    AppendFailure(failures, "width = " + std::to_string(Width) +
                        ", height = " + std::to_string(Height) + ", encoding = " +
                        std::to_string(static_cast<std::uint32_t>(Encoding)) +
                        ", exceeds or overflows maximumPayloadBytes = " +
                        std::to_string(TerrainImage::MaximumPayloadBytes));
                }
            }
            return valid;
        }

        /** Enforces positive tile multiples for one dimension and reports its actual value. */
        static bool ValidateDimension(const char* name, std::uint32_t value, std::string* failures)
        {
            if (value > 0 && value % TileDimension == 0) return true;
            if (failures)
            {
                const std::string reason = value == 0 ? "positive tile multiple" :
                    "multiple of tileDimension = " + std::to_string(TileDimension);
                AppendFailure(failures, std::string(name) + " = " + std::to_string(value) +
                    ", expected = " + reason);
            }
            return false;
        }
    };
}
