#pragma once

#include "core/Types.hpp"

#include <QWidget>

namespace pixelforge::ui {

/// Interactive 5-point Lightroom/Photoshop Luminance Tone Curve widget.
/// Double-click anywhere to reset to linear identity.
class ToneCurveWidget final : public QWidget {
    Q_OBJECT

public:
    explicit ToneCurveWidget(QWidget* parent = nullptr);

    void setCurve(const core::ToneCurveOptions& curve);
    [[nodiscard]] core::ToneCurveOptions curve() const noexcept { return curve_; }

signals:
    void curveChanged(const pixelforge::core::ToneCurveOptions& curve);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    [[nodiscard]] QPointF nodeScreenPos(int index) const;

    core::ToneCurveOptions curve_{};
    int activeHandle_ = -1;
};

} // namespace pixelforge::ui
