// StreamAnalyzerController: drives the real analysis libraries for the Stream Analyzer workspace.
//
//   GUI thread                                   worker thread (std::thread, SaWorker)
//   ----------                                   -------------------------------------
//   start(config) ------------------------------> open mats::net InputSource (file / udp / rtp / srt / http ...)
//                                                 loop: read chunk -> mats::ts::TsAnalyzer::feed()
//                                                       PES (copied in the PES callback) -> VideoEsAnalyzer (GOP,
//                                                       codec info, ES index items), AudioEsAnalyzer (ES items),
//                                                       VideoDecoder (thumbnails, ~2 s), AudioDecoder +
//                                                       LoudnessMeter (selected service), TeletextDecoder
//                                                       sections -> raw cache (hex pane) + EpgModel
//                                                 every publish period: snapshot() -> SaUpdate (plain Qt structs,
//                                                       converted on the worker thread)
//   applyUpdate(SaUpdate) <------ queued -------  QMetaObject::invokeMethod(controller, lambda, QueuedConnection)
//     -> sa::AnalyzerModel setters                (at most one update in flight; later data is merged into a carry
//                                                  update so a busy GUI never blocks or floods the worker)
//
// The analyzer object (outer TS, file offsets) and its StreamIndex are shared with the GUI through analyzer()/index():
// both are internally synchronised, so the Syntax workspace queries them directly from the GUI thread.
#pragma once
#include <QHash>
#include <QImage>
#include <QObject>
#include <QString>
#include <QVector>
#include <atomic>
#include <memory>

#include "modules/stream_analyzer/model/AnalyzerModel.h"

namespace mats {
namespace ts {
class TsAnalyzer;
class StreamIndex;
}  // namespace ts
}  // namespace mats

namespace mats::gui::sa {

class SaWorker;

struct ControllerConfig {
  QString source;           // file path or URL
  int mode = 0;             // 0 raw TS, 1 DVB-T2 (T2-MI inner TS), 2 ATSC
  int inputType = 0;        // StreamAnalyzerModule::InputType (informational; the URL scheme decides)
  int timesliceMs = 1000;   // bitrate / PCR aggregation period (100 / 1000 / 10000)
  bool buildIndex = true;   // syntax index (Syntax workspace); bounded for live inputs
  bool thumbnails = true;
  bool realtimeFile = false;  // pace files by their PCR (otherwise as fast as possible)
};

struct PcrSample {
  double timeSec = 0, intervalMs = 0, accuracyNs = 0;
};

// One batch of model changes produced by the worker. Flags tell which "replace" parts are valid; list parts are
// appended.
struct SaUpdate {
  bool hasTransport = false;
  int tsId = 0, onid = 0;
  QString networkName;
  bool hasPids = false;
  QVector<PidInfo> pids;
  bool hasServices = false;
  QVector<ServiceInfo> services;
  bool hasSi = false;
  QVector<SiNode> si;
  bool hasEpg = false;
  QVector<EpgEvent> epg;
  bool hasTeletext = false;
  QVector<TeletextPage> teletext;
  bool hasAudio = false;
  QVector<AudioInfo> audio;
  QVector<BitrateSample> bitrate;
  QVector<PcrSample> pcr;
  QVector<Etr290State> etr290;
  QVector<mats::Event> events;
  QHash<int, QVector<GopPicture>> gop;  // program number -> new pictures
  QHash<int, QImage> thumbnails;        // program number -> latest thumbnail
  bool hasStatus = false;
  AnalyzerStatus status;
  double progress = -1;                 // 0..1 for files, -1 live/unknown
  double streamTimeSec = -1;
  bool finished = false;
  QString error;
  bool demoTeletext = false;            // teletext decoder not available: demo pages are shown
  bool demoEpg = false;

  void merge(SaUpdate&& later);  // `later` wins for replace parts, lists are appended
};

class StreamAnalyzerController : public QObject {
  Q_OBJECT
 public:
  explicit StreamAnalyzerController(AnalyzerModel* model, QObject* parent = nullptr);
  ~StreamAnalyzerController() override;

  // Starts a new analysis (stops a running one first). Returns false + error when the source cannot be created.
  bool start(const ControllerConfig& config, QString* error = nullptr);
  void stop();             // non-blocking request; finished() follows
  void stopAndWait();      // used on close / destruction
  void setPaused(bool paused);
  bool isRunning() const { return running_; }
  bool isPaused() const { return paused_; }
  bool isLive() const { return live_; }
  const ControllerConfig& config() const { return config_; }
  // Path of the analysed file ("" for live inputs) - used for ByteSource based details in the Syntax workspace.
  QString filePath() const { return filePath_; }

  // Selected service (audio levels / loudness are decoded for this program only). Thread-safe.
  void setSelectedService(int programNumber);
  // Recording of the raw input to `path` ("" stops). Thread-safe.
  void setRecording(const QString& path);

  // Shared analysis objects (valid after start(), kept after the analysis ended until the next start()).
  std::shared_ptr<mats::ts::TsAnalyzer> analyzer() const { return analyzer_; }
  std::shared_ptr<mats::ts::StreamIndex> index() const;
  bool hasTeletextDecoder() const;
  bool hasEpgModel() const;

 signals:
  void started();
  void finished(bool ok, const QString& message);
  void progressChanged(double fraction);       // files: 0..1
  void streamTimeChanged(double seconds);
  void updateApplied();                         // after every applied update (syntax panels refresh on this)

 private:
  void applyUpdate(std::shared_ptr<SaUpdate> u, quint64 generation);
  void onWorkerFinished(bool ok, const QString& message, quint64 generation);
  friend class SaWorker;

  AnalyzerModel* model_;
  ControllerConfig config_;
  std::unique_ptr<SaWorker> worker_;
  std::shared_ptr<mats::ts::TsAnalyzer> analyzer_;
  QString filePath_;
  bool running_ = false;
  bool paused_ = false;
  bool live_ = false;
  bool demoTeletextApplied_ = false;
  bool demoEpgApplied_ = false;
  quint64 generation_ = 0;  // stale queued updates of a previous run are ignored
};

}  // namespace mats::gui::sa
