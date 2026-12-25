#include "core/Types.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>

namespace pixelforge::core {

std::string ImageMetadataInfo::summary() const {
    std::vector<std::string> parts;
    if (hasExif) parts.emplace_back("EXIF");
    if (hasGps) parts.emplace_back("GPS");
    if (hasCameraInfo) parts.emplace_back("Device/Camera");
    if (hasXmp) parts.emplace_back("XMP");
    if (hasIccProfile) parts.emplace_back("ICC");
    if (hasTextComments) parts.emplace_back("Text");

    if (parts.empty()) {
        return "None";
    }

    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out += ", ";
        out += parts[i];
    }
    return out;
}

std::string ImageMetadataInfo::privacySummary() const {
    std::vector<std::string> risks;
    if (hasGps) risks.emplace_back("GPS Location");
    if (hasCameraInfo) risks.emplace_back("Camera/Software");
    if (hasXmp) risks.emplace_back("XMP Tags");
    if (hasTextComments) risks.emplace_back("Embedded Text");

    if (risks.empty()) {
        return hasExif ? "Low (Basic EXIF only)" : "Clean (No sensitive tags)";
    }

    std::string out;
    for (std::size_t i = 0; i < risks.size(); ++i) {
        if (i > 0) out += ", ";
        out += risks[i];
    }
    return out;
}

std::string formatToString(ImageFormat fmt) {
    switch (fmt) {
        case ImageFormat::Original: return "Original";
        case ImageFormat::Jpeg:     return "JPEG";
        case ImageFormat::Png:      return "PNG";
        case ImageFormat::WebP:     return "WebP";
    }
    return "Unknown";
}

std::string extensionForFormat(ImageFormat fmt) {
    switch (fmt) {
        case ImageFormat::Jpeg: return ".jpg";
        case ImageFormat::Png:  return ".png";
        case ImageFormat::WebP: return ".webp";
        case ImageFormat::Original:
        default:                return ".png";
    }
}

ImageFormat detectFormatFromExtension(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });

    if (ext == ".jpg" || ext == ".jpeg" || ext == ".jpe") {
        return ImageFormat::Jpeg;
    }
    if (ext == ".png") {
        return ImageFormat::Png;
    }
    if (ext == ".webp") {
        return ImageFormat::WebP;
    }
    return ImageFormat::Original;
}

std::optional<ImageFormat> detectFormatFromBytes(const std::vector<uint8_t>& bytes) {
    if (bytes.size() >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF) {
        return ImageFormat::Jpeg;
    }
    if (bytes.size() >= 8 &&
        bytes[0] == 0x89 && bytes[1] == 0x50 && bytes[2] == 0x4E && bytes[3] == 0x47 &&
        bytes[4] == 0x0D && bytes[5] == 0x0A && bytes[6] == 0x1A && bytes[7] == 0x0A) {
        return ImageFormat::Png;
    }
    if (bytes.size() >= 12 &&
        bytes[0] == 'R' && bytes[1] == 'I' && bytes[2] == 'F' && bytes[3] == 'F' &&
        bytes[8] == 'W' && bytes[9] == 'E' && bytes[10] == 'B' && bytes[11] == 'P') {
        return ImageFormat::WebP;
    }
    return std::nullopt;
}

std::string formatBytesHuman(std::uint64_t bytes) {
    static constexpr std::array<const char*, 4> kUnits = {"B", "KB", "MB", "GB"};
    double value = static_cast<double>(bytes);
    std::size_t unitIndex = 0;

    while (value >= 1024.0 && unitIndex + 1 < kUnits.size()) {
        value /= 1024.0;
        ++unitIndex;
    }

    char buffer[64]{};
    if (unitIndex == 0) {
        std::snprintf(buffer, sizeof(buffer), "%llu %s",
                      static_cast<unsigned long long>(bytes), kUnits[unitIndex]);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%.2f %s", value, kUnits[unitIndex]);
    }
    return std::string(buffer);
}

} // namespace pixelforge::core
