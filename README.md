# PixelForge Pro v2.0

A fast, **100% offline**, cross-platform desktop & CLI AI image studio built with **C++20**, **Qt 6 Widgets**, **OpenCV**, and **Microsoft ONNX Runtime (DirectML GPU + CPU)**.

PixelForge Pro runs neural AI background studio, super-resolution, face privacy redaction, Photoshop-style HSL/curves/healing/perspective tools, CapCut-inspired creative effects, format conversion, metadata stripping, and multi-core batch processing **locally on your machine**—with zero cloud uploads, zero subscriptions, and strict original-file protection.

---

## Why PixelForge Pro?

- **100% Private & Offline**: Your photos never leave your computer. Bundled ONNX models run locally on DirectML GPU (Windows) or CPU.
- **Deterministic & Pixel-Faithful**: Unlike generative cloud chat tools that can alter faces, product labels, or text, PixelForge Pro enhances, unblurs, removes/replaces backgrounds, resizes, and compresses without hallucinating content.
- **Built for Real Workflows**: Designed for photographers, e-commerce sellers, content creators, privacy compliance, and developers needing exact target file sizes (`≤ KB`), EXIF inspection/removal, PDF contact sheets, and fast multi-core batch throughput.

---

## Features

### Offline Neural AI Studio (`ONNX Runtime DirectML GPU + CPU`)
- **AI Background Studio (`RMBG-1.4` / `GrabCut`)**:
  - **Transparent PNG / WebP Cutout** with soft edge feathering
  - **DSLR Portrait Bokeh** (background blur behind sharp foreground subject)
  - **Solid & Gradient Studio Backdrops** + **Custom Photo Background** replacement
  - **CapCut Color Splash** (vivid subject over monochrome B&W background) + **Subject Relight**
- **AI 2× / 4× Super-Resolution (`Real-ESRGAN`)**: Tiled overlap-blended neural upscaling with live per-tile progress, cancellation support, and **Stage Caching** (downstream edits reuse cached AI stages instead of re-running tiles).
- **AI Auto Face Privacy Shield (`YuNet`)**: Automatic multi-face detection with one-click Gaussian blur or pixelation across single photos or batches, plus manual canvas redaction boxes (`R`).

### Photoshop & Lightroom Grade Tools
- **Live RGB & Luminance Histogram (`HistogramWidget`)**: Real-time histogram feedback as you adjust tones.
- **Interactive 5-Point Tone Curve (`ToneCurveWidget`) & Split Toning**: Drag Blacks, Shadows, Midtones, Highlights, and Whites visually and tint shadow/highlight regions.
- **Photoshop 7-Channel HSL Color Mixer**: Independent Hue, Saturation, and Luminance sliders across Reds, Oranges/Skin, Yellows, Greens, Cyans, Blues, and Purples.
- **Magic Spot Healing & Object Eraser Brush (`E`)**: Paint directly on the canvas to remove blemishes or unwanted objects with multi-scale Telea inpainting + feather blending.
- **4-Corner Perspective Deskew (`P`)**: Drag 4 handles visually to straighten skewed documents, signs, and whiteboards.
- **Studio Tone, Unblur & Dehaze**: 1-click **Auto-Enhance** (Gray-World WB + dynamic range + CIE L\*a\*b\* CLAHE + vibrance), Exposure (`EV`), Contrast, Highlights, Shadows, Vibrance, Warmth, Dehaze, Detail Clarity, **Richardson-Lucy Unblur**, Non-Local Means Denoise, Unsharp Mask Sharpen, and Vignette.

### CapCut & Creator FX + Look Presets
- **Creative FX Suite**: **Beauty / Skin Smooth**, **Dreamy Halation Glow**, **Analog Film Grain**, **Chromatic RGB Split**, and **Comic / Anime Ink Stylize**.
- **12 Color Filters + Mix (`0–100%`)**: *Vivid Studio*, *Golden Hour*, *Teal & Orange (Cinema)*, *Matte Film*, *Moody Dark*, *Crisp B&W*, *High-Contrast Noir*, *Soft Pastel*, *Cyber Neon*, *Portra Warm Film*, *Vintage Sepia*, and *TikTok Crisp Pop*.

### Workflow, Export & Batch Power
- **50-Step Undo / Redo (`Ctrl+Z` / `Ctrl+Y`)**: Full non-destructive history across sliders, redactions, erase strokes, and perspective corners.
- **Clipboard Paste (`Ctrl+V`) & Copy (`Ctrl+C`)** + **Non-Destructive `.pxf` Project Files** + **Dark / Clean Light Theme Toggle**.
- **Geometry & Framing**: Interactive Crop (`C`), Rule-of-Thirds Grid, Rotate 90° L/R, Flip H/V, Straighten (`-15°..+15°`), Resize, Canvas Aspect Pad, and **Text + Transparent PNG Logo Watermarks**.
- **Smart Export**: JPEG/PNG/WebP conversion, **Target Max KB Solver**, **3-Way Format Benchmark** (Size, Savings %, **SSIM %**), **Custom Naming Patterns** (`{name}_{w}x{h}_{fmt}`), **Selective Queue Checkboxes**, **Multi-Page PDF & 2×2 Contact Sheet Export**, `dHash` Duplicate Finder, Live Watch Folder, and **Headless CLI**.

---

## Keyboard Shortcuts

| Shortcut | Action |
|---|---|
| `Ctrl+O` / `Ctrl+Shift+O` | Add Images / Add Folder |
| `Ctrl+V` / `Ctrl+C` | Paste Clipboard Image / Copy Processed Result |
| `Ctrl+S` / `Ctrl+Shift+S` | Export to Folder / Save As |
| `Ctrl+Z` / `Ctrl+Y` | Undo / Redo (50 steps) |
| `Ctrl+B` | Process Checked Batch |
| `Space` (Hold) | Peek Original Image |
| `C` / `R` / `E` / `P` | Toggle Crop / Privacy Redact / Magic Eraser / Perspective Quad |
| `0` / `1` / Double-Click | Zoom Fit / Zoom 100% |

---

## Quick Start

### Option 1: Portable Windows Build (End Users)
1. Download **`PixelForge-Pro-v2.0.0-win64.zip`** from **Releases** (or run `.\scripts\package_release.ps1`).
2. Extract anywhere and run **`PixelForge.exe`**. Qt runtime DLLs, OpenCV, ONNX Runtime DirectML, and all 3 offline AI models (`models/`) are self-contained.

### Option 2: Headless CLI (`PixelForgeCLI`)

```powershell
# Convert a folder to WebP with custom naming, auto-enhance, and <= 250 KB target
PixelForgeCLI.exe --input .\photos --output .\exported --format webp --naming "{name}_{w}x{h}" --max-width 1920 --auto-enhance --max-kb 250

# Batch AI Portrait Bokeh blur + Skin Smooth + Cyber Neon look
PixelForgeCLI.exe --input .\portraits --output .\bokeh --format jpeg --bg-blur 24 --skin-smooth 25 --filter neon

# Batch AI Color Splash + face privacy blur
PixelForgeCLI.exe --input .\events --output .\safe --format jpeg --bg-splash --ai-blur-faces
```

<details>
<summary>Full CLI Options Reference</summary>

- `--input <path>` : Input image file or folder (scanned recursively)
- `--output <dir>` : Output directory (never overwrites originals)
- `--format <fmt>` : `original` | `jpeg` | `png` | `webp` (default: `original`)
- `--naming <pattern>` : Output naming template (`{name}`, `{suffix}`, `{w}`, `{h}`, `{fmt}`, `{idx}`)
- `--quality <1..100>` : Lossy quality (default: `85`)
- `--max-kb <KB>` : Target max output file size in KB
- `--max-width <px>` / `--max-height <px>` : Fit within maximum dimensions
- `--auto-enhance` : Apply CIE L\*a\*b\* CLAHE & vibrance boost
- `--filter <name>` : `vivid` | `golden` | `tealorange` | `matte` | `moody` | `bw` | `noir` | `neon` | `portra` | `sepia` | `tiktok`
- `--skin-smooth <0..100>` / `--halation <0..100>` / `--grain <0..100>` / `--chromatic <0..100>` : CapCut/Studio FX
- `--denoise <0..100>` / `--sharpen <0..100>` : Non-Local Means denoise / unsharp mask
- `--ai-bg-remove` / `--bg-blur <5..60>` / `--bg-splash` : AI background studio (`RMBG-1.4`)
- `--ai-upscale <2|4>` : Neural AI super-resolution (`Real-ESRGAN 2x/4x`)
- `--ai-blur-faces` : Auto-detect & pixelate faces (`YuNet AI`)
- `--no-gpu` : Force CPU inference instead of DirectML GPU
- `--cutout` : Classic GrabCut background removal
- `--keep-exif` : Preserve metadata when safe (default strips EXIF/XMP)
- `--threads <N>` : Worker threads (default: auto)

</details>

---

## Building from Source

### Prerequisites
- **C++20 compiler** (Visual Studio 2022 / 2026 MSVC on Windows, or GCC 11+ / Clang 14+ on Linux)
- **CMake 3.21+**
- **Qt 6** (`Core`, `Gui`, `Widgets`, `Concurrent`, `PrintSupport`)
- **OpenCV 4** (`core`, `imgproc`, `imgcodecs`, `photo` with `jpeg`, `png`, `webp`)
- **Microsoft ONNX Runtime** (`onnxruntime-directml` 1.24.4+ on Windows GPU or CPU `onnxruntime`)

### Windows (MSVC + vcpkg + Qt 6 + ONNX Runtime DirectML)

```powershell
git clone https://github.com/puneethyerninti/PixelForge.git
cd PixelForge

cmake -B build -S . -G "Visual Studio 18 2026" -A x64 `
  -DCMAKE_TOOLCHAIN_FILE="D:\VisualStudio\Community\VC\vcpkg\scripts\buildsystems\vcpkg.cmake" `
  -DVCPKG_INSTALLED_DIR="D:\vcpkg_installed" `
  -DVCPKG_MANIFEST_INSTALL=OFF `
  -DONNXRUNTIME_ROOT="D:\onnxruntime\onnxruntime-directml-1.24.4" `
  -DCMAKE_PREFIX_PATH="D:\Qt\6.12.1\msvc2022_64;D:\vcpkg_installed\x64-windows"

cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

To build the portable Windows release ZIP (`dist\PixelForge-Pro-v2.0.0-win64.zip`):
```powershell
.\scripts\package_release.ps1
```

---

## Project Architecture

```text
PixelForge/
├── assets/
│   ├── models/                 # Bundled offline ONNX neural models
│   └── pixelforge.ico / .png / .rc / resources.qrc
├── scripts/
│   └── package_release.ps1     # Automated build, ctest & portable ZIP packager
├── src/
│   ├── core/                   # UI-independent C++20 engine (PixelForgeCore)
│   │   ├── AiEngine.*          # DirectML GPU / CPU ONNX inference (YuNet, RMBG-1.4, Real-ESRGAN)
│   │   ├── BatchProcessor.*    # Multi-core parallel batch + live % progress
│   │   ├── DuplicateDetector.* # Perceptual dHash near-duplicate finder
│   │   ├── ImageProcessor.*    # Stage cache, Perspective, Eraser, Bokeh/Splash, HSL, Curves, FX, SSIM
│   │   ├── MetadataInspector.* # EXIF orientation + GPS/XMP risk audit & strip
│   │   └── Types.*             # ProcessingOptions, HistogramData, Result<T>
│   ├── cli/                    # Headless PixelForgeCLI
│   └── ui/                     # Qt 6 Widgets desktop studio
│       ├── MainWindow.*        # 5-tab workspace, Undo/Redo, PDF Contact Sheet, .pxf projects
│       ├── ComparisonPreviewWidget.* # Split/Side-by-Side, Crop, Redact, Magic Eraser, Perspective Quad
│       ├── HistogramWidget.*   # Live RGB & Luminance histogram
│       ├── ToneCurveWidget.*   # Draggable 5-point Hermite tone curve
│       ├── PresetManager.*     # Presets, QSettings, .pxf JSON project serialization
│       └── Theme.*             # Modern Dark & Clean Light QSS themes
└── tests/
    └── test_main.cpp           # Comprehensive Core, AI/DirectML, StageCache & v2.0 unit tests
```

---

## Third-Party Models & Licensing

- **PixelForge Pro Source Code**: Released under the [MIT License](LICENSE).
- **Bundled Neural Models (`assets/models/`)**:
  - `face_detection_yunet_2023mar.onnx` (OpenCV Zoo YuNet) — MIT License
  - `realesr-general-x4v3.onnx` (Real-ESRGAN) — BSD-3-Clause License
  - `rmbg_1_4_quantized.onnx` (BRIA AI RMBG-1.4) — **CC-BY-NC-4.0 (Non-Commercial)**. For commercial distribution, obtain a commercial license from BRIA AI or swap in a commercially licensed segmentation model.
