#include "ui/ComparisonPreviewWidget.hpp"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QUrl>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>

namespace pixelforge::ui {

ComparisonPreviewWidget::ComparisonPreviewWidget(QWidget* parent)
    : QWidget(parent) {
    setAcceptDrops(true);
    setMouseTracking(true);
    setMinimumSize(360, 260);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void ComparisonPreviewWidget::setImages(const QImage& beforeImage, const QImage& afterImage) {
    errorMessage_.clear();
    beforeImage_ = beforeImage;
    afterImage_ = afterImage;
    if (cropRect_.isNull() && !beforeImage_.isNull()) {
        cropRect_ = beforeImage_.rect();
    }
    update();
}

void ComparisonPreviewWidget::setBeforeImage(const QImage& beforeImage) {
    errorMessage_.clear();
    beforeImage_ = beforeImage;
    if (!beforeImage_.isNull()) {
        cropRect_ = beforeImage_.rect();
    } else {
        cropRect_ = QRect();
    }
    fitToWindow_ = true;
    zoomFactor_ = 1.0;
    splitRatio_ = 0.5;
    panOffset_ = QPointF(0.0, 0.0);
    update();
}

void ComparisonPreviewWidget::setAfterImage(const QImage& afterImage) {
    afterImage_ = afterImage;
    update();
}

void ComparisonPreviewWidget::setErrorMessage(const QString& message) {
    beforeImage_ = QImage();
    afterImage_ = QImage();
    cropRect_ = QRect();
    errorMessage_ = message;
    update();
}

void ComparisonPreviewWidget::clear() {
    beforeImage_ = QImage();
    afterImage_ = QImage();
    cropRect_ = QRect();
    errorMessage_.clear();
    update();
}

void ComparisonPreviewWidget::setCompareMode(CompareMode mode) {
    compareMode_ = mode;
    update();
}

void ComparisonPreviewWidget::setCropMode(bool enabled) {
    cropMode_ = enabled;
    if (enabled) {
        redactMode_ = false;
        drawingRedact_ = false;
        eraseMode_ = false;
        drawingErase_ = false;
        perspectiveMode_ = false;
        activePerspectiveHandle_ = -1;
    }
    if (cropMode_ && cropRect_.isNull() && !beforeImage_.isNull()) {
        cropRect_ = beforeImage_.rect();
    }
    update();
}

void ComparisonPreviewWidget::setRedactMode(bool enabled) {
    redactMode_ = enabled;
    if (enabled) {
        cropMode_ = false;
        cropHandle_ = CropDragHandle::None;
        eraseMode_ = false;
        drawingErase_ = false;
        perspectiveMode_ = false;
        activePerspectiveHandle_ = -1;
    }
    drawingRedact_ = false;
    update();
}

void ComparisonPreviewWidget::setEraseMode(bool enabled) {
    eraseMode_ = enabled;
    if (enabled) {
        cropMode_ = false;
        cropHandle_ = CropDragHandle::None;
        redactMode_ = false;
        drawingRedact_ = false;
        perspectiveMode_ = false;
        activePerspectiveHandle_ = -1;
    }
    drawingErase_ = false;
    update();
}

void ComparisonPreviewWidget::setEraseBrushRadius(int radiusPx) {
    eraseBrushRadius_ = std::clamp(radiusPx, 4, 80);
    if (eraseMode_) update();
}

void ComparisonPreviewWidget::setEraseStrokes(const QVector<core::EraseStroke>& strokes) {
    eraseStrokes_ = strokes;
    update();
}

void ComparisonPreviewWidget::setPerspectiveMode(bool enabled) {
    perspectiveMode_ = enabled;
    if (enabled) {
        cropMode_ = false;
        cropHandle_ = CropDragHandle::None;
        redactMode_ = false;
        drawingRedact_ = false;
        eraseMode_ = false;
        drawingErase_ = false;
    }
    activePerspectiveHandle_ = -1;
    update();
}

void ComparisonPreviewWidget::setPerspectiveCorners(const std::array<core::NormPoint2D, 4>& corners) {
    perspectiveCorners_ = corners;
    update();
}

void ComparisonPreviewWidget::setGridOverlay(bool enabled) {
    gridOverlay_ = enabled;
    update();
}

void ComparisonPreviewWidget::setRedactionBoxes(const QVector<QRect>& boxes) {
    redactionBoxes_ = boxes;
    update();
}

void ComparisonPreviewWidget::setCropRect(const QRect& imageSpaceRect) {
    if (beforeImage_.isNull()) {
        cropRect_ = imageSpaceRect;
    } else {
        cropRect_ = imageSpaceRect.intersected(beforeImage_.rect());
    }
    update();
}

void ComparisonPreviewWidget::setPeekOriginal(bool peek) {
    if (peekOriginal_ != peek) {
        peekOriginal_ = peek;
        update();
    }
}

void ComparisonPreviewWidget::setZoomFit() {
    fitToWindow_ = true;
    zoomFactor_ = 1.0;
    panOffset_ = QPointF(0.0, 0.0);
    update();
}

void ComparisonPreviewWidget::setZoomActual() {
    fitToWindow_ = false;
    zoomFactor_ = 1.0;
    panOffset_ = QPointF(0.0, 0.0);
    update();
}

void ComparisonPreviewWidget::zoomBy(double factor) {
    if (beforeImage_.isNull()) {
        return;
    }
    if (fitToWindow_) {
        const QRectF bounds = rect().adjusted(16, 16, -16, -16);
        const double fitScale = std::min(
            bounds.width() / std::max(1, beforeImage_.width()),
            bounds.height() / std::max(1, beforeImage_.height()));
        zoomFactor_ = std::clamp(fitScale, 0.05, 8.0);
        fitToWindow_ = false;
    }
    zoomFactor_ = std::clamp(zoomFactor_ * factor, 0.05, 12.0);
    update();
}

void ComparisonPreviewWidget::setLabels(const QString& beforeLabel, const QString& afterLabel) {
    beforeLabel_ = beforeLabel;
    afterLabel_ = afterLabel;
    update();
}

double ComparisonPreviewWidget::effectiveZoomScale(const QSize& imgSize, const QRectF& bounds) const {
    if (imgSize.isEmpty() || bounds.isEmpty()) {
        return 1.0;
    }
    if (fitToWindow_) {
        return std::min(bounds.width() / imgSize.width(),
                        bounds.height() / imgSize.height());
    }
    return zoomFactor_;
}

QRectF ComparisonPreviewWidget::fittedRectForImage(const QSize& imgSize, const QRectF& bounds) const {
    if (imgSize.isEmpty() || bounds.isEmpty()) {
        return {};
    }
    const double scale = effectiveZoomScale(imgSize, bounds);
    const double drawW = imgSize.width() * scale;
    const double drawH = imgSize.height() * scale;
    const QPointF center = bounds.center() + panOffset_;
    return QRectF(center.x() - drawW * 0.5, center.y() - drawH * 0.5, drawW, drawH);
}

QPoint ComparisonPreviewWidget::widgetToImagePoint(const QPointF& widgetPt,
                                                   const QRectF& imgDisplayRect) const {
    if (beforeImage_.isNull() || imgDisplayRect.width() <= 0.0 || imgDisplayRect.height() <= 0.0) {
        return {};
    }
    const double nx = (widgetPt.x() - imgDisplayRect.left()) / imgDisplayRect.width();
    const double ny = (widgetPt.y() - imgDisplayRect.top()) / imgDisplayRect.height();
    const int ix = std::clamp(static_cast<int>(std::round(nx * beforeImage_.width())),
                              0, beforeImage_.width());
    const int iy = std::clamp(static_cast<int>(std::round(ny * beforeImage_.height())),
                              0, beforeImage_.height());
    return QPoint(ix, iy);
}

QRectF ComparisonPreviewWidget::imageToWidgetRect(const QRect& imgRect,
                                                  const QRectF& imgDisplayRect) const {
    if (beforeImage_.isNull()) {
        return {};
    }
    const double sx = imgDisplayRect.width() / std::max(1, beforeImage_.width());
    const double sy = imgDisplayRect.height() / std::max(1, beforeImage_.height());
    return QRectF(
        imgDisplayRect.left() + imgRect.x() * sx,
        imgDisplayRect.top() + imgRect.y() * sy,
        imgRect.width() * sx,
        imgRect.height() * sy
    );
}

ComparisonPreviewWidget::CropDragHandle ComparisonPreviewWidget::hitTestCropHandle(
    const QPointF& widgetPt,
    const QRectF& imgDisplayRect) const {
    if (cropRect_.isEmpty()) {
        return CropDragHandle::NewBox;
    }

    const QRectF wr = imageToWidgetRect(cropRect_, imgDisplayRect);
    constexpr double kHitRadius = 12.0;

    auto nearPt = [&](const QPointF& corner) {
        return QLineF(widgetPt, corner).length() <= kHitRadius;
    };

    if (nearPt(wr.topLeft())) return CropDragHandle::TopLeft;
    if (nearPt(wr.topRight())) return CropDragHandle::TopRight;
    if (nearPt(wr.bottomLeft())) return CropDragHandle::BottomLeft;
    if (nearPt(wr.bottomRight())) return CropDragHandle::BottomRight;
    if (wr.contains(widgetPt)) return CropDragHandle::MoveBox;
    return CropDragHandle::NewBox;
}

void ComparisonPreviewWidget::drawCheckerboard(QPainter& painter, const QRectF& rect) const {
    constexpr int tileSize = 10;
    painter.save();
    painter.setClipRect(rect);
    const int startX = static_cast<int>(std::floor(rect.left()));
    const int startY = static_cast<int>(std::floor(rect.top()));
    const int endX = static_cast<int>(std::ceil(rect.right()));
    const int endY = static_cast<int>(std::ceil(rect.bottom()));

    for (int y = startY; y < endY; y += tileSize) {
        for (int x = startX; x < endX; x += tileSize) {
            const bool dark = (((x - startX) / tileSize) + ((y - startY) / tileSize)) % 2 == 0;
            painter.fillRect(x, y, tileSize, tileSize,
                             dark ? QColor(34, 38, 46) : QColor(44, 49, 58));
        }
    }
    painter.restore();
}

void ComparisonPreviewWidget::drawBadge(QPainter& painter,
                                        const QPointF& topLeft,
                                        const QString& text,
                                        const QColor& accent) const {
    painter.save();
    QFont font = painter.font();
    font.setPointSize(9);
    font.setBold(true);
    painter.setFont(font);

    const QFontMetrics fm(font);
    const QRect textBounds = fm.boundingRect(text);
    const QRectF pillRect(topLeft.x(), topLeft.y(), textBounds.width() + 18, textBounds.height() + 10);

    painter.setPen(QPen(accent, 1));
    painter.setBrush(QColor(18, 21, 27, 220));
    painter.drawRoundedRect(pillRect, 5, 5);

    painter.setPen(QColor(240, 243, 248));
    painter.drawText(pillRect, Qt::AlignCenter, text);
    painter.restore();
}

void ComparisonPreviewWidget::drawBadgeRightAligned(QPainter& painter,
                                                    double rightEdgeX,
                                                    double topY,
                                                    const QString& text,
                                                    const QColor& accent) const {
    QFont font = painter.font();
    font.setPointSize(9);
    font.setBold(true);
    const QFontMetrics fm(font);
    const double badgeW = fm.boundingRect(text).width() + 18.0;
    drawBadge(painter, QPointF(rightEdgeX - badgeW, topY), text, accent);
}

void ComparisonPreviewWidget::paintEvent(QPaintEvent* /*event*/) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    painter.fillRect(rect(), QColor(17, 19, 24));
    painter.setPen(QPen(QColor(45, 50, 61), 1));
    painter.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 8, 8);

    if (!errorMessage_.isEmpty()) {
        const QRectF card(width() * 0.5 - 230, height() * 0.5 - 55, 460, 110);
        painter.setPen(QPen(QColor(239, 68, 68), 1));
        painter.setBrush(QColor(46, 22, 26, 220));
        painter.drawRoundedRect(card, 8, 8);

        QFont f = painter.font();
        f.setPointSize(11);
        f.setBold(true);
        painter.setFont(f);
        painter.setPen(QColor(254, 202, 202));
        painter.drawText(card.adjusted(16, 14, -16, -54), Qt::AlignCenter, tr("Could not open image"));

        f.setPointSize(9);
        f.setBold(false);
        painter.setFont(f);
        painter.setPen(QColor(243, 210, 210));
        painter.drawText(card.adjusted(16, 44, -16, -12), Qt::AlignCenter | Qt::TextWordWrap, errorMessage_);
        return;
    }

    if (beforeImage_.isNull()) {
        painter.setPen(QColor(210, 216, 228));
        QFont f = painter.font();
        f.setPointSize(14);
        f.setBold(true);
        painter.setFont(f);
        painter.drawText(rect().adjusted(24, -75, -24, 0),
                         Qt::AlignCenter,
                         tr("Drop images or folders anywhere"));

        f.setPointSize(10);
        f.setBold(false);
        painter.setFont(f);
        painter.setPen(QColor(135, 144, 162));
        painter.drawText(rect().adjusted(24, 10, -24, 0),
                         Qt::AlignCenter,
                         tr("1. Add JPEG, PNG, or WebP files    •    2. Pick a Preset or adjust Export / Transform / Studio\n"
                            "3. Compare Before & After (hold Space to peek)    •    Originals are never overwritten"));
        return;
    }

    const QRectF canvasBounds = QRectF(rect()).adjusted(14, 14, -14, -14);
    const int zoomPct = static_cast<int>(std::lround(
        effectiveZoomScale(beforeImage_.size(), canvasBounds) * 100.0));
    const QString zoomLabel = fitToWindow_
        ? tr("Fit (%1%)").arg(zoomPct)
        : tr("%1%").arg(zoomPct);

    if (cropMode_) {
        const QRectF target = fittedRectForImage(beforeImage_.size(), canvasBounds);
        if (beforeImage_.hasAlphaChannel()) drawCheckerboard(painter, target);
        painter.drawImage(target, beforeImage_);

        if (!cropRect_.isEmpty()) {
            const QRectF cropWidgetRect = imageToWidgetRect(cropRect_, target);
            QPainterPath outside;
            outside.addRect(target);
            QPainterPath inner;
            inner.addRect(cropWidgetRect);
            painter.fillPath(outside.subtracted(inner), QColor(0, 0, 0, 150));

            painter.setPen(QPen(QColor(79, 142, 247), 2));
            painter.drawRect(cropWidgetRect);

            // Rule-of-thirds guides
            painter.setPen(QPen(QColor(255, 255, 255, 75), 1, Qt::DashLine));
            const double w3 = cropWidgetRect.width() / 3.0;
            const double h3 = cropWidgetRect.height() / 3.0;
            painter.drawLine(QPointF(cropWidgetRect.left() + w3, cropWidgetRect.top()),
                             QPointF(cropWidgetRect.left() + w3, cropWidgetRect.bottom()));
            painter.drawLine(QPointF(cropWidgetRect.left() + 2 * w3, cropWidgetRect.top()),
                             QPointF(cropWidgetRect.left() + 2 * w3, cropWidgetRect.bottom()));
            painter.drawLine(QPointF(cropWidgetRect.left(), cropWidgetRect.top() + h3),
                             QPointF(cropWidgetRect.right(), cropWidgetRect.top() + h3));
            painter.drawLine(QPointF(cropWidgetRect.left(), cropWidgetRect.top() + 2 * h3),
                             QPointF(cropWidgetRect.right(), cropWidgetRect.top() + 2 * h3));

            // Corner handles
            const std::array<QPointF, 4> corners = {
                cropWidgetRect.topLeft(),
                cropWidgetRect.topRight(),
                cropWidgetRect.bottomLeft(),
                cropWidgetRect.bottomRight()
            };
            painter.setBrush(QColor(243, 245, 249));
            painter.setPen(QPen(QColor(79, 142, 247), 2));
            for (const auto& pt : corners) {
                painter.drawRect(QRectF(pt.x() - 5, pt.y() - 5, 10, 10));
            }
        }

        drawBadge(painter, QPointF(22, 22),
                  tr("CROP: %1×%2 px (drag corners or move)").arg(cropRect_.width()).arg(cropRect_.height()),
                  QColor(79, 142, 247));
        drawBadgeRightAligned(painter, width() - 22, height() - 36, zoomLabel, QColor(79, 142, 247));
        return;
    }

    if (redactMode_) {
        const QRectF target = fittedRectForImage(beforeImage_.size(), canvasBounds);
        if (beforeImage_.hasAlphaChannel()) drawCheckerboard(painter, target);
        painter.drawImage(target, beforeImage_);

        auto drawBox = [&](const QRect& box, const QString& tag, const QColor& col) {
            if (box.isEmpty()) return;
            const QRectF wr = imageToWidgetRect(box, target);
            painter.fillRect(wr, QColor(col.red(), col.green(), col.blue(), 65));
            painter.setPen(QPen(col, 2, Qt::DashLine));
            painter.drawRect(wr);
            painter.setPen(QColor(255, 255, 255));
            painter.drawText(wr.adjusted(4, 2, -4, -2), Qt::AlignTop | Qt::AlignLeft, tag);
        };

        for (int i = 0; i < redactionBoxes_.size(); ++i) {
            drawBox(redactionBoxes_[i], QStringLiteral("#%1").arg(i + 1), QColor(245, 158, 11));
        }
        if (drawingRedact_) {
            drawBox(redactCurrentBox_, tr("NEW"), QColor(239, 68, 68));
        }

        drawBadge(painter, QPointF(22, 22),
                  tr("REDACT MODE: Drag to blur/pixelate (%1 boxes)").arg(redactionBoxes_.size()),
                  QColor(245, 158, 11));
        drawBadgeRightAligned(painter, width() - 22, height() - 36, zoomLabel, QColor(79, 142, 247));
        return;
    }

    if (eraseMode_) {
        const QImage& disp = afterImage_.isNull() ? beforeImage_ : afterImage_;
        const QRectF target = fittedRectForImage(disp.size(), canvasBounds);
        if (disp.hasAlphaChannel()) drawCheckerboard(painter, target);
        painter.drawImage(target, disp);

        auto drawStroke = [&](const core::EraseStroke& st, const QColor& col) {
            if (st.points.empty()) return;
            const double screenScale = std::max(target.width(), target.height()) / std::max(100, st.referenceDim);
            const double penW = std::max(4.0, st.radiusPx * 2.0 * screenScale);
            painter.setPen(QPen(col, penW, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            QPainterPath path;
            auto toScr = [&](const core::NormPoint2D& np) {
                return QPointF(target.left() + np.x * target.width(),
                               target.top() + np.y * target.height());
            };
            path.moveTo(toScr(st.points.front()));
            for (std::size_t i = 1; i < st.points.size(); ++i) {
                path.lineTo(toScr(st.points[i]));
            }
            painter.drawPath(path);
        };

        for (const auto& s : eraseStrokes_) {
            drawStroke(s, QColor(244, 63, 94, 80));
        }
        if (drawingErase_) {
            drawStroke(activeEraseStroke_, QColor(251, 113, 133, 145));
        }

        if (target.contains(hoverPos_)) {
            const double ref = static_cast<double>(std::max(1, std::max(beforeImage_.width(), beforeImage_.height())));
            const double r = std::max(4.0, eraseBrushRadius_ * std::max(target.width(), target.height()) / ref);
            painter.setPen(QPen(QColor(255, 255, 255, 220), 1.5));
            painter.setBrush(QColor(244, 63, 94, 45));
            painter.drawEllipse(hoverPos_, r, r);
        }

        drawBadge(painter, QPointF(22, 22),
                  tr("MAGIC ERASER: Paint blemishes/objects (%1 strokes)").arg(eraseStrokes_.size()),
                  QColor(244, 63, 94));
        drawBadgeRightAligned(painter, width() - 22, height() - 36, zoomLabel, QColor(79, 142, 247));
        return;
    }

    if (perspectiveMode_) {
        const QRectF target = fittedRectForImage(beforeImage_.size(), canvasBounds);
        if (beforeImage_.hasAlphaChannel()) drawCheckerboard(painter, target);
        painter.drawImage(target, beforeImage_);

        std::array<QPointF, 4> pts;
        for (int i = 0; i < 4; ++i) {
            pts[i] = QPointF(
                target.left() + perspectiveCorners_[static_cast<std::size_t>(i)].x * target.width(),
                target.top() + perspectiveCorners_[static_cast<std::size_t>(i)].y * target.height());
        }

        QPolygonF poly;
        for (const auto& pt : pts) poly << pt;
        painter.setPen(QPen(QColor(56, 211, 153), 2.2, Qt::DashLine));
        painter.setBrush(QColor(56, 211, 153, 28));
        painter.drawPolygon(poly);

        static const std::array<QString, 4> kCornerTags{
            QStringLiteral("1 TL"), QStringLiteral("2 TR"),
            QStringLiteral("3 BR"), QStringLiteral("4 BL")
        };
        for (int i = 0; i < 4; ++i) {
            const bool active = (i == activePerspectiveHandle_);
            painter.setPen(QPen(Qt::white, 2));
            painter.setBrush(active ? QColor(56, 211, 153) : QColor(30, 38, 52));
            painter.drawEllipse(pts[i], 8, 8);
            painter.setPen(QColor(56, 211, 153));
            painter.drawText(pts[i] + QPointF(10, -8), kCornerTags[static_cast<std::size_t>(i)]);
        }

        drawBadge(painter, QPointF(22, 22),
                  tr("PERSPECTIVE DESKEW: Drag 4 corners to straighten documents/signs"),
                  QColor(56, 211, 153));
        drawBadgeRightAligned(painter, width() - 22, height() - 36, zoomLabel, QColor(79, 142, 247));
        return;
    }

    if (peekOriginal_) {
        const QRectF target = fittedRectForImage(beforeImage_.size(), canvasBounds);
        if (beforeImage_.hasAlphaChannel()) drawCheckerboard(painter, target);
        painter.drawImage(target, beforeImage_);
        drawBadge(painter, QPointF(22, 22), beforeLabel_ + tr(" (PEEK)"), QColor(245, 158, 11));
        drawBadgeRightAligned(painter, width() - 22, height() - 36, zoomLabel, QColor(79, 142, 247));
        return;
    }

    if (compareMode_ == CompareMode::SideBySide) {
        const double halfW = (canvasBounds.width() - 12.0) * 0.5;
        const QRectF leftBounds(canvasBounds.left(), canvasBounds.top(), halfW, canvasBounds.height());
        const QRectF rightBounds(canvasBounds.left() + halfW + 12.0, canvasBounds.top(), halfW, canvasBounds.height());

        const QRectF leftTarget = fittedRectForImage(beforeImage_.size(), leftBounds);
        if (beforeImage_.hasAlphaChannel()) drawCheckerboard(painter, leftTarget);
        painter.drawImage(leftTarget, beforeImage_);
        drawBadge(painter, leftBounds.topLeft() + QPointF(8, 8), beforeLabel_, QColor(142, 151, 168));

        const QImage& rightImg = afterImage_.isNull() ? beforeImage_ : afterImage_;
        const QRectF rightTarget = fittedRectForImage(rightImg.size(), rightBounds);
        if (rightImg.hasAlphaChannel()) drawCheckerboard(painter, rightTarget);
        painter.drawImage(rightTarget, rightImg);
        drawBadge(painter, rightBounds.topLeft() + QPointF(8, 8), afterLabel_, QColor(56, 211, 153));

        painter.setPen(QPen(QColor(48, 54, 66), 1));
        const double midX = canvasBounds.left() + halfW + 6.0;
        painter.drawLine(QPointF(midX, canvasBounds.top()), QPointF(midX, canvasBounds.bottom()));
        drawBadgeRightAligned(painter, width() - 22, height() - 36, zoomLabel, QColor(79, 142, 247));
        return;
    }

    // SplitSlider mode: align After onto Before's display rect whenever aspect matches
    // so Resize / 2x-4x AI Upscale compare seamlessly without shrinking/jumping across the divider.
    const double splitX = std::clamp(splitRatio_, 0.02, 0.98) * width();
    const QRectF beforeTarget = fittedRectForImage(beforeImage_.size(), canvasBounds);
    const QImage& afterImg = afterImage_.isNull() ? beforeImage_ : afterImage_;
    const double beforeAspect = static_cast<double>(beforeImage_.width()) / std::max(1, beforeImage_.height());
    const double afterAspect = static_cast<double>(afterImg.width()) / std::max(1, afterImg.height());
    const bool sameAspect = std::abs(beforeAspect - afterAspect) <= 0.02;
    const QRectF afterTarget = sameAspect
        ? beforeTarget
        : fittedRectForImage(afterImg.size(), canvasBounds);

    painter.save();
    painter.setClipRect(QRectF(0, 0, splitX, height()));
    if (beforeImage_.hasAlphaChannel()) drawCheckerboard(painter, beforeTarget);
    painter.drawImage(beforeTarget, beforeImage_);
    painter.restore();

    painter.save();
    painter.setClipRect(QRectF(splitX, 0, width() - splitX, height()));
    if (afterImg.hasAlphaChannel()) drawCheckerboard(painter, afterTarget);
    painter.drawImage(afterTarget, afterImg);
    painter.restore();

    painter.setPen(QPen(QColor(79, 142, 247), 2));
    painter.drawLine(QPointF(splitX, 8), QPointF(splitX, height() - 8));

    const QPointF handleCenter(splitX, height() * 0.5);
    painter.setBrush(QColor(24, 28, 36));
    painter.setPen(QPen(QColor(79, 142, 247), 2));
    painter.drawEllipse(handleCenter, 14, 14);

    painter.setPen(QPen(QColor(230, 233, 239), 2));
    painter.drawLine(handleCenter + QPointF(-5, -3), handleCenter + QPointF(-8, 0));
    painter.drawLine(handleCenter + QPointF(-8, 0), handleCenter + QPointF(-5, 3));
    painter.drawLine(handleCenter + QPointF(5, -3), handleCenter + QPointF(8, 0));
    painter.drawLine(handleCenter + QPointF(8, 0), handleCenter + QPointF(5, 3));

    drawBadge(painter, QPointF(22, 22), beforeLabel_, QColor(142, 151, 168));
    drawBadgeRightAligned(painter, width() - 22, 22, afterLabel_, QColor(56, 211, 153));
    if (gridOverlay_) {
        painter.setPen(QPen(QColor(255, 255, 255, 70), 1, Qt::DashLine));
        const double x1 = afterTarget.left() + afterTarget.width() / 3.0;
        const double x2 = afterTarget.left() + 2.0 * afterTarget.width() / 3.0;
        const double y1 = afterTarget.top() + afterTarget.height() / 3.0;
        const double y2 = afterTarget.top() + 2.0 * afterTarget.height() / 3.0;
        painter.drawLine(QPointF(x1, afterTarget.top()), QPointF(x1, afterTarget.bottom()));
        painter.drawLine(QPointF(x2, afterTarget.top()), QPointF(x2, afterTarget.bottom()));
        painter.drawLine(QPointF(afterTarget.left(), y1), QPointF(afterTarget.right(), y1));
        painter.drawLine(QPointF(afterTarget.left(), y2), QPointF(afterTarget.right(), y2));
    }
    drawBadgeRightAligned(painter, width() - 22, height() - 36, zoomLabel, QColor(79, 142, 247));
}

void ComparisonPreviewWidget::mousePressEvent(QMouseEvent* event) {
    if (beforeImage_.isNull()) {
        return;
    }

    if (event->button() == Qt::MiddleButton ||
        (event->button() == Qt::LeftButton && (event->modifiers() & Qt::ShiftModifier))) {
        panning_ = true;
        lastPanPos_ = event->position();
        setCursor(Qt::ClosedHandCursor);
        return;
    }

    if (eraseMode_ && event->button() == Qt::LeftButton) {
        const QImage& disp = afterImage_.isNull() ? beforeImage_ : afterImage_;
        const QRectF canvasBounds = QRectF(rect()).adjusted(14, 14, -14, -14);
        const QRectF target = fittedRectForImage(disp.size(), canvasBounds);
        if (target.width() > 1 && target.height() > 1) {
            const float nx = static_cast<float>(std::clamp((event->position().x() - target.left()) / target.width(), 0.0, 1.0));
            const float ny = static_cast<float>(std::clamp((event->position().y() - target.top()) / target.height(), 0.0, 1.0));
            drawingErase_ = true;
            activeEraseStroke_ = core::EraseStroke{};
            activeEraseStroke_.radiusPx = eraseBrushRadius_;
            activeEraseStroke_.referenceDim = std::max(100, std::max(disp.width(), disp.height()));
            activeEraseStroke_.points.push_back(core::NormPoint2D{nx, ny});
            update();
        }
        return;
    }

    if (perspectiveMode_ && event->button() == Qt::LeftButton) {
        const QRectF canvasBounds = QRectF(rect()).adjusted(14, 14, -14, -14);
        const QRectF target = fittedRectForImage(beforeImage_.size(), canvasBounds);
        int bestIdx = -1;
        qreal bestDist = 20.0;
        for (int i = 0; i < 4; ++i) {
            const QPointF p(
                target.left() + perspectiveCorners_[static_cast<std::size_t>(i)].x * target.width(),
                target.top() + perspectiveCorners_[static_cast<std::size_t>(i)].y * target.height());
            const qreal d = QLineF(event->position(), p).length();
            if (d < bestDist) {
                bestDist = d;
                bestIdx = i;
            }
        }
        activePerspectiveHandle_ = bestIdx;
        update();
        return;
    }

    if (redactMode_ && event->button() == Qt::LeftButton) {
        const QRectF canvasBounds = QRectF(rect()).adjusted(14, 14, -14, -14);
        const QRectF target = fittedRectForImage(beforeImage_.size(), canvasBounds);
        drawingRedact_ = true;
        redactStartImg_ = widgetToImagePoint(event->position(), target);
        redactCurrentBox_ = QRect(redactStartImg_, QSize(1, 1));
        update();
        return;
    }

    if (cropMode_ && event->button() == Qt::LeftButton) {
        const QRectF canvasBounds = QRectF(rect()).adjusted(14, 14, -14, -14);
        const QRectF target = fittedRectForImage(beforeImage_.size(), canvasBounds);
        cropHandle_ = hitTestCropHandle(event->position(), target);
        cropDragStartImg_ = widgetToImagePoint(event->position(), target);
        cropDragInitialRect_ = cropRect_;
        update();
        return;
    }

    if (compareMode_ == CompareMode::SplitSlider && event->button() == Qt::LeftButton) {
        draggingSplit_ = true;
        splitRatio_ = std::clamp(event->position().x() / std::max(1, width()), 0.02, 0.98);
        update();
    }
}

void ComparisonPreviewWidget::mouseMoveEvent(QMouseEvent* event) {
    hoverPos_ = event->position();
    if (panning_) {
        const QPointF delta = event->position() - lastPanPos_;
        lastPanPos_ = event->position();
        panOffset_ += delta;
        update();
        return;
    }

    if (eraseMode_) {
        if (drawingErase_) {
            const QImage& disp = afterImage_.isNull() ? beforeImage_ : afterImage_;
            const QRectF canvasBounds = QRectF(rect()).adjusted(14, 14, -14, -14);
            const QRectF target = fittedRectForImage(disp.size(), canvasBounds);
            if (target.width() > 1 && target.height() > 1) {
                const float nx = static_cast<float>(std::clamp((event->position().x() - target.left()) / target.width(), 0.0, 1.0));
                const float ny = static_cast<float>(std::clamp((event->position().y() - target.top()) / target.height(), 0.0, 1.0));
                activeEraseStroke_.points.push_back(core::NormPoint2D{nx, ny});
            }
        }
        setCursor(Qt::BlankCursor);
        update();
        return;
    }

    if (perspectiveMode_) {
        if (activePerspectiveHandle_ >= 0 && activePerspectiveHandle_ < 4) {
            const QRectF canvasBounds = QRectF(rect()).adjusted(14, 14, -14, -14);
            const QRectF target = fittedRectForImage(beforeImage_.size(), canvasBounds);
            const float nx = static_cast<float>(std::clamp((event->position().x() - target.left()) / std::max(1.0, target.width()), 0.0, 1.0));
            const float ny = static_cast<float>(std::clamp((event->position().y() - target.top()) / std::max(1.0, target.height()), 0.0, 1.0));
            perspectiveCorners_[static_cast<std::size_t>(activePerspectiveHandle_)] = core::NormPoint2D{nx, ny};
            emit perspectiveCornersChanged(perspectiveCorners_);
            update();
        }
        setCursor(Qt::CrossCursor);
        return;
    }

    if (redactMode_ && drawingRedact_) {
        const QRectF canvasBounds = QRectF(rect()).adjusted(14, 14, -14, -14);
        const QRectF target = fittedRectForImage(beforeImage_.size(), canvasBounds);
        const QPoint cur = widgetToImagePoint(event->position(), target);
        redactCurrentBox_ = QRect(redactStartImg_, cur).normalized().intersected(beforeImage_.rect());
        update();
        return;
    }

    if (cropMode_ && cropHandle_ != CropDragHandle::None) {
        const QRectF canvasBounds = QRectF(rect()).adjusted(14, 14, -14, -14);
        const QRectF target = fittedRectForImage(beforeImage_.size(), canvasBounds);
        const QPoint cur = widgetToImagePoint(event->position(), target);
        const QRect imgBounds = beforeImage_.rect();

        switch (cropHandle_) {
            case CropDragHandle::NewBox: {
                cropRect_ = QRect(cropDragStartImg_, cur).normalized().intersected(imgBounds);
                break;
            }
            case CropDragHandle::MoveBox: {
                const QPoint delta = cur - cropDragStartImg_;
                QRect moved = cropDragInitialRect_.translated(delta);
                if (moved.left() < 0) moved.moveLeft(0);
                if (moved.top() < 0) moved.moveTop(0);
                if (moved.right() > imgBounds.right()) moved.moveRight(imgBounds.right());
                if (moved.bottom() > imgBounds.bottom()) moved.moveBottom(imgBounds.bottom());
                cropRect_ = moved;
                break;
            }
            case CropDragHandle::TopLeft: {
                const int nx = std::clamp(cur.x(), 0, cropDragInitialRect_.right() - 1);
                const int ny = std::clamp(cur.y(), 0, cropDragInitialRect_.bottom() - 1);
                cropRect_ = QRect(QPoint(nx, ny), cropDragInitialRect_.bottomRight());
                break;
            }
            case CropDragHandle::TopRight: {
                const int nx = std::clamp(cur.x(), cropDragInitialRect_.left() + 1, imgBounds.right());
                const int ny = std::clamp(cur.y(), 0, cropDragInitialRect_.bottom() - 1);
                cropRect_ = QRect(QPoint(cropDragInitialRect_.left(), ny),
                                  QPoint(nx, cropDragInitialRect_.bottom()));
                break;
            }
            case CropDragHandle::BottomLeft: {
                const int nx = std::clamp(cur.x(), 0, cropDragInitialRect_.right() - 1);
                const int ny = std::clamp(cur.y(), cropDragInitialRect_.top() + 1, imgBounds.bottom());
                cropRect_ = QRect(QPoint(nx, cropDragInitialRect_.top()),
                                  QPoint(cropDragInitialRect_.right(), ny));
                break;
            }
            case CropDragHandle::BottomRight: {
                const int nx = std::clamp(cur.x(), cropDragInitialRect_.left() + 1, imgBounds.right());
                const int ny = std::clamp(cur.y(), cropDragInitialRect_.top() + 1, imgBounds.bottom());
                cropRect_ = QRect(cropDragInitialRect_.topLeft(), QPoint(nx, ny));
                break;
            }
            case CropDragHandle::None:
                break;
        }

        if (cropRect_.width() >= 8 && cropRect_.height() >= 8) {
            emit cropRectEdited(cropRect_);
        }
        update();
        return;
    }

    if (compareMode_ == CompareMode::SplitSlider && draggingSplit_) {
        splitRatio_ = std::clamp(event->position().x() / std::max(1, width()), 0.02, 0.98);
        update();
        return;
    }

    if (redactMode_) {
        setCursor(Qt::CrossCursor);
    } else if (cropMode_ && !beforeImage_.isNull()) {
        const QRectF canvasBounds = QRectF(rect()).adjusted(14, 14, -14, -14);
        const QRectF target = fittedRectForImage(beforeImage_.size(), canvasBounds);
        const auto hover = hitTestCropHandle(event->position(), target);
        switch (hover) {
            case CropDragHandle::TopLeft:
            case CropDragHandle::BottomRight:
                setCursor(Qt::SizeFDiagCursor);
                break;
            case CropDragHandle::TopRight:
            case CropDragHandle::BottomLeft:
                setCursor(Qt::SizeBDiagCursor);
                break;
            case CropDragHandle::MoveBox:
                setCursor(Qt::SizeAllCursor);
                break;
            default:
                setCursor(Qt::CrossCursor);
                break;
        }
    } else if (compareMode_ == CompareMode::SplitSlider && !beforeImage_.isNull()) {
        const double splitX = splitRatio_ * width();
        setCursor(std::abs(event->position().x() - splitX) < 16.0 ? Qt::SplitHCursor : Qt::ArrowCursor);
    } else {
        setCursor(Qt::ArrowCursor);
    }
}

void ComparisonPreviewWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (panning_) {
        panning_ = false;
        setCursor(Qt::ArrowCursor);
    }
    if (drawingErase_) {
        drawingErase_ = false;
        if (!activeEraseStroke_.points.empty()) {
            eraseStrokes_.push_back(std::move(activeEraseStroke_));
            activeEraseStroke_ = core::EraseStroke{};
            emit eraseStrokesChanged(eraseStrokes_);
        }
        update();
    }
    if (activePerspectiveHandle_ >= 0) {
        activePerspectiveHandle_ = -1;
        emit perspectiveCornersChanged(perspectiveCorners_);
        update();
    }
    if (drawingRedact_) {
        drawingRedact_ = false;
        if (redactCurrentBox_.width() >= 4 && redactCurrentBox_.height() >= 4) {
            redactionBoxes_.append(redactCurrentBox_);
            emit redactionBoxesChanged(redactionBoxes_);
        }
        redactCurrentBox_ = QRect();
        update();
    }
    if (cropHandle_ != CropDragHandle::None) {
        const auto finishedHandle = cropHandle_;
        cropHandle_ = CropDragHandle::None;
        if (cropRect_.width() >= 8 && cropRect_.height() >= 8) {
            emit cropRectEdited(cropRect_);
        } else if (finishedHandle == CropDragHandle::NewBox) {
            cropRect_ = cropDragInitialRect_;
            update();
        }
    }
    if (draggingSplit_ && event->button() == Qt::LeftButton) {
        draggingSplit_ = false;
    }
}

void ComparisonPreviewWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    if (beforeImage_.isNull() || cropMode_) {
        return;
    }
    if (event->button() == Qt::LeftButton) {
        if (fitToWindow_) {
            setZoomActual();
        } else {
            setZoomFit();
        }
    }
}

void ComparisonPreviewWidget::wheelEvent(QWheelEvent* event) {
    if (beforeImage_.isNull()) {
        return;
    }
    const double delta = event->angleDelta().y();
    if (delta > 0) {
        zoomBy(1.15);
    } else if (delta < 0) {
        zoomBy(1.0 / 1.15);
    }
    event->accept();
}

void ComparisonPreviewWidget::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void ComparisonPreviewWidget::dropEvent(QDropEvent* event) {
    QStringList paths;
    for (const QUrl& url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            paths.append(url.toLocalFile());
        }
    }
    if (!paths.isEmpty()) {
        emit filesDropped(paths);
    }
    event->acceptProposedAction();
}

} // namespace pixelforge::ui
