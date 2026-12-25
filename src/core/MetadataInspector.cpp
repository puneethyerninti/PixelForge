#include "core/MetadataInspector.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>

namespace pixelforge::core {
namespace {

[[nodiscard]] uint16_t readBe16(std::span<const uint8_t> s, std::size_t offset) {
    return static_cast<uint16_t>((static_cast<uint16_t>(s[offset]) << 8U) |
                                 static_cast<uint16_t>(s[offset + 1]));
}

[[nodiscard]] uint16_t readLe16(std::span<const uint8_t> s, std::size_t offset) {
    return static_cast<uint16_t>(static_cast<uint16_t>(s[offset]) |
                                 (static_cast<uint16_t>(s[offset + 1]) << 8U));
}

[[nodiscard]] uint32_t readBe32(std::span<const uint8_t> s, std::size_t offset) {
    return (static_cast<uint32_t>(s[offset]) << 24U) |
           (static_cast<uint32_t>(s[offset + 1]) << 16U) |
           (static_cast<uint32_t>(s[offset + 2]) << 8U) |
           static_cast<uint32_t>(s[offset + 3]);
}

[[nodiscard]] uint32_t readLe32(std::span<const uint8_t> s, std::size_t offset) {
    return static_cast<uint32_t>(s[offset]) |
           (static_cast<uint32_t>(s[offset + 1]) << 8U) |
           (static_cast<uint32_t>(s[offset + 2]) << 16U) |
           (static_cast<uint32_t>(s[offset + 3]) << 24U);
}

void writeLe32(std::vector<uint8_t>& buf, std::size_t offset, uint32_t value) {
    buf[offset]     = static_cast<uint8_t>(value & 0xFFU);
    buf[offset + 1] = static_cast<uint8_t>((value >> 8U) & 0xFFU);
    buf[offset + 2] = static_cast<uint8_t>((value >> 16U) & 0xFFU);
    buf[offset + 3] = static_cast<uint8_t>((value >> 24U) & 0xFFU);
}

[[nodiscard]] bool startsWith(std::span<const uint8_t> data, std::string_view prefix) {
    if (data.size() < prefix.size()) {
        return false;
    }
    return std::memcmp(data.data(), prefix.data(), prefix.size()) == 0;
}

[[nodiscard]] bool isJpeg(std::span<const uint8_t> bytes) {
    return bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xD8;
}

[[nodiscard]] bool isPng(std::span<const uint8_t> bytes) {
    static constexpr std::array<uint8_t, 8> kPngSig = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A
    };
    return bytes.size() >= kPngSig.size() &&
           std::memcmp(bytes.data(), kPngSig.data(), kPngSig.size()) == 0;
}

[[nodiscard]] bool isWebP(std::span<const uint8_t> bytes) {
    return bytes.size() >= 12 &&
           std::memcmp(bytes.data(), "RIFF", 4) == 0 &&
           std::memcmp(bytes.data() + 8, "WEBP", 4) == 0;
}

void parseTiffExif(std::span<const uint8_t> tiff, ImageMetadataInfo& info) {
    if (tiff.size() < 8) {
        return;
    }

    bool littleEndian = false;
    if (tiff[0] == 'I' && tiff[1] == 'I') {
        littleEndian = true;
    } else if (tiff[0] == 'M' && tiff[1] == 'M') {
        littleEndian = false;
    } else {
        return;
    }

    auto u16 = [&](std::size_t off) -> uint16_t {
        return littleEndian ? readLe16(tiff, off) : readBe16(tiff, off);
    };
    auto u32 = [&](std::size_t off) -> uint32_t {
        return littleEndian ? readLe32(tiff, off) : readBe32(tiff, off);
    };

    if (u16(2) != 42) {
        return;
    }

    const uint32_t ifd0Offset = u32(4);
    if (ifd0Offset < 8 || static_cast<std::size_t>(ifd0Offset) + 2 > tiff.size()) {
        return;
    }

    const uint16_t entryCount = u16(ifd0Offset);
    std::size_t pos = static_cast<std::size_t>(ifd0Offset) + 2;

    for (uint16_t i = 0; i < entryCount && pos + 12 <= tiff.size(); ++i, pos += 12) {
        const uint16_t tag = u16(pos);
        const uint16_t type = u16(pos + 2);
        const uint32_t count = u32(pos + 4);

        if (tag == 0x0112 && type == 3 && count >= 1) {
            const uint16_t orient = u16(pos + 8);
            if (orient >= 1 && orient <= 8) {
                info.exifOrientation = static_cast<int>(orient);
            }
        } else if (tag == 0x8825) {
            info.hasGps = true;
        } else if (tag == 0x010F || tag == 0x0110 || tag == 0x0131 || tag == 0x0132) {
            info.hasCameraInfo = true;
        }
    }
}

ImageMetadataInfo inspectJpeg(std::span<const uint8_t> bytes) {
    ImageMetadataInfo info;
    std::size_t pos = 2;

    while (pos + 1 < bytes.size()) {
        while (pos < bytes.size() && bytes[pos] != 0xFF) {
            ++pos;
        }
        while (pos < bytes.size() && bytes[pos] == 0xFF) {
            ++pos;
        }
        if (pos >= bytes.size()) {
            break;
        }

        const uint8_t marker = bytes[pos++];
        if (marker == 0xD9 || marker == 0xDA) {
            break;
        }
        if (marker == 0x00 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) {
            continue;
        }
        if (pos + 2 > bytes.size()) {
            break;
        }

        const uint16_t segLen = readBe16(bytes, pos);
        if (segLen < 2 || pos + segLen > bytes.size()) {
            break;
        }

        const auto payload = bytes.subspan(pos + 2, segLen - 2);
        if (marker == 0xE1) {
            if (startsWith(payload, std::string_view("Exif\0\0", 6))) {
                info.hasExif = true;
                parseTiffExif(payload.subspan(6), info);
            } else if (startsWith(payload, "http://ns.adobe.com/xap/1.0/")) {
                info.hasXmp = true;
            }
        } else if (marker == 0xE2) {
            if (startsWith(payload, "ICC_PROFILE")) {
                info.hasIccProfile = true;
            }
        } else if (marker == 0xED) {
            info.hasXmp = true;
        } else if (marker == 0xFE) {
            info.hasTextComments = true;
        }

        pos += segLen;
    }

    return info;
}

ImageMetadataInfo inspectPng(std::span<const uint8_t> bytes) {
    ImageMetadataInfo info;
    std::size_t pos = 8;

    while (pos + 12 <= bytes.size()) {
        const uint32_t chunkLen = readBe32(bytes, pos);
        const auto typeSpan = bytes.subspan(pos + 4, 4);
        const std::string_view type(reinterpret_cast<const char*>(typeSpan.data()), 4);

        const std::size_t totalChunkBytes = 12ULL + static_cast<std::size_t>(chunkLen);
        if (pos + totalChunkBytes > bytes.size()) {
            break;
        }

        const auto payload = bytes.subspan(pos + 8, chunkLen);
        if (type == "eXIf") {
            info.hasExif = true;
            parseTiffExif(payload, info);
        } else if (type == "iCCP") {
            info.hasIccProfile = true;
        } else if (type == "tEXt" || type == "zTXt") {
            info.hasTextComments = true;
        } else if (type == "iTXt") {
            if (startsWith(payload, "XML:com.adobe.xmp")) {
                info.hasXmp = true;
            } else {
                info.hasTextComments = true;
            }
        } else if (type == "IEND") {
            break;
        }

        pos += totalChunkBytes;
    }

    return info;
}

ImageMetadataInfo inspectWebP(std::span<const uint8_t> bytes) {
    ImageMetadataInfo info;
    std::size_t pos = 12;

    while (pos + 8 <= bytes.size()) {
        const std::string_view fourcc(reinterpret_cast<const char*>(bytes.data() + pos), 4);
        const uint32_t chunkSize = readLe32(bytes, pos + 4);
        const std::size_t paddedSize = static_cast<std::size_t>(chunkSize) + (chunkSize & 1U);

        if (pos + 8 + chunkSize > bytes.size()) {
            break;
        }

        const auto payload = bytes.subspan(pos + 8, chunkSize);
        if (fourcc == "EXIF") {
            info.hasExif = true;
            if (startsWith(payload, std::string_view("Exif\0\0", 6))) {
                parseTiffExif(payload.subspan(6), info);
            } else {
                parseTiffExif(payload, info);
            }
        } else if (fourcc == "XMP ") {
            info.hasXmp = true;
        } else if (fourcc == "ICCP") {
            info.hasIccProfile = true;
        }

        pos += 8 + paddedSize;
    }

    return info;
}

std::vector<uint8_t> stripJpegMetadata(std::span<const uint8_t> bytes) {
    std::vector<uint8_t> out;
    out.reserve(bytes.size());
    out.push_back(0xFF);
    out.push_back(0xD8);

    std::size_t pos = 2;
    while (pos + 1 < bytes.size()) {
        while (pos < bytes.size() && bytes[pos] != 0xFF) {
            ++pos;
        }
        while (pos < bytes.size() && bytes[pos] == 0xFF) {
            ++pos;
        }
        if (pos >= bytes.size()) {
            break;
        }

        const uint8_t marker = bytes[pos++];
        if (marker == 0xDA) {
            out.push_back(0xFF);
            out.push_back(0xDA);
            out.insert(out.end(), bytes.begin() + static_cast<std::ptrdiff_t>(pos), bytes.end());
            return out;
        }
        if (marker == 0xD9) {
            out.push_back(0xFF);
            out.push_back(0xD9);
            return out;
        }
        if (marker == 0x00 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) {
            out.push_back(0xFF);
            out.push_back(marker);
            continue;
        }
        if (pos + 2 > bytes.size()) {
            break;
        }

        const uint16_t segLen = readBe16(bytes, pos);
        if (segLen < 2 || pos + segLen > bytes.size()) {
            break;
        }

        const auto payload = bytes.subspan(pos + 2, segLen - 2);
        bool dropSegment = false;
        if (marker == 0xE1 &&
            (startsWith(payload, std::string_view("Exif\0\0", 6)) ||
             startsWith(payload, "http://ns.adobe.com/xap/1.0/"))) {
            dropSegment = true;
        } else if (marker == 0xE2 && startsWith(payload, "ICC_PROFILE")) {
            dropSegment = true;
        } else if (marker == 0xED || marker == 0xFE) {
            dropSegment = true;
        }

        if (!dropSegment) {
            out.push_back(0xFF);
            out.push_back(marker);
            out.insert(out.end(),
                       bytes.begin() + static_cast<std::ptrdiff_t>(pos),
                       bytes.begin() + static_cast<std::ptrdiff_t>(pos + segLen));
        }
        pos += segLen;
    }

    return out;
}

std::vector<uint8_t> stripPngMetadata(std::span<const uint8_t> bytes) {
    std::vector<uint8_t> out;
    out.reserve(bytes.size());
    out.insert(out.end(), bytes.begin(), bytes.begin() + 8);

    std::size_t pos = 8;
    while (pos + 12 <= bytes.size()) {
        const uint32_t chunkLen = readBe32(bytes, pos);
        const std::string_view type(reinterpret_cast<const char*>(bytes.data() + pos + 4), 4);
        const std::size_t totalChunkBytes = 12ULL + static_cast<std::size_t>(chunkLen);
        if (pos + totalChunkBytes > bytes.size()) {
            break;
        }

        const bool drop = (type == "eXIf" || type == "tEXt" || type == "zTXt" ||
                           type == "iTXt" || type == "iCCP");
        if (!drop) {
            out.insert(out.end(),
                       bytes.begin() + static_cast<std::ptrdiff_t>(pos),
                       bytes.begin() + static_cast<std::ptrdiff_t>(pos + totalChunkBytes));
        }
        pos += totalChunkBytes;
        if (type == "IEND") {
            break;
        }
    }
    return out;
}

std::vector<uint8_t> stripWebPMetadata(std::span<const uint8_t> bytes) {
    std::vector<uint8_t> out;
    out.reserve(bytes.size());
    out.insert(out.end(), bytes.begin(), bytes.begin() + 12);

    std::size_t pos = 12;
    while (pos + 8 <= bytes.size()) {
        const std::string_view fourcc(reinterpret_cast<const char*>(bytes.data() + pos), 4);
        const uint32_t chunkSize = readLe32(bytes, pos + 4);
        const std::size_t paddedSize = static_cast<std::size_t>(chunkSize) + (chunkSize & 1U);
        const std::size_t totalBytes = 8 + paddedSize;

        if (pos + 8 + chunkSize > bytes.size()) {
            break;
        }

        const std::size_t copyEnd = std::min(bytes.size(), pos + totalBytes);
        const bool drop = (fourcc == "EXIF" || fourcc == "XMP " || fourcc == "ICCP");
        if (!drop) {
            out.insert(out.end(),
                       bytes.begin() + static_cast<std::ptrdiff_t>(pos),
                       bytes.begin() + static_cast<std::ptrdiff_t>(copyEnd));
        }
        pos += totalBytes;
    }

    if (out.size() >= 8) {
        writeLe32(out, 4, static_cast<uint32_t>(out.size() - 8));
    }
    return out;
}

std::vector<uint8_t> preserveJpegMetadata(std::span<const uint8_t> source,
                                          std::span<const uint8_t> target,
                                          bool copyExifAndXmp) {
    std::vector<uint8_t> collected;
    std::size_t pos = 2;

    while (pos + 1 < source.size()) {
        while (pos < source.size() && source[pos] != 0xFF) ++pos;
        while (pos < source.size() && source[pos] == 0xFF) ++pos;
        if (pos >= source.size()) break;

        const uint8_t marker = source[pos++];
        if (marker == 0xD9 || marker == 0xDA) break;
        if (marker == 0x00 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) continue;
        if (pos + 2 > source.size()) break;

        const uint16_t segLen = readBe16(source, pos);
        if (segLen < 2 || pos + segLen > source.size()) break;

        const auto payload = source.subspan(pos + 2, segLen - 2);
        const bool isIcc = (marker == 0xE2 && startsWith(payload, "ICC_PROFILE"));
        const bool isMeta =
            (marker == 0xE1 &&
             (startsWith(payload, std::string_view("Exif\0\0", 6)) ||
              startsWith(payload, "http://ns.adobe.com/xap/1.0/"))) ||
            marker == 0xED || marker == 0xFE;

        if (isIcc || (copyExifAndXmp && isMeta)) {
            collected.push_back(0xFF);
            collected.push_back(marker);
            collected.insert(collected.end(),
                             source.begin() + static_cast<std::ptrdiff_t>(pos),
                             source.begin() + static_cast<std::ptrdiff_t>(pos + segLen));
        }
        pos += segLen;
    }

    if (collected.empty()) {
        return {target.begin(), target.end()};
    }

    // Insert after SOI (0xFF 0xD8), or after APP0 JFIF if present
    std::size_t insertPos = 2;
    if (target.size() >= 6 && target[2] == 0xFF && target[3] == 0xE0) {
        const uint16_t app0Len = readBe16(target, 4);
        if (4 + app0Len <= target.size()) {
            insertPos = 4 + app0Len;
        }
    }

    std::vector<uint8_t> out;
    out.reserve(target.size() + collected.size());
    out.insert(out.end(), target.begin(), target.begin() + static_cast<std::ptrdiff_t>(insertPos));
    out.insert(out.end(), collected.begin(), collected.end());
    out.insert(out.end(), target.begin() + static_cast<std::ptrdiff_t>(insertPos), target.end());
    return out;
}

std::vector<uint8_t> preservePngMetadata(std::span<const uint8_t> source,
                                         std::span<const uint8_t> target,
                                         bool copyExifAndXmp) {
    std::vector<uint8_t> collected;
    std::size_t pos = 8;

    while (pos + 12 <= source.size()) {
        const uint32_t chunkLen = readBe32(source, pos);
        const std::string_view type(reinterpret_cast<const char*>(source.data() + pos + 4), 4);
        const std::size_t totalChunkBytes = 12ULL + static_cast<std::size_t>(chunkLen);
        if (pos + totalChunkBytes > source.size()) break;

        const bool isIcc = (type == "iCCP");
        const bool isMeta = (type == "eXIf" || type == "tEXt" || type == "zTXt" || type == "iTXt");
        if (isIcc || (copyExifAndXmp && isMeta)) {
            collected.insert(collected.end(),
                             source.begin() + static_cast<std::ptrdiff_t>(pos),
                             source.begin() + static_cast<std::ptrdiff_t>(pos + totalChunkBytes));
        }
        pos += totalChunkBytes;
        if (type == "IEND") break;
    }

    if (collected.empty() || target.size() < 33) {
        return {target.begin(), target.end()};
    }

    // Insert right after IHDR (8-byte sig + 25-byte IHDR)
    const uint32_t ihdrLen = readBe32(target, 8);
    const std::size_t insertPos = std::min(target.size(), 8ULL + 12ULL + ihdrLen);

    std::vector<uint8_t> out;
    out.reserve(target.size() + collected.size());
    out.insert(out.end(), target.begin(), target.begin() + static_cast<std::ptrdiff_t>(insertPos));
    out.insert(out.end(), collected.begin(), collected.end());
    out.insert(out.end(), target.begin() + static_cast<std::ptrdiff_t>(insertPos), target.end());
    return out;
}

} // namespace

ImageMetadataInfo MetadataInspector::inspect(std::span<const uint8_t> bytes) {
    if (isJpeg(bytes)) {
        return inspectJpeg(bytes);
    }
    if (isPng(bytes)) {
        return inspectPng(bytes);
    }
    if (isWebP(bytes)) {
        return inspectWebP(bytes);
    }
    return {};
}

std::vector<uint8_t> MetadataInspector::stripMetadataChunks(std::span<const uint8_t> bytes) {
    if (isJpeg(bytes)) {
        return stripJpegMetadata(bytes);
    }
    if (isPng(bytes)) {
        return stripPngMetadata(bytes);
    }
    if (isWebP(bytes)) {
        return stripWebPMetadata(bytes);
    }
    return {bytes.begin(), bytes.end()};
}

std::vector<uint8_t> MetadataInspector::preserveMetadataChunks(
    std::span<const uint8_t> sourceBytes,
    std::span<const uint8_t> targetBytes,
    bool copyExifAndXmp) {

    if (isJpeg(sourceBytes) && isJpeg(targetBytes)) {
        return preserveJpegMetadata(sourceBytes, targetBytes, copyExifAndXmp);
    }
    if (isPng(sourceBytes) && isPng(targetBytes)) {
        return preservePngMetadata(sourceBytes, targetBytes, copyExifAndXmp);
    }
    return {targetBytes.begin(), targetBytes.end()};
}

} // namespace pixelforge::core
