# PixelForge Pro

A fast, **100% offline**, cross-platform desktop & CLI AI image studio built with **C++20**, **Qt 6 Widgets**, **OpenCV**, and **Microsoft ONNX Runtime**.

PixelForge Pro runs all neural AI enhancement, background removal, face privacy redaction, format conversion, metadata stripping, and multi-core batch processing **locally on your machine**—no cloud uploads, no subscriptions, and never overwrites original files by default.

---

## Why PixelForge Pro?

- **100% Private & Offline**: Your photos never leave your computer. Bundled ONNX models run locally on CPU.
- **Deterministic & Pixel-Faithful**: Unlike generative cloud chat tools that can alter faces, product labels, or text, PixelForge Pro enhances, unblurs, removes backgrounds, resizes, and compresses without hallucinating content.
- **Built for Real Workflows**: Designed for photographers, e-commerce sellers, content creators, privacy compliance, and developers needing exact target file sizes (`≤ KB`), EXIF inspection/removal, and fast multi-core batch throughput.

---

## Features

### Offline Neural AI Suite (`ONNX Runtime`)
- **AI Background Removal (`RMBG-1.4`)**: Extract foreground subjects cleanly with soft alpha feathering for transparent PNG/WebP or Studio backdrop padding.
- **AI 2× / 4× Super-Resolution (`Real-ESRGAN`)**: Tiled overlap-blended neural upscaling with live per-tile progress, cancellation support, and **Stage Caching** (downstream tone/filter/compression edits reuse the cached AI upscale instead of re-running tiles).
- **AI Auto Face Privacy Shield (`YuNet`)**: Automatic multi-face detection with one-click Gaussian blur or pixelation across single photos or whole folders, plus manual canvas redaction boxes (`R`).

### Studio Tone, Unblur & Photo Filters
- **1-Click Auto-Enhance**: Gray-world white balance, dynamic range stretch, CIE L\*a\*b\* luminance CLAHE, and smart vibrance.
- **Studio Adjustments**: Exposure (`EV`), Contrast, Highlights, Shadows, Vibrance, Warmth, Dehaze, Detail Clarity, Non-Local Means Denoise, Unsharp Mask Sharpen, and Vignette.
- **Unblur (`Richardson-Lucy` Deconvolution)**: Recover mild motion or focus blur cleanly offline.
- **Modern Color Filters & Mix (`0–100%`)**: *Vivid Studio*, *Golden Hour*, *Teal & Orange (Cinema)*, *Matte Film*, *Moody Dark*, *Crisp B&W*, *High-Contrast Noir*, and *Soft Pastel*.

### Essential Photoshop-Style Tools & Export Control
- **Non-Destructive Undo / Redo (`Ctrl+Z` / `Ctrl+Y`)**: 50-step edit history across parameters and redaction boxes.
- **Geometry & Framing**: Interactive Crop tool (`C`), Rotate 90° L/R, Flip H/V, Straighten (`-15°..+15°`), Resize (`FitWithin`, exact dimensions, percentage, Lanczos4/Bicubic/Area), Canvas Aspect Pad, and Watermarks.
- **Live Split & Side-by-Side Preview**: Hold `Space` to peek original, interactive split divider, zoom fit/100%.
- **Format Conversion & Smart Target Size Solver**: Convert between **JPEG**, **PNG**, and **WebP** (lossy or lossless), hit an exact **Target Max KB** automatically via binary quality search + optional downscale, and benchmark all 3 formats side-by-side (**file size**, **savings %**, **SSIM % fidelity**, **encode speed**).
- **EXIF Privacy Inspector & Stripping**: Auto-bakes phone orientation (`1–8`), flags GPS/Camera/XMP metadata risks, and strips metadata cleanly on export.
- **Multi-Core Batch + Watch Folder + Duplicate Finder**: Parallel CPU batch processing with real-time `0–100%` progress, perceptual `dHash` duplicate detector, built-in/custom Presets, and a Live Watch Folder auto-pilot.

---

## Keyboard Shortcuts

| Shortcut | Action |
|---|---|
| `Ctrl+O` / `Ctrl+Shift+O` | Add Images / Add Folder |
| `Ctrl+S` / `Ctrl+Shift+S` | Export to Folder / Save As |
| `Ctrl+Z` / `Ctrl+Y` | Undo / Redo |
| `Ctrl+B` | Process Batch |
| `Space` (Hold) | Peek Original Image |
| `C` | Toggle Interactive Crop Tool |
| `R` | Toggle Privacy Redact Box Tool |
| `0` / `1` / Double-Click | Zoom Fit / Zoom 100% |

---

## Quick Start

### Option 1: Portable Windows Build (End Users)
1. Download the latest `PixelForge-Pro-v1.2.0-win64.zip` from **Releases** (or build it yourself using `scripts\package_release.ps1`).
2. Extract anywhere and run **`PixelForge.exe`**. All Qt DLLs, OpenCV DLLs, ONNX Runtime, and all 3 offline AI models (`models/`) are self-contained.

### Option 2: Headless CLI (`PixelForgeCLI`)

`PixelForgeCLI` shares the exact same `PixelForgeCore` engine as the desktop app:

```powershell
# Convert a folder to WebP with max width, auto-enhance, and target <= 250 KB
PixelForgeCLI.exe --input .\photos --output .\exported --format webp --max-width 1920 --auto-enhance --max-kb 250

# Batch AI background removal + face privacy blur into transparent PNGs
PixelForgeCLI.exe --input .\portraits --output .\cutouts --format png --ai-bg-remove --ai-blur-faces

# Batch 2x Real-ESRGAN AI Super-Resolution
PixelForgeCLI.exe --input .\thumbnails --format png --ai-upscale 2 --sharpen 15
```

<details>
<summary>Full CLI Options Reference</summary>

- `--input <path>` : Input image file or folder (scanned recursively)
- `--output <dir>` : Output directory (never overwrites originals)
- `--format <fmt>` : `original` | `jpeg` | `png` | `webp` (default: `original`)
- `--quality <1..100>` : Lossy quality (default: `85`)
- `--max-kb <KB>` : Target max output file size in KB
- `--max-width <px>` / `--max-height <px>` : Fit within maximum dimensions
- `--auto-enhance` : Apply CIE L\*a\*b\* CLAHE & vibrance boost
- `--denoise <0..100>` : Non-Local Means color denoising
- `--sharpen <0..100>` : Post-resize unsharp mask sharpening
- `--ai-bg-remove` : Neural AI background removal (`RMBG-1.4`)
- `--ai-upscale <2|4>` : Neural AI super-resolution (`Real-ESRGAN 2x/4x`)
- `--ai-blur-faces` : Auto-detect & pixelate faces (`YuNet AI`)
- `--cutout` : Classic GrabCut background removal
- `--keep-exif` : Preserve metadata when safe (default strips EXIF/XMP)
- `--threads <N>` : Worker threads (default: auto)

</details>

---

## Building from Source

### Prerequisites
- **C++20 compiler** (Visual Studio 2022 / 2026 MSVC on Windows, or GCC 11+ / Clang 14+ on Linux)
- **CMake 3.21+**
- **Qt 6** (`Core`, `Gui`, `Widgets`, `Concurrent`)
- **OpenCV 4** (`core`, `imgproc`, `imgcodecs`, `photo` with `jpeg`, `png`, `webp`)
- **Microsoft ONNX Runtime** (v1.20+ / v1.32.0 tested)

### Windows (MSVC + vcpkg + Qt 6 + ONNX Runtime)

```powershell
git clone https://github.com/puneethyerninti/PixelForge.git
cd PixelForge

cmake -B build -S . -G "Visual Studio 18 2026" -A x64 `
  -DCMAKE_TOOLCHAIN_FILE="D:\VisualStudio\Community\VC\vcpkg\scripts\buildsystems\vcpkg.cmake" `
  -DVCPKG_INSTALLED_DIR="D:\vcpkg_installed" `
  -DVCPKG_MANIFEST_INSTALL=OFF `
  -DONNXRUNTIME_ROOT="D:\onnxruntime\onnxruntime-win-x64-1.32.0" `
  -DCMAKE_PREFIX_PATH="D:\Qt\6.12.1\msvc2022_64;D:\vcpkg_installed\x64-windows"

cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

To build the self-contained Windows release ZIP (`dist\PixelForge-Pro-v1.2.0-win64.zip`):
```powershell
.\scripts\package_release.ps1
```

### Linux (Ubuntu / Debian)

```bash
sudo apt install build-essential cmake qt6-base-dev libopencv-dev
# Ensure ONNX Runtime headers & libonnxruntime.so are in /usr/local or pass -DONNXRUNTIME_ROOT=/path/to/onnxruntime
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

---

## Project Architecture

```text
PixelForge/
├── assets/
│   ├── models/                 # Bundled offline ONNX neural models
│   ├── pixelforge.ico / .png   # App branding & Windows resource metadata
│   └── resources.qrc
├── scripts/
│   └── package_release.ps1     # Automated build, ctest & portable ZIP packager
├── src/
│   ├── core/                   # UI-independent C++20 engine (PixelForgeCore)
│   │   ├── AiEngine.*          # ONNX Runtime inference (YuNet, RMBG-1.4, Real-ESRGAN)
│   │   ├── BatchProcessor.*    # Multi-core parallel batch + live % progress
│   │   ├── DuplicateDetector.* # Perceptual dHash near-duplicate finder
│   │   ├── ImageProcessor.*    # Stage cache, transforms, enhance, unblur, encode, SSIM
│   │   ├── MetadataInspector.* # EXIF orientation + GPS/XMP risk audit & strip
│   │   └── Types.*             # ProcessingOptions, PhotoFilter, Result<T>
│   ├── cli/
│   │   └── main.cpp            # Headless PixelForgeCLI
│   ├── ui/                     # Qt 6 Widgets desktop studio
│   │   ├── MainWindow.*        # Workspace, Undo/Redo, StageCache integration, Watch Folder
│   │   ├── ComparisonPreviewWidget.* # Interactive Split/Side-by-Side/Crop/Redact canvas
│   │   ├── PresetManager.*     # Built-in & custom QSettings workflow presets
│   │   ├── ImageWorkers.*      # Async QRunnable preview & batch workers
│   │   └── Theme.*             # Slate Dark / Clean Light QSS themes
│   └── main.cpp
├── tests/
│   └── test_main.cpp           # Core, AI, StageCache, EXIF & batch unit tests
├── CMakeLists.txt
├── CHANGELOG.md
├── CONTRIBUTING.md
├── LICENSE
└── vcpkg.json
```

---

## Third-Party Models & Licensing

- **PixelForge Pro Source Code**: Released under the [MIT License](LICENSE).
- **Qt 6 / OpenCV / Microsoft ONNX Runtime**: Used under their respective open-source licenses.
- **Bundled Neural Models (`assets/models/`)**:
  - `face_detection_yunet_2023mar.onnx` (OpenCV Zoo YuNet) — MIT License
  - `realesr-general-x4v3.onnx` (Real-ESRGAN) — BSD-3-Clause License
  - `rmbg_1_4_quantized.onnx` (BRIA AI RMBG-1.4) — **CC-BY-NC-4.0 (Non-Commercial)**. For commercial distribution, obtain a commercial license from BRIA AI or replace `rmbg_1_4_quantized.onnx` with a commercially licensed segmentation model.
