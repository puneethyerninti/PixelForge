#pragma once

#include "core/Types.hpp"

#include <opencv2/core/mat.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace pixelforge::core {

struct DecodedImage {
    cv::Mat pixels;
    ImageStats stats;
    ImageMetadataInfo metadata;
    std::vector<uint8_t> rawBytes;
    bool orientationBaked = false;
};

using ProcessingProgressCallback = std::function<void(int percent, const std::string& stage)>;

/// Caches expensive intermediate pipeline stages (Face detection, Denoise,
/// AI Background Removal, AI Super-Resolution) across live preview edits so
/// downstream adjustments (filters, tone, resize, quality) stay instantaneous.
struct ProcessingStageCache {
    const void* sourceIdentity = nullptr;

    std::string geomKey;
    cv::Mat geomMat;

    std::string eraseKey;
    cv::Mat erasedMat;

    std::string faceKey;
    std::vector<RedactionBox> faceBoxes;

    std::string denoiseKey;
    cv::Mat denoisedMat;

    std::string cutoutKey;
    cv::Mat cutoutMat;

    std::string upscaleKey;
    cv::Mat upscaledMat;

    void clear() {
        sourceIdentity = nullptr;
        geomKey.clear();
        geomMat.release();
        eraseKey.clear();
        erasedMat.release();
        faceKey.clear();
        faceBoxes.clear();
        denoiseKey.clear();
        denoisedMat.release();
        cutoutKey.clear();
        cutoutMat.release();
        upscaleKey.clear();
        upscaledMat.release();
    }
};

/// UI-independent image processing engine backed by OpenCV and ONNX Runtime.
class ImageProcessor {
public:
    /// Loads and decodes an image from disk safely (supports Unicode paths).
    [[nodiscard]] static Result<DecodedImage> loadFromFile(const std::filesystem::path& path);

    /// Decodes an image directly from an in-memory encoded buffer,
    /// applying EXIF orientation automatically.
    [[nodiscard]] static Result<DecodedImage> loadFromMemory(const std::vector<uint8_t>& bytes,
                                                             const std::filesystem::path& hintPath = {});

    /// Processes a pre-decoded image into an encoded output buffer according to options.
    [[nodiscard]] static Result<ProcessedImage> processDecoded(
        const DecodedImage& source,
        const ProcessingOptions& options,
        const std::atomic<bool>* cancelFlag = nullptr,
        const ProcessingProgressCallback& onProgress = {},
        ProcessingStageCache* stageCache = nullptr);

    /// Convenience helper: loads from disk and processes to memory.
    [[nodiscard]] static Result<ProcessedImage> processFileToMemory(const std::filesystem::path& inputPath,
                                                                    const ProcessingOptions& options);

    /// Processes an image file and writes the result safely to outputDir.
    /// Never overwrites the original file unless options.allowOverwrite is explicitly true.
    [[nodiscard]] static Result<BatchItemResult> processAndSaveFile(const std::filesystem::path& inputPath,
                                                                    const std::filesystem::path& outputDir,
                                                                    const ProcessingOptions& options);

    /// Computes a collision-safe output file path that protects the original file.
    [[nodiscard]] static Result<std::filesystem::path> buildSafeOutputPath(
        const std::filesystem::path& inputPath,
        const std::filesystem::path& outputDir,
        ImageFormat targetFormat,
        const std::string& suffix,
        bool allowOverwrite,
        const std::string& namingTemplate = "{name}{suffix}",
        int width = 0,
        int height = 0,
        std::size_t index = 0);

    /// Resolves ImageFormat::Original to a concrete output format based on source stats.
    [[nodiscard]] static ImageFormat resolveTargetFormat(ImageFormat requested, ImageFormat sourceFormat);

    /// Computes the target resize dimensions without performing pixel resampling.
    [[nodiscard]] static Result<cv::Size> computeTargetSize(int sourceWidth,
                                                            int sourceHeight,
                                                            const ResizeOptions& resize);

    /// Computes fast perceptual SSIM similarity (0..100%) between two BGR/BGRA/Gray mats.
    [[nodiscard]] static double computeSsimPercent(const cv::Mat& reference, const cv::Mat& candidate);
};

} // namespace pixelforge::core
