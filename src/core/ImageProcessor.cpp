#include "core/ImageProcessor.hpp"

#include "core/AiEngine.hpp"
#include "core/MetadataInspector.hpp"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/photo.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <system_error>

namespace pixelforge::core {
namespace {

[[nodiscard]] int toOpenCvInterpolation(InterpolationMethod method) {
    switch (method) {
        case InterpolationMethod::Nearest:  return cv::INTER_NEAREST;
        case InterpolationMethod::Bilinear: return cv::INTER_LINEAR;
        case InterpolationMethod::Bicubic:  return cv::INTER_CUBIC;
        case InterpolationMethod::Area:     return cv::INTER_AREA;
        case InterpolationMethod::Lanczos4: return cv::INTER_LANCZOS4;
    }
    return cv::INTER_LANCZOS4;
}

[[nodiscard]] Result<std::vector<uint8_t>> readFileBytes(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || !std::filesystem::is_regular_file(path, ec)) {
        return Result<std::vector<uint8_t>>::fail(
            ErrorCode::FileNotFound,
            "Input file does not exist or is not a regular file: " + path.string());
    }

    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        return Result<std::vector<uint8_t>>::fail(
            ErrorCode::IoError,
            "Failed to open input file for reading: " + path.string());
    }

    const std::streamsize size = file.tellg();
    if (size <= 0) {
        return Result<std::vector<uint8_t>>::fail(
            ErrorCode::InvalidImage,
            "Input file is empty: " + path.string());
    }

    std::vector<uint8_t> buffer(static_cast<std::size_t>(size));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(buffer.data()), size)) {
        return Result<std::vector<uint8_t>>::fail(
            ErrorCode::IoError,
            "Failed to read bytes from file: " + path.string());
    }

    return Result<std::vector<uint8_t>>::ok(std::move(buffer));
}

[[nodiscard]] cv::Mat normalizeTo8Bit(const cv::Mat& input) {
    if (input.depth() == CV_8U) {
        return input;
    }
    cv::Mat normalized;
    if (input.depth() == CV_16U) {
        input.convertTo(normalized, CV_8U, 1.0 / 256.0);
    } else if (input.depth() == CV_32F || input.depth() == CV_64F) {
        input.convertTo(normalized, CV_8U, 255.0);
    } else {
        input.convertTo(normalized, CV_8U);
    }
    return normalized;
}

[[nodiscard]] cv::Mat applyExifOrientation(const cv::Mat& img, int orientation, bool& baked) {
    baked = false;
    if (orientation <= 1 || orientation > 8 || img.empty()) {
        return img;
    }

    cv::Mat out;
    switch (orientation) {
        case 2:
            cv::flip(img, out, 1);
            break;
        case 3:
            cv::rotate(img, out, cv::ROTATE_180);
            break;
        case 4:
            cv::flip(img, out, 0);
            break;
        case 5:
            cv::transpose(img, out);
            break;
        case 6:
            cv::rotate(img, out, cv::ROTATE_90_CLOCKWISE);
            break;
        case 7:
            cv::rotate(img, out, cv::ROTATE_90_CLOCKWISE);
            cv::flip(out, out, 0);
            break;
        case 8:
            cv::rotate(img, out, cv::ROTATE_90_COUNTERCLOCKWISE);
            break;
        default:
            return img;
    }
    baked = true;
    return out;
}

[[nodiscard]] cv::Mat flattenAlphaOnWhite(const cv::Mat& bgra) {
    if (bgra.channels() != 4) {
        if (bgra.channels() == 1) {
            cv::Mat bgr;
            cv::cvtColor(bgra, bgr, cv::COLOR_GRAY2BGR);
            return bgr;
        }
        return bgra;
    }

    cv::Mat bgr(bgra.rows, bgra.cols, CV_8UC3);
    for (int y = 0; y < bgra.rows; ++y) {
        const auto* srcRow = bgra.ptr<cv::Vec4b>(y);
        auto* dstRow = bgr.ptr<cv::Vec3b>(y);
        for (int x = 0; x < bgra.cols; ++x) {
            const uint32_t alpha = srcRow[x][3];
            const uint32_t invAlpha = 255U - alpha;
            dstRow[x][0] = static_cast<uint8_t>((srcRow[x][0] * alpha + 255U * invAlpha) / 255U);
            dstRow[x][1] = static_cast<uint8_t>((srcRow[x][1] * alpha + 255U * invAlpha) / 255U);
            dstRow[x][2] = static_cast<uint8_t>((srcRow[x][2] * alpha + 255U * invAlpha) / 255U);
        }
    }
    return bgr;
}

[[nodiscard]] cv::Mat applyCanvasPadding(const cv::Mat& img, const CanvasPadOptions& opts) {
    if (!opts.enabled || img.empty()) {
        return img;
    }

    cv::Mat src = img;
    if (src.channels() == 1) {
        cv::cvtColor(src, src, cv::COLOR_GRAY2BGR);
    }

    const int aspectW = std::max(1, opts.aspectWidth);
    const int aspectH = std::max(1, opts.aspectHeight);
    const double targetRatio = static_cast<double>(aspectW) / static_cast<double>(aspectH);
    const double padFraction = std::clamp(opts.paddingPercent, 0, 30) / 100.0;
    const double usableScale = std::max(0.2, 1.0 - 2.0 * padFraction);

    const double minCanvasW = static_cast<double>(src.cols) / usableScale;
    const double minCanvasH = static_cast<double>(src.rows) / usableScale;

    int canvasW = 0;
    int canvasH = 0;
    if (minCanvasW / minCanvasH > targetRatio) {
        canvasW = std::max(1, static_cast<int>(std::lround(minCanvasW)));
        canvasH = std::max(1, static_cast<int>(std::lround(canvasW / targetRatio)));
    } else {
        canvasH = std::max(1, static_cast<int>(std::lround(minCanvasH)));
        canvasW = std::max(1, static_cast<int>(std::lround(canvasH * targetRatio)));
    }

    cv::Mat canvas;
    if (opts.backgroundMode == PadBackgroundMode::BlurredPhoto) {
        // Cover-scale source to fill canvas, blur heavily, and slightly dim
        const double coverScale = std::max(
            static_cast<double>(canvasW) / src.cols,
            static_cast<double>(canvasH) / src.rows);
        const int coverW = std::max(canvasW, static_cast<int>(std::ceil(src.cols * coverScale)));
        const int coverH = std::max(canvasH, static_cast<int>(std::ceil(src.rows * coverScale)));

        cv::Mat expanded;
        cv::resize(src, expanded, cv::Size(coverW, coverH), 0, 0, cv::INTER_LINEAR);

        const int cx = std::max(0, (coverW - canvasW) / 2);
        const int cy = std::max(0, (coverH - canvasH) / 2);
        canvas = expanded(cv::Rect(cx, cy, canvasW, canvasH)).clone();

        int ksize = std::max(21, (std::min(canvasW, canvasH) / 12) | 1);
        if (ksize % 2 == 0) ++ksize;
        cv::GaussianBlur(canvas, canvas, cv::Size(ksize, ksize), 0.0);

        if (canvas.channels() == 4) {
            for (int y = 0; y < canvas.rows; ++y) {
                auto* row = canvas.ptr<cv::Vec4b>(y);
                for (int x = 0; x < canvas.cols; ++x) {
                    row[x][0] = static_cast<uint8_t>(row[x][0] * 0.72);
                    row[x][1] = static_cast<uint8_t>(row[x][1] * 0.72);
                    row[x][2] = static_cast<uint8_t>(row[x][2] * 0.72);
                    row[x][3] = 255;
                }
            }
        } else {
            canvas.convertTo(canvas, -1, 0.72, 0.0);
        }
    } else {
        const cv::Scalar fill = (src.channels() == 4)
            ? cv::Scalar(opts.bgB, opts.bgG, opts.bgR, 255)
            : cv::Scalar(opts.bgB, opts.bgG, opts.bgR);
        canvas = cv::Mat(canvasH, canvasW, src.type(), fill);
    }

    const int offsetX = std::max(0, (canvasW - src.cols) / 2);
    const int offsetY = std::max(0, (canvasH - src.rows) / 2);
    const int copyW = std::min(src.cols, canvasW - offsetX);
    const int copyH = std::min(src.rows, canvasH - offsetY);

    cv::Mat roi = canvas(cv::Rect(offsetX, offsetY, copyW, copyH));
    cv::Mat srcCrop = src(cv::Rect(0, 0, copyW, copyH));

    if (srcCrop.channels() == 4 && canvas.channels() == 4) {
        // Alpha-blend transparent foreground onto canvas
        for (int y = 0; y < copyH; ++y) {
            const auto* fg = srcCrop.ptr<cv::Vec4b>(y);
            auto* bg = roi.ptr<cv::Vec4b>(y);
            for (int x = 0; x < copyW; ++x) {
                const uint32_t a = fg[x][3];
                const uint32_t inv = 255U - a;
                bg[x][0] = static_cast<uint8_t>((fg[x][0] * a + bg[x][0] * inv) / 255U);
                bg[x][1] = static_cast<uint8_t>((fg[x][1] * a + bg[x][1] * inv) / 255U);
                bg[x][2] = static_cast<uint8_t>((fg[x][2] * a + bg[x][2] * inv) / 255U);
                bg[x][3] = 255;
            }
        }
    } else {
        srcCrop.copyTo(roi);
    }

    return canvas;
}

[[nodiscard]] std::string normalizeWatermarkText(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(raw[i]);
        if (ch < 0x80U) {
            out.push_back(static_cast<char>(ch));
        } else if (ch == 0xC2U && i + 1 < raw.size()) {
            const unsigned char next = static_cast<unsigned char>(raw[i + 1]);
            if (next == 0xA9U) { // ©
                out += "(c)";
                ++i;
            } else if (next == 0xAEU) { // ®
                out += "(R)";
                ++i;
            }
        } else if (ch == 0xE2U && i + 2 < raw.size()) {
            const unsigned char b1 = static_cast<unsigned char>(raw[i + 1]);
            const unsigned char b2 = static_cast<unsigned char>(raw[i + 2]);
            if (b1 == 0x84U && b2 == 0xA2U) { // ™
                out += "(TM)";
                i += 2;
            } else if (b1 == 0x80U && (b2 == 0x93U || b2 == 0x94U)) { // – or —
                out.push_back('-');
                i += 2;
            } else if (b1 == 0x80U && (b2 == 0x98U || b2 == 0x99U)) { // ‘ or ’
                out.push_back('\'');
                i += 2;
            } else if (b1 == 0x80U && (b2 == 0x9CU || b2 == 0x9DU)) { // “ or ”
                out.push_back('"');
                i += 2;
            }
        }
    }
    return out;
}

[[nodiscard]] cv::Mat applyWatermark(const cv::Mat& img, const WatermarkOptions& opts) {
    if (!opts.enabled || img.empty()) {
        return img;
    }

    const bool wantText = (opts.mode == WatermarkMode::Text || opts.mode == WatermarkMode::TextAndLogo);
    const bool wantLogo = (opts.mode == WatermarkMode::ImageLogo || opts.mode == WatermarkMode::TextAndLogo);
    const std::string displayText = wantText ? normalizeWatermarkText(opts.text) : std::string{};

    cv::Mat logoMat;
    if (wantLogo && !opts.logoPath.empty()) {
        std::error_code ec;
        const std::filesystem::path lp(
            reinterpret_cast<const char8_t*>(opts.logoPath.data()),
            reinterpret_cast<const char8_t*>(opts.logoPath.data() + opts.logoPath.size()));
        if (std::filesystem::exists(lp, ec)) {
            std::ifstream lf(lp, std::ios::binary | std::ios::ate);
            if (lf) {
                const auto sz = lf.tellg();
                if (sz > 0 && sz < 32 * 1024 * 1024) {
                    std::vector<uint8_t> buf(static_cast<std::size_t>(sz));
                    lf.seekg(0);
                    lf.read(reinterpret_cast<char*>(buf.data()), sz);
                    logoMat = cv::imdecode(buf, cv::IMREAD_UNCHANGED);
                }
            }
        }
    }

    if (displayText.empty() && logoMat.empty()) {
        return img;
    }

    cv::Mat base = img.clone();
    if (base.channels() == 1) {
        cv::cvtColor(base, base, cv::COLOR_GRAY2BGR);
    }

    cv::Mat overlay;
    if (base.channels() == 4) {
        cv::cvtColor(base, overlay, cv::COLOR_BGRA2BGR);
    } else {
        overlay = base.clone();
    }

    const int minDim = std::min(overlay.cols, overlay.rows);
    const int margin = std::max(12, static_cast<int>(std::lround(minDim * 0.03)));
    const double globalAlpha = std::clamp(opts.opacity, 0.05, 1.0);

    // 1. Optional Image/PNG Logo Watermark
    if (!logoMat.empty()) {
        const int targetLogoW = std::max(16, static_cast<int>(
            std::lround(minDim * std::clamp(opts.logoScalePercent, 3.0, 40.0) / 100.0)));
        const double aspect = static_cast<double>(logoMat.rows) / std::max(1, logoMat.cols);
        const int targetLogoH = std::max(8, static_cast<int>(std::lround(targetLogoW * aspect)));
        cv::Mat resizedLogo;
        cv::resize(logoMat, resizedLogo, cv::Size(targetLogoW, targetLogoH), 0, 0, cv::INTER_AREA);

        auto stampLogoAt = [&](cv::Point tl) {
            const cv::Rect dstRect = cv::Rect(tl.x, tl.y, resizedLogo.cols, resizedLogo.rows) &
                                     cv::Rect(0, 0, overlay.cols, overlay.rows);
            if (dstRect.width <= 0 || dstRect.height <= 0) return;
            const cv::Rect srcRect(dstRect.x - tl.x, dstRect.y - tl.y, dstRect.width, dstRect.height);
            cv::Mat dstRoi = overlay(dstRect);
            cv::Mat srcRoi = resizedLogo(srcRect);

            for (int y = 0; y < dstRect.height; ++y) {
                auto* dRow = dstRoi.ptr<cv::Vec3b>(y);
                if (srcRoi.channels() == 4) {
                    const auto* sRow = srcRoi.ptr<cv::Vec4b>(y);
                    for (int x = 0; x < dstRect.width; ++x) {
                        const float a = (sRow[x][3] / 255.0f) * static_cast<float>(globalAlpha);
                        for (int c = 0; c < 3; ++c) {
                            dRow[x][c] = static_cast<uint8_t>(std::lround(
                                dRow[x][c] * (1.0f - a) + sRow[x][c] * a));
                        }
                    }
                } else {
                    cv::Mat bgrLogo;
                    if (srcRoi.channels() == 1) cv::cvtColor(srcRoi, bgrLogo, cv::COLOR_GRAY2BGR);
                    else bgrLogo = srcRoi;
                    const auto* sRow = bgrLogo.ptr<cv::Vec3b>(y);
                    const float a = static_cast<float>(globalAlpha);
                    for (int x = 0; x < dstRect.width; ++x) {
                        for (int c = 0; c < 3; ++c) {
                            dRow[x][c] = static_cast<uint8_t>(std::lround(
                                dRow[x][c] * (1.0f - a) + sRow[x][c] * a));
                        }
                    }
                }
            }
        };

        const int lw = resizedLogo.cols;
        const int lh = resizedLogo.rows;
        switch (opts.position) {
            case WatermarkPosition::TopLeft:
                stampLogoAt(cv::Point(margin, margin));
                break;
            case WatermarkPosition::TopRight:
                stampLogoAt(cv::Point(std::max(margin, overlay.cols - lw - margin), margin));
                break;
            case WatermarkPosition::BottomLeft:
                stampLogoAt(cv::Point(margin, std::max(margin, overlay.rows - lh - margin)));
                break;
            case WatermarkPosition::BottomRight:
                stampLogoAt(cv::Point(std::max(margin, overlay.cols - lw - margin),
                                      std::max(margin, overlay.rows - lh - margin)));
                break;
            case WatermarkPosition::Center:
                stampLogoAt(cv::Point((overlay.cols - lw) / 2, (overlay.rows - lh) / 2));
                break;
            case WatermarkPosition::Tiled: {
                const int stepX = std::max(lw + margin * 3, overlay.cols / 3);
                const int stepY = std::max(lh + margin * 4, overlay.rows / 3);
                int rowIdx = 0;
                for (int y = margin; y < overlay.rows - margin / 2; y += stepY, ++rowIdx) {
                    const int stagger = (rowIdx % 2 == 1) ? stepX / 2 : 0;
                    for (int x = margin + stagger; x < overlay.cols - margin / 2; x += stepX) {
                        stampLogoAt(cv::Point(x, y));
                    }
                }
                break;
            }
        }
    }

    // 2. Optional Text Watermark
    if (!displayText.empty()) {
        const double desiredTextPx = std::max(14.0, minDim * (std::clamp(opts.sizePercent, 1.0, 15.0) / 100.0));
        const double fontScale = std::max(0.45, desiredTextPx / 22.0);
        const int thickness = std::max(1, static_cast<int>(std::lround(fontScale * 1.8)));
        const int fontFace = cv::FONT_HERSHEY_DUPLEX;

        int baseline = 0;
        const cv::Size textSize = cv::getTextSize(displayText, fontFace, fontScale, thickness, &baseline);
        const cv::Scalar shadowColor(0, 0, 0);
        const cv::Scalar textColor(opts.b, opts.g, opts.r);
        const int shadowShift = std::max(1, thickness);

        cv::Mat textOverlay = overlay.clone();
        auto drawAt = [&](cv::Point origin) {
            cv::putText(textOverlay, displayText, origin + cv::Point(shadowShift, shadowShift),
                        fontFace, fontScale, shadowColor, thickness, cv::LINE_AA);
            cv::putText(textOverlay, displayText, origin,
                        fontFace, fontScale, textColor, thickness, cv::LINE_AA);
        };

        const int logoPadY = (!logoMat.empty()) ? std::max(12, static_cast<int>(std::lround(minDim * 0.02))) : 0;
        switch (opts.position) {
            case WatermarkPosition::TopLeft:
                drawAt(cv::Point(margin, margin + textSize.height + (wantLogo && !logoMat.empty() ? logoPadY : 0)));
                break;
            case WatermarkPosition::TopRight:
                drawAt(cv::Point(std::max(margin, textOverlay.cols - textSize.width - margin),
                                 margin + textSize.height));
                break;
            case WatermarkPosition::BottomLeft:
                drawAt(cv::Point(margin, std::max(textSize.height, textOverlay.rows - margin)));
                break;
            case WatermarkPosition::BottomRight:
                drawAt(cv::Point(std::max(margin, textOverlay.cols - textSize.width - margin),
                                 std::max(textSize.height, textOverlay.rows - margin)));
                break;
            case WatermarkPosition::Center:
                drawAt(cv::Point(std::max(0, (textOverlay.cols - textSize.width) / 2),
                                 std::max(textSize.height, (textOverlay.rows + textSize.height) / 2)));
                break;
            case WatermarkPosition::Tiled: {
                const int stepX = std::max(textSize.width + margin * 3, textOverlay.cols / 3);
                const int stepY = std::max(textSize.height + margin * 4, textOverlay.rows / 3);
                int rowIdx = 0;
                for (int y = margin + textSize.height; y < textOverlay.rows - margin / 2; y += stepY, ++rowIdx) {
                    const int stagger = (rowIdx % 2 == 1) ? stepX / 2 : 0;
                    for (int x = margin + stagger; x < textOverlay.cols - margin / 2; x += stepX) {
                        drawAt(cv::Point(x, y));
                    }
                }
                break;
            }
        }
        cv::addWeighted(textOverlay, globalAlpha, overlay, 1.0 - globalAlpha, 0.0, overlay);
    }

    if (base.channels() == 4) {
        std::vector<cv::Mat> bgraChannels;
        cv::split(base, bgraChannels);
        std::vector<cv::Mat> bgrChannels;
        cv::split(overlay, bgrChannels);
        bgrChannels.push_back(bgraChannels[3]); // Preserve original alpha
        cv::merge(bgrChannels, base);
        return base;
    }

    return overlay;
}

bool encodeBuffer(const cv::Mat& image,
                  ImageFormat targetFormat,
                  int quality,
                  int pngCompression,
                  bool webpLossless,
                  bool jpegProgressive,
                  bool jpegOptimize,
                  std::vector<uint8_t>& outBytes,
                  std::string& errorMessage) {
    cv::Mat toEncode = image;
    std::vector<int> params;
    std::string ext;

    switch (targetFormat) {
        case ImageFormat::Jpeg:
            ext = ".jpg";
            params = {cv::IMWRITE_JPEG_QUALITY, std::clamp(quality, 1, 100)};
            if (jpegOptimize) {
                params.push_back(cv::IMWRITE_JPEG_OPTIMIZE);
                params.push_back(1);
            }
            if (jpegProgressive) {
                params.push_back(cv::IMWRITE_JPEG_PROGRESSIVE);
                params.push_back(1);
            }
            if (toEncode.channels() == 4) {
                toEncode = flattenAlphaOnWhite(toEncode);
            }
            break;

        case ImageFormat::Png:
            ext = ".png";
            params = {cv::IMWRITE_PNG_COMPRESSION, std::clamp(pngCompression, 0, 9)};
            break;

        case ImageFormat::WebP:
            ext = ".webp";
            if (webpLossless) {
                params = {cv::IMWRITE_WEBP_QUALITY, 101};
            } else {
                params = {cv::IMWRITE_WEBP_QUALITY, std::clamp(quality, 1, 100)};
            }
            break;

        case ImageFormat::Original:
            errorMessage = "Could not resolve concrete target image format.";
            return false;
    }

    outBytes.clear();
    try {
        if (!cv::imencode(ext, toEncode, outBytes, params) || outBytes.empty()) {
            errorMessage = "Failed to encode image to " + formatToString(targetFormat) + ".";
            return false;
        }
    } catch (const cv::Exception& ex) {
        errorMessage = std::string("OpenCV encoding failed: ") + ex.what();
        return false;
    }
    return true;
}

} // namespace

Result<DecodedImage> ImageProcessor::loadFromFile(const std::filesystem::path& path) {
    auto bytesResult = readFileBytes(path);
    if (!bytesResult) {
        return Result<DecodedImage>::fail(bytesResult.error().code, bytesResult.error().message);
    }
    return loadFromMemory(bytesResult.value(), path);
}

Result<DecodedImage> ImageProcessor::loadFromMemory(const std::vector<uint8_t>& bytes,
                                                    const std::filesystem::path& hintPath) {
    if (bytes.empty()) {
        return Result<DecodedImage>::fail(ErrorCode::InvalidImage, "Image buffer is empty.");
    }

    cv::Mat decoded = cv::imdecode(bytes, cv::IMREAD_UNCHANGED);
    if (decoded.empty() || decoded.cols <= 0 || decoded.rows <= 0) {
        return Result<DecodedImage>::fail(
            ErrorCode::InvalidImage,
            "Failed to decode image data (unsupported or corrupted file).");
    }

    decoded = normalizeTo8Bit(decoded);

    ImageMetadataInfo metadata = MetadataInspector::inspect(bytes);
    bool orientationBaked = false;
    decoded = applyExifOrientation(decoded, metadata.exifOrientation, orientationBaked);

    ImageFormat detectedFormat = ImageFormat::Png;
    if (auto fmt = detectFormatFromBytes(bytes)) {
        detectedFormat = *fmt;
    } else if (!hintPath.empty()) {
        const auto extFmt = detectFormatFromExtension(hintPath);
        if (extFmt != ImageFormat::Original) {
            detectedFormat = extFmt;
        }
    }

    DecodedImage result;
    result.pixels = std::move(decoded);
    result.stats = ImageStats{
        result.pixels.cols,
        result.pixels.rows,
        result.pixels.channels(),
        static_cast<std::uint64_t>(bytes.size()),
        detectedFormat
    };
    result.metadata = metadata;
    result.rawBytes = bytes;
    result.orientationBaked = orientationBaked;
    return Result<DecodedImage>::ok(std::move(result));
}

ImageFormat ImageProcessor::resolveTargetFormat(ImageFormat requested, ImageFormat sourceFormat) {
    if (requested != ImageFormat::Original) {
        return requested;
    }
    if (sourceFormat == ImageFormat::Jpeg ||
        sourceFormat == ImageFormat::Png ||
        sourceFormat == ImageFormat::WebP) {
        return sourceFormat;
    }
    return ImageFormat::Png;
}

Result<cv::Size> ImageProcessor::computeTargetSize(int sourceWidth,
                                                   int sourceHeight,
                                                   const ResizeOptions& resize) {
    if (sourceWidth <= 0 || sourceHeight <= 0) {
        return Result<cv::Size>::fail(ErrorCode::InvalidImage, "Source image has invalid dimensions.");
    }

    switch (resize.mode) {
        case ResizeMode::None:
            return Result<cv::Size>::ok(cv::Size(sourceWidth, sourceHeight));

        case ResizeMode::Percentage: {
            if (resize.scalePercent <= 0.0 || resize.scalePercent > 1000.0) {
                return Result<cv::Size>::fail(
                    ErrorCode::InvalidResize,
                    "Scale percentage must be between 0 and 1000.");
            }
            const int targetW = std::max(1, static_cast<int>(std::lround(sourceWidth * resize.scalePercent / 100.0)));
            const int targetH = std::max(1, static_cast<int>(std::lround(sourceHeight * resize.scalePercent / 100.0)));
            return Result<cv::Size>::ok(cv::Size(targetW, targetH));
        }

        case ResizeMode::ExactDimensions: {
            if (resize.width <= 0 || resize.height <= 0) {
                return Result<cv::Size>::fail(
                    ErrorCode::InvalidResize,
                    "Resize width and height must both be greater than 0.");
            }
            if (!resize.keepAspectRatio) {
                return Result<cv::Size>::ok(cv::Size(resize.width, resize.height));
            }
            const double ratioX = static_cast<double>(resize.width) / sourceWidth;
            const double ratioY = static_cast<double>(resize.height) / sourceHeight;
            const double scale = std::min(ratioX, ratioY);
            const int targetW = std::max(1, static_cast<int>(std::lround(sourceWidth * scale)));
            const int targetH = std::max(1, static_cast<int>(std::lround(sourceHeight * scale)));
            return Result<cv::Size>::ok(cv::Size(targetW, targetH));
        }

        case ResizeMode::FitWithin: {
            if (resize.width <= 0 && resize.height <= 0) {
                return Result<cv::Size>::fail(
                    ErrorCode::InvalidResize,
                    "At least one of max width or max height must be greater than 0.");
            }
            const double scaleX = resize.width > 0
                ? static_cast<double>(resize.width) / sourceWidth
                : 1e9;
            const double scaleY = resize.height > 0
                ? static_cast<double>(resize.height) / sourceHeight
                : 1e9;
            const double scale = std::min({1.0, scaleX, scaleY});
            const int targetW = std::max(1, static_cast<int>(std::lround(sourceWidth * scale)));
            const int targetH = std::max(1, static_cast<int>(std::lround(sourceHeight * scale)));
            return Result<cv::Size>::ok(cv::Size(targetW, targetH));
        }
    }

    return Result<cv::Size>::fail(ErrorCode::InvalidResize, "Unsupported resize mode.");
}

double ImageProcessor::computeSsimPercent(const cv::Mat& reference, const cv::Mat& candidate) {
    if (reference.empty() || candidate.empty()) {
        return 0.0;
    }

    auto toSmallGrayFloat = [](const cv::Mat& m, cv::Size targetSize) -> cv::Mat {
        cv::Mat resized;
        if (m.size() != targetSize) {
            cv::resize(m, resized, targetSize, 0, 0, cv::INTER_AREA);
        } else {
            resized = m;
        }
        cv::Mat gray;
        if (resized.channels() == 4) {
            cv::cvtColor(resized, gray, cv::COLOR_BGRA2GRAY);
        } else if (resized.channels() == 3) {
            cv::cvtColor(resized, gray, cv::COLOR_BGR2GRAY);
        } else {
            gray = resized;
        }
        cv::Mat flt;
        gray.convertTo(flt, CV_32F);
        return flt;
    };

    // Cap evaluation size at 512px max side so SSIM runs in < 3 ms
    const int maxSide = std::max(reference.cols, reference.rows);
    cv::Size evalSize = reference.size();
    if (maxSide > 512) {
        const double s = 512.0 / maxSide;
        evalSize = cv::Size(std::max(16, static_cast<int>(std::lround(reference.cols * s))),
                            std::max(16, static_cast<int>(std::lround(reference.rows * s))));
    }

    const cv::Mat I1 = toSmallGrayFloat(reference, evalSize);
    const cv::Mat I2 = toSmallGrayFloat(candidate, evalSize);

    static constexpr double C1 = 6.5025;   // (0.01 * 255)^2
    static constexpr double C2 = 58.5225;  // (0.03 * 255)^2

    cv::Mat mu1, mu2;
    cv::GaussianBlur(I1, mu1, cv::Size(11, 11), 1.5);
    cv::GaussianBlur(I2, mu2, cv::Size(11, 11), 1.5);

    cv::Mat mu1_2 = mu1.mul(mu1);
    cv::Mat mu2_2 = mu2.mul(mu2);
    cv::Mat mu1_mu2 = mu1.mul(mu2);

    cv::Mat sigma1_2, sigma2_2, sigma12;
    cv::GaussianBlur(I1.mul(I1), sigma1_2, cv::Size(11, 11), 1.5);
    sigma1_2 -= mu1_2;

    cv::GaussianBlur(I2.mul(I2), sigma2_2, cv::Size(11, 11), 1.5);
    sigma2_2 -= mu2_2;

    cv::GaussianBlur(I1.mul(I2), sigma12, cv::Size(11, 11), 1.5);
    sigma12 -= mu1_mu2;

    cv::Mat t1 = 2.0 * mu1_mu2 + C1;
    cv::Mat t2 = 2.0 * sigma12 + C2;
    cv::Mat t3 = t1.mul(t2);

    t1 = mu1_2 + mu2_2 + C1;
    t2 = sigma1_2 + sigma2_2 + C2;
    t1 = t1.mul(t2);

    cv::Mat ssimMap;
    cv::divide(t3, t1, ssimMap);
    const cv::Scalar meanVal = cv::mean(ssimMap);
    return std::clamp(meanVal[0] * 100.0, 0.0, 100.0);
}

namespace {
[[nodiscard]] cv::Mat applyPerspectiveDeskew(const cv::Mat& img, const PerspectiveOptions& opts) {
    if (!opts.isModified() || img.empty() || img.cols < 16 || img.rows < 16) {
        return img;
    }

    const float w = static_cast<float>(img.cols);
    const float h = static_cast<float>(img.rows);
    std::array<cv::Point2f, 4> srcPts{
        cv::Point2f(std::clamp(opts.corners[0].x, 0.0f, 1.0f) * w, std::clamp(opts.corners[0].y, 0.0f, 1.0f) * h),
        cv::Point2f(std::clamp(opts.corners[1].x, 0.0f, 1.0f) * w, std::clamp(opts.corners[1].y, 0.0f, 1.0f) * h),
        cv::Point2f(std::clamp(opts.corners[2].x, 0.0f, 1.0f) * w, std::clamp(opts.corners[2].y, 0.0f, 1.0f) * h),
        cv::Point2f(std::clamp(opts.corners[3].x, 0.0f, 1.0f) * w, std::clamp(opts.corners[3].y, 0.0f, 1.0f) * h)
    };

    const float widthTop = static_cast<float>(cv::norm(srcPts[1] - srcPts[0]));
    const float widthBot = static_cast<float>(cv::norm(srcPts[2] - srcPts[3]));
    const float heightLeft = static_cast<float>(cv::norm(srcPts[3] - srcPts[0]));
    const float heightRight = static_cast<float>(cv::norm(srcPts[2] - srcPts[1]));

    const int dstW = std::clamp(static_cast<int>(std::lround(std::max(widthTop, widthBot))), 16, img.cols * 2);
    const int dstH = std::clamp(static_cast<int>(std::lround(std::max(heightLeft, heightRight))), 16, img.rows * 2);

    const std::array<cv::Point2f, 4> dstPts{
        cv::Point2f(0.0f, 0.0f),
        cv::Point2f(static_cast<float>(dstW - 1), 0.0f),
        cv::Point2f(static_cast<float>(dstW - 1), static_cast<float>(dstH - 1)),
        cv::Point2f(0.0f, static_cast<float>(dstH - 1))
    };

    const cv::Mat M = cv::getPerspectiveTransform(srcPts.data(), dstPts.data());
    cv::Mat warped;
    cv::warpPerspective(img, warped, M, cv::Size(dstW, dstH), cv::INTER_CUBIC, cv::BORDER_REPLICATE);
    return warped;
}

[[nodiscard]] cv::Mat applyMagicEraserInpaint(const cv::Mat& img, const EraseOptions& opts) {
    if (!opts.enabled || opts.strokes.empty() || img.empty()) {
        return img;
    }

    const int maxDim = std::max(img.cols, img.rows);
    cv::Mat mask(img.size(), CV_8UC1, cv::Scalar(0));
    double radiusAccum = 0.0;
    int radiusCount = 0;

    for (const auto& stroke : opts.strokes) {
        if (stroke.points.empty()) continue;
        const int ref = std::max(100, stroke.referenceDim);
        const int pxRadius = std::clamp(
            static_cast<int>(std::lround(static_cast<double>(stroke.radiusPx) * maxDim / ref)),
            2, std::max(8, maxDim / 8));
        radiusAccum += pxRadius;
        ++radiusCount;

        auto toPt = [&](const NormPoint2D& np) {
            return cv::Point(
                std::clamp(static_cast<int>(std::lround(np.x * img.cols)), 0, img.cols - 1),
                std::clamp(static_cast<int>(std::lround(np.y * img.rows)), 0, img.rows - 1));
        };

        if (stroke.points.size() == 1) {
            cv::circle(mask, toPt(stroke.points[0]), pxRadius, cv::Scalar(255), cv::FILLED, cv::LINE_AA);
        } else {
            for (std::size_t i = 1; i < stroke.points.size(); ++i) {
                cv::line(mask, toPt(stroke.points[i - 1]), toPt(stroke.points[i]),
                         cv::Scalar(255), pxRadius * 2, cv::LINE_AA);
            }
        }
    }

    if (cv::countNonZero(mask) == 0) {
        return img;
    }

    cv::Mat alphaChannel;
    cv::Mat bgr;
    if (img.channels() == 4) {
        std::vector<cv::Mat> ch;
        cv::split(img, ch);
        alphaChannel = ch[3];
        cv::merge(std::vector<cv::Mat>{ch[0], ch[1], ch[2]}, bgr);
    } else if (img.channels() == 1) {
        cv::cvtColor(img, bgr, cv::COLOR_GRAY2BGR);
    } else {
        bgr = img;
    }

    const double avgRadius = radiusCount > 0 ? (radiusAccum / radiusCount) : 10.0;
    const double inpaintRadius = std::clamp(avgRadius * 0.55, 3.0, 24.0);
    cv::Mat inpainted;
    cv::inpaint(bgr, mask, inpainted, inpaintRadius, cv::INPAINT_TELEA);

    // Feathered boundary blend so the erased patch joins naturally
    cv::Mat softMask;
    cv::GaussianBlur(mask, softMask, cv::Size(7, 7), 0.0);
    cv::Mat out = bgr.clone();
    for (int y = 0; y < out.rows; ++y) {
        const auto* srcRow = bgr.ptr<cv::Vec3b>(y);
        const auto* inpRow = inpainted.ptr<cv::Vec3b>(y);
        const auto* mRow = softMask.ptr<uint8_t>(y);
        auto* dRow = out.ptr<cv::Vec3b>(y);
        for (int x = 0; x < out.cols; ++x) {
            if (mRow[x] == 0) continue;
            const float a = mRow[x] / 255.0f;
            for (int c = 0; c < 3; ++c) {
                dRow[x][c] = static_cast<uint8_t>(std::lround(srcRow[x][c] * (1.0f - a) + inpRow[x][c] * a));
            }
        }
    }

    if (!alphaChannel.empty()) {
        std::vector<cv::Mat> ch;
        cv::split(out, ch);
        ch.push_back(alphaChannel);
        cv::Mat bgra;
        cv::merge(ch, bgra);
        return bgra;
    }
    return out;
}

[[nodiscard]] cv::Mat applyCutoutBackgroundStudio(const cv::Mat& cutBgra,
                                                const cv::Mat& originalSrc,
                                                const CutoutOptions& opts) {
    if (!opts.enabled || cutBgra.empty() || cutBgra.channels() != 4) {
        return cutBgra;
    }

    std::vector<cv::Mat> fgCh;
    cv::split(cutBgra, fgCh);
    cv::Mat fgBgr;
    cv::merge(std::vector<cv::Mat>{fgCh[0], fgCh[1], fgCh[2]}, fgBgr);
    const cv::Mat& alpha = fgCh[3];

    if (opts.subjectRelight != 0) {
        const double gain = std::pow(2.0, std::clamp(opts.subjectRelight, -50, 50) / 50.0);
        fgBgr.convertTo(fgBgr, -1, gain, 0.0);
    }

    if (opts.backgroundMode == CutoutBackgroundMode::Transparent) {
        std::vector<cv::Mat> outCh{fgBgr};
        cv::Mat merged;
        std::vector<cv::Mat> bgrParts;
        cv::split(fgBgr, bgrParts);
        bgrParts.push_back(alpha);
        cv::merge(bgrParts, merged);
        return merged;
    }

    cv::Mat srcBgr;
    if (originalSrc.channels() == 4) {
        cv::cvtColor(originalSrc, srcBgr, cv::COLOR_BGRA2BGR);
    } else if (originalSrc.channels() == 1) {
        cv::cvtColor(originalSrc, srcBgr, cv::COLOR_GRAY2BGR);
    } else {
        srcBgr = originalSrc;
    }
    if (srcBgr.size() != cutBgra.size()) {
        cv::resize(srcBgr, srcBgr, cutBgra.size(), 0, 0, cv::INTER_LINEAR);
    }

    cv::Mat backdrop(cutBgra.size(), CV_8UC3);
    switch (opts.backgroundMode) {
        case CutoutBackgroundMode::PortraitBokeh: {
            int k = std::clamp(opts.backgroundBlurRadius, 3, 60) * 2 + 1;
            if (k % 2 == 0) ++k;
            cv::GaussianBlur(srcBgr, backdrop, cv::Size(k, k), 0.0);
            break;
        }
        case CutoutBackgroundMode::SolidBackdrop: {
            backdrop.setTo(cv::Scalar(opts.bgColor1B, opts.bgColor1G, opts.bgColor1R));
            break;
        }
        case CutoutBackgroundMode::GradientBackdrop: {
            const float cx = backdrop.cols * 0.5f;
            const float cy = backdrop.rows * 0.45f;
            for (int y = 0; y < backdrop.rows; ++y) {
                auto* row = backdrop.ptr<cv::Vec3b>(y);
                const float vy = static_cast<float>(y) / std::max(1, backdrop.rows - 1);
                const float dy = (y - cy) / std::max(1.0f, cy);
                for (int x = 0; x < backdrop.cols; ++x) {
                    const float dx = (x - cx) / std::max(1.0f, cx);
                    const float rad = std::clamp(std::sqrt(dx * dx + dy * dy) * 0.65f, 0.0f, 1.0f);
                    const float t = std::clamp(vy * 0.55f + rad * 0.45f, 0.0f, 1.0f);
                    row[x][0] = static_cast<uint8_t>(std::lround(opts.bgColor1B * (1.0f - t) + opts.bgColor2B * t));
                    row[x][1] = static_cast<uint8_t>(std::lround(opts.bgColor1G * (1.0f - t) + opts.bgColor2G * t));
                    row[x][2] = static_cast<uint8_t>(std::lround(opts.bgColor1R * (1.0f - t) + opts.bgColor2R * t));
                }
            }
            break;
        }
        case CutoutBackgroundMode::CustomImage: {
            cv::Mat customBg;
            if (!opts.backgroundImagePath.empty()) {
                std::error_code ec;
                const std::filesystem::path p(
                    reinterpret_cast<const char8_t*>(opts.backgroundImagePath.data()),
                    reinterpret_cast<const char8_t*>(opts.backgroundImagePath.data() + opts.backgroundImagePath.size()));
                if (std::filesystem::exists(p, ec)) {
                    std::ifstream f(p, std::ios::binary | std::ios::ate);
                    if (f) {
                        const auto sz = f.tellg();
                        if (sz > 0 && sz < 64 * 1024 * 1024) {
                            std::vector<uint8_t> buf(static_cast<std::size_t>(sz));
                            f.seekg(0);
                            f.read(reinterpret_cast<char*>(buf.data()), sz);
                            customBg = cv::imdecode(buf, cv::IMREAD_COLOR);
                        }
                    }
                }
            }
            if (customBg.empty()) {
                backdrop.setTo(cv::Scalar(opts.bgColor1B, opts.bgColor1G, opts.bgColor1R));
            } else {
                const double scale = std::max(
                    static_cast<double>(cutBgra.cols) / customBg.cols,
                    static_cast<double>(cutBgra.rows) / customBg.rows);
                const int rw = std::max(cutBgra.cols, static_cast<int>(std::ceil(customBg.cols * scale)));
                const int rh = std::max(cutBgra.rows, static_cast<int>(std::ceil(customBg.rows * scale)));
                cv::Mat resizedBg;
                cv::resize(customBg, resizedBg, cv::Size(rw, rh), 0, 0, cv::INTER_CUBIC);
                const int cx = std::max(0, (rw - cutBgra.cols) / 2);
                const int cy = std::max(0, (rh - cutBgra.rows) / 2);
                backdrop = resizedBg(cv::Rect(cx, cy, cutBgra.cols, cutBgra.rows)).clone();
            }
            break;
        }
        case CutoutBackgroundMode::ColorSplash: {
            cv::Mat gray;
            cv::cvtColor(srcBgr, gray, cv::COLOR_BGR2GRAY);
            cv::cvtColor(gray, backdrop, cv::COLOR_GRAY2BGR);
            backdrop.convertTo(backdrop, -1, 0.92, -6.0);
            break;
        }
        case CutoutBackgroundMode::Transparent:
            break;
    }

    cv::Mat composited(cutBgra.size(), CV_8UC3);
    for (int y = 0; y < composited.rows; ++y) {
        const auto* fRow = fgBgr.ptr<cv::Vec3b>(y);
        const auto* bRow = backdrop.ptr<cv::Vec3b>(y);
        const auto* aRow = alpha.ptr<uint8_t>(y);
        auto* dRow = composited.ptr<cv::Vec3b>(y);
        for (int x = 0; x < composited.cols; ++x) {
            const float a = aRow[x] / 255.0f;
            for (int c = 0; c < 3; ++c) {
                dRow[x][c] = static_cast<uint8_t>(std::lround(bRow[x][c] * (1.0f - a) + fRow[x][c] * a));
            }
        }
    }
    return composited;
}

[[nodiscard]] cv::Mat applyToneCurveLut(const cv::Mat& bgr, const ToneCurveOptions& curve) {
    if (curve.isIdentity() || bgr.empty()) {
        return bgr;
    }

    cv::Mat lut(1, 256, CV_8UC1);
    auto* p = lut.ptr<uint8_t>(0);

    // Smooth monotonic cubic Hermite interpolation across the 5 points {0, 0.25, 0.50, 0.75, 1.0}
    std::array<float, 5> yv = curve.points;
    for (float& v : yv) {
        v = std::clamp(v, 0.0f, 1.0f);
    }

    std::array<float, 5> slopes{};
    slopes[0] = (yv[1] - yv[0]) * 4.0f;
    slopes[1] = (yv[2] - yv[0]) * 2.0f;
    slopes[2] = (yv[3] - yv[1]) * 2.0f;
    slopes[3] = (yv[4] - yv[2]) * 2.0f;
    slopes[4] = (yv[4] - yv[3]) * 4.0f;

    for (int i = 0; i < 256; ++i) {
        const float x = static_cast<float>(i) / 255.0f;
        const int seg = std::clamp(static_cast<int>(x * 4.0f), 0, 3);
        const float x0 = seg * 0.25f;
        const float t = std::clamp((x - x0) / 0.25f, 0.0f, 1.0f);
        const float t2 = t * t;
        const float t3 = t2 * t;
        const float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
        const float h10 = t3 - 2.0f * t2 + t;
        const float h01 = -2.0f * t3 + 3.0f * t2;
        const float h11 = t3 - t2;
        const float val = h00 * yv[seg] + h10 * 0.25f * slopes[seg] +
                          h01 * yv[seg + 1] + h11 * 0.25f * slopes[seg + 1];
        p[i] = static_cast<uint8_t>(std::clamp(std::lround(val * 255.0f), 0L, 255L));
    }

    cv::Mat out;
    cv::LUT(bgr, lut, out);
    return out;
}

[[nodiscard]] cv::Mat applyHslColorMixer(const cv::Mat& bgr, const HslMixerOptions& hsl) {
    if (!hsl.hasAny() || bgr.empty()) {
        return bgr;
    }

    // Center angles (degrees 0..360) for Red, Orange, Yellow, Green, Cyan, Blue, Purple
    static constexpr std::array<float, 7> kHueCenters{0.0f, 30.0f, 60.0f, 120.0f, 180.0f, 240.0f, 290.0f};
    static constexpr std::array<float, 7> kHueWidths{28.0f, 25.0f, 28.0f, 45.0f, 40.0f, 45.0f, 45.0f};

    cv::Mat hls;
    cv::cvtColor(bgr, hls, cv::COLOR_BGR2HLS);

    for (int y = 0; y < hls.rows; ++y) {
        auto* row = hls.ptr<cv::Vec3b>(y);
        for (int x = 0; x < hls.cols; ++x) {
            const float sat01 = row[x][2] / 255.0f;
            if (sat01 < 0.03f) continue;

            const float deg = row[x][0] * 2.0f; // 0..360
            float dHue = 0.0f;
            float dSat = 0.0f;
            float dLum = 0.0f;
            for (std::size_t ch = 0; ch < 7; ++ch) {
                if (hsl.channels[ch].isZero()) continue;
                float diff = std::abs(deg - kHueCenters[ch]);
                if (diff > 180.0f) diff = 360.0f - diff;
                if (diff < kHueWidths[ch]) {
                    const float w = 0.5f * (1.0f + std::cos(diff / kHueWidths[ch] * 3.14159265f));
                    dHue += hsl.channels[ch].hue * w;
                    dSat += hsl.channels[ch].sat * w;
                    dLum += hsl.channels[ch].lum * w;
                }
            }

            if (dHue != 0.0f || dSat != 0.0f || dLum != 0.0f) {
                float nextDeg = std::fmod(deg + dHue + 360.0f, 360.0f);
                const float satMask = std::min(1.0f, sat01 * 2.5f);
                float nextL = (row[x][1] / 255.0f) + (dLum / 100.0f) * 0.35f * satMask;
                float nextS = sat01 * (1.0f + dSat / 100.0f);
                row[x][0] = static_cast<uint8_t>(std::clamp(std::lround(nextDeg * 0.5f), 0L, 179L));
                row[x][1] = static_cast<uint8_t>(std::clamp(std::lround(nextL * 255.0f), 0L, 255L));
                row[x][2] = static_cast<uint8_t>(std::clamp(std::lround(nextS * 255.0f), 0L, 255L));
            }
        }
    }

    cv::Mat out;
    cv::cvtColor(hls, out, cv::COLOR_HLS2BGR);
    return out;
}

[[nodiscard]] cv::Mat applySplitToning(const cv::Mat& bgr, const SplitToneOptions& st) {
    if (!st.hasAny() || bgr.empty()) {
        return bgr;
    }

    auto hueToRgb = [](float hueDeg) -> cv::Vec3f {
        const float h = std::fmod(std::max(0.0f, hueDeg), 360.0f) / 60.0f;
        const int idx = static_cast<int>(h) % 6;
        const float f = h - static_cast<int>(h);
        switch (idx) {
            case 0: return cv::Vec3f(1.0f, f, 0.0f);
            case 1: return cv::Vec3f(1.0f - f, 1.0f, 0.0f);
            case 2: return cv::Vec3f(0.0f, 1.0f, f);
            case 3: return cv::Vec3f(0.0f, 1.0f - f, 1.0f);
            case 4: return cv::Vec3f(f, 0.0f, 1.0f);
            default: return cv::Vec3f(1.0f, 0.0f, 1.0f - f);
        }
    };

    const cv::Vec3f shRgb = hueToRgb(static_cast<float>(st.shadowHue));
    const cv::Vec3f hiRgb = hueToRgb(static_cast<float>(st.highlightHue));
    const float shStr = std::clamp(st.shadowSat, 0, 100) / 100.0f * 0.35f;
    const float hiStr = std::clamp(st.highlightSat, 0, 100) / 100.0f * 0.35f;
    const float pivot = 0.5f - (std::clamp(st.balance, -100, 100) / 100.0f) * 0.30f;

    cv::Mat out = bgr.clone();
    for (int y = 0; y < out.rows; ++y) {
        auto* row = out.ptr<cv::Vec3b>(y);
        for (int x = 0; x < out.cols; ++x) {
            const float b = row[x][0] / 255.0f;
            const float g = row[x][1] / 255.0f;
            const float r = row[x][2] / 255.0f;
            const float lum = std::clamp(0.114f * b + 0.587f * g + 0.299f * r, 0.0f, 1.0f);

            const float wSh = lum < pivot ? std::pow((pivot - lum) / std::max(0.05f, pivot), 1.3f) : 0.0f;
            const float wHi = lum > pivot ? std::pow((lum - pivot) / std::max(0.05f, 1.0f - pivot), 1.3f) : 0.0f;

            const float nb = b + wSh * shStr * (shRgb[2] - 0.5f) + wHi * hiStr * (hiRgb[2] - 0.5f);
            const float ng = g + wSh * shStr * (shRgb[1] - 0.5f) + wHi * hiStr * (hiRgb[1] - 0.5f);
            const float nr = r + wSh * shStr * (shRgb[0] - 0.5f) + wHi * hiStr * (hiRgb[0] - 0.5f);

            row[x][0] = static_cast<uint8_t>(std::clamp(std::lround(nb * 255.0f), 0L, 255L));
            row[x][1] = static_cast<uint8_t>(std::clamp(std::lround(ng * 255.0f), 0L, 255L));
            row[x][2] = static_cast<uint8_t>(std::clamp(std::lround(nr * 255.0f), 0L, 255L));
        }
    }
    return out;
}

[[nodiscard]] cv::Mat applyCreativeFx(const cv::Mat& bgr, const CreativeFxOptions& fx) {
    if (!fx.hasAny() || bgr.empty()) {
        return bgr;
    }

    cv::Mat out = bgr.clone();

    // 1. Portrait / CapCut Skin Smooth (Edge-preserving bilateral surface smoothing)
    if (fx.skinSmooth > 0) {
        const double str = std::clamp(fx.skinSmooth, 1, 100) / 100.0;
        cv::Mat smoothed;
        cv::bilateralFilter(out, smoothed, 9, 28.0 + str * 48.0, 24.0);
        const double blend = str * 0.72;
        cv::addWeighted(smoothed, blend, out, 1.0 - blend, 0.0, out);
    }

    // 2. CapCut / Illustration Comic Stylize
    if (fx.comicStylize > 0) {
        cv::Mat styled;
        cv::stylization(out, styled, 45.0f, 0.35f);
        const double blend = std::clamp(fx.comicStylize, 1, 100) / 100.0;
        cv::addWeighted(styled, blend, out, 1.0 - blend, 0.0, out);
    }

    // 3. CapCut Chromatic Aberration / RGB Split
    if (fx.chromaticAberration > 0 && out.cols > 16) {
        const int shift = std::max(1, static_cast<int>(
            std::lround((std::clamp(fx.chromaticAberration, 1, 100) / 100.0) * std::clamp(out.cols * 0.008, 2.0, 14.0))));
        std::vector<cv::Mat> ch;
        cv::split(out, ch);
        cv::Mat bShift = ch[0].clone();
        cv::Mat rShift = ch[2].clone();
        for (int y = 0; y < out.rows; ++y) {
            const auto* bSrc = ch[0].ptr<uint8_t>(y);
            const auto* rSrc = ch[2].ptr<uint8_t>(y);
            auto* bDst = bShift.ptr<uint8_t>(y);
            auto* rDst = rShift.ptr<uint8_t>(y);
            for (int x = 0; x < out.cols; ++x) {
                bDst[x] = bSrc[std::clamp(x - shift, 0, out.cols - 1)];
                rDst[x] = rSrc[std::clamp(x + shift, 0, out.cols - 1)];
            }
        }
        ch[0] = bShift;
        ch[2] = rShift;
        cv::merge(ch, out);
    }

    // 4. Dreamy Halation / Highlight Bloom Glow
    if (fx.halationGlow > 0) {
        const float str = std::clamp(fx.halationGlow, 1, 100) / 100.0f;
        cv::Mat bright(out.size(), CV_8UC3, cv::Scalar(0, 0, 0));
        for (int y = 0; y < out.rows; ++y) {
            const auto* sRow = out.ptr<cv::Vec3b>(y);
            auto* dRow = bright.ptr<cv::Vec3b>(y);
            for (int x = 0; x < out.cols; ++x) {
                const float lum = (0.114f * sRow[x][0] + 0.587f * sRow[x][1] + 0.299f * sRow[x][2]) / 255.0f;
                if (lum > 0.62f) {
                    const float w = (lum - 0.62f) / 0.38f;
                    dRow[x] = cv::Vec3b(
                        static_cast<uint8_t>(sRow[x][0] * w),
                        static_cast<uint8_t>(sRow[x][1] * w),
                        static_cast<uint8_t>(sRow[x][2] * w));
                }
            }
        }
        const int blurK = std::max(15, (std::min(out.cols, out.rows) / 18) | 1);
        cv::GaussianBlur(bright, bright, cv::Size(blurK, blurK), 0.0);
        cv::addWeighted(out, 1.0, bright, str * 0.85, 0.0, out);
    }

    // 5. Analog Film Grain (Deterministic seeded organic luma grain)
    if (fx.filmGrain > 0) {
        const double sigma = 2.0 + (std::clamp(fx.filmGrain, 1, 100) / 100.0) * 18.0;
        cv::RNG rng(0x50464752ULL);
        cv::Mat noise(out.size(), CV_16SC1);
        rng.fill(noise, cv::RNG::NORMAL, 0.0, sigma);
        for (int y = 0; y < out.rows; ++y) {
            auto* row = out.ptr<cv::Vec3b>(y);
            const auto* nRow = noise.ptr<int16_t>(y);
            for (int x = 0; x < out.cols; ++x) {
                const int gVal = nRow[x];
                row[x][0] = static_cast<uint8_t>(std::clamp(static_cast<int>(row[x][0]) + gVal, 0, 255));
                row[x][1] = static_cast<uint8_t>(std::clamp(static_cast<int>(row[x][1]) + gVal, 0, 255));
                row[x][2] = static_cast<uint8_t>(std::clamp(static_cast<int>(row[x][2]) + gVal, 0, 255));
            }
        }
    }

    return out;
}

[[nodiscard]] HistogramData computeHistogram(const cv::Mat& img) {
    HistogramData hist{};
    if (img.empty()) {
        return hist;
    }

    const int stepY = std::max(1, img.rows / 480);
    const int stepX = std::max(1, img.cols / 480);
    const int ch = img.channels();

    for (int y = 0; y < img.rows; y += stepY) {
        const uint8_t* ptr = img.ptr<uint8_t>(y);
        for (int x = 0; x < img.cols; x += stepX) {
            uint8_t r = 0, g = 0, b = 0;
            if (ch == 1) {
                r = g = b = ptr[x];
            } else {
                b = ptr[x * ch + 0];
                g = ptr[x * ch + 1];
                r = ptr[x * ch + 2];
            }
            const uint8_t lum = static_cast<uint8_t>(std::clamp(
                static_cast<int>(0.114f * b + 0.587f * g + 0.299f * r), 0, 255));
            ++hist.red[r];
            ++hist.green[g];
            ++hist.blue[b];
            ++hist.luma[lum];
        }
    }

    uint32_t maxV = 1;
    for (int i = 4; i < 252; ++i) { // Ignore extreme clipped spikes slightly so midtones stay readable
        maxV = std::max({maxV, hist.red[i], hist.green[i], hist.blue[i], hist.luma[i]});
    }
    hist.maxChannelCount = maxV;
    return hist;
}

[[nodiscard]] cv::Mat applyPrivacyRedaction(const cv::Mat& img,
                                          const RedactionOptions& opts,
                                          int cropOffsetX,
                                          int cropOffsetY) {
    if (!opts.enabled || opts.boxes.empty() || img.empty()) {
        return img;
    }

    cv::Mat out = img.clone();
    const cv::Rect bounds(0, 0, out.cols, out.rows);

    for (const auto& box : opts.boxes) {
        if (box.width <= 0 || box.height <= 0) {
            continue;
        }
        const cv::Rect mapped(box.x - cropOffsetX, box.y - cropOffsetY, box.width, box.height);
        const cv::Rect roiRect = mapped & bounds;
        if (roiRect.width <= 1 || roiRect.height <= 1) {
            continue;
        }

        cv::Mat roi = out(roiRect);
        if (opts.style == RedactionStyle::Pixelate) {
            const int block = std::clamp(opts.strength, 4, 64);
            const int smallW = std::max(1, roiRect.width / block);
            const int smallH = std::max(1, roiRect.height / block);
            cv::Mat tiny;
            cv::resize(roi, tiny, cv::Size(smallW, smallH), 0, 0, cv::INTER_AREA);
            cv::resize(tiny, roi, roiRect.size(), 0, 0, cv::INTER_NEAREST);
        } else {
            int ksize = std::max(5, (std::clamp(opts.strength, 4, 64) * 2) | 1);
            if (ksize % 2 == 0) ++ksize;
            cv::GaussianBlur(roi, roi, cv::Size(ksize, ksize), 0.0);
        }
    }
    return out;
}

[[nodiscard]] cv::Mat applyGeometryTransforms(const cv::Mat& img, const ResizeOptions& opts) {
    if (img.empty()) return img;
    cv::Mat out = img;

    const int turns = ((opts.rotateQuarterTurns % 4) + 4) % 4;
    if (turns == 1) {
        cv::Mat rot;
        cv::rotate(out, rot, cv::ROTATE_90_CLOCKWISE);
        out = std::move(rot);
    } else if (turns == 2) {
        cv::Mat rot;
        cv::rotate(out, rot, cv::ROTATE_180);
        out = std::move(rot);
    } else if (turns == 3) {
        cv::Mat rot;
        cv::rotate(out, rot, cv::ROTATE_90_COUNTERCLOCKWISE);
        out = std::move(rot);
    }

    if (opts.flipHorizontal) {
        cv::Mat flipped;
        cv::flip(out, flipped, 1);
        out = std::move(flipped);
    }
    if (opts.flipVertical) {
        cv::Mat flipped;
        cv::flip(out, flipped, 0);
        out = std::move(flipped);
    }

    const double angle = std::clamp(opts.straightenDegrees, -15.0, 15.0);
    if (std::abs(angle) >= 0.05) {
        const double rad = std::abs(angle) * 3.14159265358979323846 / 180.0;
        const double w = static_cast<double>(out.cols);
        const double h = static_cast<double>(out.rows);
        const double maxAspect = std::max(w / std::max(1.0, h), h / std::max(1.0, w));
        const double scale = std::cos(rad) + std::sin(rad) * maxAspect;

        const cv::Point2f center(static_cast<float>(w * 0.5), static_cast<float>(h * 0.5));
        const cv::Mat M = cv::getRotationMatrix2D(center, -angle, scale);
        cv::Mat warped;
        cv::warpAffine(out, warped, M, out.size(), cv::INTER_CUBIC, cv::BORDER_REPLICATE);
        out = std::move(warped);
    }

    return out;
}

[[nodiscard]] cv::Mat applyDenoiseOnly(const cv::Mat& img, int denoiseStrength) {
    if (denoiseStrength <= 0 || img.empty()) {
        return img;
    }

    cv::Mat alphaChannel;
    cv::Mat bgr;
    if (img.channels() == 4) {
        std::vector<cv::Mat> ch;
        cv::split(img, ch);
        alphaChannel = ch[3];
        cv::merge(std::vector<cv::Mat>{ch[0], ch[1], ch[2]}, bgr);
    } else if (img.channels() == 1) {
        cv::cvtColor(img, bgr, cv::COLOR_GRAY2BGR);
    } else {
        bgr = img;
    }

    const float h = 2.0f + (static_cast<float>(std::clamp(denoiseStrength, 1, 100)) / 100.0f) * 10.0f;
    cv::Mat denoised;
    cv::fastNlMeansDenoisingColored(bgr, denoised, h, h, 7, 21);

    if (!alphaChannel.empty()) {
        std::vector<cv::Mat> ch;
        cv::split(denoised, ch);
        ch.push_back(alphaChannel);
        cv::Mat bgra;
        cv::merge(ch, bgra);
        return bgra;
    }
    return denoised;
}

/// Iterative Richardson-Lucy deconvolution to unblur mild focus/motion blur.
[[nodiscard]] cv::Mat applyRichardsonLucyDeblur(const cv::Mat& bgr, int deblurAmount) {
    if (deblurAmount <= 0 || bgr.empty()) {
        return bgr;
    }

    const double strength = std::clamp(deblurAmount, 1, 100) / 100.0;
    const double sigma = 0.75 + strength * 0.95;
    const int iterations = 3 + static_cast<int>(std::lround(strength * 4.0));

    cv::Mat originalF;
    bgr.convertTo(originalF, CV_32FC3, 1.0 / 255.0);
    cv::max(originalF, 1e-4f, originalF);

    cv::Mat estimate = originalF.clone();
    cv::Mat blurred;
    cv::Mat ratio;
    cv::Mat correction;

    for (int it = 0; it < iterations; ++it) {
        cv::GaussianBlur(estimate, blurred, cv::Size(0, 0), sigma, sigma, cv::BORDER_REPLICATE);
        cv::max(blurred, 1e-4f, blurred);
        cv::divide(originalF, blurred, ratio);
        cv::GaussianBlur(ratio, correction, cv::Size(0, 0), sigma, sigma, cv::BORDER_REPLICATE);
        cv::multiply(estimate, correction, estimate);
        cv::min(estimate, 1.0f, estimate);
        cv::max(estimate, 0.0f, estimate);
    }

    cv::Mat deblurred;
    estimate.convertTo(deblurred, CV_8UC3, 255.0);

    const double blend = std::clamp(0.35 + strength * 0.65, 0.0, 1.0);
    cv::Mat out;
    cv::addWeighted(deblurred, blend, bgr, 1.0 - blend, 0.0, out);
    return out;
}

[[nodiscard]] cv::Mat applyPhotoFilter(const cv::Mat& bgr, PhotoFilter filter, int intensity) {
    if (filter == PhotoFilter::None || intensity <= 0 || bgr.empty()) {
        return bgr;
    }

    cv::Mat styled = bgr.clone();
    const float t = static_cast<float>(std::clamp(intensity, 0, 100)) / 100.0f;

    auto sCurve = [](float v, float strength) -> float {
        // Smooth contrast S-curve in [0..1]
        const float x = std::clamp(v, 0.0f, 1.0f);
        const float s = x * x * (3.0f - 2.0f * x);
        return x * (1.0f - strength) + s * strength;
    };

    for (int y = 0; y < styled.rows; ++y) {
        auto* row = styled.ptr<cv::Vec3b>(y);
        for (int x = 0; x < styled.cols; ++x) {
            const float ob = row[x][0] / 255.0f;
            const float og = row[x][1] / 255.0f;
            const float or_ = row[x][2] / 255.0f;
            float b = ob, g = og, r = or_;
            const float lum = 0.114f * ob + 0.587f * og + 0.299f * or_;

            switch (filter) {
                case PhotoFilter::VividStudio: {
                    r = sCurve(r, 0.45f);
                    g = sCurve(g, 0.45f);
                    b = sCurve(b, 0.45f);
                    const float mean = (r + g + b) / 3.0f;
                    r = mean + (r - mean) * 1.24f;
                    g = mean + (g - mean) * 1.20f;
                    b = mean + (b - mean) * 1.24f;
                    break;
                }
                case PhotoFilter::GoldenHour: {
                    r = sCurve(r * 1.06f + 0.03f, 0.30f);
                    g = sCurve(g * 1.01f + 0.015f, 0.25f);
                    b = sCurve(b * 0.88f, 0.25f);
                    break;
                }
                case PhotoFilter::TealOrange: {
                    // Cool teal in shadows, warm amber/skin in highlights
                    const float sh = (1.0f - lum) * (1.0f - lum);
                    const float hi = lum * lum;
                    r = sCurve(r + 0.12f * hi - 0.05f * sh, 0.40f);
                    g = sCurve(g + 0.02f * hi + 0.02f * sh, 0.35f);
                    b = sCurve(b - 0.11f * hi + 0.11f * sh, 0.40f);
                    break;
                }
                case PhotoFilter::MatteFilm: {
                    const float mean = (r + g + b) / 3.0f;
                    r = 0.07f + (mean + (r - mean) * 0.86f) * 0.88f + 0.015f;
                    g = 0.068f + (mean + (g - mean) * 0.86f) * 0.88f + 0.008f;
                    b = 0.065f + (mean + (b - mean) * 0.86f) * 0.86f;
                    break;
                }
                case PhotoFilter::MoodyDark: {
                    const float mean = (r + g + b) / 3.0f;
                    r = sCurve((mean + (r - mean) * 0.82f) * 0.88f, 0.55f);
                    g = sCurve((mean + (g - mean) * 0.85f) * 0.90f, 0.55f);
                    b = sCurve((mean + (b - mean) * 0.92f) * 0.94f + 0.02f, 0.55f);
                    break;
                }
                case PhotoFilter::CrispBW: {
                    const float bw = sCurve(lum, 0.45f);
                    r = g = b = bw;
                    break;
                }
                case PhotoFilter::NoirBW: {
                    const float bw = sCurve(sCurve(lum, 0.75f), 0.50f);
                    r = g = b = bw;
                    break;
                }
                case PhotoFilter::SoftPastel: {
                    const float mean = (r + g + b) / 3.0f;
                    r = 0.06f + (mean + (r - mean) * 0.78f) * 0.92f + 0.03f;
                    g = 0.055f + (mean + (g - mean) * 0.78f) * 0.91f + 0.015f;
                    b = 0.065f + (mean + (b - mean) * 0.80f) * 0.92f + 0.025f;
                    break;
                }
                case PhotoFilter::CyberNeon: {
                    const float sh = (1.0f - lum) * (1.0f - lum);
                    const float hi = lum * lum;
                    r = sCurve(r * 1.05f + 0.14f * hi + 0.06f * sh, 0.55f);
                    g = sCurve(g * 0.94f + 0.05f * hi, 0.45f);
                    b = sCurve(b * 1.12f + 0.16f * sh, 0.55f);
                    break;
                }
                case PhotoFilter::PortraWarm: {
                    const float mean = (r + g + b) / 3.0f;
                    r = 0.03f + sCurve(mean + (r - mean) * 0.95f + 0.03f, 0.25f) * 0.96f;
                    g = 0.028f + sCurve(mean + (g - mean) * 0.94f + 0.012f, 0.25f) * 0.96f;
                    b = 0.032f + sCurve(mean + (b - mean) * 0.92f - 0.018f, 0.25f) * 0.95f;
                    break;
                }
                case PhotoFilter::VintageSepia: {
                    const float sr = std::min(1.0f, 0.393f * or_ + 0.769f * og + 0.189f * ob);
                    const float sg = std::min(1.0f, 0.349f * or_ + 0.686f * og + 0.168f * ob);
                    const float sb = std::min(1.0f, 0.272f * or_ + 0.534f * og + 0.131f * ob);
                    r = 0.04f + sr * 0.92f;
                    g = 0.035f + sg * 0.92f;
                    b = 0.03f + sb * 0.90f;
                    break;
                }
                case PhotoFilter::TikTokPop: {
                    const float mean = (r + g + b) / 3.0f;
                    r = sCurve(mean + (r - mean) * 1.32f + 0.015f, 0.55f);
                    g = sCurve(mean + (g - mean) * 1.28f + 0.01f, 0.55f);
                    b = sCurve(mean + (b - mean) * 1.34f + 0.02f, 0.55f);
                    break;
                }
                case PhotoFilter::None:
                    break;
            }

            const float fb = std::clamp(ob * (1.0f - t) + b * t, 0.0f, 1.0f);
            const float fg = std::clamp(og * (1.0f - t) + g * t, 0.0f, 1.0f);
            const float fr = std::clamp(or_ * (1.0f - t) + r * t, 0.0f, 1.0f);
            row[x][0] = static_cast<uint8_t>(std::lround(fb * 255.0f));
            row[x][1] = static_cast<uint8_t>(std::lround(fg * 255.0f));
            row[x][2] = static_cast<uint8_t>(std::lround(fr * 255.0f));
        }
    }
    return styled;
}

[[nodiscard]] cv::Mat applyStudioEnhanceAndFilters(const cv::Mat& img, const EnhanceOptions& opts) {
    // Check if any post-denoise enhancement, curve, HSL, split tone, filter, or FX is active
    const bool active = opts.autoEnhance || opts.exposureEv != 0.0 || opts.contrast != 0 ||
                        opts.highlights != 0 || opts.shadows != 0 || opts.vibrance != 0 ||
                        opts.warmth != 0 || opts.dehaze > 0 || opts.clarity > 0 ||
                        opts.deblur > 0 || opts.vignette != 0 ||
                        (opts.filter != PhotoFilter::None && opts.filterIntensity > 0) ||
                        opts.hsl.hasAny() || opts.splitTone.hasAny() ||
                        !opts.curve.isIdentity() || opts.fx.hasAny();
    if (!active || img.empty()) {
        return img;
    }

    cv::Mat alphaChannel;
    cv::Mat bgr;
    if (img.channels() == 4) {
        std::vector<cv::Mat> ch;
        cv::split(img, ch);
        alphaChannel = ch[3];
        cv::merge(std::vector<cv::Mat>{ch[0], ch[1], ch[2]}, bgr);
    } else if (img.channels() == 1) {
        cv::cvtColor(img, bgr, cv::COLOR_GRAY2BGR);
    } else {
        bgr = img.clone();
    }

    // 1. Upgraded 1-Click Auto-Enhance: Gray-World WB + Percentile Stretch + Lab CLAHE
    if (opts.autoEnhance) {
        const cv::Scalar meanBgr = cv::mean(bgr);
        const double avgGray = (meanBgr[0] + meanBgr[1] + meanBgr[2]) / 3.0;
        const double gainB = std::clamp(avgGray / std::max(1.0, meanBgr[0]), 0.80, 1.25);
        const double gainG = std::clamp(avgGray / std::max(1.0, meanBgr[1]), 0.80, 1.25);
        const double gainR = std::clamp(avgGray / std::max(1.0, meanBgr[2]), 0.80, 1.25);

        cv::Mat wb(bgr.size(), CV_8UC3);
        for (int y = 0; y < bgr.rows; ++y) {
            const auto* srcRow = bgr.ptr<cv::Vec3b>(y);
            auto* dstRow = wb.ptr<cv::Vec3b>(y);
            for (int x = 0; x < bgr.cols; ++x) {
                dstRow[x][0] = static_cast<uint8_t>(std::clamp(std::lround(srcRow[x][0] * (0.45 + 0.55 * gainB)), 0L, 255L));
                dstRow[x][1] = static_cast<uint8_t>(std::clamp(std::lround(srcRow[x][1] * (0.45 + 0.55 * gainG)), 0L, 255L));
                dstRow[x][2] = static_cast<uint8_t>(std::clamp(std::lround(srcRow[x][2] * (0.45 + 0.55 * gainR)), 0L, 255L));
            }
        }
        bgr = std::move(wb);

        cv::Mat lab;
        cv::cvtColor(bgr, lab, cv::COLOR_BGR2Lab);
        std::vector<cv::Mat> labCh;
        cv::split(lab, labCh);

        // Percentile auto-levels on L (1st..99th percentile)
        std::array<int, 256> hist{};
        for (int y = 0; y < labCh[0].rows; ++y) {
            const auto* row = labCh[0].ptr<uint8_t>(y);
            for (int x = 0; x < labCh[0].cols; ++x) {
                ++hist[row[x]];
            }
        }
        const int totalPx = labCh[0].rows * labCh[0].cols;
        int lowBin = 0, highBin = 255, acc = 0;
        for (int i = 0; i < 256; ++i) {
            acc += hist[i];
            if (acc >= totalPx / 100) { lowBin = i; break; }
        }
        acc = 0;
        for (int i = 255; i >= 0; --i) {
            acc += hist[i];
            if (acc >= totalPx / 100) { highBin = i; break; }
        }
        if (highBin > lowBin + 12) {
            cv::Mat stretched(labCh[0].size(), CV_8UC1);
            const double span = static_cast<double>(highBin - lowBin);
            for (int y = 0; y < labCh[0].rows; ++y) {
                const auto* sRow = labCh[0].ptr<uint8_t>(y);
                auto* dRow = stretched.ptr<uint8_t>(y);
                for (int x = 0; x < labCh[0].cols; ++x) {
                    const double norm = std::clamp((sRow[x] - lowBin) / span, 0.0, 1.0);
                    const double v = sRow[x] * 0.45 + (norm * 255.0) * 0.55;
                    dRow[x] = static_cast<uint8_t>(std::clamp(std::lround(v), 0L, 255L));
                }
            }
            labCh[0] = std::move(stretched);
        }

        auto clahe = cv::createCLAHE(2.2, cv::Size(8, 8));
        cv::Mat claheL;
        clahe->apply(labCh[0], claheL);
        cv::addWeighted(claheL, 0.55, labCh[0], 0.45, 0.0, labCh[0]);

        cv::merge(labCh, lab);
        cv::cvtColor(lab, bgr, cv::COLOR_Lab2BGR);
    }

    // 2. Dehaze (Dark Channel Prior atmospheric haze removal)
    if (opts.dehaze > 0) {
        const float omega = 0.72f * (static_cast<float>(std::clamp(opts.dehaze, 1, 100)) / 100.0f);
        cv::Mat dark(bgr.size(), CV_8UC1);
        for (int y = 0; y < bgr.rows; ++y) {
            const auto* row = bgr.ptr<cv::Vec3b>(y);
            auto* dRow = dark.ptr<uint8_t>(y);
            for (int x = 0; x < bgr.cols; ++x) {
                dRow[x] = std::min({row[x][0], row[x][1], row[x][2]});
            }
        }
        cv::erode(dark, dark, cv::getStructuringElement(cv::MORPH_RECT, cv::Size(9, 9)));
        cv::GaussianBlur(dark, dark, cv::Size(21, 21), 0.0);

        double maxDark = 255.0;
        cv::minMaxLoc(dark, nullptr, &maxDark);
        const float airlight = static_cast<float>(std::clamp(maxDark, 140.0, 248.0));

        cv::Mat dehazed(bgr.size(), CV_8UC3);
        for (int y = 0; y < bgr.rows; ++y) {
            const auto* row = bgr.ptr<cv::Vec3b>(y);
            const auto* dRow = dark.ptr<uint8_t>(y);
            auto* outRow = dehazed.ptr<cv::Vec3b>(y);
            for (int x = 0; x < bgr.cols; ++x) {
                const float t = std::max(0.28f, 1.0f - omega * (static_cast<float>(dRow[x]) / airlight));
                for (int c = 0; c < 3; ++c) {
                    const float rec = (static_cast<float>(row[x][c]) - airlight) / t + airlight;
                    outRow[x][c] = static_cast<uint8_t>(std::clamp(std::lround(rec), 0L, 255L));
                }
            }
        }
        bgr = std::move(dehazed);
    }

    // 3. Exposure, Contrast, Shadows, Highlights, and Warmth
    if (opts.exposureEv != 0.0 || opts.contrast != 0 || opts.warmth != 0 ||
        opts.shadows != 0 || opts.highlights != 0) {
        const float expScale = static_cast<float>(std::pow(2.0, std::clamp(opts.exposureEv, -2.0, 2.0)));
        const float contrastAlpha = 1.0f + static_cast<float>(std::clamp(opts.contrast, -50, 50)) / 100.0f;
        const float warmShift = static_cast<float>(std::clamp(opts.warmth, -50, 50)) * 0.9f;
        const float shAmount = static_cast<float>(std::clamp(opts.shadows, -100, 100)) / 100.0f;
        const float hiAmount = static_cast<float>(std::clamp(opts.highlights, -100, 100)) / 100.0f;

        for (int y = 0; y < bgr.rows; ++y) {
            auto* row = bgr.ptr<cv::Vec3b>(y);
            for (int x = 0; x < bgr.cols; ++x) {
                float b = row[x][0] * expScale;
                float g = row[x][1] * expScale;
                float r = row[x][2] * expScale;

                b = (b - 127.5f) * contrastAlpha + 127.5f - warmShift;
                g = (g - 127.5f) * contrastAlpha + 127.5f;
                r = (r - 127.5f) * contrastAlpha + 127.5f + warmShift;

                if (shAmount != 0.0f || hiAmount != 0.0f) {
                    const float lum = std::clamp((0.114f * b + 0.587f * g + 0.299f * r) / 255.0f, 0.0f, 1.0f);
                    const float sm = (1.0f - lum) * (1.0f - lum);
                    const float hm = lum * lum;
                    const float delta = (shAmount * sm * 75.0f) + (hiAmount * hm * 75.0f);
                    b += delta;
                    g += delta;
                    r += delta;
                }

                row[x][0] = static_cast<uint8_t>(std::clamp(std::lround(b), 0L, 255L));
                row[x][1] = static_cast<uint8_t>(std::clamp(std::lround(g), 0L, 255L));
                row[x][2] = static_cast<uint8_t>(std::clamp(std::lround(r), 0L, 255L));
            }
        }
    }

    // 4. Smart Vibrance
    const int effectiveVibrance = opts.vibrance + (opts.autoEnhance ? 16 : 0);
    if (effectiveVibrance != 0) {
        cv::Mat hsv;
        cv::cvtColor(bgr, hsv, cv::COLOR_BGR2HSV);
        const double vibAmount = static_cast<double>(std::clamp(effectiveVibrance, -50, 120)) / 100.0;
        for (int y = 0; y < hsv.rows; ++y) {
            auto* row = hsv.ptr<cv::Vec3b>(y);
            for (int x = 0; x < hsv.cols; ++x) {
                const double s = row[x][1] / 255.0;
                const double weight = vibAmount >= 0.0 ? (1.0 - s * 0.65) : 1.0;
                const double nextS = std::clamp(s * (1.0 + vibAmount * weight), 0.0, 1.0);
                row[x][1] = static_cast<uint8_t>(std::lround(nextS * 255.0));
            }
        }
        cv::cvtColor(hsv, bgr, cv::COLOR_HSV2BGR);
    }

    // 5. Richardson-Lucy Unblur / Deconvolution
    if (opts.deblur > 0) {
        bgr = applyRichardsonLucyDeblur(bgr, opts.deblur);
    }

    // 6. Clarity (edge-preserving detail boost)
    if (opts.clarity > 0) {
        cv::Mat detailed;
        cv::detailEnhance(bgr, detailed, 10.0f, 0.15f);
        const double blend = std::clamp(opts.clarity, 0, 100) / 100.0 * 0.75;
        cv::addWeighted(detailed, blend, bgr, 1.0 - blend, 0.0, bgr);
    }

    // 6b. Tone Curve LUT + 7-Channel Photoshop HSL Color Mixer + Split Toning
    bgr = applyToneCurveLut(bgr, opts.curve);
    bgr = applyHslColorMixer(bgr, opts.hsl);
    bgr = applySplitToning(bgr, opts.splitTone);

    // 7. Modern Color Filter / LUT Look
    bgr = applyPhotoFilter(bgr, opts.filter, opts.filterIntensity);

    // 7b. CapCut & Portrait Creative FX (Skin Smooth, Halation, Grain, Chromatic Split, Comic)
    bgr = applyCreativeFx(bgr, opts.fx);

    // 8. Smooth Radial Studio Vignette
    if (opts.vignette != 0) {
        const float vStrength = static_cast<float>(std::clamp(opts.vignette, -100, 100)) / 100.0f;
        const float cx = bgr.cols * 0.5f;
        const float cy = bgr.rows * 0.5f;
        for (int y = 0; y < bgr.rows; ++y) {
            auto* row = bgr.ptr<cv::Vec3b>(y);
            const float ny = (y - cy) / std::max(1.0f, cy);
            for (int x = 0; x < bgr.cols; ++x) {
                const float nx = (x - cx) / std::max(1.0f, cx);
                const float r2 = std::min(1.0f, (nx * nx + ny * ny) * 0.5f);
                const float gain = std::max(0.15f, 1.0f - vStrength * r2 * 0.72f);
                row[x][0] = static_cast<uint8_t>(std::clamp(std::lround(row[x][0] * gain), 0L, 255L));
                row[x][1] = static_cast<uint8_t>(std::clamp(std::lround(row[x][1] * gain), 0L, 255L));
                row[x][2] = static_cast<uint8_t>(std::clamp(std::lround(row[x][2] * gain), 0L, 255L));
            }
        }
    }

    if (!alphaChannel.empty()) {
        std::vector<cv::Mat> ch;
        cv::split(bgr, ch);
        ch.push_back(alphaChannel);
        cv::Mat bgra;
        cv::merge(ch, bgra);
        return bgra;
    }
    return bgr;
}

[[nodiscard]] cv::Mat applySubjectCutout(const cv::Mat& img, const CutoutOptions& opts) {
    if (!opts.enabled || img.empty() || img.cols < 16 || img.rows < 16) {
        return img;
    }

    cv::Mat bgr;
    if (img.channels() == 4) {
        cv::cvtColor(img, bgr, cv::COLOR_BGRA2BGR);
    } else if (img.channels() == 1) {
        cv::cvtColor(img, bgr, cv::COLOR_GRAY2BGR);
    } else {
        bgr = img;
    }

    const int insetPct = std::clamp(opts.insetPercent, 2, 30);
    const int mx = std::max(2, bgr.cols * insetPct / 100);
    const int my = std::max(2, bgr.rows * insetPct / 100);
    const cv::Rect fgRect(mx, my, std::max(4, bgr.cols - 2 * mx), std::max(4, bgr.rows - 2 * my));

    cv::Mat mask(bgr.size(), CV_8UC1, cv::Scalar(cv::GC_BGD));
    cv::Mat bgModel, fgModel;
    cv::grabCut(bgr, mask, fgRect, bgModel, fgModel,
                std::clamp(opts.iterations, 1, 6), cv::GC_INIT_WITH_RECT);

    // Binary foreground mask: definite FG or probable FG
    cv::Mat alpha(bgr.size(), CV_8UC1, cv::Scalar(0));
    for (int y = 0; y < mask.rows; ++y) {
        const auto* mRow = mask.ptr<uint8_t>(y);
        auto* aRow = alpha.ptr<uint8_t>(y);
        for (int x = 0; x < mask.cols; ++x) {
            if (mRow[x] == cv::GC_FGD || mRow[x] == cv::GC_PR_FGD) {
                aRow[x] = 255;
            }
        }
    }

    // Morphological clean-up & soft alpha edge feathering
    const cv::Mat kernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(3, 3));
    cv::morphologyEx(alpha, alpha, cv::MORPH_CLOSE, kernel);
    if (opts.featherRadius > 0) {
        int k = (std::clamp(opts.featherRadius, 1, 10) * 2) + 1;
        cv::GaussianBlur(alpha, alpha, cv::Size(k, k), 0.0);
    }

    std::vector<cv::Mat> ch;
    cv::split(bgr, ch);
    ch.push_back(alpha);
    cv::Mat bgra;
    cv::merge(ch, bgra);
    return bgra;
}

[[nodiscard]] cv::Mat applySharpening(const cv::Mat& img, int sharpenAmount) {
    if (sharpenAmount <= 0 || img.empty()) {
        return img;
    }

    cv::Mat alphaChannel;
    cv::Mat bgr;
    if (img.channels() == 4) {
        std::vector<cv::Mat> ch;
        cv::split(img, ch);
        alphaChannel = ch[3];
        cv::merge(std::vector<cv::Mat>{ch[0], ch[1], ch[2]}, bgr);
    } else {
        bgr = img;
    }

    const double amount = std::clamp(sharpenAmount, 0, 100) / 100.0 * 1.4;
    cv::Mat blurred;
    cv::GaussianBlur(bgr, blurred, cv::Size(0, 0), 1.2);
    cv::Mat sharp;
    cv::addWeighted(bgr, 1.0 + amount, blurred, -amount, 0.0, sharp);

    if (!alphaChannel.empty()) {
        std::vector<cv::Mat> ch;
        cv::split(sharp, ch);
        ch.push_back(alphaChannel);
        cv::Mat bgra;
        cv::merge(ch, bgra);
        return bgra;
    }
    return sharp;
}
} // namespace

Result<ProcessedImage> ImageProcessor::processDecoded(const DecodedImage& source,
                                                      const ProcessingOptions& options,
                                                      const std::atomic<bool>* cancelFlag,
                                                      const ProcessingProgressCallback& onProgress,
                                                      ProcessingStageCache* stageCache) {
    if (source.pixels.empty()) {
        return Result<ProcessedImage>::fail(ErrorCode::InvalidImage, "Source pixels are empty.");
    }

    auto report = [&](int pct, const std::string& stage) {
        if (onProgress) {
            onProgress(std::clamp(pct, 0, 100), stage);
        }
    };
    auto isCancelled = [&]() {
        return cancelFlag && cancelFlag->load(std::memory_order_relaxed);
    };

    if (stageCache && stageCache->sourceIdentity != &source) {
        stageCache->clear();
        stageCache->sourceIdentity = &source;
    }

    const auto startTime = std::chrono::steady_clock::now();
    report(3, "Preparing geometry...");

    // 1. Perspective 4-Corner Deskew + Crop + Rotate/Flip/Straighten (Geometry Stage)
    std::string geomKey =
        std::to_string(options.perspective.isModified()) + ":";
    if (options.perspective.isModified()) {
        for (const auto& pt : options.perspective.corners) {
            geomKey += std::to_string(static_cast<int>(std::lround(pt.x * 1000.0f))) + "," +
                       std::to_string(static_cast<int>(std::lround(pt.y * 1000.0f))) + ";";
        }
    }
    geomKey += "|" +
        std::to_string(options.crop.enabled) + ":" +
        std::to_string(options.crop.x) + "," + std::to_string(options.crop.y) + "," +
        std::to_string(options.crop.width) + "x" + std::to_string(options.crop.height) + "|" +
        std::to_string(options.resize.rotateQuarterTurns) + ":" +
        std::to_string(options.resize.flipHorizontal) + ":" +
        std::to_string(options.resize.flipVertical) + ":" +
        std::to_string(static_cast<int>(std::lround(options.resize.straightenDegrees * 10.0)));

    cv::Mat working;
    int cropOffsetX = 0;
    int cropOffsetY = 0;

    if (stageCache && stageCache->geomKey == geomKey && !stageCache->geomMat.empty()) {
        working = stageCache->geomMat;
        if (options.crop.enabled && !options.perspective.isModified()) {
            cropOffsetX = options.crop.x;
            cropOffsetY = options.crop.y;
        }
    } else {
        working = source.pixels;
        if (options.perspective.isModified()) {
            working = applyPerspectiveDeskew(working, options.perspective);
        }
        if (options.crop.enabled) {
            const CropRect& c = options.crop;
            if (c.width <= 0 || c.height <= 0 || c.x < 0 || c.y < 0 ||
                c.x + c.width > working.cols || c.y + c.height > working.rows) {
                return Result<ProcessedImage>::fail(
                    ErrorCode::InvalidCrop,
                    "Crop rectangle is out of image bounds or has non-positive dimensions.");
            }
            working = working(cv::Rect(c.x, c.y, c.width, c.height)).clone();
            if (!options.perspective.isModified()) {
                cropOffsetX = c.x;
                cropOffsetY = c.y;
            }
        }
        working = applyGeometryTransforms(working, options.resize);
        if (stageCache) {
            stageCache->geomKey = geomKey;
            stageCache->geomMat = working;
            stageCache->eraseKey.clear();
            stageCache->faceKey.clear();
            stageCache->denoiseKey.clear();
            stageCache->cutoutKey.clear();
            stageCache->upscaleKey.clear();
        }
    }

    if (isCancelled()) return Result<ProcessedImage>::fail(ErrorCode::Cancelled, "Processing cancelled.");

    // 1b. Magic Spot Healing & Object Eraser Brush (cached)
    std::string eraseKey = geomKey + "|er=off";
    if (options.erase.enabled && !options.erase.strokes.empty()) {
        eraseKey = geomKey + "|er=" + std::to_string(options.erase.strokes.size());
        for (const auto& s : options.erase.strokes) {
            eraseKey += ":" + std::to_string(s.radiusPx) + "," + std::to_string(s.points.size());
            if (!s.points.empty()) {
                eraseKey += "," + std::to_string(static_cast<int>(std::lround(s.points.front().x * 500.0f))) +
                            "," + std::to_string(static_cast<int>(std::lround(s.points.back().y * 500.0f)));
            }
        }
        if (stageCache && stageCache->eraseKey == eraseKey && !stageCache->erasedMat.empty()) {
            working = stageCache->erasedMat;
        } else {
            report(6, "Healing / Erasing Brush Regions...");
            working = applyMagicEraserInpaint(working, options.erase);
            if (stageCache) {
                stageCache->eraseKey = eraseKey;
                stageCache->erasedMat = working;
                stageCache->faceKey.clear();
                stageCache->denoiseKey.clear();
                stageCache->cutoutKey.clear();
                stageCache->upscaleKey.clear();
            }
        }
    }

    if (isCancelled()) return Result<ProcessedImage>::fail(ErrorCode::Cancelled, "Processing cancelled.");

    // 2. Privacy Redaction (AI Face detection cached by geomKey + confidence)
    std::string redactKey = "off";
    if (options.redaction.enabled) {
        redactKey = std::to_string(options.redaction.autoRedactFaces) + ":" +
                    std::to_string(static_cast<int>(options.redaction.style)) + ":" +
                    std::to_string(options.redaction.strength) + ":" +
                    std::to_string(options.redaction.boxes.size());
        for (const auto& b : options.redaction.boxes) {
            redactKey += ";" + std::to_string(b.x) + "," + std::to_string(b.y) + "," +
                         std::to_string(b.width) + "x" + std::to_string(b.height);
        }

        RedactionOptions resolvedRedact = options.redaction;
        if (options.redaction.autoRedactFaces) {
            const std::string fKey = geomKey + "|" + std::to_string(options.redaction.faceConfidence);
            std::vector<RedactionBox> detectedFaces;
            if (stageCache && stageCache->faceKey == fKey) {
                detectedFaces = stageCache->faceBoxes;
            } else {
                report(8, "Detecting faces (YuNet AI)...");
                auto facesRes = AiEngine::detectFaces(
                    working, options.redaction.faceConfidence, options.modelsDir);
                if (!facesRes) {
                    return Result<ProcessedImage>::fail(
                        facesRes.error().code, facesRes.error().message);
                }
                detectedFaces = std::move(facesRes.value());
                if (stageCache) {
                    stageCache->faceKey = fKey;
                    stageCache->faceBoxes = detectedFaces;
                }
            }
            for (const auto& fb : detectedFaces) {
                resolvedRedact.boxes.push_back(RedactionBox{
                    fb.x + cropOffsetX, fb.y + cropOffsetY, fb.width, fb.height});
            }
        }
        working = applyPrivacyRedaction(working, resolvedRedact, cropOffsetX, cropOffsetY);
    }

    if (isCancelled()) return Result<ProcessedImage>::fail(ErrorCode::Cancelled, "Processing cancelled.");

    // 3. Non-Local Means Denoising (cached so slider edits downstream stay instant)
    const std::string denoiseKey = eraseKey + "|" + redactKey + "|d=" + std::to_string(options.enhance.denoise);
    if (options.enhance.denoise > 0) {
        if (stageCache && stageCache->denoiseKey == denoiseKey && !stageCache->denoisedMat.empty()) {
            working = stageCache->denoisedMat;
        } else {
            report(16, "Denoising (Non-Local Means)...");
            working = applyDenoiseOnly(working, options.enhance.denoise);
            if (stageCache) {
                stageCache->denoiseKey = denoiseKey;
                stageCache->denoisedMat = working;
                stageCache->cutoutKey.clear();
                stageCache->upscaleKey.clear();
            }
        }
    }

    if (isCancelled()) return Result<ProcessedImage>::fail(ErrorCode::Cancelled, "Processing cancelled.");

    // 4. Smart Subject Cutout & Background Studio (Neural AI RMBG-1.4 or Classic GrabCut — raw mask cached!)
    std::string cutoutKey = denoiseKey + "|cut=off";
    if (options.cutout.enabled) {
        const cv::Mat preCutoutSrc = working;
        cutoutKey = denoiseKey + "|cut=" + std::to_string(options.cutout.useNeuralAi) + ":" +
                    std::to_string(options.useGpuAi) + ":" +
                    std::to_string(options.cutout.featherRadius) + ":" +
                    std::to_string(options.cutout.insetPercent) + ":" +
                    std::to_string(options.cutout.iterations);
        cv::Mat rawCutBgra;
        if (stageCache && stageCache->cutoutKey == cutoutKey && !stageCache->cutoutMat.empty()) {
            rawCutBgra = stageCache->cutoutMat;
        } else {
            report(25, options.cutout.useNeuralAi
                           ? "AI Background Removal (RMBG-1.4)..."
                           : "Removing Background (GrabCut)...");
            if (options.cutout.useNeuralAi) {
                auto bgRes = AiEngine::removeBackground(
                    working, options.cutout.featherRadius, options.modelsDir, options.useGpuAi);
                if (!bgRes) {
                    return Result<ProcessedImage>::fail(
                        bgRes.error().code, bgRes.error().message);
                }
                rawCutBgra = std::move(bgRes.value());
            } else {
                rawCutBgra = applySubjectCutout(working, options.cutout);
            }
            if (stageCache) {
                stageCache->cutoutKey = cutoutKey;
                stageCache->cutoutMat = rawCutBgra;
                stageCache->upscaleKey.clear();
            }
        }

        working = applyCutoutBackgroundStudio(rawCutBgra, preCutoutSrc, options.cutout);
        cutoutKey += "|bg=" + std::to_string(static_cast<int>(options.cutout.backgroundMode)) + ":" +
                     std::to_string(options.cutout.backgroundBlurRadius) + ":" +
                     std::to_string(options.cutout.subjectRelight) + ":" +
                     std::to_string(options.cutout.bgColor1R) + "," +
                     std::to_string(options.cutout.bgColor1G) + "," +
                     std::to_string(options.cutout.bgColor1B) + ":" +
                     std::to_string(options.cutout.bgColor2R) + "," +
                     std::to_string(options.cutout.bgColor2G) + "," +
                     std::to_string(options.cutout.bgColor2B) + ":" +
                     options.cutout.backgroundImagePath;
    }

    if (isCancelled()) return Result<ProcessedImage>::fail(ErrorCode::Cancelled, "Processing cancelled.");

    // 5. AI Super-Resolution (2x / 4x Real-ESRGAN ONNX — cached!)
    if (options.aiUpscale.enabled) {
        const std::string upKey = cutoutKey + "|up=" + std::to_string(options.aiUpscale.scaleFactor) +
                                  "|gpu=" + std::to_string(options.useGpuAi);
        if (stageCache && stageCache->upscaleKey == upKey && !stageCache->upscaledMat.empty()) {
            working = stageCache->upscaledMat;
        } else {
            report(35, "AI Super-Resolution starting...");
            auto upRes = AiEngine::upscaleImage(
                working, options.aiUpscale.scaleFactor, options.modelsDir, cancelFlag,
                [&](int tilePct, const std::string& stage) {
                    const int mappedPct = 35 + (tilePct * 48) / 100;
                    report(mappedPct, stage);
                },
                options.useGpuAi);
            if (!upRes) {
                return Result<ProcessedImage>::fail(
                    upRes.error().code, upRes.error().message);
            }
            working = std::move(upRes.value());
            if (stageCache) {
                stageCache->upscaleKey = upKey;
                stageCache->upscaledMat = working;
            }
        }
    }

    if (isCancelled()) return Result<ProcessedImage>::fail(ErrorCode::Cancelled, "Processing cancelled.");

    // 6. Studio Tone, Auto-Enhance, Shadows/Highlights, Dehaze, Deblur, Filters, Vignette
    report(84, "Applying Studio Tone & Filters...");
    working = applyStudioEnhanceAndFilters(working, options.enhance);

    // 7. Canvas Padding (E-commerce / Social Aspect Framing)
    working = applyCanvasPadding(working, options.canvasPad);

    // 8. Resize step
    auto targetSizeResult = computeTargetSize(working.cols, working.rows, options.resize);
    if (!targetSizeResult) {
        return Result<ProcessedImage>::fail(
            targetSizeResult.error().code,
            targetSizeResult.error().message);
    }

    const cv::Size targetSize = targetSizeResult.value();
    if (targetSize.width != working.cols || targetSize.height != working.rows) {
        report(87, "Resizing...");
        cv::Mat resized;
        cv::resize(working, resized, targetSize, 0.0, 0.0,
                   toOpenCvInterpolation(options.resize.interpolation));
        working = std::move(resized);
    }

    // 9. Post-resize Unsharp Mask Sharpening
    working = applySharpening(working, options.enhance.sharpen);

    // 10. Watermark overlay
    working = applyWatermark(working, options.watermark);

    report(90, "Encoding & Optimizing...");

    // 5. Encode (either direct quality or Target File Size binary search solver)
    const ImageFormat targetFormat = resolveTargetFormat(options.outputFormat, source.stats.format);
    const int clampedQuality = std::clamp(options.quality, 1, 100);
    const int clampedPngComp = std::clamp(options.pngCompression, 0, 9);

    std::vector<uint8_t> encodedBytes;
    int achievedQuality = clampedQuality;
    bool targetSizeUsed = options.targetSize.enabled;
    bool targetSizeMet = true;
    std::string encodeErr;

    const bool isLossy = (targetFormat == ImageFormat::Jpeg) ||
                         (targetFormat == ImageFormat::WebP && !options.webpLossless);

    if (options.targetSize.enabled) {
        const std::size_t maxBytes =
            static_cast<std::size_t>(std::max(5, options.targetSize.maxKilobytes)) * 1024ULL;
        targetSizeMet = false;

        if (isLossy) {
            cv::Mat currentMat = working;
            for (int scaleStep = 0; scaleStep < 5; ++scaleStep) {
                int lo = 8;
                int hi = 96;
                int bestQ = -1;
                std::vector<uint8_t> bestBuf;
                std::vector<uint8_t> smallestBuf;

                while (lo <= hi) {
                    const int mid = (lo + hi) / 2;
                    std::vector<uint8_t> candidate;
                    if (!encodeBuffer(currentMat, targetFormat, mid, clampedPngComp, false,
                                      options.jpegProgressive, options.jpegOptimize,
                                      candidate, encodeErr)) {
                        return Result<ProcessedImage>::fail(ErrorCode::EncodeFailed, encodeErr);
                    }
                    if (options.stripExif) {
                        candidate = MetadataInspector::stripMetadataChunks(candidate);
                    }

                    if (smallestBuf.empty() || candidate.size() < smallestBuf.size()) {
                        smallestBuf = candidate;
                    }

                    if (candidate.size() <= maxBytes) {
                        bestQ = mid;
                        bestBuf = std::move(candidate);
                        lo = mid + 1;
                    } else {
                        hi = mid - 1;
                    }
                }

                if (bestQ != -1) {
                    encodedBytes = std::move(bestBuf);
                    achievedQuality = bestQ;
                    working = currentMat;
                    targetSizeMet = true;
                    break;
                }

                encodedBytes = smallestBuf;
                achievedQuality = 8;
                working = currentMat;

                if (!options.targetSize.allowAutoDownscale ||
                    currentMat.cols <= 48 || currentMat.rows <= 48) {
                    break;
                }

                const double ratio = std::sqrt(
                    static_cast<double>(maxBytes) /
                    static_cast<double>(std::max<std::size_t>(1, smallestBuf.size())));
                const double scale = std::clamp(ratio * 0.90, 0.35, 0.85);
                const int nextW = std::max(32, static_cast<int>(std::lround(currentMat.cols * scale)));
                const int nextH = std::max(32, static_cast<int>(std::lround(currentMat.rows * scale)));
                cv::Mat downscaled;
                cv::resize(currentMat, downscaled, cv::Size(nextW, nextH), 0, 0, cv::INTER_AREA);
                currentMat = std::move(downscaled);
            }
        } else {
            // Lossless PNG or Lossless WebP target-size handling
            cv::Mat currentMat = working;
            for (int scaleStep = 0; scaleStep < 5; ++scaleStep) {
                std::vector<uint8_t> candidate;
                if (!encodeBuffer(currentMat, targetFormat, 100, 9, options.webpLossless,
                                  options.jpegProgressive, options.jpegOptimize,
                                  candidate, encodeErr)) {
                    return Result<ProcessedImage>::fail(ErrorCode::EncodeFailed, encodeErr);
                }
                if (options.stripExif) {
                    candidate = MetadataInspector::stripMetadataChunks(candidate);
                }
                encodedBytes = std::move(candidate);
                working = currentMat;
                if (encodedBytes.size() <= maxBytes) {
                    targetSizeMet = true;
                    break;
                }
                if (!options.targetSize.allowAutoDownscale ||
                    currentMat.cols <= 48 || currentMat.rows <= 48) {
                    break;
                }
                const double ratio = std::sqrt(
                    static_cast<double>(maxBytes) /
                    static_cast<double>(std::max<std::size_t>(1, encodedBytes.size())));
                const double scale = std::clamp(ratio * 0.88, 0.35, 0.85);
                const int nextW = std::max(32, static_cast<int>(std::lround(currentMat.cols * scale)));
                const int nextH = std::max(32, static_cast<int>(std::lround(currentMat.rows * scale)));
                cv::Mat downscaled;
                cv::resize(currentMat, downscaled, cv::Size(nextW, nextH), 0, 0, cv::INTER_AREA);
                currentMat = std::move(downscaled);
            }
        }
    } else {
        if (!encodeBuffer(working, targetFormat, clampedQuality, clampedPngComp,
                          options.webpLossless, options.jpegProgressive, options.jpegOptimize,
                          encodedBytes, encodeErr)) {
            return Result<ProcessedImage>::fail(ErrorCode::EncodeFailed, encodeErr);
        }
        if (options.stripExif) {
            encodedBytes = MetadataInspector::stripMetadataChunks(encodedBytes);
        }
    }

    // 6. Optional metadata preservation when stripExif is disabled
    if (!options.stripExif && !source.rawBytes.empty()) {
        const bool geometryUnchanged =
            !source.orientationBaked &&
            !options.crop.enabled &&
            !options.canvasPad.enabled &&
            working.cols == source.stats.width &&
            working.rows == source.stats.height;
        encodedBytes = MetadataInspector::preserveMetadataChunks(
            source.rawBytes, encodedBytes, geometryUnchanged);
    }

    // 7. Perceptual SSIM quality score
    double ssimPercent = 100.0;
    if (isLossy) {
        cv::Mat decodedOut = cv::imdecode(encodedBytes, cv::IMREAD_UNCHANGED);
        if (!decodedOut.empty()) {
            cv::Mat refComparable = (targetFormat == ImageFormat::Jpeg && working.channels() == 4)
                ? flattenAlphaOnWhite(working)
                : working;
            ssimPercent = computeSsimPercent(refComparable, decodedOut);
        }
    }

    const int outChannels = (targetFormat == ImageFormat::Jpeg && working.channels() == 4)
        ? 3
        : working.channels();

    const auto endTime = std::chrono::steady_clock::now();
    const double elapsedMs = std::chrono::duration<double, std::milli>(endTime - startTime).count();

    ProcessedImage output;
    output.outputStats = ImageStats{
        working.cols,
        working.rows,
        outChannels,
        static_cast<std::uint64_t>(encodedBytes.size()),
        targetFormat
    };
    output.originalStats = source.stats;
    output.originalMetadata = source.metadata;
    output.outputMetadata = MetadataInspector::inspect(encodedBytes);
    output.histogram = computeHistogram(working);
    output.encodedBytes = std::move(encodedBytes);
    output.achievedQuality = achievedQuality;
    output.targetSizeUsed = targetSizeUsed;
    output.targetSizeMet = targetSizeMet;
    output.ssimPercent = ssimPercent;
    output.orientationBaked = source.orientationBaked;
    output.elapsedMs = elapsedMs;

    return Result<ProcessedImage>::ok(std::move(output));
}

Result<ProcessedImage> ImageProcessor::processFileToMemory(const std::filesystem::path& inputPath,
                                                             const ProcessingOptions& options) {
    auto loaded = loadFromFile(inputPath);
    if (!loaded) {
        return Result<ProcessedImage>::fail(loaded.error().code, loaded.error().message);
    }
    return processDecoded(loaded.value(), options);
}

Result<std::filesystem::path> ImageProcessor::buildSafeOutputPath(
    const std::filesystem::path& inputPath,
    const std::filesystem::path& outputDir,
    ImageFormat targetFormat,
    const std::string& suffix,
    bool allowOverwrite,
    const std::string& namingTemplate,
    int width,
    int height,
    std::size_t index) {

    const std::filesystem::path resolvedDir = outputDir.empty()
        ? inputPath.parent_path()
        : outputDir;

    const std::string ext = extensionForFormat(targetFormat);
    const std::string stem = inputPath.stem().string();
    auto sanitizeFilename = [](const std::string& raw) {
        std::string clean;
        for (char ch : raw) {
            if (ch != '/' && ch != '\\' && ch != ':' && ch != '*' &&
                ch != '?' && ch != '"' && ch != '<' && ch != '>' && ch != '|') {
                clean.push_back(ch);
            }
        }
        return clean;
    };

    std::string effectiveSuffix = sanitizeFilename(suffix);
    if (effectiveSuffix.empty()) {
        effectiveSuffix = "_processed";
    }

    auto replaceAll = [](std::string& s, const std::string& from, const std::string& to) {
        std::size_t pos = 0;
        while ((pos = s.find(from, pos)) != std::string::npos) {
            s.replace(pos, from.length(), to);
            pos += to.length();
        }
    };

    std::string fmtLower = formatToString(targetFormat);
    std::transform(fmtLower.begin(), fmtLower.end(), fmtLower.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });

    std::string templatedBase = namingTemplate.empty() ? std::string("{name}{suffix}") : namingTemplate;
    replaceAll(templatedBase, "{name}", stem);
    replaceAll(templatedBase, "{suffix}", effectiveSuffix);
    replaceAll(templatedBase, "{w}", width > 0 ? std::to_string(width) : std::string("origW"));
    replaceAll(templatedBase, "{h}", height > 0 ? std::to_string(height) : std::string("origH"));
    replaceAll(templatedBase, "{fmt}", fmtLower);
    replaceAll(templatedBase, "{idx}", std::to_string(index + 1));
    templatedBase = sanitizeFilename(templatedBase);
    if (templatedBase.empty()) {
        templatedBase = stem + effectiveSuffix;
    }

    std::error_code ec;
    const auto canonicalInput = std::filesystem::weakly_canonical(inputPath, ec);

    auto sameAsInput = [&](const std::filesystem::path& candidate) {
        std::error_code candEc;
        return std::filesystem::weakly_canonical(candidate, candEc) == canonicalInput;
    };

    if (allowOverwrite) {
        std::filesystem::path direct = resolvedDir / (stem + ext);
        return Result<std::filesystem::path>::ok(std::move(direct));
    }

    const bool customPatternUsed =
        (!namingTemplate.empty() && namingTemplate != "{name}{suffix}");
    std::filesystem::path candidate = customPatternUsed
        ? (resolvedDir / (templatedBase + ext))
        : (resolvedDir / (stem + ext));

    if (sameAsInput(candidate) || std::filesystem::exists(candidate, ec)) {
        candidate = resolvedDir / (templatedBase + ext);
    }

    int counter = 1;
    while (sameAsInput(candidate) || std::filesystem::exists(candidate, ec)) {
        candidate = resolvedDir / (templatedBase + "_" + std::to_string(counter) + ext);
        ++counter;
        if (counter > 10000) {
            return Result<std::filesystem::path>::fail(
                ErrorCode::OverwriteBlocked,
                "Could not find a unique non-overwriting output filename.");
        }
    }

    return Result<std::filesystem::path>::ok(std::move(candidate));
}

Result<BatchItemResult> ImageProcessor::processAndSaveFile(const std::filesystem::path& inputPath,
                                                             const std::filesystem::path& outputDir,
                                                             const ProcessingOptions& options) {
    auto loaded = loadFromFile(inputPath);
    if (!loaded) {
        return Result<BatchItemResult>::fail(loaded.error().code, loaded.error().message);
    }

    auto processed = processDecoded(loaded.value(), options);
    if (!processed) {
        return Result<BatchItemResult>::fail(processed.error().code, processed.error().message);
    }

    const ImageFormat targetFormat = processed.value().outputStats.format;
    auto outputPathResult = buildSafeOutputPath(
        inputPath, outputDir, targetFormat, options.outputSuffix, options.allowOverwrite,
        options.namingTemplate,
        processed.value().outputStats.width,
        processed.value().outputStats.height,
        0);
    if (!outputPathResult) {
        return Result<BatchItemResult>::fail(
            outputPathResult.error().code,
            outputPathResult.error().message);
    }

    const std::filesystem::path outPath = outputPathResult.value();
    std::error_code ec;
    if (!outPath.parent_path().empty()) {
        std::filesystem::create_directories(outPath.parent_path(), ec);
        if (ec) {
            return Result<BatchItemResult>::fail(
                ErrorCode::IoError,
                "Failed to create output directory: " + outPath.parent_path().string());
        }
    }

    if (!options.allowOverwrite) {
        std::error_code eqEc;
        if (std::filesystem::weakly_canonical(outPath, eqEc) ==
            std::filesystem::weakly_canonical(inputPath, eqEc)) {
            return Result<BatchItemResult>::fail(
                ErrorCode::OverwriteBlocked,
                "Refused to overwrite original image file: " + inputPath.string());
        }
    }

    std::ofstream outFile(outPath, std::ios::binary | std::ios::trunc);
    if (!outFile) {
        return Result<BatchItemResult>::fail(
            ErrorCode::IoError,
            "Failed to open output file for writing: " + outPath.string());
    }

    const auto& bytes = processed.value().encodedBytes;
    outFile.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    outFile.flush();
    if (!outFile) {
        return Result<BatchItemResult>::fail(
            ErrorCode::IoError,
            "Failed while writing output file: " + outPath.string());
    }

    BatchItemResult item;
    item.inputPath = inputPath;
    item.outputPath = outPath;
    item.success = true;
    item.originalStats = processed.value().originalStats;
    item.outputStats = processed.value().outputStats;
    item.metadataStripped = options.stripExif &&
                            processed.value().originalMetadata.hasAnyMetadata() &&
                            !processed.value().outputMetadata.hasAnyMetadata();
    item.targetSizeMet = processed.value().targetSizeMet;
    item.ssimPercent = processed.value().ssimPercent;
    item.elapsedMs = processed.value().elapsedMs;

    return Result<BatchItemResult>::ok(std::move(item));
}

} // namespace pixelforge::core
