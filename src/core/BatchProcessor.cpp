#include "core/BatchProcessor.hpp"

#include "core/ImageProcessor.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <mutex>
#include <thread>

namespace pixelforge::core {

BatchSummary BatchProcessor::processBatch(const std::vector<std::filesystem::path>& inputPaths,
                                          const std::filesystem::path& outputDir,
                                          const ProcessingOptions& options,
                                          const std::atomic<bool>* cancelFlag,
                                          const ProgressCallback& onProgress,
                                          const OverallProgressCallback& onOverallProgress) {
    const auto startTime = std::chrono::steady_clock::now();

    BatchSummary summary;
    summary.totalFiles = inputPaths.size();
    summary.items.resize(inputPaths.size());

    if (inputPaths.empty()) {
        return summary;
    }

    if (!outputDir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(outputDir, ec);
    }

    const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());
    const int requestedThreads = options.batchThreads > 0
        ? options.batchThreads
        : static_cast<int>(hwThreads);
    const int workerCount = std::clamp(
        requestedThreads, 1, static_cast<int>(std::min<std::size_t>(inputPaths.size(), 16)));
    summary.threadsUsed = workerCount;

    std::vector<std::atomic<int>> perFilePct(inputPaths.size());
    for (auto& p : perFilePct) {
        p.store(0, std::memory_order_relaxed);
    }

    std::atomic<std::size_t> nextIndex{0};
    std::atomic<std::size_t> completedCount{0};
    std::atomic<bool> wasCancelled{false};
    std::mutex callbackMutex;
    std::mutex pathCollisionMutex;

    auto emitOverall = [&](const std::string& stage) {
        if (!onOverallProgress) return;
        long long totalPct = 0;
        for (const auto& p : perFilePct) {
            totalPct += p.load(std::memory_order_relaxed);
        }
        const int overall = std::clamp(
            static_cast<int>(totalPct / static_cast<long long>(inputPaths.size())), 0, 100);
        std::lock_guard<std::mutex> lock(callbackMutex);
        onOverallProgress(overall, stage);
    };

    auto workerLoop = [&]() {
        while (true) {
            if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
                wasCancelled.store(true, std::memory_order_relaxed);
                break;
            }

            const std::size_t idx = nextIndex.fetch_add(1, std::memory_order_relaxed);
            if (idx >= inputPaths.size()) {
                break;
            }

            const auto& inputPath = inputPaths[idx];
            auto loaded = ImageProcessor::loadFromFile(inputPath);
            BatchItemResult item;
            item.inputPath = inputPath;

            if (!loaded) {
                item.success = false;
                item.errorMessage = loaded.error().message;
            } else {
                auto processed = ImageProcessor::processDecoded(
                    loaded.value(),
                    options,
                    cancelFlag,
                    [&](int itemPct, const std::string& stage) {
                        perFilePct[idx].store(std::clamp(itemPct, 0, 98), std::memory_order_relaxed);
                        emitOverall(stage);
                    });

                if (!processed) {
                    if (processed.error().code == ErrorCode::Cancelled) {
                        wasCancelled.store(true, std::memory_order_relaxed);
                        break;
                    }
                    item.success = false;
                    item.errorMessage = processed.error().message;
                } else {
                    std::filesystem::path outPath;
                    {
                        std::lock_guard<std::mutex> pathLock(pathCollisionMutex);
                        auto outRes = ImageProcessor::buildSafeOutputPath(
                            inputPath,
                            outputDir,
                            processed.value().outputStats.format,
                            options.outputSuffix,
                            options.allowOverwrite,
                            options.namingTemplate,
                            processed.value().outputStats.width,
                            processed.value().outputStats.height,
                            idx);
                        if (!outRes) {
                            item.success = false;
                            item.errorMessage = outRes.error().message;
                        } else {
                            outPath = outRes.value();
                            if (!options.allowOverwrite) {
                                std::error_code dirEc;
                                if (!outPath.parent_path().empty()) {
                                    std::filesystem::create_directories(outPath.parent_path(), dirEc);
                                }
                                std::ofstream touch(outPath, std::ios::binary | std::ios::trunc);
                            }
                        }
                    }

                    if (!outPath.empty()) {
                        std::ofstream outFile(outPath, std::ios::binary | std::ios::trunc);
                        if (!outFile) {
                            item.success = false;
                            item.errorMessage = "Failed to open output file: " + outPath.string();
                        } else {
                            const auto& bytes = processed.value().encodedBytes;
                            outFile.write(reinterpret_cast<const char*>(bytes.data()),
                                          static_cast<std::streamsize>(bytes.size()));
                            outFile.flush();
                            if (!outFile) {
                                item.success = false;
                                item.errorMessage = "Failed while writing: " + outPath.string();
                            } else {
                                item.outputPath = outPath;
                                item.success = true;
                                item.originalStats = processed.value().originalStats;
                                item.outputStats = processed.value().outputStats;
                                item.metadataStripped =
                                    options.stripExif &&
                                    processed.value().originalMetadata.hasAnyMetadata() &&
                                    !processed.value().outputMetadata.hasAnyMetadata();
                                item.targetSizeMet = processed.value().targetSizeMet;
                                item.ssimPercent = processed.value().ssimPercent;
                                item.elapsedMs = processed.value().elapsedMs;
                            }
                        }
                    }
                }
            }

            perFilePct[idx].store(100, std::memory_order_relaxed);
            summary.items[idx] = item;
            const std::size_t done = completedCount.fetch_add(1, std::memory_order_relaxed) + 1;

            if (onOverallProgress) {
                emitOverall("Completed " + std::to_string(done) + "/" + std::to_string(inputPaths.size()));
            }
            if (onProgress) {
                std::lock_guard<std::mutex> lock(callbackMutex);
                onProgress(done, inputPaths.size(), item);
            }
        }
    };

    if (workerCount == 1) {
        workerLoop();
    } else {
        std::vector<std::thread> threads;
        threads.reserve(static_cast<std::size_t>(workerCount));
        for (int t = 0; t < workerCount; ++t) {
            threads.emplace_back(workerLoop);
        }
        for (auto& t : threads) {
            t.join();
        }
    }

    for (const auto& item : summary.items) {
        if (item.inputPath.empty()) {
            continue;
        }
        if (item.success) {
            ++summary.succeeded;
            summary.totalOriginalBytes += item.originalStats.fileSizeBytes;
            summary.totalOutputBytes += item.outputStats.fileSizeBytes;
        } else {
            ++summary.failed;
        }
    }

    summary.cancelled = wasCancelled.load(std::memory_order_relaxed);
    const auto endTime = std::chrono::steady_clock::now();
    summary.elapsedMs = std::chrono::duration<double, std::milli>(endTime - startTime).count();

    return summary;
}

} // namespace pixelforge::core
