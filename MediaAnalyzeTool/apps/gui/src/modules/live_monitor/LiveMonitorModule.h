// Live Monitor: live network inputs (UDP / RTP / SRT / HLS / DASH / RTMP / NDI / T2-MI) with QoS (bitrate, IAT jitter,
// RTP loss, MDI DF:MLR per RFC 4445), QoE (MOS estimate, startup, stalls, variant switches) and a network-wide table.
//
// Start runs LiveRuntime (engine::ChannelProcessor per URL: mats_net InputSource QoS, MDI, protocol statistics) which
// feeds updateQos()/setQoe()/setProtocolJson()/setThumbnail(). The labelled simulation is only used when the GUI is
// built without mats_net / mats_ts.
#pragma once
#include <QImage>
#include <QVector>

#include "app/ModuleWidget.h"

class QLabel;
class QTabWidget;
class QTimer;
class QFormLayout;

namespace mats::gui {

class PlotWidget;
class TableWidgetBase;
class JsonTreeView;
class LiveRuntime;
class VideoView;

class LiveMonitorModule : public ModuleWidget {
  Q_OBJECT
 public:
  struct QosSample {
    double bitrateBps = 0;
    double jitterMs = 0;      // RFC 3550 interarrival jitter (or IAT jitter for plain UDP)
    double lossPercent = 0;   // packets lost / expected over the last interval
    qint64 packets = 0, lost = 0;
    double mdiDfMs = 0;       // MDI delay factor
    double mdiMlr = 0;        // MDI media loss rate (packets/s)
  };
  struct QoeInfo {
    double mos = -1;            // 1..5, < 0 unknown
    double startupMs = -1;
    int stalls = 0;
    double rebufferRatio = 0;   // 0..1
    QString variant;            // current HLS/DASH variant ("1920x1080 6.0 Mbit/s")
    int variantSwitches = 0;
    QString state;              // "playing", "buffering", "no signal"...
  };

  explicit LiveMonitorModule(QWidget* parent = nullptr);

  QString moduleId() const override { return QStringLiteral("live_monitor"); }
  QString title() const override { return tr("Live Monitor"); }
  QString description() const override;
  bool openSource(const QString& pathOrUrl, QString* error = nullptr) override;  // adds a live input
  QList<QAction*> toolbarActions() const override;
  QJsonObject saveState() const override;
  void restoreState(const QJsonObject& state) override;
  QString reportFileFilter() const override;
  bool exportReport(const QString& path, QString* error = nullptr) override;
  void selfTest() override;

  // ---- configuration ----
  int addInput(const QString& name, const QString& url);
  void removeInput(int index);
  void clearInputs();
  int inputCount() const { return inputs_.size(); }
  QString inputUrl(int index) const;
  static QString protocolOf(const QString& url);  // "UDP", "RTP", "SRT", "HLS", "DASH", "RTMP", "NDI", "T2-MI", "File"

  // ---- data entry points (called by the input engine) ----
  void updateQos(int input, double timeSec, const QosSample& sample);
  void setQoe(int input, const QoeInfo& qoe);
  void setProtocolJson(int input, const mats::Json& json);  // RTP/SRT statistics, HLS playlist, T2-MI PLPs ...
  void setThumbnail(int input, const QImage& image);
  void setInputState(int input, const QString& state);
  void setRunning(bool running);
  void startInputs() { onStart(); }  // same as the Start action

 signals:
  void startRequested(const QStringList& urls);
  void stopRequested();

 private:
  struct Input {
    QString name, url, state;
    QosSample last;
    QoeInfo qoe;
    mats::Json protocol;
    QImage thumbnail;
    QVector<QPointF> bitrate, jitter, loss, df, mlr;
  };
  void buildUi();
  void refreshRow(int input);
  void showInput(int input);
  int selectedInput() const;
  void onStart();
  void simulateStep();
  static void appendBounded(QVector<QPointF>& v, double x, double y);

  QVector<Input> inputs_;
  LiveRuntime* runtime_ = nullptr;
  bool running_ = false;
  QTimer* simTimer_ = nullptr;
  int simTick_ = 0;

  TableWidgetBase* table_ = nullptr;
  QTabWidget* tabs_ = nullptr;
  QLabel* kpi_[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
  PlotWidget* bitratePlot_ = nullptr;
  PlotWidget* jitterPlot_ = nullptr;
  PlotWidget* lossPlot_ = nullptr;
  PlotWidget* mdiPlot_ = nullptr;
  int sBitrate_ = -1, sJitter_ = -1, sLoss_ = -1, sDf_ = -1, sMlr_ = -1;
  QFormLayout* qoeForm_ = nullptr;
  QLabel* qoeLabels_[7] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
  VideoView* thumb_ = nullptr;
  JsonTreeView* protocolView_ = nullptr;

  QAction* startAction_ = nullptr;
  QAction* stopAction_ = nullptr;
  QAction* addAction_ = nullptr;
  QAction* removeAction_ = nullptr;
};

}  // namespace mats::gui
