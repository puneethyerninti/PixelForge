#include "ui/ToneCurveWidget.hpp"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>

#include <algorithm>
#include <array>
#include <cmath>

namespace pixelforge::ui {

ToneCurveWidget::ToneCurveWidget(QWidget* parent)
    : QWidget(parent) {
    setMinimumHeight(112);
    setMaximumHeight(130);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMouseTracking(true);
    setToolTip(tr("Drag curve handles (Blacks, Shadows, Midtones, Highlights, Whites). Double-click to reset."));
}

void ToneCurveWidget::setCurve(const core::ToneCurveOptions& curve) {
    curve_ = curve;
    update();
}

QPointF ToneCurveWidget::nodeScreenPos(int index) const {
    const QRectF r = rect().adjusted(10, 10, -10, -10);
    const qreal nx = static_cast<qreal>(index) * 0.25;
    const qreal ny = std::clamp(static_cast<qreal>(curve_.points[static_cast<std::size_t>(index)]), 0.0, 1.0);
    return QPointF(r.left() + nx * r.width(), r.bottom() - ny * r.height());
}

void ToneCurveWidget::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF outer = rect().adjusted(1, 1, -1, -1);
    p.setPen(QPen(QColor(58, 66, 86), 1));
    p.setBrush(QColor(15, 19, 28));
    p.drawRoundedRect(outer, 6, 6);

    const QRectF r = rect().adjusted(10, 10, -10, -10);
    p.setPen(QPen(QColor(38, 45, 60), 1, Qt::DashLine));
    for (int i = 1; i <= 3; ++i) {
        const qreal x = r.left() + (r.width() * i) / 4.0;
        const qreal y = r.top() + (r.height() * i) / 4.0;
        p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
        p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
    }

    // Diagonal identity baseline
    p.setPen(QPen(QColor(72, 82, 104), 1, Qt::DotLine));
    p.drawLine(r.bottomLeft(), r.topRight());

    // Smooth Hermite spline preview matching ImageProcessor LUT
    std::array<float, 5> yv = curve_.points;
    for (float& v : yv) v = std::clamp(v, 0.0f, 1.0f);
    std::array<float, 5> slopes{};
    slopes[0] = (yv[1] - yv[0]) * 4.0f;
    slopes[1] = (yv[2] - yv[0]) * 2.0f;
    slopes[2] = (yv[3] - yv[1]) * 2.0f;
    slopes[3] = (yv[4] - yv[2]) * 2.0f;
    slopes[4] = (yv[4] - yv[3]) * 4.0f;

    QPainterPath path;
    for (int i = 0; i <= 64; ++i) {
        const float x = static_cast<float>(i) / 64.0f;
        const int seg = std::clamp(static_cast<int>(x * 4.0f), 0, 3);
        const float t = std::clamp((x - seg * 0.25f) / 0.25f, 0.0f, 1.0f);
        const float t2 = t * t;
        const float t3 = t2 * t;
        const float val = std::clamp(
            (2.0f * t3 - 3.0f * t2 + 1.0f) * yv[seg] +
            (t3 - 2.0f * t2 + t) * 0.25f * slopes[seg] +
            (-2.0f * t3 + 3.0f * t2) * yv[seg + 1] +
            (t3 - t2) * 0.25f * slopes[seg + 1],
            0.0f, 1.0f);
        const QPointF pt(r.left() + x * r.width(), r.bottom() - val * r.height());
        if (i == 0) path.moveTo(pt);
        else path.lineTo(pt);
    }

    p.setPen(QPen(QColor(92, 168, 255), 2.2));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);

    for (int i = 0; i < 5; ++i) {
        const QPointF pt = nodeScreenPos(i);
        const bool isActive = (i == activeHandle_);
        p.setPen(QPen(Qt::white, isActive ? 2.2 : 1.5));
        p.setBrush(isActive ? QColor(92, 168, 255) : QColor(24, 30, 44));
        p.drawEllipse(pt, isActive ? 6.0 : 5.0, isActive ? 6.0 : 5.0);
    }
}

void ToneCurveWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    int closest = -1;
    qreal minDist = 18.0;
    for (int i = 0; i < 5; ++i) {
        const QPointF pos = nodeScreenPos(i);
        const qreal d = std::hypot(event->position().x() - pos.x(), event->position().y() - pos.y());
        if (d < minDist) {
            minDist = d;
            closest = i;
        }
    }
    if (closest >= 0) {
        activeHandle_ = closest;
        update();
    }
}

void ToneCurveWidget::mouseMoveEvent(QMouseEvent* event) {
    if (activeHandle_ < 0) return;
    const QRectF r = rect().adjusted(10, 10, -10, -10);
    const float ny = static_cast<float>(
        std::clamp((r.bottom() - event->position().y()) / std::max(1.0, r.height()), 0.0, 1.0));
    curve_.points[static_cast<std::size_t>(activeHandle_)] = ny;
    update();
    emit curveChanged(curve_);
}

void ToneCurveWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && activeHandle_ >= 0) {
        activeHandle_ = -1;
        update();
    }
}

void ToneCurveWidget::mouseDoubleClickEvent(QMouseEvent* /*event*/) {
    curve_ = core::ToneCurveOptions{};
    activeHandle_ = -1;
    update();
    emit curveChanged(curve_);
}

} // namespace pixelforge::ui
