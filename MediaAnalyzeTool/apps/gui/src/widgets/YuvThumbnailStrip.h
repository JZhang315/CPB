// Horizontal navigation strip of frame thumbnails (YUV Viewer "Navigation" panel). Virtualised: only the visible
// cells are painted and thumbnails are generated lazily on worker threads (QtConcurrent, at most two jobs in
// flight, visible frames first) through a caller supplied provider, then kept in an LRU cache. The current frame
// is highlighted and kept visible; clicking a cell emits frameActivated().
#pragma once
#include <QAbstractScrollArea>
#include <QHash>
#include <QImage>
#include <QList>
#include <QSet>
#include <functional>

template <typename T>
class QFutureWatcher;

namespace mats::gui {

class YuvThumbnailStrip : public QAbstractScrollArea {
  Q_OBJECT
 public:
  // Called on a worker thread: returns frame `index` scaled to fit maxW x maxH (null image on failure).
  using Provider = std::function<QImage(int index, int maxW, int maxH)>;

  explicit YuvThumbnailStrip(QWidget* parent = nullptr);
  ~YuvThumbnailStrip() override;

  void setSource(int frameCount, Provider provider, double aspect);
  void clear();
  void setCurrent(int index);
  int current() const { return current_; }
  int frameCount() const { return count_; }
  int cachedCount() const { return int(cache_.size()); }
  void setCacheLimit(int thumbnails) { cacheLimit_ = qMax(16, thumbnails); }
  // Blocks until pending thumbnail jobs are done (tests / shutdown).
  void waitForJobs();

  QSize sizeHint() const override { return QSize(800, 96); }
  QSize minimumSizeHint() const override { return QSize(120, 60); }

 signals:
  void frameActivated(int index);

 protected:
  void paintEvent(QPaintEvent* e) override;
  void resizeEvent(QResizeEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;
  void scrollContentsBy(int dx, int dy) override;

 private:
  int cellWidth() const;
  QSize thumbSize() const;
  void updateScrollRange();
  void requestVisible();
  void startJobs();

  Provider provider_;
  int count_ = 0;
  double aspect_ = 16.0 / 9.0;
  int current_ = -1;
  int generation_ = 0;
  int cacheLimit_ = 1500;
  QHash<int, QImage> cache_;
  QList<int> cacheOrder_;
  QList<int> queue_;
  QSet<int> inFlight_;
  QList<QFutureWatcher<QImage>*> watchers_;
};

}  // namespace mats::gui
