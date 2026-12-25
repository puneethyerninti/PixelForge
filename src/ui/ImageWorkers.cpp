#include "ui/ImageWorkers.hpp"

#include "core/BatchProcessor.hpp"

#include <opencv2/imgproc.hpp>

namespace pixelforge::ui {

QImage matToQImage(const cv::Mat& mat) {
    if (mat.empty()) {
        return {};
    }

    if (mat.channels() == 1) {
        QImage img(mat.data, mat.cols, mat.rows, static_cast<int>(mat.step), QImage::Format_Grayscale8);
        return img.copy();
    }

    if (mat.channels() == 3) {
        cv::Mat rgb;
        cv::cvtColor(mat, rgb, cv::COLOR_BGR2RGB);
        QImage img(rgb.data, rgb.cols, rgb.rows, static_cast<int>(rgb.step), QImage::Format_RGB888);
        return img.copy();
    }

    if (mat.channels() == 4) {
        cv::Mat rgba;
        cv::cvtColor(mat, rgba, cv::COLOR_BGRA2RGBA);
        QImage img(rgba.data, rgba.cols, rgba.rows, static_cast<int>(rgba.step), QImage::Format_RGBA8888);
        return img.copy();
    }

    return {};
}

BatchWorker::BatchWorker(std::vector<std::filesystem::path> inputs,
                         std::filesystem::path outputDir,
                         core::ProcessingOptions options,
                         QObject* parent)
    : QObject(parent),
      inputs_(std::move(inputs)),
      outputDir_(std::move(outputDir)),
      options_(std::move(options)) {}

void BatchWorker::requestCancel() {
    cancelFlag_.store(true, std::memory_order_relaxed);
}

void BatchWorker::run() {
    emit overallProgressChanged(0, tr("Starting batch..."));

    auto summary = core::BatchProcessor::processBatch(
        inputs_,
        outputDir_,
        options_,
        &cancelFlag_,
        [this](std::size_t completed, std::size_t total, const core::BatchItemResult& item) {
            emit itemCompleted(static_cast<int>(completed), static_cast<int>(total), item);
        },
        [this](int overallPercent, const std::string& stage) {
            emit overallProgressChanged(overallPercent, QString::fromStdString(stage));
        });

    emit overallProgressChanged(100, summary.cancelled ? tr("Cancelled") : tr("Complete"));
    emit finished(summary);
}

} // namespace pixelforge::ui
