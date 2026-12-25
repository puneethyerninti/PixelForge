#include "core/DuplicateDetector.hpp"

#include "core/ImageProcessor.hpp"

#include <opencv2/imgproc.hpp>

#include <bit>
#include <mutex>
#include <optional>
#include <thread>

namespace pixelforge::core {
namespace {

std::uint64_t computeDHash64(const cv::Mat& pixels) {
    cv::Mat gray;
    if (pixels.channels() == 4) {
        cv::cvtColor(pixels, gray, cv::COLOR_BGRA2GRAY);
    } else if (pixels.channels() == 3) {
        cv::cvtColor(pixels, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = pixels;
    }

    cv::Mat small;
    cv::resize(gray, small, cv::Size(9, 8), 0, 0, cv::INTER_AREA);

    std::uint64_t hash = 0;
    int bit = 0;
    for (int y = 0; y < 8; ++y) {
        const auto* row = small.ptr<uint8_t>(y);
        for (int x = 0; x < 8; ++x) {
            if (row[x] < row[x + 1]) {
                hash |= (1ULL << bit);
            }
            ++bit;
        }
    }
    return hash;
}

} // namespace

int DuplicateDetector::hammingDistance(std::uint64_t a, std::uint64_t b) noexcept {
    return std::popcount(a ^ b);
}

DuplicateScanResult DuplicateDetector::findDuplicates(
    const std::vector<std::filesystem::path>& paths,
    int maxHammingDistance) {

    DuplicateScanResult result;
    result.totalScanned = paths.size();
    if (paths.size() < 2) {
        return result;
    }

    std::vector<std::optional<std::uint64_t>> hashes(paths.size());
    std::atomic<std::size_t> nextIdx{0};

    const unsigned int hw = std::max(1U, std::thread::hardware_concurrency());
    const unsigned int numThreads = std::min<unsigned int>(hw, static_cast<unsigned int>(paths.size()));

    auto worker = [&]() {
        while (true) {
            const std::size_t idx = nextIdx.fetch_add(1, std::memory_order_relaxed);
            if (idx >= paths.size()) break;
            auto loaded = ImageProcessor::loadFromFile(paths[idx]);
            if (loaded && !loaded.value().pixels.empty()) {
                hashes[idx] = computeDHash64(loaded.value().pixels);
            }
        }
    };

    std::vector<std::thread> pool;
    pool.reserve(numThreads);
    for (unsigned int t = 0; t < numThreads; ++t) {
        pool.emplace_back(worker);
    }
    for (auto& th : pool) {
        th.join();
    }

    std::vector<std::uint64_t> uniqueHashes;
    uniqueHashes.reserve(paths.size());
    for (std::size_t i = 0; i < paths.size(); ++i) {
        if (!hashes[i]) continue;
        bool isDup = false;
        for (std::uint64_t prev : uniqueHashes) {
            if (hammingDistance(*hashes[i], prev) <= maxHammingDistance) {
                isDup = true;
                break;
            }
        }
        if (isDup) {
            result.duplicateIndices.push_back(i);
        } else {
            uniqueHashes.push_back(*hashes[i]);
        }
    }

    return result;
}

} // namespace pixelforge::core
