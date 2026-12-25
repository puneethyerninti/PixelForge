#pragma once

#include "core/Types.hpp"

#include <QWidget>

namespace pixelforge::ui {

/// Live RGB & Luminance Histogram display rendered cleanly in dark/light studio themes.
class HistogramWidget final : public QWidget {
    Q_OBJECT

public:
    explicit HistogramWidget(QWidget* parent = nullptr);

    void setHistogram(const core::HistogramData& data);
    void clear();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    core::HistogramData data_{};
    bool hasData_ = false;
};

} // namespace pixelforge::ui
