#include "core/AiEngine.hpp"
#include "core/BatchProcessor.hpp"
#include "core/DuplicateDetector.hpp"
#include "core/ImageProcessor.hpp"
#include "core/MetadataInspector.hpp"
#include "core/Types.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace pixelforge::core;

#define PF_ASSERT(cond, msg)                                                      \
    do {                                                                          \
        if (!(cond)) {                                                            \
            throw std::runtime_error(std::string("Assertion failed: ") + (msg));  \
        }                                                                         \
    } while (false)

struct TempDirGuard {
    std::filesystem::path path;

    TempDirGuard() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() / ("pixelforge_test_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

cv::Mat makeTexturedTestImage(int width, int height, int channels = 3) {
    cv::Mat img(height, width, channels == 4 ? CV_8UC4 : CV_8UC3);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const uint8_t b = static_cast<uint8_t>((x * 7 + y * 3) % 256);
            const uint8_t g = static_cast<uint8_t>((x * 13 + y * 11) % 256);
            const uint8_t r = static_cast<uint8_t>(((x ^ y) * 17) % 256);
            if (channels == 4) {
                const uint8_t a = static_cast<uint8_t>((x < width / 2) ? 128 : 255);
                img.at<cv::Vec4b>(y, x) = cv::Vec4b(b, g, r, a);
            } else {
                img.at<cv::Vec3b>(y, x) = cv::Vec3b(b, g, r);
            }
        }
    }
    return img;
}

void writeBytes(const std::filesystem::path& path, const std::vector<uint8_t>& data) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    PF_ASSERT(static_cast<bool>(f), "Could not open temp file for writing");
    f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    f.flush();
    PF_ASSERT(static_cast<bool>(f), "Could not flush temp file");
}

std::vector<uint8_t> readBytes(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    PF_ASSERT(static_cast<bool>(f), "Could not open file for reading");
    const auto sz = f.tellg();
    std::vector<uint8_t> buf(static_cast<std::size_t>(sz));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(buf.data()), sz);
    return buf;
}

// Injects a valid Little-Endian TIFF APP1 EXIF segment with Orientation=6, Make, and GPS pointer.
std::vector<uint8_t> injectRichJpegExif(const std::vector<uint8_t>& jpeg, uint16_t orientation = 6) {
    PF_ASSERT(jpeg.size() > 4 && jpeg[0] == 0xFF && jpeg[1] == 0xD8, "Expected valid JPEG");

    std::vector<uint8_t> exif;
    // "Exif\0\0"
    exif.insert(exif.end(), {'E', 'x', 'i', 'f', 0x00, 0x00});
    // TIFF header: "II", 42 (LE), IFD0 offset = 8
    exif.insert(exif.end(), {'I', 'I', 0x2A, 0x00, 0x08, 0x00, 0x00, 0x00});
    // IFD0 entry count = 3 (LE)
    exif.push_back(0x03);
    exif.push_back(0x00);

    auto pushIfdEntry = [&](uint16_t tag, uint16_t type, uint32_t count, uint32_t value) {
        exif.push_back(static_cast<uint8_t>(tag & 0xFFU));
        exif.push_back(static_cast<uint8_t>(tag >> 8U));
        exif.push_back(static_cast<uint8_t>(type & 0xFFU));
        exif.push_back(static_cast<uint8_t>(type >> 8U));
        exif.push_back(static_cast<uint8_t>(count & 0xFFU));
        exif.push_back(static_cast<uint8_t>((count >> 8U) & 0xFFU));
        exif.push_back(static_cast<uint8_t>((count >> 16U) & 0xFFU));
        exif.push_back(static_cast<uint8_t>((count >> 24U) & 0xFFU));
        exif.push_back(static_cast<uint8_t>(value & 0xFFU));
        exif.push_back(static_cast<uint8_t>((value >> 8U) & 0xFFU));
        exif.push_back(static_cast<uint8_t>((value >> 16U) & 0xFFU));
        exif.push_back(static_cast<uint8_t>((value >> 24U) & 0xFFU));
    };

    // 0x010F Make ("SONY"), 0x0112 Orientation, 0x8825 GPS IFD pointer
    pushIfdEntry(0x010F, 2, 4, 0x594E4F53U);
    pushIfdEntry(0x0112, 3, 1, orientation);
    pushIfdEntry(0x8825, 4, 1, 64);
    // Next IFD offset = 0
    exif.insert(exif.end(), {0x00, 0x00, 0x00, 0x00});

    const uint16_t segLen = static_cast<uint16_t>(2 + exif.size());
    std::vector<uint8_t> out;
    out.push_back(0xFF);
    out.push_back(0xD8);
    out.push_back(0xFF);
    out.push_back(0xE1);
    out.push_back(static_cast<uint8_t>((segLen >> 8U) & 0xFFU));
    out.push_back(static_cast<uint8_t>(segLen & 0xFFU));
    out.insert(out.end(), exif.begin(), exif.end());
    out.insert(out.end(), jpeg.begin() + 2, jpeg.end());
    return out;
}

std::vector<uint8_t> injectSyntheticPngTextChunk(const std::vector<uint8_t>& png) {
    PF_ASSERT(png.size() > 33, "Expected valid PNG");
    const std::string payload = "Comment\0CreatedWithTest";
    const uint32_t len = 23;
    std::vector<uint8_t> chunk;
    chunk.push_back(0);
    chunk.push_back(0);
    chunk.push_back(0);
    chunk.push_back(static_cast<uint8_t>(len));
    chunk.push_back('t');
    chunk.push_back('E');
    chunk.push_back('X');
    chunk.push_back('t');
    chunk.insert(chunk.end(), payload.begin(), payload.begin() + len);
    chunk.insert(chunk.end(), {0x00, 0x00, 0x00, 0x00});

    std::vector<uint8_t> out;
    const std::size_t insertPos = png.size() - 12;
    out.insert(out.end(), png.begin(), png.begin() + static_cast<std::ptrdiff_t>(insertPos));
    out.insert(out.end(), chunk.begin(), chunk.end());
    out.insert(out.end(), png.begin() + static_cast<std::ptrdiff_t>(insertPos), png.end());
    return out;
}

void testInvalidAndMissingFiles(const TempDirGuard& tmp) {
    auto missing = ImageProcessor::loadFromFile(tmp.path / "does_not_exist.jpg");
    PF_ASSERT(!missing.hasValue(), "Missing file must fail");
    PF_ASSERT(missing.error().code == ErrorCode::FileNotFound, "Expected FileNotFound");

    const auto emptyPath = tmp.path / "empty.png";
    writeBytes(emptyPath, {});
    auto emptyRes = ImageProcessor::loadFromFile(emptyPath);
    PF_ASSERT(!emptyRes.hasValue(), "Empty file must fail");

    const auto garbagePath = tmp.path / "corrupt.jpg";
    writeBytes(garbagePath, {0x01, 0x02, 0x03, 0x04, 0x55, 0x66});
    auto corruptRes = ImageProcessor::loadFromFile(garbagePath);
    PF_ASSERT(!corruptRes.hasValue(), "Corrupt file must fail");
    PF_ASSERT(corruptRes.error().code == ErrorCode::InvalidImage, "Expected InvalidImage");
}

void testResizeModes() {
    const cv::Mat img = makeTexturedTestImage(800, 400);
    std::vector<uint8_t> pngBytes;
    PF_ASSERT(cv::imencode(".png", img, pngBytes), "Encode test PNG failed");

    auto decoded = ImageProcessor::loadFromMemory(pngBytes, "test.png");
    PF_ASSERT(decoded.hasValue(), "Load from memory failed");

    ProcessingOptions fitOpts;
    fitOpts.resize.mode = ResizeMode::FitWithin;
    fitOpts.resize.width = 400;
    fitOpts.resize.height = 400;
    auto fitRes = ImageProcessor::processDecoded(decoded.value(), fitOpts);
    PF_ASSERT(fitRes.hasValue(), "FitWithin resize failed");
    PF_ASSERT(fitRes.value().outputStats.width == 400 && fitRes.value().outputStats.height == 200,
              "FitWithin dimensions mismatch");

    ProcessingOptions exactOpts;
    exactOpts.resize.mode = ResizeMode::ExactDimensions;
    exactOpts.resize.width = 300;
    exactOpts.resize.height = 300;
    exactOpts.resize.keepAspectRatio = false;
    auto exactRes = ImageProcessor::processDecoded(decoded.value(), exactOpts);
    PF_ASSERT(exactRes.hasValue(), "Exact resize failed");
    PF_ASSERT(exactRes.value().outputStats.width == 300 && exactRes.value().outputStats.height == 300,
              "Exact dimensions mismatch");

    ProcessingOptions pctOpts;
    pctOpts.resize.mode = ResizeMode::Percentage;
    pctOpts.resize.scalePercent = 25.0;
    auto pctRes = ImageProcessor::processDecoded(decoded.value(), pctOpts);
    PF_ASSERT(pctRes.hasValue(), "Percentage resize failed");
    PF_ASSERT(pctRes.value().outputStats.width == 200 && pctRes.value().outputStats.height == 100,
              "Percentage dimensions mismatch");

    ProcessingOptions badOpts;
    badOpts.resize.mode = ResizeMode::ExactDimensions;
    badOpts.resize.width = 0;
    badOpts.resize.height = 100;
    auto badRes = ImageProcessor::processDecoded(decoded.value(), badOpts);
    PF_ASSERT(!badRes.hasValue(), "Zero-width resize must fail");
    PF_ASSERT(badRes.error().code == ErrorCode::InvalidResize, "Expected InvalidResize");
}

void testCropValidation() {
    const cv::Mat img = makeTexturedTestImage(400, 300);
    std::vector<uint8_t> pngBytes;
    PF_ASSERT(cv::imencode(".png", img, pngBytes), "Encode crop PNG failed");

    auto decoded = ImageProcessor::loadFromMemory(pngBytes, "crop.png");
    PF_ASSERT(decoded.hasValue(), "Load crop PNG failed");

    ProcessingOptions validCrop;
    validCrop.crop = CropRect{true, 50, 40, 120, 90};
    auto res = ImageProcessor::processDecoded(decoded.value(), validCrop);
    PF_ASSERT(res.hasValue(), "Valid crop failed");
    PF_ASSERT(res.value().outputStats.width == 120 && res.value().outputStats.height == 90,
              "Cropped dimensions mismatch");

    ProcessingOptions oobCrop;
    oobCrop.crop = CropRect{true, 350, 250, 100, 100};
    auto bad = ImageProcessor::processDecoded(decoded.value(), oobCrop);
    PF_ASSERT(!bad.hasValue(), "Out-of-bounds crop must fail");
    PF_ASSERT(bad.error().code == ErrorCode::InvalidCrop, "Expected InvalidCrop");
}

void testFormatConversionQualityAndSsim() {
    const cv::Mat rgbaImg = makeTexturedTestImage(320, 240, 4);
    std::vector<uint8_t> pngBytes;
    PF_ASSERT(cv::imencode(".png", rgbaImg, pngBytes), "Encode RGBA PNG failed");

    auto decoded = ImageProcessor::loadFromMemory(pngBytes, "alpha.png");
    PF_ASSERT(decoded.hasValue(), "Load RGBA PNG failed");
    PF_ASSERT(decoded.value().stats.channels == 4, "Expected 4 channels");

    ProcessingOptions jpgLow;
    jpgLow.outputFormat = ImageFormat::Jpeg;
    jpgLow.quality = 15;
    auto lowRes = ImageProcessor::processDecoded(decoded.value(), jpgLow);
    PF_ASSERT(lowRes.hasValue(), "RGBA -> JPEG low quality failed");
    PF_ASSERT(lowRes.value().outputStats.channels == 3, "JPEG output must be 3 channels");
    PF_ASSERT(detectFormatFromBytes(lowRes.value().encodedBytes) == ImageFormat::Jpeg,
              "Output bytes must be JPEG");

    ProcessingOptions jpgHigh = jpgLow;
    jpgHigh.quality = 95;
    auto highRes = ImageProcessor::processDecoded(decoded.value(), jpgHigh);
    PF_ASSERT(highRes.hasValue(), "RGBA -> JPEG high quality failed");
    PF_ASSERT(lowRes.value().encodedBytes.size() < highRes.value().encodedBytes.size(),
              "Lower JPEG quality should yield smaller byte size");
    PF_ASSERT(highRes.value().ssimPercent > lowRes.value().ssimPercent,
              "Higher JPEG quality should have higher SSIM score");

    ProcessingOptions webpLossy;
    webpLossy.outputFormat = ImageFormat::WebP;
    webpLossy.quality = 20;
    auto webpLow = ImageProcessor::processDecoded(decoded.value(), webpLossy);
    PF_ASSERT(webpLow.hasValue(), "WebP lossy low-quality conversion failed");

    ProcessingOptions webpHighOpts = webpLossy;
    webpHighOpts.quality = 95;
    auto webpHigh = ImageProcessor::processDecoded(decoded.value(), webpHighOpts);
    PF_ASSERT(webpHigh.hasValue(), "WebP lossy high-quality conversion failed");
    PF_ASSERT(webpLow.value().encodedBytes.size() < webpHigh.value().encodedBytes.size(),
              "Lower WebP quality should yield smaller byte size");

    ProcessingOptions webpLossless;
    webpLossless.outputFormat = ImageFormat::WebP;
    webpLossless.webpLossless = true;
    auto webpFull = ImageProcessor::processDecoded(decoded.value(), webpLossless);
    PF_ASSERT(webpFull.hasValue(), "WebP lossless conversion failed");
    PF_ASSERT(webpFull.value().outputStats.channels == 4,
              "Lossless WebP should preserve 4-channel alpha");
    PF_ASSERT(webpFull.value().ssimPercent == 100.0,
              "Lossless WebP should report 100% SSIM");
}

void testTargetFileSizeSolver() {
    const cv::Mat largeImg = makeTexturedTestImage(960, 720, 3);
    std::vector<uint8_t> pngBytes;
    PF_ASSERT(cv::imencode(".png", largeImg, pngBytes), "Encode large PNG failed");

    auto decoded = ImageProcessor::loadFromMemory(pngBytes, "large.png");
    PF_ASSERT(decoded.hasValue(), "Load large PNG failed");

    ProcessingOptions opts;
    opts.outputFormat = ImageFormat::Jpeg;
    opts.targetSize.enabled = true;
    opts.targetSize.maxKilobytes = 45;
    opts.targetSize.allowAutoDownscale = true;

    auto res = ImageProcessor::processDecoded(decoded.value(), opts);
    PF_ASSERT(res.hasValue(), "Target size processing failed");
    PF_ASSERT(res.value().targetSizeUsed, "Expected targetSizeUsed flag");
    PF_ASSERT(res.value().targetSizeMet, "Expected targetSizeMet to succeed");
    PF_ASSERT(res.value().encodedBytes.size() <= 45ULL * 1024ULL,
              "Output size must satisfy <= 45 KB target");
}

void testCanvasPadAndWatermark() {
    const cv::Mat img = makeTexturedTestImage(400, 200, 4);
    std::vector<uint8_t> pngBytes;
    PF_ASSERT(cv::imencode(".png", img, pngBytes), "Encode pad PNG failed");

    auto decoded = ImageProcessor::loadFromMemory(pngBytes, "wide.png");
    PF_ASSERT(decoded.hasValue(), "Load pad PNG failed");

    ProcessingOptions opts;
    opts.outputFormat = ImageFormat::Png;
    opts.canvasPad.enabled = true;
    opts.canvasPad.aspectWidth = 1;
    opts.canvasPad.aspectHeight = 1;
    opts.canvasPad.paddingPercent = 10;
    opts.canvasPad.backgroundMode = PadBackgroundMode::BlurredPhoto;

    opts.watermark.enabled = true;
    opts.watermark.text = "© PixelForge";
    opts.watermark.position = WatermarkPosition::Tiled;
    opts.watermark.opacity = 0.5;

    auto res = ImageProcessor::processDecoded(decoded.value(), opts);
    PF_ASSERT(res.hasValue(), "CanvasPad + Watermark processing failed");
    PF_ASSERT(std::abs(res.value().outputStats.width - res.value().outputStats.height) <= 1,
              "1:1 padded canvas must be square");
    PF_ASSERT(res.value().outputStats.channels == 4, "PNG output should retain 4 channels");
}

void testExifOrientationPrivacyAndRemoval(const TempDirGuard& tmp) {
    const cv::Mat img = makeTexturedTestImage(120, 80);
    std::vector<uint8_t> rawJpg;
    PF_ASSERT(cv::imencode(".jpg", img, rawJpg), "Encode JPG failed");

    const std::vector<uint8_t> jpgWithExif = injectRichJpegExif(rawJpg, 6);
    const auto inspectedBefore = MetadataInspector::inspect(jpgWithExif);
    PF_ASSERT(inspectedBefore.hasExif, "Synthetic EXIF should be detected");
    PF_ASSERT(inspectedBefore.hasGps, "Synthetic GPS IFD should be detected");
    PF_ASSERT(inspectedBefore.hasCameraInfo, "Synthetic Camera Make should be detected");
    PF_ASSERT(inspectedBefore.exifOrientation == 6, "Expected EXIF orientation 6");

    const auto jpgPath = tmp.path / "with_exif.jpg";
    writeBytes(jpgPath, jpgWithExif);

    auto loaded = ImageProcessor::loadFromFile(jpgPath);
    PF_ASSERT(loaded.hasValue(), "Failed to load EXIF JPEG");
    PF_ASSERT(loaded.value().orientationBaked, "Orientation 6 should be baked on load");
    PF_ASSERT(loaded.value().stats.width == 80 && loaded.value().stats.height == 120,
              "Rotated 120x80 with orientation 6 must become 80x120");

    ProcessingOptions opts;
    opts.outputFormat = ImageFormat::Jpeg;
    opts.stripExif = true;

    auto processed = ImageProcessor::processDecoded(loaded.value(), opts);
    PF_ASSERT(processed.hasValue(), "Processing EXIF JPEG failed");
    PF_ASSERT(!processed.value().outputMetadata.hasAnyMetadata(),
              "Output JPEG must have all metadata stripped");

    std::vector<uint8_t> rawPng;
    PF_ASSERT(cv::imencode(".png", img, rawPng), "Encode PNG failed");
    const std::vector<uint8_t> pngWithText = injectSyntheticPngTextChunk(rawPng);
    PF_ASSERT(MetadataInspector::inspect(pngWithText).hasTextComments,
              "Synthetic PNG tEXt chunk should be detected");

    const std::vector<uint8_t> strippedPng = MetadataInspector::stripMetadataChunks(pngWithText);
    PF_ASSERT(!MetadataInspector::inspect(strippedPng).hasAnyMetadata(),
              "Stripped PNG must have no metadata chunks");

    // Verify stripExif == false preserves metadata on unchanged-geometry JPEG
    const std::vector<uint8_t> jpgNormalExif = injectRichJpegExif(rawJpg, 1);
    auto normalLoaded = ImageProcessor::loadFromMemory(jpgNormalExif, "normal.jpg");
    PF_ASSERT(normalLoaded.hasValue(), "Load normal EXIF JPEG failed");

    ProcessingOptions keepOpts;
    keepOpts.outputFormat = ImageFormat::Jpeg;
    keepOpts.stripExif = false;
    auto preserved = ImageProcessor::processDecoded(normalLoaded.value(), keepOpts);
    PF_ASSERT(preserved.hasValue(), "Preserve EXIF processing failed");
    PF_ASSERT(preserved.value().outputMetadata.hasExif,
              "stripExif=false with unchanged geometry should preserve EXIF");
}

void testNeverOverwriteOriginals(const TempDirGuard& tmp) {
    const cv::Mat img = makeTexturedTestImage(200, 150);
    std::vector<uint8_t> rawJpg;
    PF_ASSERT(cv::imencode(".jpg", img, rawJpg), "Encode JPG failed");

    const auto originalPath = tmp.path / "photo.jpg";
    writeBytes(originalPath, rawJpg);

    ProcessingOptions opts;
    opts.outputFormat = ImageFormat::Jpeg;
    opts.quality = 60;
    opts.allowOverwrite = false;

    auto firstSave = ImageProcessor::processAndSaveFile(originalPath, tmp.path, opts);
    PF_ASSERT(firstSave.hasValue(), "First save failed");
    PF_ASSERT(firstSave.value().outputPath != originalPath,
              "Output path must never equal original path");
    PF_ASSERT(firstSave.value().outputPath.filename() == "photo_processed.jpg",
              "Expected _processed suffix on collision");

    auto secondSave = ImageProcessor::processAndSaveFile(originalPath, tmp.path, opts);
    PF_ASSERT(secondSave.hasValue(), "Second save failed");
    PF_ASSERT(secondSave.value().outputPath.filename() == "photo_processed_1.jpg",
              "Expected numbered suffix on repeated save");

    PF_ASSERT(readBytes(originalPath) == rawJpg, "Original image bytes were modified!");

    // Verify invalid filename characters in suffix are sanitized
    auto sanitizedPath = ImageProcessor::buildSafeOutputPath(
        originalPath, tmp.path, ImageFormat::Jpeg, "/\\:*?\"<>|_ok", false);
    PF_ASSERT(sanitizedPath.hasValue(), "Sanitized path failed");
    PF_ASSERT(sanitizedPath.value().filename() == "photo_ok.jpg",
              "Expected invalid suffix chars stripped");
}

void testParallelBatchProcessing(const TempDirGuard& tmp) {
    const cv::Mat img = makeTexturedTestImage(160, 120);
    std::vector<uint8_t> rawPng;
    PF_ASSERT(cv::imencode(".png", img, rawPng), "Encode batch PNG failed");

    const auto in1 = tmp.path / "a" / "img.png";
    const auto in2 = tmp.path / "b" / "img.png"; // Same filename in different folders!
    const auto in3 = tmp.path / "a" / "img3.png";
    const auto bad = tmp.path / "a" / "bad.png";
    writeBytes(in1, rawPng);
    writeBytes(in2, rawPng);
    writeBytes(in3, rawPng);
    writeBytes(bad, {0x10, 0x20, 0x30});

    const auto outDir = tmp.path / "out";
    ProcessingOptions opts;
    opts.outputFormat = ImageFormat::WebP;
    opts.quality = 80;
    opts.batchThreads = 4;

    const auto summary = BatchProcessor::processBatch({in1, bad, in2, in3}, outDir, opts);
    PF_ASSERT(summary.totalFiles == 4, "Expected 4 total files");
    PF_ASSERT(summary.succeeded == 3, "Expected 3 succeeded files");
    PF_ASSERT(summary.failed == 1, "Expected 1 failed file");
    PF_ASSERT(!summary.cancelled, "Batch should not be cancelled");

    // Ensure colliding filenames across subfolders received distinct output paths
    std::set<std::filesystem::path> uniqueOutputs;
    for (const auto& item : summary.items) {
        if (item.success) {
            PF_ASSERT(uniqueOutputs.insert(item.outputPath).second,
                      "Parallel batch produced colliding output paths");
        }
    }

    std::atomic<bool> cancelFlag{true};
    const auto cancelledSummary = BatchProcessor::processBatch({in1, in2}, outDir, opts, &cancelFlag);
    PF_ASSERT(cancelledSummary.cancelled, "Expected batch cancellation");
    PF_ASSERT(cancelledSummary.succeeded == 0, "Expected 0 processed after immediate cancel");
}

void testEnhanceDenoiseAndSharpen() {
    const cv::Mat img = makeTexturedTestImage(160, 120, 4);
    std::vector<uint8_t> pngBytes;
    PF_ASSERT(cv::imencode(".png", img, pngBytes), "Encode enhance PNG failed");

    auto decoded = ImageProcessor::loadFromMemory(pngBytes, "enhance.png");
    PF_ASSERT(decoded.hasValue(), "Load enhance PNG failed");

    ProcessingOptions opts;
    opts.outputFormat = ImageFormat::Png;
    opts.enhance.autoEnhance = true;
    opts.enhance.exposureEv = 0.2;
    opts.enhance.contrast = 15;
    opts.enhance.vibrance = 20;
    opts.enhance.warmth = 10;
    opts.enhance.clarity = 25;
    opts.enhance.sharpen = 30;
    opts.enhance.denoise = 20;

    auto res = ImageProcessor::processDecoded(decoded.value(), opts);
    PF_ASSERT(res.hasValue(), "Enhance + Denoise + Sharpen processing failed");
    PF_ASSERT(res.value().outputStats.channels == 4, "RGBA alpha must survive Enhance pipeline");
}

void testSubjectCutoutGrabCut() {
    // Dark uniform background with bright distinct center square subject
    cv::Mat img(180, 180, CV_8UC3, cv::Scalar(15, 18, 22));
    cv::rectangle(img, cv::Rect(45, 45, 90, 90), cv::Scalar(40, 210, 240), cv::FILLED);

    std::vector<uint8_t> pngBytes;
    PF_ASSERT(cv::imencode(".png", img, pngBytes), "Encode cutout PNG failed");

    auto decoded = ImageProcessor::loadFromMemory(pngBytes, "subject.png");
    PF_ASSERT(decoded.hasValue(), "Load cutout PNG failed");

    ProcessingOptions opts;
    opts.outputFormat = ImageFormat::Png;
    opts.cutout.enabled = true;
    opts.cutout.insetPercent = 15;
    opts.cutout.featherRadius = 1;
    opts.cutout.iterations = 3;

    auto res = ImageProcessor::processDecoded(decoded.value(), opts);
    PF_ASSERT(res.hasValue(), "GrabCut cutout failed");
    PF_ASSERT(res.value().outputStats.channels == 4, "Cutout output must be 4-channel BGRA");

    cv::Mat outMat = cv::imdecode(res.value().encodedBytes, cv::IMREAD_UNCHANGED);
    PF_ASSERT(!outMat.empty() && outMat.channels() == 4, "Decoded cutout must be BGRA");
    PF_ASSERT(outMat.at<cv::Vec4b>(5, 5)[3] < 40, "Outer background corner should be transparent");
    PF_ASSERT(outMat.at<cv::Vec4b>(90, 90)[3] > 200, "Center subject should remain opaque");
}

void testPrivacyRedaction() {
    cv::Mat img(140, 140, CV_8UC3, cv::Scalar(30, 60, 90));
    cv::rectangle(img, cv::Rect(40, 40, 60, 60), cv::Scalar(255, 255, 255), cv::FILLED);
    cv::line(img, cv::Point(40, 40), cv::Point(100, 100), cv::Scalar(0, 0, 255), 4);

    std::vector<uint8_t> pngBytes;
    PF_ASSERT(cv::imencode(".png", img, pngBytes), "Encode redact PNG failed");
    auto decoded = ImageProcessor::loadFromMemory(pngBytes, "redact.png");
    PF_ASSERT(decoded.hasValue(), "Load redact PNG failed");

    ProcessingOptions opts;
    opts.outputFormat = ImageFormat::Png;
    opts.redaction.enabled = true;
    opts.redaction.style = RedactionStyle::Pixelate;
    opts.redaction.strength = 16;
    opts.redaction.boxes.push_back(RedactionBox{40, 40, 60, 60});

    auto res = ImageProcessor::processDecoded(decoded.value(), opts);
    PF_ASSERT(res.hasValue(), "Privacy redaction failed");

    cv::Mat outMat = cv::imdecode(res.value().encodedBytes, cv::IMREAD_UNCHANGED);
    PF_ASSERT(outMat.at<cv::Vec3b>(10, 10) == cv::Vec3b(30, 60, 90),
              "Pixels outside redaction box must remain untouched");
}

void testDuplicateDetector(const TempDirGuard& tmp) {
    const cv::Mat imgA = makeTexturedTestImage(160, 120);
    cv::Mat imgB(160, 120, CV_8UC3, cv::Scalar(240, 180, 40));
    cv::circle(imgB, cv::Point(60, 80), 40, cv::Scalar(20, 40, 200), cv::FILLED);

    std::vector<uint8_t> jpgA1, jpgA2, pngB;
    PF_ASSERT(cv::imencode(".jpg", imgA, jpgA1, {cv::IMWRITE_JPEG_QUALITY, 95}), "Encode A1 failed");
    PF_ASSERT(cv::imencode(".jpg", imgA, jpgA2, {cv::IMWRITE_JPEG_QUALITY, 60}), "Encode A2 failed");
    PF_ASSERT(cv::imencode(".png", imgB, pngB), "Encode B failed");

    const auto p1 = tmp.path / "dup_1.jpg";
    const auto p2 = tmp.path / "dup_2.jpg";
    const auto p3 = tmp.path / "unique.png";
    writeBytes(p1, jpgA1);
    writeBytes(p2, jpgA2);
    writeBytes(p3, pngB);

    const auto scan = DuplicateDetector::findDuplicates({p1, p2, p3}, 5);
    PF_ASSERT(scan.totalScanned == 3, "Expected 3 scanned files");
    PF_ASSERT(scan.duplicateIndices.size() == 1 && scan.duplicateIndices[0] == 1,
              "Expected dup_2.jpg (index 1) flagged as duplicate of dup_1.jpg");
}

static std::filesystem::path defaultTestModelsDir() {
#ifdef PIXELFORGE_MODELS_DIR
    const std::filesystem::path p(PIXELFORGE_MODELS_DIR);
    if (std::filesystem::exists(p)) return p;
#endif
    return AiEngine::resolveModelsDir();
}

void testNeuralAiEngine() {
    const std::filesystem::path modelsDir = defaultTestModelsDir();
    PF_ASSERT(AiEngine::isFaceModelAvailable(modelsDir), "YuNet ONNX model missing");
    PF_ASSERT(AiEngine::isBgRemovalModelAvailable(modelsDir), "RMBG-1.4 ONNX model missing");
    PF_ASSERT(AiEngine::isUpscaleModelAvailable(modelsDir), "Real-ESRGAN ONNX model missing");

    // 1. Neural AI Background Removal (RMBG-1.4)
    cv::Mat objImg(240, 240, CV_8UC3, cv::Scalar(240, 242, 245));
    cv::circle(objImg, cv::Point(120, 120), 60, cv::Scalar(25, 45, 190), cv::FILLED);
    cv::circle(objImg, cv::Point(110, 110), 25, cv::Scalar(20, 160, 220), cv::FILLED);
    std::vector<uint8_t> pngObj;
    PF_ASSERT(cv::imencode(".png", objImg, pngObj), "Encode AI bg PNG failed");
    auto decObj = ImageProcessor::loadFromMemory(pngObj, "obj.png");
    PF_ASSERT(decObj.hasValue(), "Load AI bg PNG failed");

    ProcessingOptions rmbgOpts;
    rmbgOpts.outputFormat = ImageFormat::Png;
    rmbgOpts.cutout.enabled = true;
    rmbgOpts.cutout.useNeuralAi = true;
    rmbgOpts.cutout.featherRadius = 1;
    rmbgOpts.modelsDir = modelsDir;

    auto rmbgRes = ImageProcessor::processDecoded(decObj.value(), rmbgOpts);
    PF_ASSERT(rmbgRes.hasValue(), "RMBG-1.4 neural cutout failed");
    PF_ASSERT(rmbgRes.value().outputStats.channels == 4, "RMBG-1.4 output must be BGRA");

    cv::Mat rmbgMat = cv::imdecode(rmbgRes.value().encodedBytes, cv::IMREAD_UNCHANGED);
    PF_ASSERT(!rmbgMat.empty() && rmbgMat.channels() == 4, "Decoded RMBG-1.4 must be BGRA");
    PF_ASSERT(rmbgMat.at<cv::Vec4b>(120, 120)[3] > rmbgMat.at<cv::Vec4b>(5, 5)[3],
              "RMBG-1.4 should keep center subject more opaque than outer background");

    // 2. Neural AI Super-Resolution (Real-ESRGAN 2x & 4x)
    const cv::Mat lowRes = makeTexturedTestImage(64, 64, 3);
    std::vector<uint8_t> pngLow;
    PF_ASSERT(cv::imencode(".png", lowRes, pngLow), "Encode lowres PNG failed");
    auto decLow = ImageProcessor::loadFromMemory(pngLow, "low.png");
    PF_ASSERT(decLow.hasValue(), "Load lowres PNG failed");

    ProcessingOptions up2Opts;
    up2Opts.outputFormat = ImageFormat::Png;
    up2Opts.aiUpscale.enabled = true;
    up2Opts.aiUpscale.scaleFactor = 2;
    up2Opts.modelsDir = modelsDir;
    int lastPct = 0;
    auto up2Res = ImageProcessor::processDecoded(
        decLow.value(), up2Opts, nullptr,
        [&](int pct, const std::string&) { lastPct = pct; });
    PF_ASSERT(up2Res.hasValue(), "Real-ESRGAN 2x upscale failed");
    PF_ASSERT(up2Res.value().outputStats.width == 128 && up2Res.value().outputStats.height == 128,
              "Real-ESRGAN 2x output must be 128x128");
    PF_ASSERT(lastPct >= 85, "Progress callback should reach >= 85% before completion");

    std::atomic<bool> cancelPreview{true};
    auto cancelledUp = ImageProcessor::processDecoded(decLow.value(), up2Opts, &cancelPreview);
    PF_ASSERT(!cancelledUp.hasValue() && cancelledUp.error().code == ErrorCode::Cancelled,
              "Cancelled AI upscale must return ErrorCode::Cancelled");

    ProcessingOptions up4Opts = up2Opts;
    up4Opts.aiUpscale.scaleFactor = 4;
    auto up4Res = ImageProcessor::processDecoded(decLow.value(), up4Opts);
    PF_ASSERT(up4Res.hasValue(), "Real-ESRGAN 4x upscale failed");
    PF_ASSERT(up4Res.value().outputStats.width == 256 && up4Res.value().outputStats.height == 256,
              "Real-ESRGAN 4x output must be 256x256");

    // 3. Neural AI Face Detection Pipeline (YuNet)
    ProcessingOptions faceOpts;
    faceOpts.outputFormat = ImageFormat::Jpeg;
    faceOpts.redaction.enabled = true;
    faceOpts.redaction.autoRedactFaces = true;
    faceOpts.modelsDir = modelsDir;
    auto faceRes = ImageProcessor::processDecoded(decObj.value(), faceOpts);
    PF_ASSERT(faceRes.hasValue(), "YuNet auto face-redact pipeline failed");
}

void testStageCacheFiltersDeblurAndTransforms() {
    const std::filesystem::path modelsDir = defaultTestModelsDir();
    const cv::Mat img = makeTexturedTestImage(64, 48, 3);
    std::vector<uint8_t> pngBytes;
    PF_ASSERT(cv::imencode(".png", img, pngBytes), "Encode stage test PNG failed");
    auto decoded = ImageProcessor::loadFromMemory(pngBytes, "stage.png");
    PF_ASSERT(decoded.hasValue(), "Load stage PNG failed");

    ProcessingStageCache cache;
    ProcessingOptions opts;
    opts.outputFormat = ImageFormat::Png;
    opts.aiUpscale.enabled = true;
    opts.aiUpscale.scaleFactor = 2;
    opts.modelsDir = modelsDir;

    auto firstRun = ImageProcessor::processDecoded(decoded.value(), opts, nullptr, {}, &cache);
    PF_ASSERT(firstRun.hasValue(), "First cached AI run failed");
    PF_ASSERT(!cache.upscaledMat.empty(), "StageCache must populate upscaledMat");

    // Downstream filter/deblur/dehaze/vignette edit must NOT re-run AI Upscale tiles
    opts.enhance.filter = PhotoFilter::TealOrange;
    opts.enhance.filterIntensity = 85;
    opts.enhance.shadows = 25;
    opts.enhance.highlights = -20;
    opts.enhance.dehaze = 30;
    opts.enhance.deblur = 40;
    opts.enhance.vignette = 25;

    bool sawUpscaleTileStage = false;
    auto secondRun = ImageProcessor::processDecoded(
        decoded.value(), opts, nullptr,
        [&](int, const std::string& stage) {
            if (stage.find("AI Upscale tile") != std::string::npos) {
                sawUpscaleTileStage = true;
            }
        },
        &cache);
    PF_ASSERT(secondRun.hasValue(), "Second cached filter/deblur run failed");
    PF_ASSERT(!sawUpscaleTileStage, "Downstream filter/deblur edit must reuse cached AI Upscale!");
    PF_ASSERT(secondRun.value().outputStats.width == 128 && secondRun.value().outputStats.height == 96,
              "Cached 2x upscale dimensions mismatch");

    // Verify Rotate 90 + Flip + Straighten
    ProcessingOptions rotOpts;
    rotOpts.outputFormat = ImageFormat::Png;
    rotOpts.resize.rotateQuarterTurns = 1;
    rotOpts.resize.flipHorizontal = true;
    rotOpts.resize.straightenDegrees = 4.5;
    auto rotRes = ImageProcessor::processDecoded(decoded.value(), rotOpts);
    PF_ASSERT(rotRes.hasValue(), "Rotate/Flip/Straighten failed");
    PF_ASSERT(rotRes.value().outputStats.width == 48 && rotRes.value().outputStats.height == 64,
              "Rotate 90 on 64x48 must produce 48x64");
}

void testV2PhotoshopCapCutAndBackgroundStudio(const TempDirGuard& tmp) {
    const std::filesystem::path modelsDir = defaultTestModelsDir();
    const cv::Mat img = makeTexturedTestImage(160, 120, 3);
    std::vector<uint8_t> pngBytes;
    PF_ASSERT(cv::imencode(".png", img, pngBytes), "Encode v2 test PNG failed");
    auto decoded = ImageProcessor::loadFromMemory(pngBytes, "v2test.png");
    PF_ASSERT(decoded.hasValue(), "Load v2test PNG failed");

    // 1. 4-Corner Perspective Deskew + Magic Eraser Brush + StageCache
    ProcessingStageCache cache;
    ProcessingOptions opts;
    opts.outputFormat = ImageFormat::Png;
    opts.perspective.enabled = true;
    opts.perspective.corners = {
        NormPoint2D{0.08f, 0.08f}, NormPoint2D{0.92f, 0.10f},
        NormPoint2D{0.90f, 0.90f}, NormPoint2D{0.06f, 0.92f}
    };
    opts.erase.enabled = true;
    EraseStroke stroke;
    stroke.radiusPx = 12;
    stroke.referenceDim = 160;
    stroke.points = {NormPoint2D{0.3f, 0.3f}, NormPoint2D{0.6f, 0.6f}};
    opts.erase.strokes.push_back(stroke);

    // 2. Photoshop 7-Channel HSL + ToneCurve + SplitTone + CapCut Creative FX + Histogram
    opts.enhance.curve.points = {0.02f, 0.22f, 0.56f, 0.80f, 0.98f};
    opts.enhance.hsl.channels[5].hue = 10;
    opts.enhance.hsl.channels[5].sat = 25;
    opts.enhance.splitTone.shadowHue = 215;
    opts.enhance.splitTone.shadowSat = 25;
    opts.enhance.fx.skinSmooth = 25;
    opts.enhance.fx.halationGlow = 20;
    opts.enhance.fx.filmGrain = 18;
    opts.enhance.fx.chromaticAberration = 20;
    opts.enhance.filter = PhotoFilter::CyberNeon;
    opts.enhance.filterIntensity = 75;

    auto res1 = ImageProcessor::processDecoded(decoded.value(), opts, nullptr, {}, &cache);
    PF_ASSERT(res1.hasValue(), "v2 Photoshop/CapCut pipeline failed");
    PF_ASSERT(!cache.erasedMat.empty(), "StageCache must populate erasedMat");
    PF_ASSERT(res1.value().histogram.maxChannelCount > 0, "ProcessedImage must return live HistogramData");

    // 3. AI Background Studio: Portrait Bokeh + Color Splash + PNG Logo Watermark
    cv::Mat logoMat(48, 48, CV_8UC4, cv::Scalar(40, 200, 255, 220));
    const auto logoPath = tmp.path / "brand_logo.png";
    std::vector<uint8_t> logoBytes;
    PF_ASSERT(cv::imencode(".png", logoMat, logoBytes), "Encode logo PNG failed");
    writeBytes(logoPath, logoBytes);

    ProcessingOptions studioOpts;
    studioOpts.outputFormat = ImageFormat::Jpeg;
    studioOpts.quality = 90;
    studioOpts.modelsDir = modelsDir;
    studioOpts.cutout.enabled = true;
    studioOpts.cutout.useNeuralAi = true;
    studioOpts.cutout.backgroundMode = CutoutBackgroundMode::PortraitBokeh;
    studioOpts.cutout.backgroundBlurRadius = 22;
    studioOpts.watermark.enabled = true;
    studioOpts.watermark.mode = WatermarkMode::TextAndLogo;
    studioOpts.watermark.logoPath = logoPath.string();
    studioOpts.watermark.logoScalePercent = 18.0;

    ProcessingStageCache studioCache;
    auto bokehRes = ImageProcessor::processDecoded(decoded.value(), studioOpts, nullptr, {}, &studioCache);
    PF_ASSERT(bokehRes.hasValue(), "Portrait Bokeh + TextAndLogo Watermark failed");
    PF_ASSERT(bokehRes.value().outputStats.channels == 3, "Portrait Bokeh composited JPEG must be 3-channel");

    // Switching Bokeh -> ColorSplash must reuse cached cutoutMat without re-running RMBG-1.4
    bool sawRmbgStage = false;
    studioOpts.cutout.backgroundMode = CutoutBackgroundMode::ColorSplash;
    auto splashRes = ImageProcessor::processDecoded(
        decoded.value(), studioOpts, nullptr,
        [&](int, const std::string& stage) {
            if (stage.find("RMBG-1.4") != std::string::npos) sawRmbgStage = true;
        },
        &studioCache);
    PF_ASSERT(splashRes.hasValue(), "Color Splash studio composite failed");
    PF_ASSERT(!sawRmbgStage, "Background mode switch must reuse cached AI cutoutMat");

    // 4. Custom Naming Template & Original Overwrite Safety
    const auto srcImg = tmp.path / "sample.png";
    writeBytes(srcImg, pngBytes);
    auto safeNamed = ImageProcessor::buildSafeOutputPath(
        srcImg, tmp.path, ImageFormat::WebP, "_proc", false, "{name}_{w}x{h}_{fmt}", 160, 120, 0);
    PF_ASSERT(safeNamed.hasValue(), "Naming template output path failed");
    PF_ASSERT(safeNamed.value().filename().string() == "sample_160x120_webp.webp",
              "Naming template mismatch");
}

} // namespace

int main() {
    try {
        TempDirGuard tmp;
        testInvalidAndMissingFiles(tmp);
        testResizeModes();
        testCropValidation();
        testFormatConversionQualityAndSsim();
        testTargetFileSizeSolver();
        testCanvasPadAndWatermark();
        testExifOrientationPrivacyAndRemoval(tmp);
        testNeverOverwriteOriginals(tmp);
        testParallelBatchProcessing(tmp);
        testEnhanceDenoiseAndSharpen();
        testSubjectCutoutGrabCut();
        testPrivacyRedaction();
        testDuplicateDetector(tmp);
        testNeuralAiEngine();
        testStageCacheFiltersDeblurAndTransforms();
        testV2PhotoshopCapCutAndBackgroundStudio(tmp);

        std::cout << "[PASS] All PixelForgeCore v2.0 + DirectML/Neural AI tests passed.\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "[FAIL] " << ex.what() << '\n';
        return 1;
    }
}
