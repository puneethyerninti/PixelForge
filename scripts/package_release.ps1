param(
    [string]$Version = "2.0.0",
    [string]$QtPrefix = "D:\Qt\6.12.1\msvc2022_64",
    [string]$VcpkgToolchain = "D:\VisualStudio\Community\VC\vcpkg\scripts\buildsystems\vcpkg.cmake",
    [string]$VcpkgInstalled = "D:\vcpkg_installed",
    [string]$OnnxRuntimeRoot = "D:\onnxruntime\onnxruntime-directml-1.24.4"
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$BuildDir = Join-Path $Root "build"
$ReleaseDir = Join-Path $BuildDir "Release"
$DistRoot = Join-Path $Root "dist"
$StageName = "PixelForge-Pro-v$Version-win64"
$StageDir = Join-Path $DistRoot $StageName
$ZipPath = Join-Path $DistRoot "$StageName.zip"

Write-Host "=== 1. Configuring CMake ==="
cmake -B $BuildDir -S $Root -G "Visual Studio 18 2026" -A x64 `
    -DCMAKE_TOOLCHAIN_FILE="$VcpkgToolchain" `
    -DVCPKG_INSTALLED_DIR="$VcpkgInstalled" `
    -DVCPKG_MANIFEST_INSTALL=OFF `
    -DONNXRUNTIME_ROOT="$OnnxRuntimeRoot" `
    -DCMAKE_PREFIX_PATH="$QtPrefix;$VcpkgInstalled\x64-windows"
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }

Write-Host "=== 2. Building Release Targets ==="
cmake --build $BuildDir --config Release --parallel
if ($LASTEXITCODE -ne 0) { throw "Release build failed." }

Write-Host "=== 3. Running Unit Tests ==="
ctest --test-dir $BuildDir -C Release --output-on-failure
if ($LASTEXITCODE -ne 0) { throw "Unit tests failed." }

Write-Host "=== 4. Staging Portable Distribution ==="
if (Test-Path $StageDir) { Remove-Item -Recurse -Force $StageDir }
if (Test-Path $ZipPath) { Remove-Item -Force $ZipPath }
New-Item -ItemType Directory -Force -Path $StageDir | Out-Null

# Copy executables, deployed runtime DLLs/plugins, and offline ONNX AI models
Get-ChildItem -Path $ReleaseDir | Where-Object {
    $_.PSIsContainer -or ($_.Extension -in @(".exe", ".dll"))
} | ForEach-Object {
    if ($_.Name -ne "PixelForgeTests.exe") {
        Copy-Item -Path $_.FullName -Destination $StageDir -Recurse -Force
    }
}

$ModelsSrc = Join-Path $Root "assets\models"
$ModelsDst = Join-Path $StageDir "models"
if (Test-Path $ModelsSrc) {
    New-Item -ItemType Directory -Force -Path $ModelsDst | Out-Null
    Copy-Item -Path "$ModelsSrc\*" -Destination $ModelsDst -Recurse -Force
}

Copy-Item (Join-Path $Root "README.md") $StageDir -Force
Copy-Item (Join-Path $Root "LICENSE") $StageDir -Force
Copy-Item (Join-Path $Root "CHANGELOG.md") $StageDir -Force

Write-Host "=== 5. Creating Release Archive ==="
Compress-Archive -Path "$StageDir\*" -DestinationPath $ZipPath -CompressionLevel Optimal

$ZipSizeMB = [math]::Round((Get-Item $ZipPath).Length / 1MB, 2)
Write-Host "=== Release Ready: $ZipPath ($ZipSizeMB MB) ==="
