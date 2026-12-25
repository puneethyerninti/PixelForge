#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "core/AiEngine.hpp"

#include <onnxruntime_cxx_api.h>
#ifdef PIXELFORGE_HAS_DIRECTML
#include <dml_provider_factory.h>
#endif

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <mutex>

namespace pixelforge::core {
namespace {

constexpr const char* kFaceModelName = "face_detection_yunet_2023mar.onnx";
constexpr const char* kRmbgModelName = "rmbg_1_4_quantized.onnx";
constexpr const char* kUpscaleModelName = "realesr-general-x4v3.onnx";

std::filesystem::path executableDirectory() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        return std::filesystem::path(buf).parent_path();
    }
#endif
    return std::filesystem::current_path();
}

Ort::Env& sharedOrtEnv() {
    static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "PixelForgeAI");
    return env;
}

Ort::SessionOptions makeSessionOptions(bool useGpu) {
    Ort::SessionOptions opts;
    opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
#ifdef PIXELFORGE_HAS_DIRECTML
    if (useGpu) {
        opts.DisableMemPattern();
        opts.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
        if (OrtStatus* status = OrtSessionOptionsAppendExecutionProvider_DML(opts, 0)) {
            Ort::GetApi().ReleaseStatus(status);
            // Fall back cleanly to CPU execution options
            Ort::SessionOptions cpuOpts;
            cpuOpts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
            cpuOpts.SetIntraOpNumThreads(0);
            return cpuOpts;
        }
        return opts;
    }
#else
    (void)useGpu;
#endif
    opts.SetIntraOpNumThreads(0); // Let ORT use optimal CPU threads
    return opts;
}

std::unique_ptr<Ort::Session> createSessionFromPath(const std::filesystem::path& modelPath, bool useGpu) {
    if (useGpu) {
        try {
            auto gpuOpts = makeSessionOptions(true);
#ifdef _WIN32
            return std::make_unique<Ort::Session>(sharedOrtEnv(), modelPath.c_str(), gpuOpts);
#else
            return std::make_unique<Ort::Session>(sharedOrtEnv(), modelPath.string().c_str(), gpuOpts);
#endif
        } catch (const Ort::Exception&) {
            // Gracefully fall back to CPU if DirectML EP rejects an op or device
        }
    }

    auto cpuOpts = makeSessionOptions(false);
#ifdef _WIN32
    return std::make_unique<Ort::Session>(sharedOrtEnv(), modelPath.c_str(), cpuOpts);
#else
    return std::make_unique<Ort::Session>(sharedOrtEnv(), modelPath.string().c_str(), cpuOpts);
#endif
}

struct CachedSession {
    std::mutex mutex;
    std::filesystem::path loadedPath;
    bool loadedGpu = false;
    std::shared_ptr<Ort::Session> session;

    std::shared_ptr<Ort::Session> getOrLoad(const std::filesystem::path& path, bool useGpu) {
        std::lock_guard<std::mutex> lock(mutex);
        if (!session || loadedPath != path || loadedGpu != useGpu) {
            session = std::shared_ptr<Ort::Session>(createSessionFromPath(path, useGpu).release());
            loadedPath = path;
            loadedGpu = useGpu;
        }
        return session;
    }
};

CachedSession& faceCache() {
    static CachedSession cache;
    return cache;
}

CachedSession& rmbgCache() {
    static CachedSession cache;
    return cache;
}

CachedSession& upscaleCache() {
    static CachedSession cache;
    return cache;
}

cv::Mat ensureBgr(const cv::Mat& img) {
    if (img.channels() == 3) return img;
    cv::Mat out;
    if (img.channels() == 4) {
        cv::cvtColor(img, out, cv::COLOR_BGRA2BGR);
    } else if (img.channels() == 1) {
        cv::cvtColor(img, out, cv::COLOR_GRAY2BGR);
    } else {
        out = img;
    }
    return out;
}

float iouRect(const cv::Rect2f& a, const cv::Rect2f& b) {
    const float x1 = std::max(a.x, b.x);
    const float y1 = std::max(a.y, b.y);
    const float x2 = std::min(a.x + a.width, b.x + b.width);
    const float y2 = std::min(a.y + a.height, b.y + b.height);
    const float inter = std::max(0.0f, x2 - x1) * std::max(0.0f, y2 - y1);
    const float uni = a.width * a.height + b.width * b.height - inter;
    return uni > 0.0f ? (inter / uni) : 0.0f;
}

} // namespace

std::filesystem::path AiEngine::resolveModelsDir(const std::filesystem::path& overrideDir) {
    std::error_code ec;
    if (!overrideDir.empty() && std::filesystem::exists(overrideDir, ec)) {
        return overrideDir;
    }

    const std::filesystem::path exeModels = executableDirectory() / "models";
    if (std::filesystem::exists(exeModels, ec)) {
        return exeModels;
    }

    const std::filesystem::path cwdModels = std::filesystem::current_path() / "assets" / "models";
    if (std::filesystem::exists(cwdModels, ec)) {
        return cwdModels;
    }

    const std::filesystem::path parentModels = std::filesystem::current_path().parent_path() / "assets" / "models";
    if (std::filesystem::exists(parentModels, ec)) {
        return parentModels;
    }

    return exeModels;
}

bool AiEngine::isDirectMlSupported() noexcept {
#ifdef PIXELFORGE_HAS_DIRECTML
    return true;
#else
    return false;
#endif
}

bool AiEngine::isFaceModelAvailable(const std::filesystem::path& overrideDir) {
    std::error_code ec;
    return std::filesystem::exists(resolveModelsDir(overrideDir) / kFaceModelName, ec);
}

bool AiEngine::isBgRemovalModelAvailable(const std::filesystem::path& overrideDir) {
    std::error_code ec;
    return std::filesystem::exists(resolveModelsDir(overrideDir) / kRmbgModelName, ec);
}

bool AiEngine::isUpscaleModelAvailable(const std::filesystem::path& overrideDir) {
    std::error_code ec;
    return std::filesystem::exists(resolveModelsDir(overrideDir) / kUpscaleModelName, ec);
}

Result<std::vector<RedactionBox>> AiEngine::detectFaces(const cv::Mat& img,
                                                        float confidenceThreshold,
                                                        const std::filesystem::path& modelsDir) {
    if (img.empty()) {
        return Result<std::vector<RedactionBox>>::fail(ErrorCode::InvalidImage, "Input image is empty.");
    }

    const std::filesystem::path modelPath = resolveModelsDir(modelsDir) / kFaceModelName;
    std::error_code ec;
    if (!std::filesystem::exists(modelPath, ec)) {
        return Result<std::vector<RedactionBox>>::fail(
            ErrorCode::FileNotFound,
            "Face detection AI model not found: " + modelPath.string());
    }

    constexpr int kInputW = 640;
    constexpr int kInputH = 640;

    cv::Mat bgr = ensureBgr(img);
    const float scale = std::min(static_cast<float>(kInputW) / bgr.cols,
                                 static_cast<float>(kInputH) / bgr.rows);
    const int resizedW = std::max(1, static_cast<int>(std::lround(bgr.cols * scale)));
    const int resizedH = std::max(1, static_cast<int>(std::lround(bgr.rows * scale)));

    cv::Mat resized;
    cv::resize(bgr, resized, cv::Size(resizedW, resizedH), 0, 0, cv::INTER_AREA);

    cv::Mat padded(kInputH, kInputW, CV_8UC3, cv::Scalar(0, 0, 0));
    resized.copyTo(padded(cv::Rect(0, 0, resizedW, resizedH)));

    // YuNet expects NCHW float32 BGR in [0..255]
    std::vector<float> inputData(3ULL * kInputH * kInputW);
    const std::size_t planeSize = static_cast<std::size_t>(kInputH) * kInputW;
    for (int y = 0; y < kInputH; ++y) {
        const auto* row = padded.ptr<cv::Vec3b>(y);
        for (int x = 0; x < kInputW; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y) * kInputW + x;
            inputData[0 * planeSize + idx] = static_cast<float>(row[x][0]);
            inputData[1 * planeSize + idx] = static_cast<float>(row[x][1]);
            inputData[2 * planeSize + idx] = static_cast<float>(row[x][2]);
        }
    }

    const std::array<int64_t, 4> inputShape = {1, 3, kInputH, kInputW};
    const Ort::MemoryInfo memInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    Ort::Value inputTensor = Ort::Value::CreateTensor<float>(
        memInfo, inputData.data(), inputData.size(), inputShape.data(), inputShape.size());

    static constexpr std::array<const char*, 1> kInputNames = {"input"};
    static constexpr std::array<const char*, 9> kOutputNames = {
        "cls_8", "cls_16", "cls_32",
        "obj_8", "obj_16", "obj_32",
        "bbox_8", "bbox_16", "bbox_32"
    };

    std::vector<Ort::Value> outputs;
    try {
        auto session = faceCache().getOrLoad(modelPath, false);
        outputs = session->Run(
            Ort::RunOptions{nullptr},
            kInputNames.data(), &inputTensor, 1,
            kOutputNames.data(), kOutputNames.size());
    } catch (const Ort::Exception& ex) {
        return Result<std::vector<RedactionBox>>::fail(
            ErrorCode::EncodeFailed,
            std::string("ONNX Face Detection error: ") + ex.what());
    }

    struct Candidate {
        cv::Rect2f box;
        float score;
    };
    std::vector<Candidate> candidates;

    static constexpr std::array<int, 3> kStrides = {8, 16, 32};
    for (std::size_t sIdx = 0; sIdx < kStrides.size(); ++sIdx) {
        const int stride = kStrides[sIdx];
        const int cols = kInputW / stride;
        const int rows = kInputH / stride;
        const int count = cols * rows;

        const float* clsPtr = outputs[sIdx].GetTensorData<float>();
        const float* objPtr = outputs[sIdx + 3].GetTensorData<float>();
        const float* bboxPtr = outputs[sIdx + 6].GetTensorData<float>();

        for (int idx = 0; idx < count; ++idx) {
            const float clsScore = std::clamp(clsPtr[idx], 0.0f, 1.0f);
            const float objScore = std::clamp(objPtr[idx], 0.0f, 1.0f);
            const float score = std::sqrt(clsScore * objScore);
            if (score < confidenceThreshold) {
                continue;
            }

            const int r = idx / cols;
            const int c = idx % cols;
            const float cx = (static_cast<float>(c) + bboxPtr[idx * 4 + 0]) * stride;
            const float cy = (static_cast<float>(r) + bboxPtr[idx * 4 + 1]) * stride;
            const float bw = std::exp(bboxPtr[idx * 4 + 2]) * stride;
            const float bh = std::exp(bboxPtr[idx * 4 + 3]) * stride;

            const float x1 = std::max(0.0f, (cx - bw * 0.5f) / scale);
            const float y1 = std::max(0.0f, (cy - bh * 0.5f) / scale);
            const float w = std::min(static_cast<float>(bgr.cols) - x1, bw / scale);
            const float h = std::min(static_cast<float>(bgr.rows) - y1, bh / scale);

            if (w >= 4.0f && h >= 4.0f) {
                candidates.push_back(Candidate{cv::Rect2f(x1, y1, w, h), score});
            }
        }
    }

    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.score > b.score;
    });

    std::vector<RedactionBox> finalBoxes;
    std::vector<bool> suppressed(candidates.size(), false);
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        if (suppressed[i]) continue;
        const auto& b = candidates[i].box;
        finalBoxes.push_back(RedactionBox{
            static_cast<int>(std::lround(b.x)),
            static_cast<int>(std::lround(b.y)),
            std::max(1, static_cast<int>(std::lround(b.width))),
            std::max(1, static_cast<int>(std::lround(b.height)))
        });
        for (std::size_t j = i + 1; j < candidates.size(); ++j) {
            if (!suppressed[j] && iouRect(b, candidates[j].box) > 0.35f) {
                suppressed[j] = true;
            }
        }
    }

    return Result<std::vector<RedactionBox>>::ok(std::move(finalBoxes));
}

Result<cv::Mat> AiEngine::removeBackground(const cv::Mat& img,
                                           int featherRadius,
                                           const std::filesystem::path& modelsDir,
                                           bool useGpu) {
    if (img.empty()) {
        return Result<cv::Mat>::fail(ErrorCode::InvalidImage, "Input image is empty.");
    }

    const std::filesystem::path modelPath = resolveModelsDir(modelsDir) / kRmbgModelName;
    std::error_code ec;
    if (!std::filesystem::exists(modelPath, ec)) {
        return Result<cv::Mat>::fail(
            ErrorCode::FileNotFound,
            "AI Background Removal model not found: " + modelPath.string());
    }

    constexpr int kModelSize = 1024;
    cv::Mat bgr = ensureBgr(img);
    cv::Mat resized;
    cv::resize(bgr, resized, cv::Size(kModelSize, kModelSize), 0, 0, cv::INTER_AREA);

    // RMBG-1.4 expects NCHW float32 RGB normalized by (px / 255.0 - 0.5)
    std::vector<float> inputData(3ULL * kModelSize * kModelSize);
    const std::size_t planeSize = static_cast<std::size_t>(kModelSize) * kModelSize;
    for (int y = 0; y < kModelSize; ++y) {
        const auto* row = resized.ptr<cv::Vec3b>(y);
        for (int x = 0; x < kModelSize; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y) * kModelSize + x;
            inputData[0 * planeSize + idx] = (row[x][2] / 255.0f) - 0.5f; // R
            inputData[1 * planeSize + idx] = (row[x][1] / 255.0f) - 0.5f; // G
            inputData[2 * planeSize + idx] = (row[x][0] / 255.0f) - 0.5f; // B
        }
    }

    const std::array<int64_t, 4> inputShape = {1, 3, kModelSize, kModelSize};
    const Ort::MemoryInfo memInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    Ort::Value inputTensor = Ort::Value::CreateTensor<float>(
        memInfo, inputData.data(), inputData.size(), inputShape.data(), inputShape.size());

    static constexpr std::array<const char*, 1> kInputNames = {"input"};
    static constexpr std::array<const char*, 1> kOutputNames = {"output"};

    std::vector<Ort::Value> outputs;
    try {
        auto session = rmbgCache().getOrLoad(modelPath, useGpu);
        outputs = session->Run(
            Ort::RunOptions{nullptr},
            kInputNames.data(), &inputTensor, 1,
            kOutputNames.data(), 1);
    } catch (const Ort::Exception& ex) {
        if (useGpu) {
            try {
                auto cpuSession = rmbgCache().getOrLoad(modelPath, false);
                outputs = cpuSession->Run(
                    Ort::RunOptions{nullptr},
                    kInputNames.data(), &inputTensor, 1,
                    kOutputNames.data(), 1);
            } catch (const Ort::Exception& cpuEx) {
                return Result<cv::Mat>::fail(
                    ErrorCode::EncodeFailed,
                    std::string("ONNX RMBG-1.4 error: ") + cpuEx.what());
            }
        } else {
            return Result<cv::Mat>::fail(
                ErrorCode::EncodeFailed,
                std::string("ONNX RMBG-1.4 error: ") + ex.what());
        }
    }

    const float* maskPtr = outputs[0].GetTensorData<float>();
    float minV = maskPtr[0];
    float maxV = maskPtr[0];
    for (std::size_t i = 1; i < planeSize; ++i) {
        minV = std::min(minV, maskPtr[i]);
        maxV = std::max(maxV, maskPtr[i]);
    }
    const float span = std::max(1e-6f, maxV - minV);

    cv::Mat mask1024(kModelSize, kModelSize, CV_8UC1);
    for (int y = 0; y < kModelSize; ++y) {
        auto* dst = mask1024.ptr<uint8_t>(y);
        for (int x = 0; x < kModelSize; ++x) {
            const float norm = (maskPtr[static_cast<std::size_t>(y) * kModelSize + x] - minV) / span;
            dst[x] = static_cast<uint8_t>(std::clamp(std::lround(norm * 255.0f), 0L, 255L));
        }
    }

    cv::Mat alpha;
    cv::resize(mask1024, alpha, bgr.size(), 0, 0, cv::INTER_LINEAR);
    if (featherRadius > 0) {
        const int k = std::clamp(featherRadius, 1, 10) * 2 + 1;
        cv::GaussianBlur(alpha, alpha, cv::Size(k, k), 0.0);
    }

    std::vector<cv::Mat> ch;
    cv::split(bgr, ch);
    ch.push_back(alpha);
    cv::Mat bgra;
    cv::merge(ch, bgra);
    return Result<cv::Mat>::ok(std::move(bgra));
}

Result<cv::Mat> AiEngine::upscaleImage(const cv::Mat& img,
                                       int scaleFactor,
                                       const std::filesystem::path& modelsDir,
                                       const std::atomic<bool>* cancelFlag,
                                       const AiProgressCallback& onProgress,
                                       bool useGpu) {
    if (img.empty()) {
        return Result<cv::Mat>::fail(ErrorCode::InvalidImage, "Input image is empty.");
    }
    if (scaleFactor != 2 && scaleFactor != 4) {
        return Result<cv::Mat>::fail(ErrorCode::InvalidResize, "AI Upscale scaleFactor must be 2 or 4.");
    }

    const std::filesystem::path modelPath = resolveModelsDir(modelsDir) / kUpscaleModelName;
    std::error_code ec;
    if (!std::filesystem::exists(modelPath, ec)) {
        return Result<cv::Mat>::fail(
            ErrorCode::FileNotFound,
            "AI Super-Resolution model not found: " + modelPath.string());
    }

    cv::Mat alphaChannel;
    cv::Mat bgr;
    if (img.channels() == 4) {
        std::vector<cv::Mat> ch;
        cv::split(img, ch);
        alphaChannel = ch[3];
        cv::merge(std::vector<cv::Mat>{ch[0], ch[1], ch[2]}, bgr);
    } else {
        bgr = ensureBgr(img);
    }

    constexpr int kModelScale = 4;
    constexpr int kTileSize = 192;
    constexpr int kOverlap = 16;

    const int srcW = bgr.cols;
    const int srcH = bgr.rows;
    const int outW = srcW * kModelScale;
    const int outH = srcH * kModelScale;

    cv::Mat accum(outH, outW, CV_32FC3, cv::Scalar(0, 0, 0));
    cv::Mat weightAccum(outH, outW, CV_32FC1, cv::Scalar(0));

    static constexpr std::array<const char*, 1> kInputNames = {"input"};
    static constexpr std::array<const char*, 1> kOutputNames = {"output"};
    const Ort::MemoryInfo memInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

    std::shared_ptr<Ort::Session> session;
    try {
        session = upscaleCache().getOrLoad(modelPath, useGpu);
    } catch (const Ort::Exception& ex) {
        return Result<cv::Mat>::fail(
            ErrorCode::EncodeFailed,
            std::string("Failed to load AI Upscaler model: ") + ex.what());
    }

    struct TileSpec {
        int tileX0;
        int tileY0;
        int tileW;
        int tileH;
        int x1;
        int y1;
    };
    std::vector<TileSpec> tiles;
    const int step = std::max(32, kTileSize - kOverlap);
    for (int y0 = 0; y0 < srcH; y0 += step) {
        const int y1 = std::min(srcH, y0 + kTileSize);
        const int tileY0 = std::max(0, y1 - kTileSize);
        const int tileH = y1 - tileY0;
        for (int x0 = 0; x0 < srcW; x0 += step) {
            const int x1 = std::min(srcW, x0 + kTileSize);
            const int tileX0 = std::max(0, x1 - kTileSize);
            const int tileW = x1 - tileX0;
            tiles.push_back(TileSpec{tileX0, tileY0, tileW, tileH, x1, y1});
            if (x1 >= srcW) break;
        }
        if (y1 >= srcH) break;
    }

    const std::size_t totalTiles = std::max<std::size_t>(1, tiles.size());
    for (std::size_t tileIdx = 0; tileIdx < tiles.size(); ++tileIdx) {
        if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
            return Result<cv::Mat>::fail(ErrorCode::Cancelled, "AI Upscale cancelled.");
        }

        const auto& t = tiles[tileIdx];
        const int tileX0 = t.tileX0;
        const int tileY0 = t.tileY0;
        const int tileW = t.tileW;
        const int tileH = t.tileH;
        const int x1 = t.x1;
        const int y1 = t.y1;

        cv::Mat tile = bgr(cv::Rect(tileX0, tileY0, tileW, tileH));
        std::vector<float> inputData(3ULL * tileH * tileW);
        const std::size_t inPlane = static_cast<std::size_t>(tileH) * tileW;
        for (int y = 0; y < tileH; ++y) {
            const auto* row = tile.ptr<cv::Vec3b>(y);
            for (int x = 0; x < tileW; ++x) {
                const std::size_t idx = static_cast<std::size_t>(y) * tileW + x;
                inputData[0 * inPlane + idx] = row[x][2] / 255.0f;
                inputData[1 * inPlane + idx] = row[x][1] / 255.0f;
                inputData[2 * inPlane + idx] = row[x][0] / 255.0f;
            }
        }

        const std::array<int64_t, 4> inShape = {1, 3, tileH, tileW};
        Ort::Value inputTensor = Ort::Value::CreateTensor<float>(
            memInfo, inputData.data(), inputData.size(), inShape.data(), inShape.size());

        std::vector<Ort::Value> outputs;
        try {
            outputs = session->Run(
                Ort::RunOptions{nullptr},
                kInputNames.data(), &inputTensor, 1,
                kOutputNames.data(), 1);
        } catch (const Ort::Exception& ex) {
            if (useGpu) {
                try {
                    session = upscaleCache().getOrLoad(modelPath, false);
                    useGpu = false;
                    outputs = session->Run(
                        Ort::RunOptions{nullptr},
                        kInputNames.data(), &inputTensor, 1,
                        kOutputNames.data(), 1);
                } catch (const Ort::Exception& cpuEx) {
                    return Result<cv::Mat>::fail(
                        ErrorCode::EncodeFailed,
                        std::string("ONNX Real-ESRGAN inference failed: ") + cpuEx.what());
                }
            } else {
                return Result<cv::Mat>::fail(
                    ErrorCode::EncodeFailed,
                    std::string("ONNX Real-ESRGAN inference failed: ") + ex.what());
            }
        }

        const int upW = tileW * kModelScale;
        const int upH = tileH * kModelScale;
        const std::size_t outPlane = static_cast<std::size_t>(upH) * upW;
        const float* outPtr = outputs[0].GetTensorData<float>();

        const int dstX0 = tileX0 * kModelScale;
        const int dstY0 = tileY0 * kModelScale;
        const int featherPx = kOverlap * kModelScale / 2;

        for (int y = 0; y < upH; ++y) {
            float wy = 1.0f;
            if (tileY0 > 0 && y < featherPx) {
                wy = static_cast<float>(y + 1) / static_cast<float>(featherPx + 1);
            } else if (y1 < srcH && y >= upH - featherPx) {
                wy = static_cast<float>(upH - y) / static_cast<float>(featherPx + 1);
            }

            auto* accRow = accum.ptr<cv::Vec3f>(dstY0 + y);
            auto* wRow = weightAccum.ptr<float>(dstY0 + y);
            for (int x = 0; x < upW; ++x) {
                float wx = 1.0f;
                if (tileX0 > 0 && x < featherPx) {
                    wx = static_cast<float>(x + 1) / static_cast<float>(featherPx + 1);
                } else if (x1 < srcW && x >= upW - featherPx) {
                    wx = static_cast<float>(upW - x) / static_cast<float>(featherPx + 1);
                }
                const float w = std::max(0.05f, wx * wy);
                const std::size_t idx = static_cast<std::size_t>(y) * upW + x;

                const float r = std::clamp(outPtr[0 * outPlane + idx], 0.0f, 1.0f) * 255.0f;
                const float g = std::clamp(outPtr[1 * outPlane + idx], 0.0f, 1.0f) * 255.0f;
                const float b = std::clamp(outPtr[2 * outPlane + idx], 0.0f, 1.0f) * 255.0f;

                accRow[dstX0 + x][0] += b * w;
                accRow[dstX0 + x][1] += g * w;
                accRow[dstX0 + x][2] += r * w;
                wRow[dstX0 + x] += w;
            }
        }

        if (onProgress) {
            const int pct = static_cast<int>(((tileIdx + 1) * 100) / totalTiles);
            onProgress(pct, "AI Upscale tile " + std::to_string(tileIdx + 1) + "/" + std::to_string(totalTiles));
        }
    }

    cv::Mat upscaled4x(outH, outW, CV_8UC3);
    for (int y = 0; y < outH; ++y) {
        const auto* accRow = accum.ptr<cv::Vec3f>(y);
        const auto* wRow = weightAccum.ptr<float>(y);
        auto* dstRow = upscaled4x.ptr<cv::Vec3b>(y);
        for (int x = 0; x < outW; ++x) {
            const float invW = 1.0f / std::max(1e-5f, wRow[x]);
            dstRow[x][0] = static_cast<uint8_t>(std::clamp(std::lround(accRow[x][0] * invW), 0L, 255L));
            dstRow[x][1] = static_cast<uint8_t>(std::clamp(std::lround(accRow[x][1] * invW), 0L, 255L));
            dstRow[x][2] = static_cast<uint8_t>(std::clamp(std::lround(accRow[x][2] * invW), 0L, 255L));
        }
    }

    cv::Mat finalBgr = upscaled4x;
    if (scaleFactor == 2) {
        cv::resize(upscaled4x, finalBgr, cv::Size(srcW * 2, srcH * 2), 0, 0, cv::INTER_AREA);
    }

    if (!alphaChannel.empty()) {
        cv::Mat upAlpha;
        cv::resize(alphaChannel, upAlpha, finalBgr.size(), 0, 0, cv::INTER_CUBIC);
        std::vector<cv::Mat> ch;
        cv::split(finalBgr, ch);
        ch.push_back(upAlpha);
        cv::Mat bgra;
        cv::merge(ch, bgra);
        return Result<cv::Mat>::ok(std::move(bgra));
    }

    return Result<cv::Mat>::ok(std::move(finalBgr));
}

} // namespace pixelforge::core
