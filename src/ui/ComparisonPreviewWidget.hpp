#pragma once

#include "core/Types.hpp"

#include <QImage>
#include <QPoint>
#include <QRect>
#include <QString>
#include <QVector>
#include <QWidget>

#include <array>

namespace pixelforge::ui {

enum class CompareMode {
    SplitSlider,
    SideBySide
};

/// Interactive Before/After canvas supporting split-divider scrubbing,
/// side-by-side comparison, zoom/pan, transparency checkerboard,
/// and interactive crop selection with corner handles & drag-to-move.
class ComparisonPreviewWidget : public QWidget {
    Q_OBJECT

public:
    explicit ComparisonPreviewWidget(QWidget* parent = nullptr);

    void setImages(const QImage& beforeImage, const QImage& afterImage);
    void setBeforeImage(const QImage& beforeImage);
    void setAfterImage(const QImage& afterImage);
    void setErrorMessage(const QString& message);
    void clear();

    void setCompareMode(CompareMode mode);
    [[nodiscard]] CompareMode compareMode() const noexcept { return compareMode_; }

    void setCropMode(bool enabled);
    [[nodiscard]] bool isCropMode() const noexcept { return cropMode_; }

    void setRedactMode(bool enabled);
    [[nodiscard]] bool isRedactMode() const noexcept { return redactMode_; }

    void setEraseMode(bool enabled);
    [[nodiscard]] bool isEraseMode() const noexcept { return eraseMode_; }
    void setEraseBrushRadius(int radiusPx);
    void setEraseStrokes(const QVector<core::EraseStroke>& strokes);
    [[nodiscard]] QVector<core::EraseStroke> eraseStrokes() const noexcept { return eraseStrokes_; }

    void setPerspectiveMode(bool enabled);
    [[nodiscard]] bool isPerspectiveMode() const noexcept { return perspectiveMode_; }
    void setPerspectiveCorners(const std::array<core::NormPoint2D, 4>& corners);
    [[nodiscard]] std::array<core::NormPoint2D, 4> perspectiveCorners() const noexcept { return perspectiveCorners_; }

    void setGridOverlay(bool enabled);

    void setRedactionBoxes(const QVector<QRect>& boxes);
    [[nodiscard]] QVector<QRect> redactionBoxes() const noexcept { return redactionBoxes_; }

    void setCropRect(const QRect& imageSpaceRect);
    [[nodiscard]] QRect cropRect() const noexcept { return cropRect_; }

    void setPeekOriginal(bool peek);

    void setZoomFit();
    void setZoomActual();
    void zoomBy(double factor);

    void setLabels(const QString& beforeLabel, const QString& afterLabel);

signals:
    void cropRectEdited(const QRect& imageSpaceRect);
    void redactionBoxesChanged(const QVector<QRect>& boxes);
    void eraseStrokesChanged(const QVector<pixelforge::core::EraseStroke>& strokes);
    void perspectiveCornersChanged(const std::array<pixelforge::core::NormPoint2D, 4>& corners);
    void filesDropped(const QStringList& paths);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    enum class CropDragHandle {
        None,
        NewBox,
        MoveBox,
        TopLeft,
        TopRight,
        BottomLeft,
        BottomRight
    };

    [[nodiscard]] QRectF fittedRectForImage(const QSize& imgSize, const QRectF& bounds) const;
    [[nodiscard]] double effectiveZoomScale(const QSize& imgSize, const QRectF& bounds) const;
    [[nodiscard]] QPoint widgetToImagePoint(const QPointF& widgetPt, const QRectF& imgDisplayRect) const;
    [[nodiscard]] QRectF imageToWidgetRect(const QRect& imgRect, const QRectF& imgDisplayRect) const;
    [[nodiscard]] CropDragHandle hitTestCropHandle(const QPointF& widgetPt, const QRectF& imgDisplayRect) const;
    void drawCheckerboard(QPainter& painter, const QRectF& rect) const;
    void drawBadge(QPainter& painter, const QPointF& topLeft, const QString& text, const QColor& accent) const;
    void drawBadgeRightAligned(QPainter& painter, double rightEdgeX, double topY, const QString& text, const QColor& accent) const;

    QImage beforeImage_;
    QImage afterImage_;
    QString errorMessage_;
    QString beforeLabel_ = QStringLiteral("ORIGINAL");
    QString afterLabel_  = QStringLiteral("PROCESSED");

    CompareMode compareMode_ = CompareMode::SplitSlider;
    double splitRatio_ = 0.5;
    bool draggingSplit_ = false;
    bool peekOriginal_ = false;

    bool fitToWindow_ = true;
    double zoomFactor_ = 1.0;
    QPointF panOffset_{0.0, 0.0};
    bool panning_ = false;
    QPointF lastPanPos_;

    bool cropMode_ = false;
    QRect cropRect_;
    CropDragHandle cropHandle_ = CropDragHandle::None;
    QPoint cropDragStartImg_;
    QRect cropDragInitialRect_;

    bool redactMode_ = false;
    QVector<QRect> redactionBoxes_;
    bool drawingRedact_ = false;
    QPoint redactStartImg_;
    QRect redactCurrentBox_;

    bool eraseMode_ = false;
    int eraseBrushRadius_ = 18;
    QVector<core::EraseStroke> eraseStrokes_;
    bool drawingErase_ = false;
    core::EraseStroke activeEraseStroke_;
    QPointF hoverPos_{-100.0, -100.0};

    bool perspectiveMode_ = false;
    std::array<core::NormPoint2D, 4> perspectiveCorners_{
        core::NormPoint2D{0.0f, 0.0f},
        core::NormPoint2D{1.0f, 0.0f},
        core::NormPoint2D{1.0f, 1.0f},
        core::NormPoint2D{0.0f, 1.0f}
    };
    int activePerspectiveHandle_ = -1;

    bool gridOverlay_ = false;
};

} // namespace pixelforge::ui
