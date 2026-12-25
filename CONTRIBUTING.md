# Contributing to PixelForge Pro

Thank you for your interest in contributing to **PixelForge Pro**!

## Architecture Guidelines

- **`src/core/` (`PixelForgeCore`)**: Keep all image-processing, ONNX inference, EXIF inspection, duplicate detection, and batch orchestration **100% independent of Qt (`Qt6::Core`, `Qt6::Gui`, `Qt6::Widgets`)**.
- **`src/ui/` (`PixelForge`)**: Handles the Qt 6 desktop interface, background workers, undo/redo history, preview canvas, and preset persistence.
- **`src/cli/` (`PixelForgeCLI`)**: Exposes core batch and AI features cleanly for automation pipelines.

## Before Opening a Pull Request

1. Build `Release` without warnings:
   ```powershell
   cmake --build build --config Release --parallel
   ```
2. Run the full unit + AI test suite:
   ```powershell
   ctest --test-dir build -C Release --output-on-failure
   ```
3. Ensure original images are never overwritten by default and no personal paths or temporary test artifacts are committed.
