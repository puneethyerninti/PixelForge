#include "ui/HistogramWidget.hpp"

#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>

#include <algorithm>
#include <array>

namespace pixelforge::ui {

HistogramWidget::HistogramWidget(QWidget* parent)
    : QWidget(parent) {
    setMinimumHeight(74);
    setMaximumHeight(92);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setToolTip(tr("Live RGB & Luminance Histogram of Processed Output"));
}

void HistogramWidget::setHistogram(const core::HistogramData& histData) {
    data_ = histData;
    hasData_ = true;
    update();
}

void HistogramWidget::clear() {
    data_ = core::HistogramData{};
    hasData_ = false;
    update();
}

void HistogramWidget::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF r = rect().adjusted(1, 1, -1, -1);
    p.setPen(QPen(QColor(58, 66, 86), 1));
    p.setBrush(QColor(15, 19, 28));
    p.drawRoundedRect(r, 6, 6);

    // Subtle quarter grid lines
    p.setPen(QPen(QColor(42, 49, 64), 1, Qt::DashLine));
    for (int i = 1; i <= 3; ++i) {
        const qreal x = r.left() + (r.width() * i) / 4.0;
        p.drawLine(QPointF(x, r.top() + 3), QPointF(x, r.bottom() - 3));
    }

    if (!hasData_ || data_.maxChannelCount == 0) {
        p.setPen(QColor(120, 130, 150));
        p.drawText(r, Qt::AlignCenter, tr("No Histogram"));
        return;
    }

    const qreal denom = static_cast<qreal>(std::max<uint32_t>(1, data_.maxChannelCount));
    const qreal plotW = r.width() - 6.0;
    const qreal plotH = r.height() - 8.0;
    const qreal baseY = r.bottom() - 4.0;
    const qreal startX = r.left() + 3.0;

    auto drawCurve = [&](const std::array<uint32_t, 256>& bins, const QColor& stroke, const QColor& fill) {
        QPainterPath fillPath;
        QPainterPath linePath;
        fillPath.moveTo(startX, baseY);

        for (int i = 0; i < 256; ++i) {
            const qreal x = startX + (plotW * i) / 255.0;
            const qreal norm = std::clamp(static_cast<qreal>(bins[i]) / denom, 0.0, 1.0);
            const qreal y = baseY - norm * plotH;
            if (i == 0) {
                linePath.moveTo(x, y);
            } else {
                linePath.lineTo(x, y);
            }
            fillPath.lineTo(x, y);
        }

        fillPath.lineTo(startX + plotW, baseY);
        fillPath.closeSubpath();

        p.setPen(Qt::NoPen);
        p.setBrush(fill);
        p.drawPath(fillPath);

        p.setPen(QPen(stroke, 1.3));
        p.setBrush(Qt::NoBrush);
        p.drawPath(linePath);
    };

    drawCurve(data_.blue,  QColor(70, 145, 255, 200), QColor(70, 145, 255, 55));
    drawCurve(data_.green, QColor(75, 215, 130, 200), QColor(75, 215, 130, 50));
    drawCurve(data_.red,   QColor(255, 95, 105, 200), QColor(255, 95, 105, 55));
    drawCurve(data_.luma,  QColor(232, 238, 248, 210), QColor(232, 238, 248, 36));
}

} // namespace pixelforge::ui
