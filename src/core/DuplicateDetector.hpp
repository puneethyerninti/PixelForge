#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace pixelforge::core {

struct DuplicateScanResult {
    /// Indices into the original input path list that are near-duplicates
    /// of an earlier image in the list.
    std::vector<std::size_t> duplicateIndices;
    std::size_t totalScanned = 0;
};

/// Perceptual 64-bit Difference Hash (dHash) duplicate detector.
class DuplicateDetector {
public:
    [[nodiscard]] static int hammingDistance(std::uint64_t a, std::uint64_t b) noexcept;
    [[nodiscard]] static DuplicateScanResult findDuplicates(
        const std::vector<std::filesystem::path>& paths,
        int maxHammingDistance = 5);
};

} // namespace pixelforge::core
