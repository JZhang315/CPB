// Stream Compare: N encoded streams side by side on a synchronised time axis.
//
//   * one chart per stream (stacked, scrollable) with a header line (path + codec / profile / chroma / resolution /
//     fps), selectable series: bit allocation, instant bitrate, luminance, movement, luminance & movement, sizes
//     (frame-size bars by picture type), QP; synchronised zoom / pan and cursor
//   * bitstream statistics from mats::codec::VideoEsAnalyzer (raw ES natively, containers through mats_media
//     demux); luminance / movement from mats::quality::ContentAnalyzer on frames decoded with mats_media - both run
//     on worker threads, per stream
//   * left docks: Stream (info incl. "ePSNR (estimate)" from the average QP, Frame at the cursor) and Headers
//     (VideoEsAnalyzer::headersJson syntax tree of the selected stream)
//   * JSON / CSV export
#pragma once
#include <QJsonObject>
#include <QVector>
#include <atomic>
#include <memory>

#include "app/ModuleWidget.h"
#include "modules/stream_compare/model/ScStream.h"
#include "modules/vq_estimator/model/VqAsync.h"

class QAction;
class QLabel;
class QMainWindow;
class QProgressBar;
class QScrollArea;
class QTabWidget;
class QToolBar;
class QVBoxLayout;

namespace mats::gui {

class JsonTreeView;
class VqFrameChart;
class VqStreamInfoTree;

class StreamCompareModule : public ModuleWidget {
  Q_OBJECT
 public:
  explicit StreamCompareModule(QWidget* parent = nullptr);
  ~StreamCompareModule() override;

  QString moduleId() const override { return QStringLiteral("stream_compare"); }
  QString title() const override { return tr("Stream Compare"); }
  QString description() const override;
  bool openSource(const QString& pathOrUrl, QString* error = nullptr) override;  // adds a stream
  void closeSource() override;                                                   // removes every stream
  bool acceptsSource(const QString& pathOrUrl) const override;
  QList<QAction*> toolbarActions() const override;
  QJsonObject saveState() const override;
  void restoreState(const QJsonObject& state) override;
  QString reportFileFilter() const override;
  bool exportReport(const QString& path, QString* error = nullptr) override;
  void selfTest() override;

  // ---- API
  int addStream(const QString& path);  // returns the stream id
  void removeStream(int id);
  void clearStreams();
  int streamCount() const { return int(streams_.size()); }
  const sc::StreamData* stream(int id) const;
  void selectStream(int id);
  int selectedStream() const { return selected_; }
  void setSeriesVisible(sc::Series s, bool visible);
  bool isSeriesVisible(sc::Series s) const;
  void setCursorTime(double seconds);
  double cursorTime() const { return cursor_; }

 private:
  struct Entry {
    std::shared_ptr<sc::StreamData> data;
    VqFrameChart* chart = nullptr;
    std::shared_ptr<std::atomic<bool>> cancel;
  };
  void buildWorkspace();
  void buildToolBar();
  Entry* entry(int id);
  const Entry* entry(int id) const;
  int insertStream(std::shared_ptr<sc::StreamData> streamData, bool analyse);
  void startAnalysis(Entry& e);
  void startContent(int id);
  void rebuildChart(Entry& e);
  void rebuildAllCharts();
  void syncTimeRange();
  void refreshInfo();
  void refreshFrameInfo();
  void updatePlaceholder();
  void updateBusy();
  void stepFrame(int delta);
  bool writeCsv(const QString& path, QString* error) const;
  bool writeJson(const QString& path, QString* error) const;

  QVector<Entry> streams_;
  int nextId_ = 1;
  int selected_ = -1;
  double cursor_ = 0.0;
  double view0_ = 0, view1_ = 0;
  unsigned seriesMask_ = 0;
  bool busy_ = false;
  vq::AsyncTracker async_{this};

  QMainWindow* workspace_ = nullptr;
  QToolBar* toolbar_ = nullptr;
  QScrollArea* scroll_ = nullptr;
  QWidget* chartHost_ = nullptr;
  QVBoxLayout* chartLayout_ = nullptr;
  QLabel* placeholder_ = nullptr;
  QTabWidget* infoTabs_ = nullptr;
  VqStreamInfoTree* streamInfo_ = nullptr;
  VqStreamInfoTree* frameInfo_ = nullptr;
  JsonTreeView* headers_ = nullptr;
  QProgressBar* progress_ = nullptr;
  QLabel* statusCursor_ = nullptr;
  QAction* addAction_ = nullptr;
  QAction* removeAction_ = nullptr;
  QAction* clearAction_ = nullptr;
  QAction* exportAction_ = nullptr;
  QAction* barsAction_ = nullptr;
  QAction* seriesActions_[sc::kSeriesCount] = {};
};

}  // namespace mats::gui
