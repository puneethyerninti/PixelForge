#pragma once

#include "core/Types.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace pixelforge::core {

/// Inspects encoded image byte buffers (JPEG, PNG, WebP) for embedded metadata
/// chunks (EXIF, XMP, ICC profiles, text comments) without modifying pixels.
class MetadataInspector {
public:
    [[nodiscard]] static ImageMetadataInfo inspect(std::span<const uint8_t> bytes);

    /// Removes known metadata segments (EXIF, XMP, ICC, comments) from encoded
    /// JPEG, PNG, or WebP byte streams if any codec left them behind.
    [[nodiscard]] static std::vector<uint8_t> stripMetadataChunks(std::span<const uint8_t> bytes);

    /// Copies metadata segments (EXIF/XMP/ICC/Text) from sourceBytes into targetBytes
    /// when both share the same container format. If copyExifAndXmp is false, only
    /// color profile (ICC) segments are preserved.
    [[nodiscard]] static std::vector<uint8_t> preserveMetadataChunks(
        std::span<const uint8_t> sourceBytes,
        std::span<const uint8_t> targetBytes,
        bool copyExifAndXmp);
};

} // namespace pixelforge::core
