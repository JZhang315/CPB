#include "widgets/YuvImageView.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"

namespace mats::gui {

namespace {
// Rectangle spanned by two pixel-edge corners.
QRect dragRect(const QPoint& a, const QPoint& b) {
  const int x0 = std::min(a.x(), b.x()), x1 = std::max(a.x(), b.x());
  const int y0 = std::min(a.y(), b.y()), y1 = std::max(a.y(), b.y());
  return QRect(x0, y0, x1 - x0, y1 - y0);
}
}  // namespace

YuvImageView::YuvImageView(QWidget* parent) : QWidget(parent) {
  setMouseTracking(true);
  setAttribute(Qt::WA_OpaquePaintEvent);
  setFocusPolicy(Qt::ClickFocus);
  setMinimumSize(64, 36);
}

YuvImageView::~YuvImageView() = default;

QVector<double> YuvImageView::zoomSteps() { return {0.25, 0.5, 0.75, 1.0, 1.5, 2.0, 3.0, 4.0, 6.0, 8.0, 12.0, 16.0}; }

void YuvImageView::setImage(const QImage& image) {
  const bool sizeChanged = image.size() != image_.size();
  image_ = image;
  if (sizeChanged) {
    center_ = QPointF(image_.width() / 2.0, image_.height() / 2.0);
    if (roi_.isValid() && !QRect(QPoint(0, 0), image_.size()).contains(roi_)) roi_ = roi_.intersected(QRect(QPoint(0, 0), image_.size()));
  }
  update();
}

void YuvImageView::clearImage() {
  image_ = QImage();
  update();
}

void YuvImageView::setPlaceholderText(const QString& text) {
  placeholder_ = text;
  update();
}

void YuvImageView::setCaption(const QString& text) {
  caption_ = text;
  update();
}

double YuvImageView::fitScale() const {
  if (image_.isNull() || width() <= 0 || height() <= 0) return 1.0;
  return std::min(double(width()) / image_.width(), double(height()) / image_.height());
}

double YuvImageView::effectiveScale() const { return zoom_ > 0 ? zoom_ : fitScale(); }

QPointF YuvImageView::origin() const {
  const double s = effectiveScale();
  if (zoom_ <= 0) return QPointF((width() - image_.width() * s) / 2.0, (height() - image_.height() * s) / 2.0);
  return QPointF(width() / 2.0 - center_.x() * s, height() / 2.0 - center_.y() * s);
}

void YuvImageView::clampCenter() {
  if (image_.isNull()) return;
  center_.setX(qBound(0.0, center_.x(), double(image_.width())));
  center_.setY(qBound(0.0, center_.y(), double(image_.height())));
}

void YuvImageView::setZoom(double zoom) {
  zoom_ = zoom > 0 ? qBound(0.05, zoom, 64.0) : 0.0;
  update();
  Q_EMIT zoomChanged(zoom_);
}

void YuvImageView::setCenter(const QPointF& imagePoint) {
  center_ = imagePoint;
  clampCenter();
  update();
}

void YuvImageView::setViewState(double zoom, const QPointF& center) {
  const bool zoomDiffers = zoom != zoom_;
  zoom_ = zoom;
  center_ = center;
  clampCenter();
  update();
  if (zoomDiffers) Q_EMIT zoomChanged(zoom_);
}

void YuvImageView::setGridSize(int pixels) {
  grid_ = qMax(0, pixels);
  update();
}

void YuvImageView::setRoiMode(bool on) {
  roiMode_ = on;
  setCursor(on ? Qt::CrossCursor : Qt::ArrowCursor);
}

void YuvImageView::setRoi(const QRect& roi) {
  roi_ = roi;
  update();
}

void YuvImageView::setMarker(const QPoint& imagePoint) {
  marker_ = imagePoint;
  update();
}

QPoint YuvImageView::widgetToImage(const QPointF& widgetPos) const {
  if (image_.isNull()) return QPoint(-1, -1);
  const double s = effectiveScale();
  const QPointF o = origin();
  const int x = int(std::floor((widgetPos.x() - o.x()) / s));
  const int y = int(std::floor((widgetPos.y() - o.y()) / s));
  if (x < 0 || y < 0 || x >= image_.width() || y >= image_.height()) return QPoint(-1, -1);
  return QPoint(x, y);
}

void YuvImageView::userViewChange() {
  Q_EMIT viewChangedByUser(zoom_, center_);
  if (group_) group_->sync(this);
}

void YuvImageView::paintEvent(QPaintEvent*) {
  const ThemeManager& tm = ThemeManager::instance();
  QPainter p(this);
  p.fillRect(rect(), tm.isDark() ? QColor(0x16, 0x18, 0x1c) : QColor(0xd8, 0xdb, 0xe0));
  if (image_.isNull()) {
    p.setPen(tm.mutedForeground());
    p.drawText(rect().adjusted(10, 10, -10, -10), Qt::AlignCenter | Qt::TextWordWrap, placeholder_);
    return;
  }
  const double s = effectiveScale();
  const QPointF o = origin();
  // visible source rectangle (whole pixels) and its target
  const double sx0 = std::max(0.0, std::floor((0 - o.x()) / s));
  const double sy0 = std::max(0.0, std::floor((0 - o.y()) / s));
  const double sx1 = std::min(double(image_.width()), std::ceil((width() - o.x()) / s));
  const double sy1 = std::min(double(image_.height()), std::ceil((height() - o.y()) / s));
  if (sx1 > sx0 && sy1 > sy0) {
    const QRectF src(sx0, sy0, sx1 - sx0, sy1 - sy0);
    const QRectF dst(o.x() + sx0 * s, o.y() + sy0 * s, (sx1 - sx0) * s, (sy1 - sy0) * s);
    p.setRenderHint(QPainter::SmoothPixmapTransform, s < 1.0);
    p.drawImage(dst, image_, src);
  }
  const QRectF imgRect(o.x(), o.y(), image_.width() * s, image_.height() * s);

  // pixel grid at high zoom
  if (s >= 12.0) {
    p.setPen(QPen(QColor(128, 128, 128, 90), 1));
    for (int x = int(sx0); x <= int(sx1); ++x) p.drawLine(QPointF(o.x() + x * s, std::max(0.0, imgRect.top())), QPointF(o.x() + x * s, std::min(double(height()), imgRect.bottom())));
    for (int y = int(sy0); y <= int(sy1); ++y) p.drawLine(QPointF(std::max(0.0, imgRect.left()), o.y() + y * s), QPointF(std::min(double(width()), imgRect.right()), o.y() + y * s));
  }
  // block grid
  if (grid_ > 0 && grid_ * s >= 4.0) {
    p.setPen(QPen(QColor(0, 0, 0, 170), 1));
    const int gx0 = int(sx0) / grid_ * grid_, gy0 = int(sy0) / grid_ * grid_;
    for (int x = gx0; x <= int(sx1); x += grid_) {
      const double wx = std::floor(o.x() + x * s) + 0.5;
      p.drawLine(QPointF(wx, std::max(0.0, imgRect.top())), QPointF(wx, std::min(double(height()), imgRect.bottom())));
    }
    for (int y = gy0; y <= int(sy1); y += grid_) {
      const double wy = std::floor(o.y() + y * s) + 0.5;
      p.drawLine(QPointF(std::max(0.0, imgRect.left()), wy), QPointF(std::min(double(width()), imgRect.right()), wy));
    }
  }
  // ROI
  QRect roi = roi_;
  if (drawingRoi_) roi = dragRect(roiStart_, lastHover_);
  if (roi.isValid() && roi.width() > 0 && roi.height() > 0) {
    const QRectF r(o.x() + roi.x() * s, o.y() + roi.y() * s, roi.width() * s, roi.height() * s);
    QPainterPath outside;
    outside.addRect(imgRect);
    QPainterPath inside;
    inside.addRect(r);
    p.fillPath(outside.subtracted(inside), QColor(255, 255, 255, 70));
    p.setPen(QPen(QColor(0xff, 0xe0, 0x30), 2));
    p.drawRect(r);
  }
  // locked marker
  if (marker_.x() >= 0) {
    const QRectF m(o.x() + marker_.x() * s, o.y() + marker_.y() * s, std::max(s, 1.0), std::max(s, 1.0));
    p.setPen(QPen(QColor(0xff, 0x40, 0x40), 2));
    p.drawRect(m.adjusted(-3, -3, 3, 3));
  }
  if (!caption_.isEmpty()) {
    const QFontMetrics fm(font());
    const QRect cr(6, 6, fm.horizontalAdvance(caption_) + 10, fm.height() + 4);
    p.fillRect(cr, QColor(0, 0, 0, 140));
    p.setPen(Qt::white);
    p.drawText(cr, Qt::AlignCenter, caption_);
  }
}

void YuvImageView::mousePressEvent(QMouseEvent* e) {
  pressed_ = true;
  dragging_ = false;
  pressButton_ = e->button();
  pressPos_ = compat::pos(e);
  pressCenter_ = zoom_ > 0 ? center_ : QPointF(image_.width() / 2.0, image_.height() / 2.0);
  if (roiMode_ && e->button() == Qt::LeftButton && !image_.isNull()) {
    const QPoint ip = widgetToImage(pressPos_);
    if (ip.x() >= 0) {
      drawingRoi_ = true;
      roiStart_ = ip;
      lastHover_ = ip;
    }
  }
}

void YuvImageView::mouseMoveEvent(QMouseEvent* e) {
  const QPointF pos = compat::pos(e);
  const QPoint ip = widgetToImage(pos);
  if (drawingRoi_) {
    const double s = effectiveScale();
    const QPointF o = origin();
    lastHover_ = QPoint(qBound(0, int(std::ceil((pos.x() - o.x()) / s)), image_.width()), qBound(0, int(std::ceil((pos.y() - o.y()) / s)), image_.height()));
    update();
  } else if (pressed_ && (pressButton_ == Qt::LeftButton || pressButton_ == Qt::MiddleButton)) {
    const QPointF d = pos - pressPos_;
    if (!dragging_ && (std::fabs(d.x()) > 3 || std::fabs(d.y()) > 3)) {
      dragging_ = true;
      if (zoom_ <= 0) zoom_ = fitScale();
      setCursor(Qt::ClosedHandCursor);
    }
    if (dragging_) {
      const double s = effectiveScale();
      center_ = pressCenter_ - d / s;
      clampCenter();
      update();
      userViewChange();
    }
  }
  if (ip != lastHover_ || !drawingRoi_) {
    if (!drawingRoi_) lastHover_ = ip;
    Q_EMIT pixelHovered(ip.x(), ip.y());
  }
}

void YuvImageView::mouseReleaseEvent(QMouseEvent* e) {
  if (drawingRoi_) {
    drawingRoi_ = false;
    const QRect fixed = dragRect(roiStart_, lastHover_);
    if (fixed.width() >= 4 && fixed.height() >= 4) {
      roi_ = fixed;
      Q_EMIT roiEdited(roi_);
    }
    update();
  } else if (!dragging_ && pressed_) {
    const QPoint ip = widgetToImage(compat::pos(e));
    if (ip.x() >= 0) Q_EMIT pixelClicked(ip.x(), ip.y(), e->button());
  }
  if (dragging_) setCursor(roiMode_ ? Qt::CrossCursor : Qt::ArrowCursor);
  pressed_ = false;
  dragging_ = false;
}

void YuvImageView::mouseDoubleClickEvent(QMouseEvent* e) {
  if (roiMode_) return;
  if (zoom_ > 0) {
    zoom_ = 0;
  } else {
    const QPoint ip = widgetToImage(compat::pos(e));
    zoom_ = 1.0;
    if (ip.x() >= 0) center_ = QPointF(ip) + QPointF(0.5, 0.5);
  }
  update();
  Q_EMIT zoomChanged(zoom_);
  userViewChange();
}

void YuvImageView::wheelEvent(QWheelEvent* e) {
  if (image_.isNull()) return;
  const int dy = e->angleDelta().y();
  if (dy == 0) return;
  const double cur = effectiveScale();
  const QVector<double> steps = zoomSteps();
  double next = cur;
  if (dy > 0) {
    next = steps.last();
    for (double s : steps)
      if (s > cur * 1.001) {
        next = s;
        break;
      }
  } else {
    next = steps.first();
    for (int i = compat::count(steps) - 1; i >= 0; --i)
      if (steps[i] < cur * 0.999) {
        next = steps[i];
        break;
      }
  }
  // keep the image point under the mouse fixed
  const QPointF pos = compat::pos(e);
  const QPointF o = origin();
  const QPointF imgPt((pos.x() - o.x()) / cur, (pos.y() - o.y()) / cur);
  zoom_ = next;
  center_ = imgPt - QPointF(pos.x() - width() / 2.0, pos.y() - height() / 2.0) / next;
  clampCenter();
  update();
  Q_EMIT zoomChanged(zoom_);
  userViewChange();
  e->accept();
}

void YuvImageView::leaveEvent(QEvent*) {
  if (!drawingRoi_) {
    lastHover_ = QPoint(-1, -1);
    Q_EMIT pixelHovered(-1, -1);
  }
}

// ------------------------------------------------------------------------------------------------ YuvViewGroup

YuvViewGroup::YuvViewGroup(QObject* parent) : QObject(parent) {}

void YuvViewGroup::add(YuvImageView* view) {
  if (!view) return;
  views_.append(view);
  view->group_ = this;
  connect(view, &YuvImageView::zoomChanged, this, [this](double z) {
    if (!syncing_) Q_EMIT zoomChanged(z);
  });
}

void YuvViewGroup::sync(YuvImageView* source) {
  if (syncing_) return;
  syncing_ = true;
  for (const QPointer<YuvImageView>& v : views_)
    if (v && v != source) v->setViewState(source->zoom(), source->center());
  syncing_ = false;
  Q_EMIT zoomChanged(source->zoom());
}

void YuvViewGroup::setZoom(double zoom) {
  syncing_ = true;
  for (const QPointer<YuvImageView>& v : views_)
    if (v) v->setZoom(zoom);
  syncing_ = false;
  Q_EMIT zoomChanged(zoom);
}

void YuvViewGroup::setGridSize(int pixels) {
  for (const QPointer<YuvImageView>& v : views_)
    if (v) v->setGridSize(pixels);
}

void YuvViewGroup::setRoiMode(bool on) {
  for (const QPointer<YuvImageView>& v : views_)
    if (v) v->setRoiMode(on);
}

void YuvViewGroup::setRoi(const QRect& roi) {
  for (const QPointer<YuvImageView>& v : views_)
    if (v) v->setRoi(roi);
}

void YuvViewGroup::setMarker(const QPoint& p) {
  for (const QPointer<YuvImageView>& v : views_)
    if (v) v->setMarker(p);
}

}  // namespace mats::gui
