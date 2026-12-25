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
    const std::string displayText = normalizeWatermarkText(opts.text);
    if (!opts.enabled || displayText.empty() || img.empty()) {
        return img;
    }

    cv::Mat base = img.clone();
    if (base.channels() == 1) {
        cv::cvtColor(base, base, cv::COLOR_GRAY2BGR);
    }

    // Extract BGR overlay for clean OpenCV text drawing, then blend back
    cv::Mat overlay;
    if (base.channels() == 4) {
        cv::cvtColor(base, overlay, cv::COLOR_BGRA2BGR);
    } else {
        overlay = base.clone();
    }

    const int minDim = std::min(overlay.cols, overlay.rows);
    const double desiredTextPx = std::max(14.0, minDim * (std::clamp(opts.sizePercent, 1.0, 15.0) / 100.0));
    const double fontScale = std::max(0.45, desiredTextPx / 22.0);
    const int thickness = std::max(1, static_cast<int>(std::lround(fontScale * 1.8)));
    const int fontFace = cv::FONT_HERSHEY_DUPLEX;

    int baseline = 0;
    const cv::Size textSize = cv::getTextSize(displayText, fontFace, fontScale, thickness, &baseline);
    const int margin = std::max(12, static_cast<int>(std::lround(minDim * 0.03)));

    const cv::Scalar shadowColor(0, 0, 0);
    const cv::Scalar textColor(opts.b, opts.g, opts.r);
    const int shadowShift = std::max(1, thickness);

    auto drawAt = [&](cv::Point origin) {
        cv::putText(overlay, displayText, origin + cv::Point(shadowShift, shadowShift),
                    fontFace, fontScale, shadowColor, thickness, cv::LINE_AA);
        cv::putText(overlay, displayText, origin,
                    fontFace, fontScale, textColor, thickness, cv::LINE_AA);
    };

    switch (opts.position) {
        case WatermarkPosition::TopLeft:
            drawAt(cv::Point(margin, margin + textSize.height));
            break;
        case WatermarkPosition::TopRight:
            drawAt(cv::Point(std::max(margin, overlay.cols - textSize.width - margin),
                             margin + textSize.height));
            break;
        case WatermarkPosition::BottomLeft:
            drawAt(cv::Point(margin, std::max(textSize.height, overlay.rows - margin)));
            break;
        case WatermarkPosition::BottomRight:
            drawAt(cv::Point(std::max(margin, overlay.cols - textSize.width - margin),
                             std::max(textSize.height, overlay.rows - margin)));
            break;
        case WatermarkPosition::Center:
            drawAt(cv::Point(std::max(0, (overlay.cols - textSize.width) / 2),
                             std::max(textSize.height, (overlay.rows + textSize.height) / 2)));
            break;
        case WatermarkPosition::Tiled: {
            const int stepX = std::max(textSize.width + margin * 3, overlay.cols / 3);
            const int stepY = std::max(textSize.height + margin * 4, overlay.rows / 3);
            int rowIdx = 0;
            for (int y = margin + textSize.height; y < overlay.rows - margin / 2; y += stepY, ++rowIdx) {
                const int stagger = (rowIdx % 2 == 1) ? stepX / 2 : 0;
                for (int x = margin + stagger; x < overlay.cols - margin / 2; x += stepX) {
                    drawAt(cv::Point(x, y));
                }
            }
            break;
        }
    }

    const double alpha = std::clamp(opts.opacity, 0.05, 1.0);
    if (base.channels() == 4) {
        cv::Mat baseBgr;
        cv::cvtColor(base, baseBgr, cv::COLOR_BGRA2BGR);
        cv::Mat blendedBgr;
        cv::addWeighted(overlay, alpha, baseBgr, 1.0 - alpha, 0.0, blendedBgr);

        std::vector<cv::Mat> bgraChannels;
        cv::split(base, bgraChannels);
        std::vector<cv::Mat> bgrChannels;
        cv::split(blendedBgr, bgrChannels);
        bgrChannels.push_back(bgraChannels[3]); // Preserve original alpha
        cv::merge(bgrChannels, base);
        return base;
    }

    cv::Mat blended;
    cv::addWeighted(overlay, alpha, base, 1.0 - alpha, 0.0, blended);
    return blended;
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
    // Check if any post-denoise enhancement or filter is active
    const bool active = opts.autoEnhance || opts.exposureEv != 0.0 || opts.contrast != 0 ||
                        opts.highlights != 0 || opts.shadows != 0 || opts.vibrance != 0 ||
                        opts.warmth != 0 || opts.dehaze > 0 || opts.clarity > 0 ||
                        opts.deblur > 0 || opts.vignette != 0 ||
                        (opts.filter != PhotoFilter::None && opts.filterIntensity > 0);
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

    // 7. Modern Color Filter / LUT Look
    bgr = applyPhotoFilter(bgr, opts.filter, opts.filterIntensity);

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

    // 1. Crop + Rotate/Flip/Straighten (Geometry Stage)
    const std::string geomKey =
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
        if (options.crop.enabled) {
            cropOffsetX = options.crop.x;
            cropOffsetY = options.crop.y;
        }
    } else {
        working = source.pixels;
        if (options.crop.enabled) {
            const CropRect& c = options.crop;
            if (c.width <= 0 || c.height <= 0 || c.x < 0 || c.y < 0 ||
                c.x + c.width > working.cols || c.y + c.height > working.rows) {
                return Result<ProcessedImage>::fail(
                    ErrorCode::InvalidCrop,
                    "Crop rectangle is out of image bounds or has non-positive dimensions.");
            }
            working = working(cv::Rect(c.x, c.y, c.width, c.height)).clone();
            cropOffsetX = c.x;
            cropOffsetY = c.y;
        }
        working = applyGeometryTransforms(working, options.resize);
        if (stageCache) {
            stageCache->geomKey = geomKey;
            stageCache->geomMat = working;
            stageCache->faceKey.clear();
            stageCache->denoiseKey.clear();
            stageCache->cutoutKey.clear();
            stageCache->upscaleKey.clear();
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
    const std::string denoiseKey = geomKey + "|" + redactKey + "|d=" + std::to_string(options.enhance.denoise);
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

    // 4. Smart Subject Cutout (Neural AI RMBG-1.4 or Classic GrabCut — cached!)
    std::string cutoutKey = denoiseKey + "|cut=off";
    if (options.cutout.enabled) {
        cutoutKey = denoiseKey + "|cut=" + std::to_string(options.cutout.useNeuralAi) + ":" +
                    std::to_string(options.cutout.featherRadius) + ":" +
                    std::to_string(options.cutout.insetPercent) + ":" +
                    std::to_string(options.cutout.iterations);
        if (stageCache && stageCache->cutoutKey == cutoutKey && !stageCache->cutoutMat.empty()) {
            working = stageCache->cutoutMat;
        } else {
            report(25, options.cutout.useNeuralAi
                           ? "AI Background Removal (RMBG-1.4)..."
                           : "Removing Background (GrabCut)...");
            if (options.cutout.useNeuralAi) {
                auto bgRes = AiEngine::removeBackground(
                    working, options.cutout.featherRadius, options.modelsDir);
                if (!bgRes) {
                    return Result<ProcessedImage>::fail(
                        bgRes.error().code, bgRes.error().message);
                }
                working = std::move(bgRes.value());
            } else {
                working = applySubjectCutout(working, options.cutout);
            }
            if (stageCache) {
                stageCache->cutoutKey = cutoutKey;
                stageCache->cutoutMat = working;
                stageCache->upscaleKey.clear();
            }
        }
    }

    if (isCancelled()) return Result<ProcessedImage>::fail(ErrorCode::Cancelled, "Processing cancelled.");

    // 5. AI Super-Resolution (2x / 4x Real-ESRGAN ONNX — cached!)
    if (options.aiUpscale.enabled) {
        const std::string upKey = cutoutKey + "|up=" + std::to_string(options.aiUpscale.scaleFactor);
        if (stageCache && stageCache->upscaleKey == upKey && !stageCache->upscaledMat.empty()) {
            working = stageCache->upscaledMat;
        } else {
            report(35, "AI Super-Resolution starting...");
            auto upRes = AiEngine::upscaleImage(
                working, options.aiUpscale.scaleFactor, options.modelsDir, cancelFlag,
                [&](int tilePct, const std::string& stage) {
                    const int mappedPct = 35 + (tilePct * 48) / 100;
                    report(mappedPct, stage);
                });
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
    bool allowOverwrite) {

    const std::filesystem::path resolvedDir = outputDir.empty()
        ? inputPath.parent_path()
        : outputDir;

    const std::string ext = extensionForFormat(targetFormat);
    const std::string stem = inputPath.stem().string();
    std::string effectiveSuffix;
    for (char ch : suffix) {
        if (ch != '/' && ch != '\\' && ch != ':' && ch != '*' &&
            ch != '?' && ch != '"' && ch != '<' && ch != '>' && ch != '|') {
            effectiveSuffix.push_back(ch);
        }
    }
    if (effectiveSuffix.empty()) {
        effectiveSuffix = "_processed";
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

    std::filesystem::path candidate = resolvedDir / (stem + ext);
    if (sameAsInput(candidate) || std::filesystem::exists(candidate, ec)) {
        candidate = resolvedDir / (stem + effectiveSuffix + ext);
    }

    int counter = 1;
    while (sameAsInput(candidate) || std::filesystem::exists(candidate, ec)) {
        candidate = resolvedDir / (stem + effectiveSuffix + "_" + std::to_string(counter) + ext);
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
        inputPath, outputDir, targetFormat, options.outputSuffix, options.allowOverwrite);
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
