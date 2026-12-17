#include "widgets/VideoView.h"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <cmath>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"

namespace mats::gui {

VideoView::VideoView(QWidget* parent) : QWidget(parent) {
  setMouseTracking(true);
  setFocusPolicy(Qt::WheelFocus);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  setAutoFillBackground(false);
  placeholder_ = tr("No picture");
}

void VideoView::setOverlayPainter(OverlayPainter painter) {
  overlay_ = std::move(painter);
  update();
}

void VideoView::setPlaceholderText(const QString& text) {
  placeholder_ = text;
  update();
}

void VideoView::setCheckerboardEnabled(bool enabled) {
  checkerboard_ = enabled;
  update();
}

void VideoView::setSmoothScaling(bool smooth) {
  smooth_ = smooth;
  update();
}

void VideoView::setImage(const QImage& image) {
  const bool sizeChanged = image.size() != image_.size();
  image_ = image;  // implicit sharing
  if (sizeChanged) {
    updateTransform();
    Q_EMIT imageChanged(image_.size());
  }
  update();
}

void VideoView::clearImage() {
  image_ = QImage();
  updateTransform();
  update();
  Q_EMIT imageChanged(QSize());
}

double VideoView::fitScale() const {
  if (image_.isNull() || width() <= 0 || height() <= 0) return 1.0;
  const double sx = double(width()) / image_.width();
  const double sy = double(height()) / image_.height();
  return qMin(sx, sy);
}

void VideoView::zoomToFit() {
  mode_ = ZoomMode::Fit;
  updateTransform();
  update();
  Q_EMIT zoomChanged(zoom_);
}

void VideoView::setZoom(double factor) {
  factor = qBound(0.05, factor, 64.0);
  // keep the widget centre stable
  const QPointF centreImg = imageToWidget_.inverted().map(QPointF(width() / 2.0, height() / 2.0));
  mode_ = ZoomMode::Fixed;
  zoom_ = factor;
  pan_ = QPointF(width() / 2.0 - centreImg.x() * zoom_, height() / 2.0 - centreImg.y() * zoom_);
  clampPan();
  updateTransform();
  update();
  Q_EMIT zoomChanged(zoom_);
}

void VideoView::zoomIn() { setZoom(zoom_ * 1.25); }

void VideoView::zoomOut() { setZoom(zoom_ / 1.25); }

void VideoView::setPixelGridEnabled(bool enabled) {
  pixelGrid_ = enabled;
  update();
}

void VideoView::centerOn(const QPointF& imagePoint) {
  if (mode_ == ZoomMode::Fit) return;
  pan_ = QPointF(width() / 2.0 - imagePoint.x() * zoom_, height() / 2.0 - imagePoint.y() * zoom_);
  clampPan();
  updateTransform();
  update();
}

void VideoView::clampPan() {
  if (image_.isNull()) return;
  const double w = image_.width() * zoom_, h = image_.height() * zoom_;
  if (w <= width())
    pan_.setX((width() - w) / 2.0);
  else
    pan_.setX(qBound(width() - w, pan_.x(), 0.0));
  if (h <= height())
    pan_.setY((height() - h) / 2.0);
  else
    pan_.setY(qBound(height() - h, pan_.y(), 0.0));
}

void VideoView::updateTransform() {
  if (mode_ == ZoomMode::Fit) {
    zoom_ = fitScale();
    const double w = image_.width() * zoom_, h = image_.height() * zoom_;
    pan_ = QPointF((width() - w) / 2.0, (height() - h) / 2.0);
  } else {
    clampPan();
  }
  imageToWidget_ = QTransform();
  imageToWidget_.translate(pan_.x(), pan_.y());
  imageToWidget_.scale(zoom_, zoom_);
}

QPoint VideoView::widgetToImage(const QPointF& widgetPos) const {
  if (image_.isNull()) return QPoint(-1, -1);
  const QPointF ip = imageToWidget_.inverted().map(widgetPos);
  const int x = int(std::floor(ip.x())), y = int(std::floor(ip.y()));
  if (x < 0 || y < 0 || x >= image_.width() || y >= image_.height()) return QPoint(-1, -1);
  return QPoint(x, y);
}

void VideoView::resizeEvent(QResizeEvent* e) {
  QWidget::resizeEvent(e);
  updateTransform();
  if (mode_ == ZoomMode::Fit) Q_EMIT zoomChanged(zoom_);
}

void VideoView::paintEvent(QPaintEvent*) {
  QPainter p(this);
  const ThemeManager& th = ThemeManager::instance();
  // checkerboard background
  if (checkerboard_) {
    const int cs = 12;
    const QColor a = th.isDark() ? QColor(0x1a, 0x1c, 0x20) : QColor(0xd9, 0xdc, 0xe1);
    const QColor b = th.isDark() ? QColor(0x22, 0x25, 0x2b) : QColor(0xe9, 0xeb, 0xef);
    p.fillRect(rect(), a);
    for (int y = 0; y < height(); y += cs)
      for (int x = ((y / cs) % 2) * cs; x < width(); x += 2 * cs) p.fillRect(x, y, cs, cs, b);
  } else {
    p.fillRect(rect(), Qt::black);
  }
  if (image_.isNull()) {
    p.setPen(th.mutedForeground());
    p.drawText(rect(), Qt::AlignCenter, placeholder_);
    return;
  }
  p.save();
  p.setTransform(imageToWidget_);
  p.setRenderHint(QPainter::SmoothPixmapTransform, smooth_ && zoom_ < 1.0);
  p.drawImage(QPointF(0, 0), image_);
  p.restore();

  if (pixelGrid_ && zoom_ >= 6.0) {
    p.setPen(QPen(QColor(255, 255, 255, 60), 1));
    const QRectF imgRect = imageToWidget_.mapRect(QRectF(0, 0, image_.width(), image_.height())).intersected(rect());
    const int x0 = qMax(0, int(std::floor((imgRect.left() - pan_.x()) / zoom_)));
    const int x1 = qMin(image_.width(), int(std::ceil((imgRect.right() - pan_.x()) / zoom_)) + 1);
    const int y0 = qMax(0, int(std::floor((imgRect.top() - pan_.y()) / zoom_)));
    const int y1 = qMin(image_.height(), int(std::ceil((imgRect.bottom() - pan_.y()) / zoom_)) + 1);
    for (int x = x0; x <= x1; ++x) {
      const double px = pan_.x() + x * zoom_;
      p.drawLine(QPointF(px, imgRect.top()), QPointF(px, imgRect.bottom()));
    }
    for (int y = y0; y <= y1; ++y) {
      const double py = pan_.y() + y * zoom_;
      p.drawLine(QPointF(imgRect.left(), py), QPointF(imgRect.right(), py));
    }
  }
  if (overlay_) {
    p.save();
    p.setClipRect(imageToWidget_.mapRect(QRectF(0, 0, image_.width(), image_.height())));
    overlay_(p, imageToWidget_);
    p.restore();
  }
  // zoom badge
  p.setPen(th.mutedForeground());
  const QString badge = mode_ == ZoomMode::Fit ? tr("Fit (%1%)").arg(int(zoom_ * 100)) : tr("%1%").arg(int(zoom_ * 100));
  p.drawText(rect().adjusted(0, 0, -6, -4), Qt::AlignRight | Qt::AlignBottom, badge);
}

void VideoView::mousePressEvent(QMouseEvent* e) {
  const QPointF pos = compat::pos(e);
  if (e->button() == Qt::LeftButton || e->button() == Qt::MiddleButton) {
    dragging_ = mode_ == ZoomMode::Fixed;
    dragStart_ = pos;
    panStart_ = pan_;
    if (dragging_) setCursor(Qt::ClosedHandCursor);
  }
  const QPoint ip = widgetToImage(pos);
  if (ip.x() >= 0) Q_EMIT pixelClicked(ip.x(), ip.y(), e->button());
  QWidget::mousePressEvent(e);
}

void VideoView::mouseMoveEvent(QMouseEvent* e) {
  const QPointF pos = compat::pos(e);
  if (dragging_) {
    pan_ = panStart_ + (pos - dragStart_);
    clampPan();
    updateTransform();
    update();
  }
  const QPoint ip = widgetToImage(pos);
  if (ip != lastHover_) {
    lastHover_ = ip;
    Q_EMIT pixelHovered(ip.x(), ip.y());
  }
  QWidget::mouseMoveEvent(e);
}

void VideoView::mouseReleaseEvent(QMouseEvent* e) {
  if (dragging_) {
    dragging_ = false;
    setCursor(Qt::ArrowCursor);
  }
  QWidget::mouseReleaseEvent(e);
}

void VideoView::mouseDoubleClickEvent(QMouseEvent* e) {
  if (e->button() == Qt::LeftButton) {
    if (mode_ == ZoomMode::Fit)
      setZoom(1.0);
    else
      zoomToFit();
  }
  QWidget::mouseDoubleClickEvent(e);
}

void VideoView::wheelEvent(QWheelEvent* e) {
  if (!(e->modifiers() & Qt::ControlModifier)) {
    e->ignore();
    return;
  }
  const int delta = e->angleDelta().y();
  if (delta == 0 || image_.isNull()) return;
  const QPointF pos = compat::pos(e);
  const QPointF imgPt = imageToWidget_.inverted().map(pos);
  const double factor = delta > 0 ? 1.25 : 1.0 / 1.25;
  mode_ = ZoomMode::Fixed;
  zoom_ = qBound(0.05, zoom_ * factor, 64.0);
  pan_ = pos - imgPt * zoom_;  // keep the pixel under the cursor fixed
  clampPan();
  updateTransform();
  update();
  Q_EMIT zoomChanged(zoom_);
  e->accept();
}

void VideoView::leaveEvent(QEvent* e) {
  if (lastHover_.x() >= 0) {
    lastHover_ = QPoint(-1, -1);
    Q_EMIT pixelHovered(-1, -1);
  }
  QWidget::leaveEvent(e);
}

}  // namespace mats::gui
