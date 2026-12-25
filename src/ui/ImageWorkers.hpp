#pragma once

#include "core/ImageProcessor.hpp"
#include "core/Types.hpp"

#include <QImage>
#include <QObject>
#include <QString>

#include <atomic>
#include <filesystem>
#include <vector>

namespace pixelforge::ui {

struct PreviewRenderResult {
    std::uint64_t requestId = 0;
    bool success = false;
    bool cancelled = false;
    QString errorMessage;
    QImage afterImage;
    core::ProcessedImage processed;
};

/// Converts an OpenCV cv::Mat (BGR/BGRA/Gray) into a QImage safely by copying.
[[nodiscard]] QImage matToQImage(const cv::Mat& mat);

/// Worker executed in a background thread to process a batch of files.
class BatchWorker : public QObject {
    Q_OBJECT

public:
    BatchWorker(std::vector<std::filesystem::path> inputs,
                std::filesystem::path outputDir,
                core::ProcessingOptions options,
                QObject* parent = nullptr);

    void requestCancel();

public slots:
    void run();

signals:
    void overallProgressChanged(int percent, const QString& stage);
    void itemCompleted(int completed, int total, const pixelforge::core::BatchItemResult& item);
    void finished(const pixelforge::core::BatchSummary& summary);

private:
    std::vector<std::filesystem::path> inputs_;
    std::filesystem::path outputDir_;
    core::ProcessingOptions options_;
    std::atomic<bool> cancelFlag_{false};
};

} // namespace pixelforge::ui

Q_DECLARE_METATYPE(pixelforge::core::BatchItemResult)
Q_DECLARE_METATYPE(pixelforge::core::BatchSummary)
Q_DECLARE_METATYPE(pixelforge::ui::PreviewRenderResult)
