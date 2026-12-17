#include "modules/streameye/panels/SePictureView.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStandardItemModel>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <cmath>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"
#include "modules/streameye/panels/SeUtil.h"

namespace mats::gui::se {

namespace {
const QColor kMvL0(0x30, 0xd0, 0x40);
const QColor kMvL1(0xe8, 0x30, 0x30);

void drawArrow(QPainter& p, const QPointF& a, const QPointF& b) {
  p.drawLine(a, b);
  const QPointF d = b - a;
  const double len = std::hypot(d.x(), d.y());
  if (len < 5) return;
  const QPointF u = d / len;
  const QPointF nrm(-u.y(), u.x());
  const double h = qMin(6.0, len * 0.4);
  p.drawLine(b, b - u * h + nrm * h * 0.5);
  p.drawLine(b, b - u * h - nrm * h * 0.5);
}

QSize pictureSizeOf(const StreamEyeModel* m, int d) {
  const StreamSummary& s = m->summary();
  if (s.width > 0 && s.height > 0) return QSize(s.width, s.height);
  if (std::shared_ptr<const PictureBlocks> b = m->blocks(d)) return b->size;
  const QImage img = m->image(d);
  return img.isNull() ? QSize() : img.size();
}
}  // namespace

// ================================================================================================= overlay painter

QColor OverlayPainter::qpColor(int qp, int qpMin, int qpMax, int alpha) {
  const double t = qpMax > qpMin ? qBound(0.0, double(qp - qpMin) / double(qpMax - qpMin), 1.0) : 0.5;
  QColor c;
  if (t < 0.5) {
    const double u = t * 2;
    c = QColor(int(0x20 + (0x30 - 0x20) * u), int(0x50 + (0xd0 - 0x50) * u), int(0xff + (0x40 - 0xff) * u));
  } else {
    const double u = (t - 0.5) * 2;
    c = QColor(int(0x30 + (0xff - 0x30) * u), int(0xd0 + (0x30 - 0xd0) * u), int(0x40 + (0x20 - 0x40) * u));
  }
  c.setAlpha(alpha);
  return c;
}

void OverlayPainter::paint(QPainter& p, const PictureBlocks& b, const OverlayOptions& o, const QTransform& t, const QRectF& visible, bool numbers) {
  const double s = t.m11();
  p.save();
  p.setRenderHint(QPainter::Antialiasing, false);
  auto map = [&t](const QRect& r) { return t.mapRect(QRectF(r)); };
  // fills
  if (o.predFill) {
    const QVector<Block>& src = b.pus.isEmpty() ? b.cus : b.pus;
    for (const Block& blk : src) {
      if (!QRectF(blk.r).intersects(visible)) continue;
      QColor c = blockCatColor(blk.cat);
      c.setAlpha(blk.cat == BlockCat::Skip ? o.fillAlpha / 3 : o.fillAlpha);
      p.fillRect(map(blk.r), c);
    }
  }
  if (o.qpMap) {
    for (const Block& blk : b.cus) {
      if (!QRectF(blk.r).intersects(visible)) continue;
      p.fillRect(map(blk.r), qpColor(blk.qp, b.qpMin, b.qpMax, qMin(220, o.fillAlpha + 40)));
    }
  }
  // grids
  if (o.tuGrid) {
    QVector<QRectF> rects;
    for (const Block& blk : b.tus)
      if (blk.r.width() * s >= 4 && QRectF(blk.r).intersects(visible)) rects.append(map(blk.r));
    QPen pen(QColor(255, 255, 255, 120), 0, Qt::DotLine);
    pen.setCosmetic(true);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawRects(rects);
  }
  if (o.cuGrid) {
    QVector<QRectF> rects;
    for (const Block& blk : b.cus)
      if (blk.r.width() * s >= 3 && QRectF(blk.r).intersects(visible)) rects.append(map(blk.r));
    QPen pen(QColor(0, 0, 0, 170), 0);
    pen.setCosmetic(true);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawRects(rects);
    // partition boundaries inside CUs (PUs smaller than their CU)
    QVector<QRectF> parts;
    for (const Block& blk : b.pus)
      if (blk.r.width() * s >= 6 && blk.index >= 0 && QRectF(blk.r).intersects(visible)) parts.append(map(blk.r));
    QPen pp(QColor(0, 0, 0, 90), 0, Qt::DashLine);
    pp.setCosmetic(true);
    p.setPen(pp);
    p.drawRects(parts);
  }
  const int ctu = qMax(1, b.ctuSize);
  if (o.ctuGrid && ctu * s >= 4) {
    QPen pen(QColor(255, 255, 255, 150), 0);
    pen.setCosmetic(true);
    p.setPen(pen);
    const int x0 = qMax(0, int(visible.left()) / ctu * ctu), x1 = qMin(b.size.width(), int(visible.right()) + ctu);
    const int y0 = qMax(0, int(visible.top()) / ctu * ctu), y1 = qMin(b.size.height(), int(visible.bottom()) + ctu);
    for (int x = x0; x <= x1; x += ctu) p.drawLine(t.map(QPointF(x, y0)), t.map(QPointF(x, y1)));
    for (int y = y0; y <= y1; y += ctu) p.drawLine(t.map(QPointF(x0, y)), t.map(QPointF(x1, y)));
  }
  if (o.slices) {
    const int cols = (b.size.width() + ctu - 1) / ctu;
    const int rows = (b.size.height() + ctu - 1) / ctu;
    if (b.ctuSlice.size() >= cols * rows) {
      QPen pen(QColor(0xf0, 0xc0, 0x20), 3);
      pen.setCosmetic(true);
      p.setPen(pen);
      for (int y = 0; y < rows; ++y)
        for (int x = 0; x < cols; ++x) {
          const int sl = b.ctuSlice[y * cols + x];
          if (x + 1 < cols && b.ctuSlice[y * cols + x + 1] != sl)
            p.drawLine(t.map(QPointF((x + 1) * ctu, y * ctu)), t.map(QPointF((x + 1) * ctu, (y + 1) * ctu)));
          if (y + 1 < rows && b.ctuSlice[(y + 1) * cols + x] != sl)
            p.drawLine(t.map(QPointF(x * ctu, (y + 1) * ctu)), t.map(QPointF((x + 1) * ctu, (y + 1) * ctu)));
        }
    }
    QPen tp(QColor(0x20, 0xe0, 0xf0), 2, Qt::DashLine);
    tp.setCosmetic(true);
    p.setPen(tp);
    for (int x : b.tileColumns) p.drawLine(t.map(QPointF(x, 0)), t.map(QPointF(x, b.size.height())));
    for (int y : b.tileRows) p.drawLine(t.map(QPointF(0, y)), t.map(QPointF(b.size.width(), y)));
  }
  // motion vectors
  if (o.mvL0 || o.mvL1) {
    p.setRenderHint(QPainter::Antialiasing, true);
    QPen pens[2] = {QPen(kMvL0, 1.2), QPen(kMvL1, 1.2)};
    const QRectF vis = visible.adjusted(-128, -128, 128, 128);
    for (const MotionVec& v : b.mvs) {
      if ((v.list == 0 && !o.mvL0) || (v.list != 0 && !o.mvL1)) continue;
      if (qMax(v.blockSize.width(), v.blockSize.height()) * s < 7) continue;
      if (!vis.contains(v.origin)) continue;
      const QPointF a = t.map(v.origin);
      const QPointF e = t.map(v.origin + v.delta);
      p.setPen(pens[v.list ? 1 : 0]);
      if ((e - a).manhattanLength() < 1.5) {
        p.drawPoint(a);
        continue;
      }
      drawArrow(p, a, e);
    }
    p.setRenderHint(QPainter::Antialiasing, false);
  }
  // numbers: QP / size
  if (numbers) {
    QFont f = p.font();
    f.setPixelSize(10);
    f.setBold(true);
    p.setFont(f);
    for (const Block& blk : b.cus) {
      if (blk.r.width() * s < 24 || !QRectF(blk.r).intersects(visible)) continue;
      const QRectF r = map(blk.r).adjusted(2, 1, -1, -1);
      const QString txt = QStringLiteral("%1\n%2").arg(blk.qp).arg(blk.r.width());
      p.setPen(QColor(0, 0, 0, 200));
      p.drawText(r.translated(1, 1), Qt::AlignLeft | Qt::AlignTop, txt);
      p.setPen(QColor(0xff, 0xe0, 0x30));
      p.drawText(r, Qt::AlignLeft | Qt::AlignTop, txt);
    }
  }
  p.restore();
}

// ================================================================================================= picture canvas

PictureCanvas::PictureCanvas(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  setMouseTracking(true);
  setFocusPolicy(Qt::ClickFocus);
  setAttribute(Qt::WA_OpaquePaintEvent, true);
  setMinimumSize(160, 100);
  auto upd = [this]() { update(); };
  connect(model_, &StreamEyeModel::currentPictureChanged, this, upd);
  connect(model_, &StreamEyeModel::selectedBlockChanged, this, upd);
  connect(model_, &StreamEyeModel::overlayChanged, this, upd);
  connect(model_, &StreamEyeModel::summaryChanged, this, upd);
  connect(model_, &StreamEyeModel::cleared, this, upd);
  connect(model_, &StreamEyeModel::imageChanged, this, [this](int d) {
    if (d < 0 || d == model_->currentPicture()) update();
  });
  connect(model_, &StreamEyeModel::blocksChanged, this, [this](int d) {
    if (d < 0 || d == model_->currentPicture()) update();
  });
}

QSize PictureCanvas::pictureSize() const { return pictureSizeOf(model_, model_->currentPicture()); }

double PictureCanvas::effectiveScale() const {
  const QSize ps = pictureSize();
  if (ps.isEmpty()) return 1.0;
  if (zoom_ > 0) return zoom_;
  return qMax(0.01, qMin(double(width() - 8) / ps.width(), double(height() - 8) / ps.height()));
}

QTransform PictureCanvas::lumaToWidget() const {
  const QSize ps = pictureSize();
  const double s = effectiveScale();
  QPointF off = offset_;
  if (zoom_ <= 0) off = QPointF((width() - ps.width() * s) / 2.0, (height() - ps.height() * s) / 2.0);
  QTransform t;
  t.translate(off.x(), off.y());
  t.scale(s, s);
  return t;
}

void PictureCanvas::setZoom(double zoom) {
  const QSize ps = pictureSize();
  if (zoom > 0 && !ps.isEmpty()) {
    // keep the centre of the view fixed
    const QTransform t = lumaToWidget();
    const QPointF centreLuma = t.inverted().map(QPointF(width() / 2.0, height() / 2.0));
    zoom_ = zoom;
    offset_ = QPointF(width() / 2.0 - centreLuma.x() * zoom, height() / 2.0 - centreLuma.y() * zoom);
    clampOffset();
  } else {
    zoom_ = 0;
  }
  update();
  Q_EMIT zoomChanged(zoom_);
}

void PictureCanvas::clampOffset() {
  if (zoom_ <= 0) return;
  const QSize ps = pictureSize();
  const double w = ps.width() * zoom_, h = ps.height() * zoom_;
  if (w <= width()) offset_.setX((width() - w) / 2.0);
  else offset_.setX(qBound(width() - w - 20, offset_.x(), 20.0));
  if (h <= height()) offset_.setY((height() - h) / 2.0);
  else offset_.setY(qBound(height() - h - 20, offset_.y(), 20.0));
}

void PictureCanvas::resizeEvent(QResizeEvent* e) {
  QWidget::resizeEvent(e);
  clampOffset();
}

void PictureCanvas::paintEvent(QPaintEvent*) {
  QPainter p(this);
  const ThemeManager& th = ThemeManager::instance();
  p.fillRect(rect(), th.isDark() ? QColor(0x10, 0x12, 0x16) : QColor(0x50, 0x54, 0x5a));
  const int d = model_->currentPicture();
  const QSize ps = pictureSize();
  if (d < 0 || ps.isEmpty()) {
    p.setPen(QColor(0xc0, 0xc4, 0xcc));
    p.drawText(rect(), Qt::AlignCenter, tr("Open an elementary stream or container file (File > Open)"));
    return;
  }
  const QTransform t = lumaToWidget();
  const QRectF picRect = t.mapRect(QRectF(QPointF(0, 0), QSizeF(ps)));
  const QRectF visibleLuma = t.inverted().mapRect(QRectF(rect())).intersected(QRectF(QPointF(0, 0), QSizeF(ps)));
  const QImage img = model_->image(d);
  if (!img.isNull()) {
    const double sx = double(img.width()) / ps.width(), sy = double(img.height()) / ps.height();
    const QRectF src(visibleLuma.left() * sx, visibleLuma.top() * sy, visibleLuma.width() * sx, visibleLuma.height() * sy);
    p.setRenderHint(QPainter::SmoothPixmapTransform, effectiveScale() * sx < 2.0);
    p.drawImage(t.mapRect(visibleLuma), img, src);
  } else {
    p.fillRect(picRect, QColor(0x30, 0x34, 0x3a));
    p.setPen(QColor(0xb0, 0xb4, 0xbc));
    p.drawText(picRect, Qt::AlignCenter, model_->progress() >= 0 ? tr("decoding...") : tr("picture not decoded"));
  }
  std::shared_ptr<const PictureBlocks> blocks = model_->blocks(d);
  if (blocks) OverlayPainter::paint(p, *blocks, model_->overlay(), t, visibleLuma, false);
  // selection
  const QPoint sel = model_->selectedBlock();
  if (sel.x() >= 0) {
    QRect cuRect(sel, QSize(1, 1));
    if (blocks) {
      const int cu = blocks->cuIndexAt(sel);
      if (cu >= 0) cuRect = blocks->cus[cu].r;
      QPen ctuPen(QColor(255, 255, 255, 200), 1, Qt::DashLine);
      p.setPen(ctuPen);
      p.drawRect(t.mapRect(QRectF(blocks->ctuRect(sel))));
    }
    const QRectF r = t.mapRect(QRectF(cuRect)).adjusted(-1, -1, 1, 1);
    p.setPen(QPen(Qt::black, 3));
    p.drawRect(r);
    p.setPen(QPen(QColor(0xff, 0xff, 0xff), 1.5));
    p.drawRect(r);
  }
  // info label
  if (const PictureEntry* e = model_->picture(d)) {
    QFont f = font();
    f.setPixelSize(11);
    p.setFont(f);
    QString txt = QStringLiteral("Strm %1  Disp %2  %3  poc %4  x%5").arg(e->decodeIndex).arg(e->displayIndex).arg(pictureTypeName(*e)).arg(e->poc).arg(effectiveScale(), 0, 'f', 2);
    if (model_->isDemo()) txt += tr("  [demo data]");
    if (blocks && blocks->source.size()) txt += QStringLiteral("  |  ") + blocks->source;
    const QRect labelRect(6, 6, p.fontMetrics().horizontalAdvance(txt) + 12, p.fontMetrics().height() + 6);
    p.fillRect(labelRect, QColor(0, 0, 0, 150));
    p.setPen(QColor(0xf0, 0xf0, 0xf0));
    p.drawText(labelRect, Qt::AlignCenter, txt);
  }
}

void PictureCanvas::mousePressEvent(QMouseEvent* e) {
  pressed_ = true;
  dragging_ = false;
  pressPos_ = compat::pos(e).toPoint();
  if (zoom_ <= 0) {
    const QTransform t = lumaToWidget();
    pressOffset_ = QPointF(t.dx(), t.dy());
  } else {
    pressOffset_ = offset_;
  }
  if (e->button() != Qt::LeftButton) dragging_ = true;
}

void PictureCanvas::mouseMoveEvent(QMouseEvent* e) {
  if (!pressed_) return;
  const QPoint pos = compat::pos(e).toPoint();
  if (!dragging_ && (pos - pressPos_).manhattanLength() > 4) dragging_ = true;
  if (!dragging_) return;
  if (zoom_ <= 0) {
    zoom_ = effectiveScale();
    Q_EMIT zoomChanged(zoom_);
  }
  offset_ = pressOffset_ + QPointF(pos - pressPos_);
  clampOffset();
  setCursor(Qt::ClosedHandCursor);
  update();
}

void PictureCanvas::mouseReleaseEvent(QMouseEvent* e) {
  if (pressed_ && !dragging_ && e->button() == Qt::LeftButton) {
    const QPointF luma = lumaToWidget().inverted().map(compat::pos(e));
    const QSize ps = pictureSize();
    if (luma.x() >= 0 && luma.y() >= 0 && luma.x() < ps.width() && luma.y() < ps.height())
      model_->setSelectedBlock(QPoint(int(luma.x()), int(luma.y())));
  }
  pressed_ = false;
  dragging_ = false;
  unsetCursor();
}

void PictureCanvas::mouseDoubleClickEvent(QMouseEvent*) { setZoom(zoom_ > 0 ? 0.0 : 1.0); }

void PictureCanvas::wheelEvent(QWheelEvent* e) {
  const QSize ps = pictureSize();
  if (ps.isEmpty()) return;
  const double s = effectiveScale();
  const double factor = e->angleDelta().y() > 0 ? 1.25 : 0.8;
  const double ns = qBound(0.05, s * factor, 16.0);
  const QPointF cursor = compat::pos(e);
  const QTransform t = lumaToWidget();
  const QPointF off(t.dx(), t.dy());
  offset_ = cursor - (cursor - off) * (ns / s);
  zoom_ = ns;
  clampOffset();
  update();
  Q_EMIT zoomChanged(zoom_);
  e->accept();
}

// ================================================================================================= picture view

PictureView::PictureView(StreamEyeModel* model, QWidget* parent) : QWidget(parent) {
  auto* l = new QVBoxLayout(this);
  l->setContentsMargins(0, 0, 0, 0);
  l->setSpacing(0);
  tabs_ = new QTabBar(this);
  tabs_->setDocumentMode(true);
  tabs_->setExpanding(false);
  tabs_->addTab(tr("Decoded"));
  tabs_->addTab(tr("Predicted"));
  tabs_->addTab(tr("Unfiltered"));
  tabs_->addTab(tr("Residual"));
  tabs_->setTabToolTip(0, tr("Decoded (reconstructed, in-loop filtered) picture"));
  const QString na = tr("Not available: the %1 picture needs decoder internals (prediction / reconstruction buffers) that the decoder does not export.");
  tabs_->setTabToolTip(1, na.arg(tr("predicted")));
  tabs_->setTabToolTip(2, na.arg(tr("unfiltered (before deblocking / SAO)")));
  tabs_->setTabToolTip(3, na.arg(tr("residual")));
  for (int i = 1; i < 4; ++i) tabs_->setTabEnabled(i, false);
  l->addWidget(tabs_);
  canvas_ = new PictureCanvas(model, this);
  l->addWidget(canvas_, 1);
}

// ================================================================================================= block presenter

BlockCanvas::BlockCanvas(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  setMinimumSize(120, 120);
  setAttribute(Qt::WA_OpaquePaintEvent, true);
  auto upd = [this]() { update(); };
  connect(model_, &StreamEyeModel::currentPictureChanged, this, upd);
  connect(model_, &StreamEyeModel::selectedBlockChanged, this, upd);
  connect(model_, &StreamEyeModel::overlayChanged, this, upd);
  connect(model_, &StreamEyeModel::cleared, this, upd);
  connect(model_, &StreamEyeModel::imageChanged, this, [this](int d) {
    if (d < 0 || d == model_->currentPicture()) update();
  });
  connect(model_, &StreamEyeModel::blocksChanged, this, [this](int d) {
    if (d < 0 || d == model_->currentPicture()) update();
  });
}

QRect BlockCanvas::region() const {
  const int d = model_->currentPicture();
  const QSize ps = pictureSizeOf(model_, d);
  const QPoint sel = model_->selectedBlock();
  if (d < 0 || ps.isEmpty() || sel.x() < 0) return QRect();
  QRect r;
  if (std::shared_ptr<const PictureBlocks> b = model_->blocks(d)) {
    r = b->ctuRect(sel);
    if (b->macroblocks) r = QRect(r.x() - 16, r.y() - 16, 48, 48);   // MB with its neighbours
  } else {
    r = QRect(sel.x() / 64 * 64, sel.y() / 64 * 64, 64, 64);
  }
  return r.intersected(QRect(QPoint(0, 0), ps));
}

QTransform BlockCanvas::transform(const QRect& region) const {
  double s = magnification_;
  if (s <= 0) s = qMax(0.1, qMin(double(width() - 8) / region.width(), double(height() - 8) / region.height()));
  QTransform t;
  t.translate((width() - region.width() * s) / 2.0, (height() - region.height() * s) / 2.0);
  t.scale(s, s);
  t.translate(-region.x(), -region.y());
  return t;
}

void BlockCanvas::paintEvent(QPaintEvent*) {
  QPainter p(this);
  const ThemeManager& th = ThemeManager::instance();
  p.fillRect(rect(), th.isDark() ? QColor(0x10, 0x12, 0x16) : QColor(0x50, 0x54, 0x5a));
  const QRect reg = region();
  const int d = model_->currentPicture();
  if (reg.isEmpty()) {
    p.setPen(QColor(0xc0, 0xc4, 0xcc));
    p.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, tr("Click a block in the picture"));
    return;
  }
  const QTransform t = transform(reg);
  p.setClipRect(t.mapRect(QRectF(reg)).adjusted(-1, -1, 1, 1));
  const QSize ps = pictureSizeOf(model_, d);
  const QImage img = model_->image(d);
  if (!img.isNull()) {
    const double sx = double(img.width()) / ps.width(), sy = double(img.height()) / ps.height();
    p.setRenderHint(QPainter::SmoothPixmapTransform, false);
    p.drawImage(t.mapRect(QRectF(reg)), img, QRectF(reg.x() * sx, reg.y() * sy, reg.width() * sx, reg.height() * sy));
  }
  std::shared_ptr<const PictureBlocks> b = model_->blocks(d);
  if (b) {
    OverlayOptions o = model_->overlay();
    o.cuGrid = grid_;
    o.tuGrid = grid_ && o.tuGrid;
    o.ctuGrid = true;
    OverlayPainter::paint(p, *b, o, t, QRectF(reg), numbers_ && o.numbers);
    const int cu = b->cuIndexAt(model_->selectedBlock());
    if (cu >= 0) {
      p.setPen(QPen(QColor(0xff, 0xff, 0xff), 2));
      p.setBrush(Qt::NoBrush);
      p.drawRect(t.mapRect(QRectF(b->cus[cu].r)));
    }
  }
  p.setClipping(false);
  QFont f = font();
  f.setPixelSize(10);
  p.setFont(f);
  const QString label = QStringLiteral("%1x%2 @ %3,%4").arg(reg.width()).arg(reg.height()).arg(reg.x()).arg(reg.y());
  p.fillRect(QRect(2, height() - 16, p.fontMetrics().horizontalAdvance(label) + 8, 14), QColor(0, 0, 0, 150));
  p.setPen(QColor(0xf0, 0xf0, 0xf0));
  p.drawText(QRect(6, height() - 16, width(), 14), Qt::AlignLeft | Qt::AlignVCenter, label);
}

void BlockCanvas::mousePressEvent(QMouseEvent* e) {
  const QRect reg = region();
  if (reg.isEmpty()) return;
  const QPointF luma = transform(reg).inverted().map(compat::pos(e));
  if (QRectF(reg).contains(luma)) model_->setSelectedBlock(QPoint(int(luma.x()), int(luma.y())));
}

BlockPresenter::BlockPresenter(StreamEyeModel* model, QWidget* parent) : QWidget(parent) {
  auto* l = new QVBoxLayout(this);
  l->setContentsMargins(0, 0, 0, 0);
  l->setSpacing(2);
  auto* bar = new QHBoxLayout;
  bar->setContentsMargins(4, 2, 4, 0);
  auto* source = new QComboBox(this);
  source->addItems({tr("Decoded"), tr("Predicted"), tr("Residual")});
  if (auto* sm = qobject_cast<QStandardItemModel*>(source->model())) {
    for (int i = 1; i < 3; ++i) {
      if (QStandardItem* it = sm->item(i)) {
        it->setEnabled(false);
        it->setToolTip(tr("Not available: needs decoder internals"));
      }
    }
  }
  auto* zoom = new QComboBox(this);
  zoom->addItem(tr("Auto"), 0);
  for (int z : {2, 4, 8, 16}) zoom->addItem(QStringLiteral("x%1").arg(z), z);
  auto* grid = new QToolButton(this);
  grid->setIcon(seIcon(QStringLiteral("grid")));
  grid->setToolTip(tr("Sub-block grid"));
  grid->setCheckable(true);
  grid->setChecked(true);
  grid->setAutoRaise(true);
  auto* numbers = new QToolButton(this);
  numbers->setIcon(seIcon(QStringLiteral("numbers")));
  numbers->setToolTip(tr("QP / size numbers"));
  numbers->setCheckable(true);
  numbers->setChecked(true);
  numbers->setAutoRaise(true);
  bar->addWidget(source);
  bar->addWidget(zoom);
  bar->addWidget(grid);
  bar->addWidget(numbers);
  bar->addStretch(1);
  l->addLayout(bar);
  canvas_ = new BlockCanvas(model, this);
  l->addWidget(canvas_, 1);
  connect(zoom, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, zoom](int) { canvas_->setMagnification(zoom->currentData().toInt()); });
  connect(grid, &QToolButton::toggled, canvas_, &BlockCanvas::setShowGrid);
  connect(numbers, &QToolButton::toggled, canvas_, &BlockCanvas::setShowNumbers);
}

// ================================================================================================= block info

BlockInfoPanel::BlockInfoPanel(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* l = new QVBoxLayout(this);
  l->setContentsMargins(0, 0, 0, 0);
  l->setSpacing(2);
  header_ = new QLabel(this);
  header_->setContentsMargins(6, 2, 6, 0);
  makeClippingLabel(header_);
  l->addWidget(header_);
  tree_ = new QTreeWidget(this);
  tree_->setColumnCount(2);
  tree_->setHeaderLabels({tr("name"), tr("value")});
  tree_->setUniformRowHeights(true);
  tree_->setAlternatingRowColors(true);
  tree_->setIndentation(12);
  tree_->setColumnWidth(0, 170);
  l->addWidget(tree_, 1);
  timer_ = new QTimer(this);
  timer_->setSingleShot(true);
  timer_->setInterval(25);
  connect(timer_, &QTimer::timeout, this, &BlockInfoPanel::refresh);
  connect(model_, &StreamEyeModel::selectedBlockChanged, timer_, QOverload<>::of(&QTimer::start));
  connect(model_, &StreamEyeModel::currentPictureChanged, timer_, QOverload<>::of(&QTimer::start));
  connect(model_, &StreamEyeModel::cleared, timer_, QOverload<>::of(&QTimer::start));
  connect(model_, &StreamEyeModel::blocksChanged, this, [this](int d) {
    if (d < 0 || d == model_->currentPicture()) timer_->start();
  });
}

void BlockInfoPanel::refresh() {
  const int d = model_->currentPicture();
  const QPoint sel = model_->selectedBlock();
  if (d < 0 || sel.x() < 0) {
    tree_->clear();
    header_->setText(tr("No block selected"));
    return;
  }
  std::shared_ptr<const PictureBlocks> b = model_->blocks(d);
  header_->setText(b ? QStringLiteral("%1  -  Strm %2, %3x%4").arg(b->codec).arg(d).arg(sel.x()).arg(sel.y())
                     : tr("Strm %1: no block level data").arg(d));
  fillTree(tree_, model_->blockInfo(d, sel), 4);
}

}  // namespace mats::gui::se
