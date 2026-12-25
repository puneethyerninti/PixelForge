#include "core/BatchProcessor.hpp"
#include "core/ImageProcessor.hpp"
#include "core/Types.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace pixelforge::core;

void printUsage() {
    std::cout << "PixelForgeCLI v2.0.0 — Headless C++20, DirectML GPU & Neural AI Image Studio\n\n"
              << "Usage:\n"
              << "  PixelForgeCLI --input <file|folder> [options]\n\n"
              << "Options:\n"
              << "  --input <path>        Input image file or folder (recursive)\n"
              << "  --output <dir>        Output directory (never overwrites originals)\n"
              << "  --format <fmt>        original | jpeg | png | webp (default: original)\n"
              << "  --naming <pattern>    Output template (e.g. {name}_{w}x{h})\n"
              << "  --quality <1..100>    Lossy quality (default: 85)\n"
              << "  --max-kb <KB>         Target max file size in KB (auto-quality)\n"
              << "  --max-width <px>      Fit within max width\n"
              << "  --max-height <px>     Fit within max height\n"
              << "  --auto-enhance        Apply Lab CLAHE & vibrance boost\n"
              << "  --filter <name>       vivid | golden | tealorange | matte | moody | bw | noir | neon | portra | sepia | tiktok\n"
              << "  --skin-smooth <0..100> Beauty / skin smooth effect\n"
              << "  --halation <0..100>   Dreamy highlight glow\n"
              << "  --grain <0..100>      Analog film grain\n"
              << "  --chromatic <0..100>  Chromatic RGB split\n"
              << "  --denoise <0..100>    Apply Non-Local Means denoising\n"
              << "  --sharpen <0..100>    Apply post-resize sharpening\n"
              << "  --ai-bg-remove        Neural AI background removal (RMBG-1.4)\n"
              << "  --bg-blur <5..60>     Enable AI Portrait Bokeh background blur\n"
              << "  --bg-splash           Enable AI Color Splash (Mono BG + Color Subject)\n"
              << "  --ai-upscale <2|4>    Neural AI super-resolution (Real-ESRGAN 2x/4x)\n"
              << "  --ai-blur-faces       Auto-detect & pixelate faces (YuNet AI)\n"
              << "  --no-gpu              Force CPU ONNX inference instead of DirectML GPU\n"
              << "  --cutout              Classic GrabCut background removal\n"
              << "  --keep-exif           Preserve metadata when safe (default: strip)\n"
              << "  --threads <N>         Worker threads (default: auto)\n"
              << "  --help                Show this help\n";
}

bool isSupportedExt(std::filesystem::path p) {
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    static const std::set<std::string> kExts = {
        ".jpg", ".jpeg", ".jpe", ".png", ".webp", ".bmp", ".tif", ".tiff"
    };
    return kExts.contains(ext);
}

} // namespace

int main(int argc, char* argv[]) {
    std::filesystem::path inputPath;
    std::filesystem::path outputDir;
    ProcessingOptions opts;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto nextVal = [&](std::string& out) -> bool {
            if (i + 1 >= argc) return false;
            out = argv[++i];
            return true;
        };

        std::string val;
        if (arg == "--help" || arg == "-h") {
            printUsage();
            return 0;
        } else if (arg == "--input" && nextVal(val)) {
            inputPath = val;
        } else if (arg == "--output" && nextVal(val)) {
            outputDir = val;
        } else if (arg == "--format" && nextVal(val)) {
            std::string lower = val;
            std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            if (lower == "jpeg" || lower == "jpg") opts.outputFormat = ImageFormat::Jpeg;
            else if (lower == "png") opts.outputFormat = ImageFormat::Png;
            else if (lower == "webp") opts.outputFormat = ImageFormat::WebP;
            else opts.outputFormat = ImageFormat::Original;
        } else if (arg == "--quality" && nextVal(val)) {
            opts.quality = std::stoi(val);
        } else if (arg == "--max-kb" && nextVal(val)) {
            opts.targetSize.enabled = true;
            opts.targetSize.maxKilobytes = std::stoi(val);
        } else if (arg == "--max-width" && nextVal(val)) {
            opts.resize.mode = ResizeMode::FitWithin;
            opts.resize.width = std::stoi(val);
        } else if (arg == "--max-height" && nextVal(val)) {
            opts.resize.mode = ResizeMode::FitWithin;
            opts.resize.height = std::stoi(val);
        } else if (arg == "--auto-enhance") {
            opts.enhance.autoEnhance = true;
        } else if (arg == "--denoise" && nextVal(val)) {
            opts.enhance.denoise = std::stoi(val);
        } else if (arg == "--sharpen" && nextVal(val)) {
            opts.enhance.sharpen = std::stoi(val);
        } else if (arg == "--ai-bg-remove") {
            opts.cutout.enabled = true;
            opts.cutout.useNeuralAi = true;
        } else if (arg == "--ai-upscale" && nextVal(val)) {
            opts.aiUpscale.enabled = true;
            opts.aiUpscale.scaleFactor = std::stoi(val);
        } else if (arg == "--ai-blur-faces") {
            opts.redaction.enabled = true;
            opts.redaction.autoRedactFaces = true;
        } else if (arg == "--cutout") {
            opts.cutout.enabled = true;
            opts.cutout.useNeuralAi = false;
        } else if (arg == "--naming" && nextVal(val)) {
            opts.namingTemplate = val;
        } else if (arg == "--filter" && nextVal(val)) {
            std::string lf = val;
            std::transform(lf.begin(), lf.end(), lf.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            if (lf == "vivid") opts.enhance.filter = PhotoFilter::VividStudio;
            else if (lf == "golden") opts.enhance.filter = PhotoFilter::GoldenHour;
            else if (lf == "tealorange") opts.enhance.filter = PhotoFilter::TealOrange;
            else if (lf == "matte") opts.enhance.filter = PhotoFilter::MatteFilm;
            else if (lf == "moody") opts.enhance.filter = PhotoFilter::MoodyDark;
            else if (lf == "bw") opts.enhance.filter = PhotoFilter::CrispBW;
            else if (lf == "noir") opts.enhance.filter = PhotoFilter::NoirBW;
            else if (lf == "neon") opts.enhance.filter = PhotoFilter::CyberNeon;
            else if (lf == "portra") opts.enhance.filter = PhotoFilter::PortraWarm;
            else if (lf == "sepia") opts.enhance.filter = PhotoFilter::VintageSepia;
            else if (lf == "tiktok") opts.enhance.filter = PhotoFilter::TikTokPop;
        } else if (arg == "--skin-smooth" && nextVal(val)) {
            opts.enhance.fx.skinSmooth = std::stoi(val);
        } else if (arg == "--halation" && nextVal(val)) {
            opts.enhance.fx.halationGlow = std::stoi(val);
        } else if (arg == "--grain" && nextVal(val)) {
            opts.enhance.fx.filmGrain = std::stoi(val);
        } else if (arg == "--chromatic" && nextVal(val)) {
            opts.enhance.fx.chromaticAberration = std::stoi(val);
        } else if (arg == "--bg-blur" && nextVal(val)) {
            opts.cutout.enabled = true;
            opts.cutout.useNeuralAi = true;
            opts.cutout.backgroundMode = CutoutBackgroundMode::PortraitBokeh;
            opts.cutout.backgroundBlurRadius = std::stoi(val);
        } else if (arg == "--bg-splash") {
            opts.cutout.enabled = true;
            opts.cutout.useNeuralAi = true;
            opts.cutout.backgroundMode = CutoutBackgroundMode::ColorSplash;
        } else if (arg == "--no-gpu") {
            opts.useGpuAi = false;
        } else if (arg == "--keep-exif") {
            opts.stripExif = false;
        } else if (arg == "--threads" && nextVal(val)) {
            opts.batchThreads = std::stoi(val);
        } else {
            std::cerr << "Unknown or incomplete argument: " << arg << "\n";
            printUsage();
            return 2;
        }
    }

    if (inputPath.empty()) {
        printUsage();
        return 2;
    }

    std::error_code ec;
    std::vector<std::filesystem::path> inputs;
    if (std::filesystem::is_directory(inputPath, ec)) {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(inputPath, ec)) {
            if (entry.is_regular_file(ec) && isSupportedExt(entry.path())) {
                inputs.push_back(entry.path());
            }
        }
        if (outputDir.empty()) {
            outputDir = inputPath / "pixelforge_output";
        }
    } else if (std::filesystem::is_regular_file(inputPath, ec)) {
        inputs.push_back(inputPath);
        if (outputDir.empty()) {
            outputDir = inputPath.parent_path() / "pixelforge_output";
        }
    } else {
        std::cerr << "Error: Input path not found: " << inputPath << "\n";
        return 1;
    }

    if (inputs.empty()) {
        std::cerr << "No supported images found in " << inputPath << "\n";
        return 1;
    }

    const BatchSummary summary = BatchProcessor::processBatch(
        inputs, outputDir, opts, nullptr,
        [](std::size_t done, std::size_t total, const BatchItemResult& item) {
            if (item.success) {
                std::cout << "[" << done << "/" << total << "] OK: "
                          << item.outputPath.filename().string()
                          << " (" << formatBytesHuman(item.outputStats.fileSizeBytes)
                          << ", SSIM " << item.ssimPercent << "%)\n";
            } else {
                std::cerr << "[" << done << "/" << total << "] FAIL: "
                          << item.inputPath.string() << " — " << item.errorMessage << "\n";
            }
        });

    std::cout << "\nCompleted: " << summary.succeeded << "/" << summary.totalFiles
              << " succeeded, " << summary.failed << " failed in "
              << summary.elapsedMs << " ms (" << summary.threadsUsed << " threads).\n";
    return summary.failed == 0 ? 0 : 1;
}
