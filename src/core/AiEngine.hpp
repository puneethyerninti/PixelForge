#pragma once

#include "core/Types.hpp"

#include <opencv2/core/mat.hpp>

#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace pixelforge::core {

using AiProgressCallback = std::function<void(int percent, const std::string& stage)>;

/// Offline neural AI engine powered by ONNX Runtime (DirectML GPU + CPU fallback).
/// Lazily loads and caches sessions in a thread-safe manner.
class AiEngine {
public:
    /// Resolves the directory containing ONNX model files.
    [[nodiscard]] static std::filesystem::path resolveModelsDir(
        const std::filesystem::path& overrideDir = {});

    [[nodiscard]] static bool isDirectMlSupported() noexcept;
    [[nodiscard]] static bool isFaceModelAvailable(const std::filesystem::path& overrideDir = {});
    [[nodiscard]] static bool isBgRemovalModelAvailable(const std::filesystem::path& overrideDir = {});
    [[nodiscard]] static bool isUpscaleModelAvailable(const std::filesystem::path& overrideDir = {});

    /// Detects human faces using YuNet ONNX and returns bounding boxes in image pixel space.
    [[nodiscard]] static Result<std::vector<RedactionBox>> detectFaces(
        const cv::Mat& bgrOrBgra,
        float confidenceThreshold = 0.55f,
        const std::filesystem::path& modelsDir = {});

    /// Removes background using BRIA RMBG-1.4 ONNX, returning 4-channel BGRA.
    [[nodiscard]] static Result<cv::Mat> removeBackground(
        const cv::Mat& img,
        int featherRadius = 1,
        const std::filesystem::path& modelsDir = {},
        bool useGpu = true);

    /// Super-resolution upscaling (2x or 4x) using tiled Real-ESRGAN ONNX.
    [[nodiscard]] static Result<cv::Mat> upscaleImage(
        const cv::Mat& img,
        int scaleFactor = 2,
        const std::filesystem::path& modelsDir = {},
        const std::atomic<bool>* cancelFlag = nullptr,
        const AiProgressCallback& onProgress = {},
        bool useGpu = true);
};

} // namespace pixelforge::core
