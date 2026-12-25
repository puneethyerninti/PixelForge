# Changelog

## [1.2.0] - 2026-12-24
### Added
- **Offline Neural AI Engine (`AiEngine` powered by Microsoft ONNX Runtime v1.32.0)**:
  - **AI Background Removal (`BRIA RMBG-1.4` ONNX)**: High-precision neural foreground extraction with transparent PNG/WebP export and soft alpha feathering.
  - **AI 2× / 4× Super-Resolution (`Real-ESRGAN` ONNX)**: Tiled overlap-blended neural upscaling for sharp detail recovery on any resolution.
  - **AI Auto Face Privacy Shield (`YuNet` ONNX)**: Automatic multi-face detection and one-click pixelate/Gaussian blur across single images and batches.
- **Bundled Offline AI Models & Built-in AI Presets**:
  - Ships 3 verified ONNX models (`face_detection_yunet_2023mar.onnx`, `rmbg_1_4_quantized.onnx`, `realesr-general-x4v3.onnx`) in `models/` for 100% offline use.
  - Added `--ai-bg-remove`, `--ai-upscale <2|4>`, and `--ai-blur-faces` flags to `PixelForgeCLI`.

## [1.1.0] - 2026-12-24
### Added
- **Studio Enhancement Engine (`EnhanceOptions`)**:
  - 1-click **Auto-Enhance** (CIE L*a*b* luminance CLAHE + smart vibrance).
  - Manual Exposure (EV), Contrast, Vibrance, Warmth, Detail Clarity (`cv::detailEnhance`), Unsharp Mask Sharpening, and Non-Local Means Denoising (`cv::fastNlMeansDenoisingColored`).
  - Dual-quality mode: fast real-time preview vs. maximum-quality export.
- **Smart Subject Cutout (`GrabCut`)**:
  - Local foreground isolation with configurable center margin and soft alpha edge feathering for transparent PNG/WebP or Studio backdrop compositing.
- **Interactive Privacy Redaction (`RedactionOptions`)**:
  - Draw blur or pixelate redaction regions directly on the canvas to protect faces, plates, or sensitive details before export.
- **3-Way Format Benchmark ("Compare Formats")**:
  - Side-by-side JPEG vs. PNG vs. WebP file size, savings %, SSIM fidelity %, and encode timing comparison with one-click winner selection.
- **Perceptual Duplicate Finder (`dHash`)**:
  - Detects identical and near-duplicate burst photos in the queue for fast cleanup.
- **Live Watch Folder (Auto-Pilot)**:
  - Automatically processes newly added images in a watched folder using your active preset.
- **Headless CLI (`PixelForgeCLI`)**:
  - Scriptable command-line batch tool sharing `PixelForgeCore`.
- **Release Packaging**:
  - Embedded Windows application icon & version metadata, About/Shortcuts dialog, CPack configuration, and `scripts/package_release.ps1` portable ZIP builder.

## [1.0.0] - 2026-12-24
- Initial release with C++20/Qt6/OpenCV image engine, Target Max KB solver, SSIM quality telemetry, EXIF orientation auto-bake & stripping, canvas framing, watermarks, presets, and multi-core batch processing.
