#pragma once

#include "core/Types.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace pixelforge::core {

/// Executes batch image processing across CPU cores with real-time per-item
/// and sub-step (AI tile) progress callbacks, keeping batch orchestration Qt-free.
class BatchProcessor {
public:
    using ProgressCallback = std::function<void(std::size_t completed,
                                                std::size_t total,
                                                const BatchItemResult& latest)>;

    using OverallProgressCallback = std::function<void(int overallPercent,
                                                       const std::string& stage)>;

    static BatchSummary processBatch(const std::vector<std::filesystem::path>& inputPaths,
                                     const std::filesystem::path& outputDir,
                                     const ProcessingOptions& options,
                                     const std::atomic<bool>* cancelFlag = nullptr,
                                     const ProgressCallback& onProgress = {},
                                     const OverallProgressCallback& onOverallProgress = {});
};

} // namespace pixelforge::core
