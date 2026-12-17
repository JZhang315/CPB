// StreamEyeController: fills a se::StreamEyeModel from the real analysis libraries in a worker thread.
//
// Pipeline (one job per opened file / selected stream; cancellable, the UI thread never blocks):
//   1. Input   - raw elementary streams are read as is; containers (MP4 / MKV / TS / ...) are demuxed with mats_media and
//                the selected video stream is converted to an Annex B (or AV1 Section 5) elementary stream in memory.
//                The resulting bytes become StreamEyeModel::rawBytes() (offsets everywhere refer to them).
//   2. Analyse - mats::codec::VideoEsAnalyzer: pictures, stream statistics, headers, encoder parameters, syntax units,
//                DPB snapshots, CPB / VBV simulation, parse events. Syntax element trees are traced on demand.
//   3. Blocks  - HEVC: mats::codec::HevcBlockParser (CTU / CU / PU / TU, MVs, candidates, QP, SAO, syntax bits).
//                H.264: mats::codec::H264BlockParser (MB types, partitions, MVs, QP, CBP, intra modes, bits).
//                MPEG-2: libavcodec MV / QP export through mats::media::VideoDecoder.
//   4. Decode  - mats::media::VideoDecoder pictures (RGB preview, luma plane, thumbnail) within a memory budget.
// Results are posted to the GUI thread in batches; the model emits its change signals there.
#pragma once
#include <QObject>
#include <QString>
#include <QStringList>
#include <memory>

namespace mats::gui::se {

class StreamEyeModel;

class StreamEyeController : public QObject {
  Q_OBJECT
 public:
  explicit StreamEyeController(StreamEyeModel* model, QObject* parent = nullptr);
  ~StreamEyeController() override;

  // True when mats_codec is linked (real analysis possible).
  static bool analysisAvailable();
  static bool decodingAvailable();     // mats_media linked
  // Starts the analysis of `path` (streamIndex -1 = first video stream). Returns false for immediate errors (file
  // missing, libraries not linked); otherwise progress and results arrive asynchronously.
  bool open(const QString& path, int streamIndex = -1, QString* error = nullptr);
  void cancel();
  bool isRunning() const { return running_; }
  // Blocks until the current job has stopped (used on shutdown / tests). Returns false on timeout.
  bool waitForIdle(int timeoutMs);

 signals:
  void started();
  void progress(const QString& stage, double fraction);
  void finished(bool ok, const QString& message);

 private:
  struct Job;
  struct Impl;
  friend struct Impl;
  StreamEyeModel* model_;
  std::unique_ptr<Impl> impl_;
  quint64 generation_ = 0;
  bool running_ = false;
};

}  // namespace mats::gui::se
