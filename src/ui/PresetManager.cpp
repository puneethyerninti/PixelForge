#include "ui/PresetManager.hpp"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryFile>

namespace pixelforge::ui {
namespace {

std::vector<ProcessingPreset> makeBuiltInPresets() {
    std::vector<ProcessingPreset> list;

    {
        ProcessingPreset p;
        p.name = QStringLiteral("Web Hero (WebP 82%, ≤1920px)");
        p.builtIn = true;
        p.options.outputFormat = core::ImageFormat::WebP;
        p.options.quality = 82;
        p.options.resize.mode = core::ResizeMode::FitWithin;
        p.options.resize.width = 1920;
        p.options.resize.height = 1080;
        p.options.enhance.sharpen = 18;
        p.options.stripExif = true;
        list.push_back(std::move(p));
    }
    {
        ProcessingPreset p;
        p.name = QStringLiteral("E-Commerce Square (1:1 White Pad, 1600px)");
        p.builtIn = true;
        p.options.outputFormat = core::ImageFormat::Jpeg;
        p.options.quality = 90;
        p.options.enhance.autoEnhance = true;
        p.options.enhance.sharpen = 20;
        p.options.canvasPad.enabled = true;
        p.options.canvasPad.aspectWidth = 1;
        p.options.canvasPad.aspectHeight = 1;
        p.options.canvasPad.paddingPercent = 8;
        p.options.canvasPad.backgroundMode = core::PadBackgroundMode::SolidColor;
        p.options.canvasPad.bgR = 255;
        p.options.canvasPad.bgG = 255;
        p.options.canvasPad.bgB = 255;
        p.options.resize.mode = core::ResizeMode::FitWithin;
        p.options.resize.width = 1600;
        p.options.resize.height = 1600;
        p.options.stripExif = true;
        list.push_back(std::move(p));
    }
    {
        ProcessingPreset p;
        p.name = QStringLiteral("AI Background Removal (RMBG-1.4 PNG)");
        p.builtIn = true;
        p.options.outputFormat = core::ImageFormat::Png;
        p.options.cutout.enabled = true;
        p.options.cutout.useNeuralAi = true;
        p.options.cutout.featherRadius = 2;
        p.options.stripExif = true;
        list.push_back(std::move(p));
    }
    {
        ProcessingPreset p;
        p.name = QStringLiteral("AI 2× Super-Resolution (Real-ESRGAN)");
        p.builtIn = true;
        p.options.outputFormat = core::ImageFormat::Png;
        p.options.aiUpscale.enabled = true;
        p.options.aiUpscale.scaleFactor = 2;
        p.options.enhance.sharpen = 15;
        p.options.stripExif = true;
        list.push_back(std::move(p));
    }
    {
        ProcessingPreset p;
        p.name = QStringLiteral("AI Face Privacy Shield (YuNet Blur + Strip EXIF)");
        p.builtIn = true;
        p.options.outputFormat = core::ImageFormat::Jpeg;
        p.options.quality = 90;
        p.options.redaction.enabled = true;
        p.options.redaction.autoRedactFaces = true;
        p.options.redaction.style = core::RedactionStyle::Pixelate;
        p.options.redaction.strength = 20;
        p.options.stripExif = true;
        list.push_back(std::move(p));
    }
    {
        ProcessingPreset p;
        p.name = QStringLiteral("Studio Portrait Polish & Unblur");
        p.builtIn = true;
        p.options.outputFormat = core::ImageFormat::Jpeg;
        p.options.quality = 92;
        p.options.enhance.autoEnhance = true;
        p.options.enhance.shadows = 20;
        p.options.enhance.highlights = -15;
        p.options.enhance.deblur = 30;
        p.options.enhance.sharpen = 20;
        p.options.enhance.denoise = 15;
        p.options.stripExif = true;
        list.push_back(std::move(p));
    }
    {
        ProcessingPreset p;
        p.name = QStringLiteral("Cinematic Teal & Orange Look");
        p.builtIn = true;
        p.options.outputFormat = core::ImageFormat::Jpeg;
        p.options.quality = 90;
        p.options.enhance.filter = core::PhotoFilter::TealOrange;
        p.options.enhance.filterIntensity = 80;
        p.options.enhance.vignette = 25;
        p.options.stripExif = true;
        list.push_back(std::move(p));
    }
    {
        ProcessingPreset p;
        p.name = QStringLiteral("Photo Polish & Denoise (Lab Auto-Enhance)");
        p.builtIn = true;
        p.options.outputFormat = core::ImageFormat::Jpeg;
        p.options.quality = 92;
        p.options.enhance.autoEnhance = true;
        p.options.enhance.denoise = 25;
        p.options.enhance.clarity = 20;
        p.options.enhance.sharpen = 25;
        p.options.stripExif = true;
        list.push_back(std::move(p));
    }
    {
        ProcessingPreset p;
        p.name = QStringLiteral("Social Portrait (4:5 Blurred Pad, WebP)");
        p.builtIn = true;
        p.options.outputFormat = core::ImageFormat::WebP;
        p.options.quality = 88;
        p.options.canvasPad.enabled = true;
        p.options.canvasPad.aspectWidth = 4;
        p.options.canvasPad.aspectHeight = 5;
        p.options.canvasPad.paddingPercent = 6;
        p.options.canvasPad.backgroundMode = core::PadBackgroundMode::BlurredPhoto;
        p.options.resize.mode = core::ResizeMode::FitWithin;
        p.options.resize.width = 1350;
        p.options.resize.height = 1688;
        p.options.stripExif = true;
        list.push_back(std::move(p));
    }
    {
        ProcessingPreset p;
        p.name = QStringLiteral("Strict Upload Limit (≤200 KB JPEG)");
        p.builtIn = true;
        p.options.outputFormat = core::ImageFormat::Jpeg;
        p.options.targetSize.enabled = true;
        p.options.targetSize.maxKilobytes = 200;
        p.options.targetSize.allowAutoDownscale = true;
        p.options.stripExif = true;
        list.push_back(std::move(p));
    }
    {
        ProcessingPreset p;
        p.name = QStringLiteral("Privacy Clean Lossless (PNG, Strip EXIF)");
        p.builtIn = true;
        p.options.outputFormat = core::ImageFormat::Png;
        p.options.pngCompression = 7;
        p.options.stripExif = true;
        list.push_back(std::move(p));
    }
    {
        ProcessingPreset p;
        p.name = QStringLiteral("Portrait DSLR Bokeh (RMBG AI Blur)");
        p.builtIn = true;
        p.options.outputFormat = core::ImageFormat::Jpeg;
        p.options.quality = 92;
        p.options.cutout.enabled = true;
        p.options.cutout.useNeuralAi = true;
        p.options.cutout.featherRadius = 3;
        p.options.cutout.backgroundMode = core::CutoutBackgroundMode::PortraitBokeh;
        p.options.cutout.backgroundBlurRadius = 26;
        p.options.cutout.subjectRelight = 8;
        p.options.enhance.fx.skinSmooth = 22;
        p.options.stripExif = true;
        list.push_back(std::move(p));
    }
    {
        ProcessingPreset p;
        p.name = QStringLiteral("CapCut Color Splash (Mono BG)");
        p.builtIn = true;
        p.options.outputFormat = core::ImageFormat::Jpeg;
        p.options.quality = 92;
        p.options.cutout.enabled = true;
        p.options.cutout.useNeuralAi = true;
        p.options.cutout.featherRadius = 2;
        p.options.cutout.backgroundMode = core::CutoutBackgroundMode::ColorSplash;
        p.options.enhance.vibrance = 25;
        p.options.stripExif = true;
        list.push_back(std::move(p));
    }
    {
        ProcessingPreset p;
        p.name = QStringLiteral("CapCut Cyber Neon & RGB Split");
        p.builtIn = true;
        p.options.outputFormat = core::ImageFormat::Jpeg;
        p.options.quality = 90;
        p.options.enhance.filter = core::PhotoFilter::CyberNeon;
        p.options.enhance.filterIntensity = 85;
        p.options.enhance.fx.chromaticAberration = 35;
        p.options.enhance.fx.halationGlow = 30;
        p.options.enhance.vignette = 25;
        p.options.stripExif = true;
        list.push_back(std::move(p));
    }
    {
        ProcessingPreset p;
        p.name = QStringLiteral("Studio Soft Beauty & Portra Warm");
        p.builtIn = true;
        p.options.outputFormat = core::ImageFormat::Jpeg;
        p.options.quality = 92;
        p.options.enhance.filter = core::PhotoFilter::PortraWarm;
        p.options.enhance.filterIntensity = 75;
        p.options.enhance.fx.skinSmooth = 32;
        p.options.enhance.fx.halationGlow = 20;
        p.options.enhance.fx.filmGrain = 15;
        p.options.stripExif = true;
        list.push_back(std::move(p));
    }

    return list;
}

} // namespace

void PresetManager::writeOptionsToSettings(QSettings& s, const core::ProcessingOptions& opts) {
    s.setValue("outputFormat", static_cast<int>(opts.outputFormat));
    s.setValue("quality", opts.quality);
    s.setValue("pngCompression", opts.pngCompression);
    s.setValue("webpLossless", opts.webpLossless);
    s.setValue("jpegProgressive", opts.jpegProgressive);
    s.setValue("jpegOptimize", opts.jpegOptimize);
    s.setValue("stripExif", opts.stripExif);
    s.setValue("useGpuAi", opts.useGpuAi);
    s.setValue("outputSuffix", QString::fromStdString(opts.outputSuffix));
    s.setValue("namingTemplate", QString::fromStdString(opts.namingTemplate));

    s.setValue("targetSize/enabled", opts.targetSize.enabled);
    s.setValue("targetSize/maxKilobytes", opts.targetSize.maxKilobytes);
    s.setValue("targetSize/allowAutoDownscale", opts.targetSize.allowAutoDownscale);

    s.setValue("enhance/autoEnhance", opts.enhance.autoEnhance);
    s.setValue("enhance/exposureEv", opts.enhance.exposureEv);
    s.setValue("enhance/contrast", opts.enhance.contrast);
    s.setValue("enhance/highlights", opts.enhance.highlights);
    s.setValue("enhance/shadows", opts.enhance.shadows);
    s.setValue("enhance/vibrance", opts.enhance.vibrance);
    s.setValue("enhance/warmth", opts.enhance.warmth);
    s.setValue("enhance/dehaze", opts.enhance.dehaze);
    s.setValue("enhance/clarity", opts.enhance.clarity);
    s.setValue("enhance/deblur", opts.enhance.deblur);
    s.setValue("enhance/sharpen", opts.enhance.sharpen);
    s.setValue("enhance/denoise", opts.enhance.denoise);
    s.setValue("enhance/vignette", opts.enhance.vignette);
    s.setValue("enhance/filter", static_cast<int>(opts.enhance.filter));
    s.setValue("enhance/filterIntensity", opts.enhance.filterIntensity);

    for (std::size_t i = 0; i < 7; ++i) {
        s.setValue(QString("enhance/hsl_%1_h").arg(i), opts.enhance.hsl.channels[i].hue);
        s.setValue(QString("enhance/hsl_%1_s").arg(i), opts.enhance.hsl.channels[i].sat);
        s.setValue(QString("enhance/hsl_%1_l").arg(i), opts.enhance.hsl.channels[i].lum);
    }
    s.setValue("enhance/splitShHue", opts.enhance.splitTone.shadowHue);
    s.setValue("enhance/splitShSat", opts.enhance.splitTone.shadowSat);
    s.setValue("enhance/splitHiHue", opts.enhance.splitTone.highlightHue);
    s.setValue("enhance/splitHiSat", opts.enhance.splitTone.highlightSat);
    s.setValue("enhance/splitBalance", opts.enhance.splitTone.balance);
    for (std::size_t i = 0; i < 5; ++i) {
        s.setValue(QString("enhance/curve_%1").arg(i), static_cast<double>(opts.enhance.curve.points[i]));
    }
    s.setValue("enhance/fxSkinSmooth", opts.enhance.fx.skinSmooth);
    s.setValue("enhance/fxHalation", opts.enhance.fx.halationGlow);
    s.setValue("enhance/fxGrain", opts.enhance.fx.filmGrain);
    s.setValue("enhance/fxChromatic", opts.enhance.fx.chromaticAberration);
    s.setValue("enhance/fxComic", opts.enhance.fx.comicStylize);

    s.setValue("cutout/enabled", opts.cutout.enabled);
    s.setValue("cutout/useNeuralAi", opts.cutout.useNeuralAi);
    s.setValue("cutout/insetPercent", opts.cutout.insetPercent);
    s.setValue("cutout/featherRadius", opts.cutout.featherRadius);
    s.setValue("cutout/iterations", opts.cutout.iterations);
    s.setValue("cutout/backgroundMode", static_cast<int>(opts.cutout.backgroundMode));
    s.setValue("cutout/backgroundBlurRadius", opts.cutout.backgroundBlurRadius);
    s.setValue("cutout/bgColor1R", opts.cutout.bgColor1R);
    s.setValue("cutout/bgColor1G", opts.cutout.bgColor1G);
    s.setValue("cutout/bgColor1B", opts.cutout.bgColor1B);
    s.setValue("cutout/bgColor2R", opts.cutout.bgColor2R);
    s.setValue("cutout/bgColor2G", opts.cutout.bgColor2G);
    s.setValue("cutout/bgColor2B", opts.cutout.bgColor2B);
    s.setValue("cutout/backgroundImagePath", QString::fromStdString(opts.cutout.backgroundImagePath));
    s.setValue("cutout/subjectRelight", opts.cutout.subjectRelight);

    s.setValue("aiUpscale/enabled", opts.aiUpscale.enabled);
    s.setValue("aiUpscale/scaleFactor", opts.aiUpscale.scaleFactor);

    s.setValue("redaction/enabled", opts.redaction.enabled);
    s.setValue("redaction/autoRedactFaces", opts.redaction.autoRedactFaces);
    s.setValue("redaction/style", static_cast<int>(opts.redaction.style));
    s.setValue("redaction/strength", opts.redaction.strength);

    s.setValue("resize/mode", static_cast<int>(opts.resize.mode));
    s.setValue("resize/width", opts.resize.width);
    s.setValue("resize/height", opts.resize.height);
    s.setValue("resize/scalePercent", opts.resize.scalePercent);
    s.setValue("resize/keepAspectRatio", opts.resize.keepAspectRatio);
    s.setValue("resize/interpolation", static_cast<int>(opts.resize.interpolation));
    s.setValue("resize/rotateQuarterTurns", opts.resize.rotateQuarterTurns);
    s.setValue("resize/flipHorizontal", opts.resize.flipHorizontal);
    s.setValue("resize/flipVertical", opts.resize.flipVertical);
    s.setValue("resize/straightenDegrees", opts.resize.straightenDegrees);

    s.setValue("canvasPad/enabled", opts.canvasPad.enabled);
    s.setValue("canvasPad/aspectWidth", opts.canvasPad.aspectWidth);
    s.setValue("canvasPad/aspectHeight", opts.canvasPad.aspectHeight);
    s.setValue("canvasPad/paddingPercent", opts.canvasPad.paddingPercent);
    s.setValue("canvasPad/backgroundMode", static_cast<int>(opts.canvasPad.backgroundMode));
    s.setValue("canvasPad/bgR", opts.canvasPad.bgR);
    s.setValue("canvasPad/bgG", opts.canvasPad.bgG);
    s.setValue("canvasPad/bgB", opts.canvasPad.bgB);

    s.setValue("watermark/enabled", opts.watermark.enabled);
    s.setValue("watermark/mode", static_cast<int>(opts.watermark.mode));
    s.setValue("watermark/text", QString::fromStdString(opts.watermark.text));
    s.setValue("watermark/logoPath", QString::fromStdString(opts.watermark.logoPath));
    s.setValue("watermark/logoScalePercent", opts.watermark.logoScalePercent);
    s.setValue("watermark/position", static_cast<int>(opts.watermark.position));
    s.setValue("watermark/opacity", opts.watermark.opacity);
    s.setValue("watermark/sizePercent", opts.watermark.sizePercent);
    s.setValue("watermark/r", opts.watermark.r);
    s.setValue("watermark/g", opts.watermark.g);
    s.setValue("watermark/b", opts.watermark.b);
}

core::ProcessingOptions PresetManager::readOptionsFromSettings(const QSettings& s) {
    core::ProcessingOptions opts;
    opts.outputFormat = static_cast<core::ImageFormat>(s.value("outputFormat", 0).toInt());
    opts.quality = s.value("quality", 85).toInt();
    opts.pngCompression = s.value("pngCompression", 6).toInt();
    opts.webpLossless = s.value("webpLossless", false).toBool();
    opts.jpegProgressive = s.value("jpegProgressive", true).toBool();
    opts.jpegOptimize = s.value("jpegOptimize", true).toBool();
    opts.stripExif = s.value("stripExif", true).toBool();
    opts.useGpuAi = s.value("useGpuAi", true).toBool();
    opts.outputSuffix = s.value("outputSuffix", "_processed").toString().toStdString();
    opts.namingTemplate = s.value("namingTemplate", "{name}{suffix}").toString().toStdString();

    opts.targetSize.enabled = s.value("targetSize/enabled", false).toBool();
    opts.targetSize.maxKilobytes = s.value("targetSize/maxKilobytes", 250).toInt();
    opts.targetSize.allowAutoDownscale = s.value("targetSize/allowAutoDownscale", true).toBool();

    opts.enhance.autoEnhance = s.value("enhance/autoEnhance", false).toBool();
    opts.enhance.exposureEv = s.value("enhance/exposureEv", 0.0).toDouble();
    opts.enhance.contrast = s.value("enhance/contrast", 0).toInt();
    opts.enhance.highlights = s.value("enhance/highlights", 0).toInt();
    opts.enhance.shadows = s.value("enhance/shadows", 0).toInt();
    opts.enhance.vibrance = s.value("enhance/vibrance", 0).toInt();
    opts.enhance.warmth = s.value("enhance/warmth", 0).toInt();
    opts.enhance.dehaze = s.value("enhance/dehaze", 0).toInt();
    opts.enhance.clarity = s.value("enhance/clarity", 0).toInt();
    opts.enhance.deblur = s.value("enhance/deblur", 0).toInt();
    opts.enhance.sharpen = s.value("enhance/sharpen", 0).toInt();
    opts.enhance.denoise = s.value("enhance/denoise", 0).toInt();
    opts.enhance.vignette = s.value("enhance/vignette", 0).toInt();
    opts.enhance.filter = static_cast<core::PhotoFilter>(s.value("enhance/filter", 0).toInt());
    opts.enhance.filterIntensity = s.value("enhance/filterIntensity", 80).toInt();

    for (std::size_t i = 0; i < 7; ++i) {
        opts.enhance.hsl.channels[i].hue = s.value(QString("enhance/hsl_%1_h").arg(i), 0).toInt();
        opts.enhance.hsl.channels[i].sat = s.value(QString("enhance/hsl_%1_s").arg(i), 0).toInt();
        opts.enhance.hsl.channels[i].lum = s.value(QString("enhance/hsl_%1_l").arg(i), 0).toInt();
    }
    opts.enhance.splitTone.shadowHue = s.value("enhance/splitShHue", 210).toInt();
    opts.enhance.splitTone.shadowSat = s.value("enhance/splitShSat", 0).toInt();
    opts.enhance.splitTone.highlightHue = s.value("enhance/splitHiHue", 38).toInt();
    opts.enhance.splitTone.highlightSat = s.value("enhance/splitHiSat", 0).toInt();
    opts.enhance.splitTone.balance = s.value("enhance/splitBalance", 0).toInt();
    static constexpr std::array<float, 5> kDefaultCurve{0.0f, 0.25f, 0.50f, 0.75f, 1.0f};
    for (std::size_t i = 0; i < 5; ++i) {
        opts.enhance.curve.points[i] = static_cast<float>(
            s.value(QString("enhance/curve_%1").arg(i), static_cast<double>(kDefaultCurve[i])).toDouble());
    }
    opts.enhance.fx.skinSmooth = s.value("enhance/fxSkinSmooth", 0).toInt();
    opts.enhance.fx.halationGlow = s.value("enhance/fxHalation", 0).toInt();
    opts.enhance.fx.filmGrain = s.value("enhance/fxGrain", 0).toInt();
    opts.enhance.fx.chromaticAberration = s.value("enhance/fxChromatic", 0).toInt();
    opts.enhance.fx.comicStylize = s.value("enhance/fxComic", 0).toInt();

    opts.cutout.enabled = s.value("cutout/enabled", false).toBool();
    opts.cutout.useNeuralAi = s.value("cutout/useNeuralAi", true).toBool();
    opts.cutout.insetPercent = s.value("cutout/insetPercent", 8).toInt();
    opts.cutout.featherRadius = s.value("cutout/featherRadius", 2).toInt();
    opts.cutout.iterations = s.value("cutout/iterations", 3).toInt();
    opts.cutout.backgroundMode = static_cast<core::CutoutBackgroundMode>(s.value("cutout/backgroundMode", 0).toInt());
    opts.cutout.backgroundBlurRadius = s.value("cutout/backgroundBlurRadius", 24).toInt();
    opts.cutout.bgColor1R = static_cast<uint8_t>(s.value("cutout/bgColor1R", 245).toUInt());
    opts.cutout.bgColor1G = static_cast<uint8_t>(s.value("cutout/bgColor1G", 247).toUInt());
    opts.cutout.bgColor1B = static_cast<uint8_t>(s.value("cutout/bgColor1B", 250).toUInt());
    opts.cutout.bgColor2R = static_cast<uint8_t>(s.value("cutout/bgColor2R", 30).toUInt());
    opts.cutout.bgColor2G = static_cast<uint8_t>(s.value("cutout/bgColor2G", 45).toUInt());
    opts.cutout.bgColor2B = static_cast<uint8_t>(s.value("cutout/bgColor2B", 90).toUInt());
    opts.cutout.backgroundImagePath = s.value("cutout/backgroundImagePath", "").toString().toStdString();
    opts.cutout.subjectRelight = s.value("cutout/subjectRelight", 0).toInt();

    opts.aiUpscale.enabled = s.value("aiUpscale/enabled", false).toBool();
    opts.aiUpscale.scaleFactor = s.value("aiUpscale/scaleFactor", 2).toInt();

    opts.redaction.enabled = s.value("redaction/enabled", false).toBool();
    opts.redaction.autoRedactFaces = s.value("redaction/autoRedactFaces", false).toBool();
    opts.redaction.style = static_cast<core::RedactionStyle>(s.value("redaction/style", 0).toInt());
    opts.redaction.strength = s.value("redaction/strength", 18).toInt();

    opts.resize.mode = static_cast<core::ResizeMode>(s.value("resize/mode", 0).toInt());
    opts.resize.width = s.value("resize/width", 1280).toInt();
    opts.resize.height = s.value("resize/height", 720).toInt();
    opts.resize.scalePercent = s.value("resize/scalePercent", 50.0).toDouble();
    opts.resize.keepAspectRatio = s.value("resize/keepAspectRatio", true).toBool();
    opts.resize.interpolation = static_cast<core::InterpolationMethod>(
        s.value("resize/interpolation", static_cast<int>(core::InterpolationMethod::Lanczos4)).toInt());
    opts.resize.rotateQuarterTurns = s.value("resize/rotateQuarterTurns", 0).toInt();
    opts.resize.flipHorizontal = s.value("resize/flipHorizontal", false).toBool();
    opts.resize.flipVertical = s.value("resize/flipVertical", false).toBool();
    opts.resize.straightenDegrees = s.value("resize/straightenDegrees", 0.0).toDouble();

    opts.canvasPad.enabled = s.value("canvasPad/enabled", false).toBool();
    opts.canvasPad.aspectWidth = s.value("canvasPad/aspectWidth", 1).toInt();
    opts.canvasPad.aspectHeight = s.value("canvasPad/aspectHeight", 1).toInt();
    opts.canvasPad.paddingPercent = s.value("canvasPad/paddingPercent", 6).toInt();
    opts.canvasPad.backgroundMode =
        static_cast<core::PadBackgroundMode>(s.value("canvasPad/backgroundMode", 0).toInt());
    opts.canvasPad.bgR = static_cast<uint8_t>(s.value("canvasPad/bgR", 255).toUInt());
    opts.canvasPad.bgG = static_cast<uint8_t>(s.value("canvasPad/bgG", 255).toUInt());
    opts.canvasPad.bgB = static_cast<uint8_t>(s.value("canvasPad/bgB", 255).toUInt());

    opts.watermark.enabled = s.value("watermark/enabled", false).toBool();
    opts.watermark.mode = static_cast<core::WatermarkMode>(s.value("watermark/mode", 0).toInt());
    opts.watermark.text = s.value("watermark/text", "(c) PixelForge").toString().toStdString();
    opts.watermark.logoPath = s.value("watermark/logoPath", "").toString().toStdString();
    opts.watermark.logoScalePercent = s.value("watermark/logoScalePercent", 14.0).toDouble();
    opts.watermark.position =
        static_cast<core::WatermarkPosition>(s.value("watermark/position", 0).toInt());
    opts.watermark.opacity = s.value("watermark/opacity", 0.55).toDouble();
    opts.watermark.sizePercent = s.value("watermark/sizePercent", 3.5).toDouble();
    opts.watermark.r = static_cast<uint8_t>(s.value("watermark/r", 255).toUInt());
    opts.watermark.g = static_cast<uint8_t>(s.value("watermark/g", 255).toUInt());
    opts.watermark.b = static_cast<uint8_t>(s.value("watermark/b", 255).toUInt());

    return opts;
}

std::vector<ProcessingPreset> PresetManager::loadAllPresets() {
    auto list = makeBuiltInPresets();

    QSettings s;
    s.beginGroup("CustomPresets");
    const QStringList groups = s.childGroups();
    for (const QString& name : groups) {
        s.beginGroup(name);
        ProcessingPreset p;
        p.name = name;
        p.builtIn = false;
        p.options = readOptionsFromSettings(s);
        list.push_back(std::move(p));
        s.endGroup();
    }
    s.endGroup();

    return list;
}

void PresetManager::saveCustomPreset(const QString& name, const core::ProcessingOptions& options) {
    if (name.trimmed().isEmpty()) {
        return;
    }
    QSettings s;
    s.beginGroup("CustomPresets");
    s.beginGroup(name.trimmed());
    writeOptionsToSettings(s, options);
    s.endGroup();
    s.endGroup();
}

void PresetManager::deleteCustomPreset(const QString& name) {
    QSettings s;
    s.beginGroup("CustomPresets");
    s.remove(name.trimmed());
    s.endGroup();
}

void PresetManager::saveLastOptions(const core::ProcessingOptions& options) {
    QSettings s;
    s.beginGroup("LastOptions");
    writeOptionsToSettings(s, options);
    s.endGroup();
}

core::ProcessingOptions PresetManager::loadLastOptions() {
    QSettings s;
    s.beginGroup("LastOptions");
    const auto opts = readOptionsFromSettings(s);
    s.endGroup();
    return opts;
}

bool PresetManager::saveProjectFile(const QString& path, const ProjectState& state, QString* errOut) {
    QJsonObject root;
    root["version"] = QStringLiteral("2.0");

    QJsonArray qArr;
    for (const QString& f : state.queueFiles) qArr.append(f);
    root["queueFiles"] = qArr;

    // Persist options cleanly into JSON without touching persistent AppData
    QTemporaryFile tmpIni;
    if (!tmpIni.open()) {
        if (errOut) *errOut = tmpIni.errorString();
        return false;
    }
    tmpIni.close();
    {
        QSettings mem(tmpIni.fileName(), QSettings::IniFormat);
        writeOptionsToSettings(mem, state.options);
        mem.sync();
        QJsonObject optObj;
        for (const QString& key : mem.allKeys()) {
            optObj[key] = QJsonValue::fromVariant(mem.value(key));
        }
        root["options"] = optObj;
    }

    // Save Erase strokes & Perspective corners
    QJsonObject geomObj;
    geomObj["perspectiveEnabled"] = state.options.perspective.enabled;
    QJsonArray cornersArr;
    for (const auto& c : state.options.perspective.corners) {
        QJsonObject pt;
        pt["x"] = c.x;
        pt["y"] = c.y;
        cornersArr.append(pt);
    }
    geomObj["perspectiveCorners"] = cornersArr;

    geomObj["eraseEnabled"] = state.options.erase.enabled;
    QJsonArray strokesArr;
    for (const auto& st : state.options.erase.strokes) {
        QJsonObject sObj;
        sObj["radiusPx"] = st.radiusPx;
        sObj["referenceDim"] = st.referenceDim;
        QJsonArray pts;
        for (const auto& p : st.points) {
            QJsonObject po;
            po["x"] = p.x;
            po["y"] = p.y;
            pts.append(po);
        }
        sObj["points"] = pts;
        strokesArr.append(sObj);
    }
    geomObj["eraseStrokes"] = strokesArr;
    root["geometryExtras"] = geomObj;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (errOut) *errOut = file.errorString();
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return true;
}

bool PresetManager::loadProjectFile(const QString& path, ProjectState& outState, QString* errOut) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errOut) *errOut = file.errorString();
        return false;
    }
    QJsonParseError parseErr{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseErr);
    if (doc.isNull() || !doc.isObject()) {
        if (errOut) *errOut = parseErr.errorString();
        return false;
    }

    const QJsonObject root = doc.object();
    outState.queueFiles.clear();
    for (const QJsonValue& v : root["queueFiles"].toArray()) {
        outState.queueFiles.append(v.toString());
    }

    QTemporaryFile tmpIni;
    if (!tmpIni.open()) {
        if (errOut) *errOut = tmpIni.errorString();
        return false;
    }
    tmpIni.close();
    {
        QSettings mem(tmpIni.fileName(), QSettings::IniFormat);
        const QJsonObject optObj = root["options"].toObject();
        for (auto it = optObj.begin(); it != optObj.end(); ++it) {
            mem.setValue(it.key(), it.value().toVariant());
        }
        mem.sync();
        outState.options = readOptionsFromSettings(mem);
    }

    const QJsonObject geomObj = root["geometryExtras"].toObject();
    outState.options.perspective.enabled = geomObj["perspectiveEnabled"].toBool(false);
    const QJsonArray cornersArr = geomObj["perspectiveCorners"].toArray();
    if (cornersArr.size() == 4) {
        for (int i = 0; i < 4; ++i) {
            const QJsonObject pt = cornersArr[i].toObject();
            outState.options.perspective.corners[static_cast<std::size_t>(i)] =
                core::NormPoint2D{static_cast<float>(pt["x"].toDouble()),
                                  static_cast<float>(pt["y"].toDouble())};
        }
    }
    outState.options.erase.enabled = geomObj["eraseEnabled"].toBool(false);
    outState.options.erase.strokes.clear();
    for (const QJsonValue& sv : geomObj["eraseStrokes"].toArray()) {
        const QJsonObject sObj = sv.toObject();
        core::EraseStroke st;
        st.radiusPx = sObj["radiusPx"].toInt(18);
        st.referenceDim = sObj["referenceDim"].toInt(1000);
        for (const QJsonValue& pv : sObj["points"].toArray()) {
            const QJsonObject po = pv.toObject();
            st.points.push_back(core::NormPoint2D{
                static_cast<float>(po["x"].toDouble()),
                static_cast<float>(po["y"].toDouble())});
        }
        if (!st.points.empty()) {
            outState.options.erase.strokes.push_back(std::move(st));
        }
    }
    return true;
}

} // namespace pixelforge::ui
