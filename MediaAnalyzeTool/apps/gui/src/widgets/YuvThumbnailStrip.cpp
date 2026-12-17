#include "widgets/YuvThumbnailStrip.h"

#include <QFutureWatcher>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QWheelEvent>
#include <QtConcurrent>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"

namespace mats::gui {

namespace {
constexpr int kMaxJobs = 2;
constexpr int kCellPad = 6;
}  // namespace

YuvThumbnailStrip::YuvThumbnailStrip(QWidget* parent) : QAbstractScrollArea(parent) {
  setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  horizontalScrollBar()->setSingleStep(40);
  viewport()->setMouseTracking(true);
}

YuvThumbnailStrip::~YuvThumbnailStrip() { waitForJobs(); }

void YuvThumbnailStrip::waitForJobs() {
  for (QFutureWatcher<QImage>* w : watchers_) w->waitForFinished();
}

void YuvThumbnailStrip::setSource(int frameCount, Provider provider, double aspect) {
  ++generation_;
  provider_ = std::move(provider);
  count_ = qMax(0, frameCount);
  aspect_ = aspect > 0.05 ? aspect : 16.0 / 9.0;
  cache_.clear();
  cacheOrder_.clear();
  queue_.clear();
  current_ = qMin(current_, count_ - 1);
  updateScrollRange();
  horizontalScrollBar()->setValue(0);
  requestVisible();
  viewport()->update();
}

void YuvThumbnailStrip::clear() { setSource(0, Provider(), aspect_); }

QSize YuvThumbnailStrip::thumbSize() const {
  const int labelH = fontMetrics().height();
  const int h = qMax(16, viewport()->height() - labelH - kCellPad - 2);
  return QSize(qMax(16, int(h * aspect_ + 0.5)), h);
}

int YuvThumbnailStrip::cellWidth() const { return thumbSize().width() + kCellPad; }

void YuvThumbnailStrip::updateScrollRange() {
  const int total = count_ * cellWidth();
  horizontalScrollBar()->setRange(0, qMax(0, total - viewport()->width()));
  horizontalScrollBar()->setPageStep(viewport()->width());
}

void YuvThumbnailStrip::setCurrent(int index) {
  if (index == current_) return;
  current_ = index;
  if (index >= 0 && count_ > 0) {
    const int cw = cellWidth();
    const int x = index * cw;
    const int v = horizontalScrollBar()->value();
    if (x < v)
      horizontalScrollBar()->setValue(x - cw);
    else if (x + cw > v + viewport()->width())
      horizontalScrollBar()->setValue(x + 2 * cw - viewport()->width());
  }
  viewport()->update();
}

void YuvThumbnailStrip::requestVisible() {
  if (!provider_ || count_ <= 0) return;
  const int cw = cellWidth();
  const int first = qMax(0, horizontalScrollBar()->value() / cw);
  const int last = qMin(count_ - 1, (horizontalScrollBar()->value() + viewport()->width()) / cw + 1);
  // visible frames first (left to right), then a small look-ahead on both sides
  QList<int> wanted;
  for (int i = first; i <= last; ++i) wanted << i;
  for (int k = 1; k <= 8; ++k) {
    if (last + k < count_) wanted << last + k;
    if (first - k >= 0) wanted << first - k;
  }
  queue_.clear();
  for (int i : wanted)
    if (!cache_.contains(i) && !inFlight_.contains(i)) queue_ << i;
  startJobs();
}

void YuvThumbnailStrip::startJobs() {
  const QSize ts = thumbSize();
  while (!queue_.isEmpty() && inFlight_.size() < kMaxJobs && provider_) {
    const int index = queue_.takeFirst();
    inFlight_.insert(index);
    const Provider provider = provider_;
    const int gen = generation_;
    auto* watcher = new QFutureWatcher<QImage>(this);
    watchers_.append(watcher);
    connect(watcher, &QFutureWatcher<QImage>::finished, this, [this, watcher, index, gen]() {
      watchers_.removeOne(watcher);
      watcher->deleteLater();
      inFlight_.remove(index);
      if (gen != generation_) {
        startJobs();
        return;
      }
      const QImage img = watcher->result();
      cache_.insert(index, img.isNull() ? QImage(1, 1, QImage::Format_ARGB32) : img);
      cacheOrder_.append(index);
      while (cacheOrder_.size() > cacheLimit_) {
        const int old = cacheOrder_.takeFirst();
        if (old != current_) cache_.remove(old);
      }
      viewport()->update();
      startJobs();
    });
    const int w = ts.width(), h = ts.height();
    watcher->setFuture(QtConcurrent::run([provider, index, w, h]() { return provider(index, w, h); }));
  }
}

void YuvThumbnailStrip::paintEvent(QPaintEvent*) {
  const ThemeManager& tm = ThemeManager::instance();
  QPainter p(viewport());
  p.fillRect(viewport()->rect(), tm.background());
  if (count_ <= 0) {
    p.setPen(tm.mutedForeground());
    p.drawText(viewport()->rect(), Qt::AlignCenter, tr("No frames"));
    return;
  }
  const QSize ts = thumbSize();
  const int cw = cellWidth();
  const int off = horizontalScrollBar()->value();
  const int first = qMax(0, off / cw);
  const int last = qMin(count_ - 1, (off + viewport()->width()) / cw + 1);
  const int labelH = fontMetrics().height();
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);
  for (int i = first; i <= last; ++i) {
    const int x = i * cw - off + kCellPad / 2;
    const QRect thumbRect(x, 3, ts.width(), ts.height());
    const auto it = cache_.constFind(i);
    if (it != cache_.constEnd() && it->width() > 1) {
      const QImage& img = *it;
      const QSize s = img.size().scaled(thumbRect.size(), Qt::KeepAspectRatio);
      const QRect r(thumbRect.x() + (thumbRect.width() - s.width()) / 2, thumbRect.y() + (thumbRect.height() - s.height()) / 2, s.width(), s.height());
      p.drawImage(r, img);
    } else {
      p.fillRect(thumbRect, tm.panel());
      p.setPen(tm.grid());
      p.drawRect(thumbRect.adjusted(0, 0, -1, -1));
    }
    const bool cur = i == current_;
    p.setPen(cur ? tm.accent() : tm.mutedForeground());
    QFont f = font();
    f.setBold(cur);
    p.setFont(f);
    p.drawText(QRect(x, thumbRect.bottom() + 1, ts.width(), labelH + 2), Qt::AlignCenter, QString::number(i));
    if (cur) {
      p.setPen(QPen(tm.accent(), 3));
      p.drawRect(QRect(x - 2, 1, ts.width() + 3, ts.height() + labelH + 4));
    }
  }
  p.setFont(font());
}

void YuvThumbnailStrip::resizeEvent(QResizeEvent* e) {
  QAbstractScrollArea::resizeEvent(e);
  updateScrollRange();
  requestVisible();
}

void YuvThumbnailStrip::scrollContentsBy(int, int) {
  requestVisible();
  viewport()->update();
}

void YuvThumbnailStrip::mousePressEvent(QMouseEvent* e) {
  if (count_ <= 0) return;
  const int x = int(compat::pos(e).x()) + horizontalScrollBar()->value();
  const int index = x / cellWidth();
  if (index >= 0 && index < count_) {
    setCurrent(index);
    Q_EMIT frameActivated(index);
  }
}

void YuvThumbnailStrip::wheelEvent(QWheelEvent* e) {
  const int d = e->angleDelta().y() != 0 ? e->angleDelta().y() : e->angleDelta().x();
  horizontalScrollBar()->setValue(horizontalScrollBar()->value() - d * cellWidth() / 120);
  e->accept();
}

}  // namespace mats::gui
