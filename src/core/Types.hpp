#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace pixelforge::core {

enum class ImageFormat {
    Original,
    Jpeg,
    Png,
    WebP
};

enum class ResizeMode {
    None,
    FitWithin,
    ExactDimensions,
    Percentage
};

enum class InterpolationMethod {
    Nearest,
    Bilinear,
    Bicubic,
    Area,
    Lanczos4
};

enum class PadBackgroundMode {
    SolidColor,
    BlurredPhoto
};

enum class WatermarkPosition {
    BottomRight,
    BottomLeft,
    TopRight,
    TopLeft,
    Center,
    Tiled
};

enum class RedactionStyle {
    Pixelate,
    GaussianBlur
};

enum class PhotoFilter {
    None,
    VividStudio,
    GoldenHour,
    TealOrange,
    MatteFilm,
    MoodyDark,
    CrispBW,
    NoirBW,
    SoftPastel,
    CyberNeon,
    PortraWarm,
    VintageSepia,
    TikTokPop
};

enum class CutoutBackgroundMode {
    Transparent,
    PortraitBokeh,
    SolidBackdrop,
    GradientBackdrop,
    CustomImage,
    ColorSplash
};

enum class WatermarkMode {
    Text,
    ImageLogo,
    TextAndLogo
};

struct NormPoint2D {
    float x = 0.0f;
    float y = 0.0f;
};

struct EraseStroke {
    int radiusPx = 18; // Brush radius in preview/image space scaled by source max dim
    int referenceDim = 1000;
    std::vector<NormPoint2D> points; // Normalized 0..1 coordinates on current image
};

struct EraseOptions {
    bool enabled = false;
    std::vector<EraseStroke> strokes;
};

struct PerspectiveOptions {
    bool enabled = false;
    // Normalized (0..1) 4 corners in order: TopLeft, TopRight, BottomRight, BottomLeft
    std::array<NormPoint2D, 4> corners{
        NormPoint2D{0.0f, 0.0f},
        NormPoint2D{1.0f, 0.0f},
        NormPoint2D{1.0f, 1.0f},
        NormPoint2D{0.0f, 1.0f}
    };

    [[nodiscard]] bool isModified() const noexcept {
        return enabled &&
               (std::abs(corners[0].x) > 1e-4f || std::abs(corners[0].y) > 1e-4f ||
                std::abs(corners[1].x - 1.0f) > 1e-4f || std::abs(corners[1].y) > 1e-4f ||
                std::abs(corners[2].x - 1.0f) > 1e-4f || std::abs(corners[2].y - 1.0f) > 1e-4f ||
                std::abs(corners[3].x) > 1e-4f || std::abs(corners[3].y - 1.0f) > 1e-4f);
    }
};

struct CropRect {
    bool enabled = false;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

struct RedactionBox {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

struct RedactionOptions {
    bool enabled = false;
    bool autoRedactFaces = false;
    float faceConfidence = 0.55f;
    RedactionStyle style = RedactionStyle::Pixelate;
    int strength = 18; // Pixel block size or blur radius factor
    std::vector<RedactionBox> boxes;
};

struct AiUpscaleOptions {
    bool enabled = false;
    int scaleFactor = 2; // 2 or 4
};

struct HslChannelShift {
    int hue = 0; // -30 .. +30 deg shift
    int sat = 0; // -100 .. +100%
    int lum = 0; // -100 .. +100%

    [[nodiscard]] bool isZero() const noexcept {
        return hue == 0 && sat == 0 && lum == 0;
    }
};

struct HslMixerOptions {
    // 0: Red, 1: Orange, 2: Yellow, 3: Green, 4: Cyan, 5: Blue, 6: Purple
    std::array<HslChannelShift, 7> channels{};

    [[nodiscard]] bool hasAny() const noexcept {
        for (const auto& c : channels) {
            if (!c.isZero()) return true;
        }
        return false;
    }
};

struct SplitToneOptions {
    int shadowHue = 210;    // 0 .. 360
    int shadowSat = 0;      // 0 .. 100
    int highlightHue = 38;  // 0 .. 360
    int highlightSat = 0;   // 0 .. 100
    int balance = 0;        // -100 .. +100

    [[nodiscard]] bool hasAny() const noexcept {
        return shadowSat > 0 || highlightSat > 0;
    }
};

struct ToneCurveOptions {
    // 5 anchor points along input domain {0.0, 0.25, 0.50, 0.75, 1.0} -> output y in [0.0 .. 1.0]
    std::array<float, 5> points{0.0f, 0.25f, 0.50f, 0.75f, 1.0f};

    [[nodiscard]] bool isIdentity() const noexcept {
        static constexpr std::array<float, 5> kId{0.0f, 0.25f, 0.50f, 0.75f, 1.0f};
        for (std::size_t i = 0; i < 5; ++i) {
            if (std::abs(points[i] - kId[i]) > 0.005f) return false;
        }
        return true;
    }
};

struct CreativeFxOptions {
    int skinSmooth = 0;          // 0 .. 100 (CapCut/Portrait surface beauty)
    int halationGlow = 0;        // 0 .. 100 (Dreamy highlight bloom)
    int filmGrain = 0;           // 0 .. 100 (Organic analog film grain)
    int chromaticAberration = 0; // 0 .. 100 (CapCut RGB split)
    int comicStylize = 0;        // 0 .. 100 (Illustration/anime ink style)

    [[nodiscard]] bool hasAny() const noexcept {
        return skinSmooth > 0 || halationGlow > 0 || filmGrain > 0 ||
               chromaticAberration > 0 || comicStylize > 0;
    }
};

struct EnhanceOptions {
    bool autoEnhance = false;   // Auto WB + dynamic range + Lab CLAHE + vibrance
    double exposureEv = 0.0;    // -2.0 .. +2.0 EV
    int contrast = 0;           // -50 .. +50
    int highlights = 0;         // -100 .. +100
    int shadows = 0;            // -100 .. +100
    int vibrance = 0;           // -50 .. +100
    int warmth = 0;             // -50 .. +50
    int dehaze = 0;             // 0 .. 100 (atmospheric clarity)
    int clarity = 0;            // 0 .. 100 (edge-aware detail enhance)
    int deblur = 0;             // 0 .. 100 (Richardson-Lucy deconvolution unblur)
    int sharpen = 0;            // 0 .. 100 (unsharp mask after resize)
    int denoise = 0;            // 0 .. 100 (Non-Local Means color denoise)
    int vignette = 0;           // -100 .. +100
    PhotoFilter filter = PhotoFilter::None;
    int filterIntensity = 80;   // 0 .. 100%
    HslMixerOptions hsl{};
    SplitToneOptions splitTone{};
    ToneCurveOptions curve{};
    CreativeFxOptions fx{};

    [[nodiscard]] bool hasAnyToneOrDenoise() const noexcept {
        return autoEnhance || exposureEv != 0.0 || contrast != 0 ||
               highlights != 0 || shadows != 0 || vibrance != 0 || warmth != 0 ||
               dehaze > 0 || clarity > 0 || deblur > 0 || denoise > 0 ||
               vignette != 0 || (filter != PhotoFilter::None && filterIntensity > 0) ||
               hsl.hasAny() || splitTone.hasAny() || !curve.isIdentity() || fx.hasAny();
    }
};

struct CutoutOptions {
    bool enabled = false;
    bool useNeuralAi = true; // True = BRIA RMBG-1.4 ONNX, False = Classic GrabCut
    int insetPercent = 8;    // 2 .. 30% margin for classic GrabCut
    int featherRadius = 2;   // 0 .. 10 px alpha edge smoothing
    int iterations = 3;      // 1 .. 6 GrabCut iterations
    CutoutBackgroundMode backgroundMode = CutoutBackgroundMode::Transparent;
    int backgroundBlurRadius = 24; // 5 .. 60 px for PortraitBokeh
    uint8_t bgColor1R = 245, bgColor1G = 247, bgColor1B = 250;
    uint8_t bgColor2R = 30, bgColor2G = 45, bgColor2B = 90;
    std::string backgroundImagePath;
    int subjectRelight = 0; // -50 .. +50 subject brightness vs background
};

struct ResizeOptions {
    ResizeMode mode = ResizeMode::None;
    int width = 0;
    int height = 0;
    double scalePercent = 100.0;
    bool keepAspectRatio = true;
    InterpolationMethod interpolation = InterpolationMethod::Lanczos4;
    int rotateQuarterTurns = 0; // 0, 1 (90 CW), 2 (180), 3 (270 CW / 90 CCW)
    bool flipHorizontal = false;
    bool flipVertical = false;
    double straightenDegrees = 0.0; // -15.0 .. +15.0
};

struct CanvasPadOptions {
    bool enabled = false;
    int aspectWidth = 1;
    int aspectHeight = 1;
    int paddingPercent = 6; // 0..30% margin around image
    PadBackgroundMode backgroundMode = PadBackgroundMode::SolidColor;
    uint8_t bgR = 255;
    uint8_t bgG = 255;
    uint8_t bgB = 255;
};

struct WatermarkOptions {
    bool enabled = false;
    WatermarkMode mode = WatermarkMode::Text;
    std::string text = "(c) PixelForge";
    std::string logoPath;
    double logoScalePercent = 14.0; // 3 .. 40% of min image dimension
    WatermarkPosition position = WatermarkPosition::BottomRight;
    double opacity = 0.55;      // 0.05 .. 1.0
    double sizePercent = 3.5;   // Text height relative to min(w, h)
    uint8_t r = 255;
    uint8_t g = 255;
    uint8_t b = 255;
};

struct TargetSizeOptions {
    bool enabled = false;
    int maxKilobytes = 250;
    bool allowAutoDownscale = true;
};

struct ProcessingOptions {
    ResizeOptions resize{};
    CropRect crop{};
    PerspectiveOptions perspective{};
    EraseOptions erase{};
    RedactionOptions redaction{};
    EnhanceOptions enhance{};
    CutoutOptions cutout{};
    AiUpscaleOptions aiUpscale{};
    CanvasPadOptions canvasPad{};
    WatermarkOptions watermark{};
    TargetSizeOptions targetSize{};
    ImageFormat outputFormat = ImageFormat::Original;
    int quality = 85;          // 1..100 for JPEG and lossy WebP
    int pngCompression = 6;    // 0..9 for PNG (higher = smaller, slower)
    bool webpLossless = false; // If true, encode WebP losslessly
    bool jpegProgressive = true;
    bool jpegOptimize = true;
    bool stripExif = true;     // Remove EXIF / XMP / metadata chunks
    bool allowOverwrite = false;
    bool useGpuAi = true;      // DirectML GPU acceleration when supported
    std::string outputSuffix = "_processed";
    std::string namingTemplate = "{name}{suffix}";
    int batchThreads = 0;      // 0 = auto hardware_concurrency
    std::filesystem::path modelsDir;
};

struct HistogramData {
    std::array<uint32_t, 256> luma{};
    std::array<uint32_t, 256> red{};
    std::array<uint32_t, 256> green{};
    std::array<uint32_t, 256> blue{};
    uint32_t maxChannelCount = 1;
};

enum class ErrorCode {
    None,
    Cancelled,
    FileNotFound,
    IoError,
    InvalidImage,
    UnsupportedFormat,
    InvalidCrop,
    InvalidResize,
    EncodeFailed,
    OverwriteBlocked
};

struct ProcessingError {
    ErrorCode code = ErrorCode::None;
    std::string message;
};

template <typename T>
class Result {
public:
    static Result<T> ok(T value) {
        return Result<T>(std::move(value));
    }

    static Result<T> fail(ErrorCode code, std::string message) {
        return Result<T>(ProcessingError{code, std::move(message)});
    }

    [[nodiscard]] bool hasValue() const noexcept {
        return std::holds_alternative<T>(storage_);
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return hasValue();
    }

    [[nodiscard]] const T& value() const& {
        return std::get<T>(storage_);
    }

    [[nodiscard]] T& value() & {
        return std::get<T>(storage_);
    }

    [[nodiscard]] T&& value() && {
        return std::get<T>(std::move(storage_));
    }

    [[nodiscard]] const ProcessingError& error() const {
        return std::get<ProcessingError>(storage_);
    }

private:
    explicit Result(T value) : storage_(std::move(value)) {}
    explicit Result(ProcessingError error) : storage_(std::move(error)) {}

    std::variant<T, ProcessingError> storage_;
};

struct ImageMetadataInfo {
    bool hasExif = false;
    bool hasXmp = false;
    bool hasIccProfile = false;
    bool hasTextComments = false;
    bool hasGps = false;
    bool hasCameraInfo = false;
    int exifOrientation = 1; // TIFF orientation 1..8

    [[nodiscard]] bool hasAnyMetadata() const noexcept {
        return hasExif || hasXmp || hasIccProfile || hasTextComments;
    }

    [[nodiscard]] bool hasPrivacyRisks() const noexcept {
        return hasGps || hasCameraInfo || hasXmp;
    }

    [[nodiscard]] std::string summary() const;
    [[nodiscard]] std::string privacySummary() const;
};

struct ImageStats {
    int width = 0;
    int height = 0;
    int channels = 0;
    std::uint64_t fileSizeBytes = 0;
    ImageFormat format = ImageFormat::Original;
};

struct ProcessedImage {
    std::vector<uint8_t> encodedBytes;
    ImageStats originalStats;
    ImageStats outputStats;
    ImageMetadataInfo originalMetadata;
    ImageMetadataInfo outputMetadata;
    HistogramData histogram{};
    int achievedQuality = 85;
    bool targetSizeUsed = false;
    bool targetSizeMet = true;
    double ssimPercent = 100.0;
    bool orientationBaked = false;
    double elapsedMs = 0.0;
};

struct BatchItemResult {
    std::filesystem::path inputPath;
    std::filesystem::path outputPath;
    bool success = false;
    std::string errorMessage;
    ImageStats originalStats;
    ImageStats outputStats;
    bool metadataStripped = false;
    bool targetSizeMet = true;
    double ssimPercent = 100.0;
    double elapsedMs = 0.0;
};

struct BatchSummary {
    std::size_t totalFiles = 0;
    std::size_t succeeded = 0;
    std::size_t failed = 0;
    bool cancelled = false;
    std::uint64_t totalOriginalBytes = 0;
    std::uint64_t totalOutputBytes = 0;
    double elapsedMs = 0.0;
    int threadsUsed = 1;
    std::vector<BatchItemResult> items;
};

[[nodiscard]] std::string formatToString(ImageFormat fmt);
[[nodiscard]] std::string extensionForFormat(ImageFormat fmt);
[[nodiscard]] ImageFormat detectFormatFromExtension(const std::filesystem::path& path);
[[nodiscard]] std::optional<ImageFormat> detectFormatFromBytes(const std::vector<uint8_t>& bytes);
[[nodiscard]] std::string formatBytesHuman(std::uint64_t bytes);

} // namespace pixelforge::core
