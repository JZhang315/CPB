// ChannelProcessor: one input (URL or file) analysed on one worker thread.
//
//   mats_net InputSource (UDP/RTP/SRT/HLS/DASH/file ...)  ->  mats::ts::TsAnalyzer (live mode for network inputs)
//     -> PES callback for the selected services' video/audio PIDs
//        -> mats::media::VideoDecoder (raw ES, skip_frame/skip_loop_filter/lowres depending on the DecodeMode)
//           -> scale to tile size -> BlackFrameDetector / FreezeFrameDetector / AspectDetector -> picture (QImage)
//           -> mats::quality::noReferenceScores on the native frame about once per second (when requested)
//        -> mats::media::AudioDecoder -> peak levels (10 Hz), SilenceDetector (primary audio), LoudnessMeter (per PID)
//     -> 1 Hz: services (PAT/PMT/SDT), EIT now/next, flags, ETR 290 status, QoS, service/PID loss, CC, scrambling
//
// Results leave the worker as Qt signals; receivers live on the GUI thread, so the connections are queued.
// Several GUI modules may use the same input at the same time (one UDP port can only be read once): every
// module is an "owner" with its own requirements (decode mode per service, VQ, all audio PIDs, event sinks); the
// processor applies the union. Instances are shared through ChannelHub.
//
// CPU budget (see docs/FEATURES.md, "GUI engine"): one TS reader per input whatever the number of services, decoders only
// for services somebody looks at, KeyFrames mode for thumbnails, Reduced mode for wall tiles, Full only for a soloed tile.
//
// File inputs are played in real time and looped (demo / playout check): MPEG-TS files through FileSource
// (pcr=1 pacing, loop=1), other containers (MP4, MKV, ...) through FfmpegSource remuxing with PCR pacing and
// re-opening done here. Every loop restarts the TS analysis (the loop point would otherwise show CC/PCR errors).
#pragma once
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "engine/EngineTypes.h"
#include "mats/core/Event.h"

namespace mats::gui::engine {

class ChannelProcessor : public QObject {
  Q_OBJECT
 public:
  using OwnerId = quintptr;

  explicit ChannelProcessor(const QString& url, QObject* parent = nullptr);
  ~ChannelProcessor() override;  // stops and joins the worker

  QString url() const { return url_; }
  bool isFileInput() const { return file_; }

  void start();
  void stop();  // blocks until the worker has ended (bounded by the read timeout, ~100 ms)
  bool isRunning() const { return thread_ != nullptr; }

  // ---- owner requirements (thread-safe, applied by the worker within ~100 ms)
  void setServiceDecode(OwnerId owner, int serviceId, DecodeMode mode);  // serviceId -1 = all services
  void clearServiceDecode(OwnerId owner);
  void setVideoQuality(OwnerId owner, bool enabled);  // no-reference VQ about once per second per decoded service
  void setAllAudioPids(OwnerId owner, bool enabled);  // decode every audio PID (loudness per PID) instead of the first
  void setPictureSize(OwnerId owner, int serviceId, QSize maxSize);  // largest request wins; default 480x270
  void addEventSink(OwnerId owner, mats::EventSink* sink);  // receives analyzer/source/detector events (worker thread)
  void removeOwner(OwnerId owner);
  bool hasOwners() const;
  // Detection thresholds: serviceId -1 = default for all services. Last writer wins (shared by all owners).
  void setDetection(int serviceId, const DetectionConfig& config);
  void clearDetection(int serviceId);

  // ---- last known state (thread-safe copies)
  QVector<ServiceDesc> services() const;
  QString state() const;

 signals:
  void stateChanged(const QString& state, const QString& detail);
  void servicesChanged(const QVector<mats::gui::engine::ServiceDesc>& services);
  void picture(int serviceId, const QImage& image);
  void audioLevels(int serviceId, const QVector<float>& levelsDb);
  void alarmChanged(int serviceId, const QString& code, bool active, const QString& message);
  void serviceStatus(const QVector<mats::gui::engine::ServiceStatus>& status);
  void etr290(const QVector<mats::gui::engine::EtrCheck>& checks);
  void qos(const mats::gui::engine::QosInfo& qos);
  void videoQuality(const mats::gui::engine::VqInfo& vq);
  void loudness(const mats::gui::engine::LoudnessInfo& loudness);
  // Teletext page 100 (25 rows, Level 1 spacing attributes kept as control characters < 0x20) and the current
  // teletext subtitle lines of a service (only when mats_ts provides the teletext decoder). Sent on change.
  void teletext(int serviceId, const QStringList& rows, const QStringList& subtitleLines);

 private:
  struct Worker;
  friend struct Worker;
  struct Requirements {
    std::map<int, DecodeMode> decode;  // serviceId (-1 = all) -> mode
    bool vq = false;
    bool allAudio = false;
    std::map<int, QSize> pictureSize;
  };
  // Snapshot of the merged requirements for the worker.
  struct Merged {
    std::map<int, DecodeMode> decode;
    DecodeMode allServices = DecodeMode::Off;
    bool vq = false;
    bool allAudio = false;
    std::map<int, QSize> pictureSize;
    QSize defaultPicture{480, 270};
    std::map<int, DetectionConfig> detection;  // -1 = default
  };
  Merged merged() const;
  void bumpConfig() { configGeneration_.fetch_add(1); }
  void setState(const QString& state, const QString& detail);
  void setServices(const QVector<ServiceDesc>& services);
  void fanout(const mats::Event& e);  // worker thread -> owner sinks

  QString url_;
  bool file_ = false;
  mutable QMutex mutex_;
  std::map<OwnerId, Requirements> owners_;
  std::map<int, DetectionConfig> detection_;
  QVector<ServiceDesc> services_;
  QString state_;
  std::mutex sinkMutex_;
  std::map<OwnerId, std::vector<mats::EventSink*>> sinks_;
  std::atomic<int> configGeneration_{1};
  std::atomic<bool> stop_{false};
  std::unique_ptr<std::thread> thread_;
  std::unique_ptr<Worker> worker_;
};

}  // namespace mats::gui::engine
