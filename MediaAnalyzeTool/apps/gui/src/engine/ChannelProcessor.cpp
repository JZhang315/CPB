#include "engine/ChannelProcessor.h"

#include <QDateTime>
#include <QFileInfo>
#include <QMutexLocker>
#include <QTimeZone>
#include <QUrl>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <set>

#include "mats/core/Time.h"

#if defined(MATS_GUI_HAVE_NET) && defined(MATS_GUI_HAVE_TS)
#define MATS_ENGINE_TS 1
#include "mats/net/FfmpegSource.h"
#include "mats/net/FileSource.h"
#include "mats/net/InputSource.h"
#include "mats/ts/StreamTypes.h"
#include "mats/ts/TsAnalyzer.h"
#if __has_include("mats/ts/Teletext.h")
#include "mats/ts/Teletext.h"
#define MATS_ENGINE_TELETEXT 1
#endif
#endif
#if defined(MATS_ENGINE_TS) && defined(MATS_GUI_HAVE_MEDIA) && defined(MATS_GUI_HAVE_QC)
#define MATS_ENGINE_DECODE 1
#include "mats/media/AudioDecoder.h"
#include "mats/media/Scaler.h"
#include "mats/media/VideoDecoder.h"
#include "mats/qc/AspectDetector.h"
#include "mats/qc/BlackFrameDetector.h"
#include "mats/qc/FreezeFrameDetector.h"
#include "mats/qc/LoudnessMeter.h"
#include "mats/qc/SilenceDetector.h"
#endif
#if defined(MATS_ENGINE_DECODE) && defined(MATS_GUI_HAVE_QUALITY)
#define MATS_ENGINE_VQ 1
#include "mats/quality/Metrics.h"
#endif

namespace mats::gui::engine {

namespace {

bool looksLikeLocalFile(const QString& url) {
  const QString scheme = QUrl(url).scheme().toLower();
  // Windows drive letters ("C:/...") parse as a one-letter scheme.
  return scheme.isEmpty() || scheme == QLatin1String("file") || scheme.size() == 1;
}

}  // namespace

// ================================================================================================ owner side

ChannelProcessor::ChannelProcessor(const QString& url, QObject* parent) : QObject(parent), url_(url) {
  registerMetaTypes();
  file_ = looksLikeLocalFile(url);
  state_ = QStringLiteral("stopped");
}

ChannelProcessor::~ChannelProcessor() { stop(); }

void ChannelProcessor::setServiceDecode(OwnerId owner, int serviceId, DecodeMode mode) {
  QMutexLocker l(&mutex_);
  Requirements& r = owners_[owner];
  if (mode == DecodeMode::Off)
    r.decode.erase(serviceId);
  else
    r.decode[serviceId] = mode;
  bumpConfig();
}

void ChannelProcessor::clearServiceDecode(OwnerId owner) {
  QMutexLocker l(&mutex_);
  owners_[owner].decode.clear();
  bumpConfig();
}

void ChannelProcessor::setVideoQuality(OwnerId owner, bool enabled) {
  QMutexLocker l(&mutex_);
  owners_[owner].vq = enabled;
  bumpConfig();
}

void ChannelProcessor::setAllAudioPids(OwnerId owner, bool enabled) {
  QMutexLocker l(&mutex_);
  owners_[owner].allAudio = enabled;
  bumpConfig();
}

void ChannelProcessor::setPictureSize(OwnerId owner, int serviceId, QSize maxSize) {
  QMutexLocker l(&mutex_);
  if (maxSize.isValid())
    owners_[owner].pictureSize[serviceId] = maxSize;
  else
    owners_[owner].pictureSize.erase(serviceId);
  bumpConfig();
}

void ChannelProcessor::addEventSink(OwnerId owner, mats::EventSink* sink) {
  std::lock_guard<std::mutex> l(sinkMutex_);
  sinks_[owner].push_back(sink);
}

void ChannelProcessor::removeOwner(OwnerId owner) {
  {
    std::lock_guard<std::mutex> l(sinkMutex_);  // after this returns the worker no longer calls the owner's sinks
    sinks_.erase(owner);
  }
  QMutexLocker l(&mutex_);
  owners_.erase(owner);
  bumpConfig();
}

bool ChannelProcessor::hasOwners() const {
  QMutexLocker l(&mutex_);
  return !owners_.empty();
}

void ChannelProcessor::setDetection(int serviceId, const DetectionConfig& config) {
  QMutexLocker l(&mutex_);
  auto it = detection_.find(serviceId);
  if (it != detection_.end() && it->second == config) return;
  detection_[serviceId] = config;
  bumpConfig();
}

void ChannelProcessor::clearDetection(int serviceId) {
  QMutexLocker l(&mutex_);
  if (detection_.erase(serviceId) > 0) bumpConfig();
}

ChannelProcessor::Merged ChannelProcessor::merged() const {
  QMutexLocker l(&mutex_);
  Merged m;
  for (const auto& o : owners_) {
    for (const auto& d : o.second.decode) {
      if (d.first < 0)
        m.allServices = std::max(m.allServices, d.second);
      else
        m.decode[d.first] = std::max(m.decode[d.first], d.second);
    }
    m.vq = m.vq || o.second.vq;
    m.allAudio = m.allAudio || o.second.allAudio;
    for (const auto& p : o.second.pictureSize) {
      QSize& s = p.first < 0 ? m.defaultPicture : m.pictureSize[p.first];
      s = s.isValid() ? s.expandedTo(p.second) : p.second;
    }
  }
  m.detection = detection_;
  return m;
}

QVector<ServiceDesc> ChannelProcessor::services() const {
  QMutexLocker l(&mutex_);
  return services_;
}

QString ChannelProcessor::state() const {
  QMutexLocker l(&mutex_);
  return state_;
}

void ChannelProcessor::setState(const QString& state, const QString& detail) {
  {
    QMutexLocker l(&mutex_);
    if (state_ == state) return;
    state_ = state;
  }
  Q_EMIT stateChanged(state, detail);
}

void ChannelProcessor::setServices(const QVector<ServiceDesc>& services) {
  {
    QMutexLocker l(&mutex_);
    services_ = services;
  }
  Q_EMIT servicesChanged(services);
}

void ChannelProcessor::fanout(const mats::Event& e) {
  std::lock_guard<std::mutex> l(sinkMutex_);
  for (const auto& o : sinks_)
    for (mats::EventSink* s : o.second) s->onEvent(e);
}

// ================================================================================================ worker

#if defined(MATS_ENGINE_TS)

namespace {

constexpr int64_t kNsPerSec = 1000000000LL;
constexpr int kReadTimeoutMs = 100;

QString localPath(const QString& url) {
  const QUrl u(url);
  if (u.scheme().toLower() == QLatin1String("file")) return u.toLocalFile();
  return url;
}

int64_t monoNs() { return mats::nowMonotonicNs(); }

// Maps 90 kHz timestamps to a monotonic time line: 33-bit wrap and discontinuities (file loops, splices) are
// rebased so detectors never see time going backwards or jumping far ahead.
class ClockMapper {
 public:
  double map(int64_t pts90k, double nominalStep) {
    if (pts90k == INT64_MIN) {
      last_ += nominalStep;
      return last_;
    }
    if (!init_) {
      init_ = true;
      base_ = pts90k;
      offset_ = 0;
      last_ = 0;
      return 0;
    }
    int64_t diff = (pts90k - base_) & ((int64_t(1) << 33) - 1);
    double t = offset_ + double(diff) / 90000.0;
    if (t < last_ - 1.0 || t > last_ + 10.0) {  // discontinuity: continue the time line
      base_ = pts90k;
      offset_ = last_ + nominalStep;
      t = offset_;
    }
    if (t > last_) last_ = t;
    return t;
  }

 private:
  bool init_ = false;
  int64_t base_ = 0;
  double offset_ = 0;
  double last_ = 0;
};

#if defined(MATS_ENGINE_DECODE)
std::string decoderNameFor(const std::string& codec) {
  if (codec == "latm") return "aac_latm";
  return codec;
}

bool decodableVideo(const std::string& c) {
  return c == "h264" || c == "hevc" || c == "mpeg2video" || c == "mpeg1video" || c == "vvc" || c == "av1" || c == "mpeg4video";
}

bool decodableAudio(const std::string& c) {
  return c == "aac" || c == "latm" || c == "ac3" || c == "eac3" || c == "mp2" || c == "mp1" || c == "mp3";
}

#endif

QString eitText(const std::string& start, int durationSec, const std::string& name) {
  if (name.empty()) return QString();
  const QString title = QString::fromStdString(name);
  QDateTime t = QDateTime::fromString(QString::fromStdString(start), QStringLiteral("yyyy-MM-dd HH:mm:ss"));
  if (!t.isValid()) t = QDateTime::fromString(QString::fromStdString(start), Qt::ISODate);
  if (!t.isValid()) return title;
  t.setTimeZone(QTimeZone::utc());  // EIT times are UTC
  const QDateTime local = t.toLocalTime();
  if (durationSec <= 0) return QStringLiteral("%1 %2").arg(local.toString(QStringLiteral("HH:mm")), title);
  return QStringLiteral("%1-%2 %3").arg(local.toString(QStringLiteral("HH:mm")), local.addSecs(durationSec).toString(QStringLiteral("HH:mm")), title);
}

}  // namespace

struct ChannelProcessor::Worker {
  explicit Worker(ChannelProcessor* proc) : p(proc), fan(proc) {}

  // ---------------------------------------------------------------- event plumbing
  struct Fanout : mats::EventSink {
    explicit Fanout(ChannelProcessor* proc) : p(proc) {}
    void onEvent(const mats::Event& e) override { p->fanout(e); }
    ChannelProcessor* p;
  };

  // Receives detector events of one chain, turns *_start/*_end into alarms and forwards them.
  struct DetectorSink : mats::EventSink {
    Worker* w = nullptr;
    int serviceId = -1;
    int pid = -1;
    void onEvent(const mats::Event& in) override {
      mats::Event e = in;
      e.serviceId = serviceId;
      if (e.pid < 0) e.pid = pid;
      e.source = w->sourceName;
      static const struct {
        const char* start;
        const char* end;
        const char* alarm;
      } map[] = {{"black_frame_start", "black_frame_end", alarm::kBlack},
                 {"freeze_frame_start", "freeze_frame_end", alarm::kFreeze},
                 {"silence_start", "silence_end", alarm::kSilence},
                 {"aspect_error_start", "aspect_error_end", alarm::kAspect}};
      for (const auto& m : map) {
        if (e.code == m.start) w->setAlarm(serviceId, m.alarm, true, QString::fromStdString(e.message));
        if (e.code == m.end) w->setAlarm(serviceId, m.alarm, false, QString::fromStdString(e.message));
      }
      w->fan.onEvent(e);
    }
  };

#if defined(MATS_ENGINE_DECODE)
  struct VideoChain {
    int serviceId = -1;
    uint16_t pid = 0;
    std::string codec;
    DecodeMode mode = DecodeMode::Off;
    bool lowres = false;
    media::VideoDecoder dec;
    media::Scaler scaler, rgb;
    std::unique_ptr<qc::BlackFrameDetector> black;
    std::unique_ptr<qc::FreezeFrameDetector> freeze;
    std::unique_ptr<qc::AspectDetector> aspect;
    DetectionConfig det;
    bool detConfigured = false;
    DetectorSink sink;
    ClockMapper clock;
    QSize maxPicture{480, 270};
    int64_t lastPictureNs = 0, lastVqNs = 0;
    int64_t framesWindow = 0, windowStartNs = 0;
    double fps = 0;
    int width = 0, height = 0;
    QString aspectName;
    double videoBitrate = 0;
  };
  struct AudioChain {
    int serviceId = -1;
    uint16_t pid = 0;
    std::string codec;
    QString label, language;
    bool primary = false;
    media::AudioDecoder dec;
    std::unique_ptr<qc::SilenceDetector> silence;
    std::unique_ptr<qc::LoudnessMeter> loud;
    DetectionConfig det;
    bool detConfigured = false;
    DetectorSink sink;
    int64_t samples = 0;
    int sampleRate = 0;
    std::vector<float> peak;
    int64_t lastLevelsNs = 0, lastLoudNs = 0;
  };
  std::map<int, std::unique_ptr<VideoChain>> video;                 // serviceId
  std::map<uint16_t, std::unique_ptr<AudioChain>> audio;             // pid
#endif

  ChannelProcessor* p;
  Fanout fan;
  std::string sourceName;
  std::unique_ptr<net::InputSource> src;
  std::mutex srcMutex;  // guards `src` pointer swaps against interrupt() from the GUI thread
  bool live = false;
  bool ffmpegFile = false;
  int fileLoops = 0;
  int64_t loops = 0;
  // PCR pacing for remuxed (FfmpegSource) files
  int pacePid = -1;
  int64_t paceFirstPcr = -1, paceLastPcr = -1, paceBaseMono = 0;
  std::unique_ptr<ts::TsAnalyzer> analyzer;
  QVector<ServiceDesc> descs;
  std::map<int, ts::ServiceInfo> lastServices;
  Merged cfg;
  int cfgGen = 0;
  int64_t startMono = 0, lastDataMono = 0, lastTickMono = 0, lastStatusMono = 0, graceUntilMono = 0;
  std::map<std::pair<int, std::string>, bool> alarms;
  struct PidTrack {
    uint64_t packets = 0;
    int64_t lastChangeMono = 0;
    uint64_t cc = 0;
    int64_t lastCcMono = 0;
  };
  std::map<int, PidTrack> pidTrack;
  std::map<int, int64_t> missingSince;
  struct EtrTrack {
    uint64_t count = 0;
    int64_t lastChangeMono = 0;
  };
  std::map<std::string, EtrTrack> etrTrack;
  net::QosStats prevQos;
  bool havePrevQos = false;
  uint64_t prevCc = 0, prevPackets = 0;

  // ---------------------------------------------------------------- helpers
  void setAlarm(int serviceId, const char* code, bool active, const QString& message) {
    bool& cur = alarms[{serviceId, std::string(code)}];
    if (cur == active) return;
    cur = active;
    Q_EMIT p->alarmChanged(serviceId, QLatin1String(code), active, message);
  }

  void clearServiceAlarms(int serviceId, const std::vector<const char*>& codes) {
    for (const char* c : codes) setAlarm(serviceId, c, false, QString());
  }

  DetectionConfig detectionFor(int serviceId) const {
    auto it = cfg.detection.find(serviceId);
    if (it != cfg.detection.end()) return it->second;
    it = cfg.detection.find(-1);
    return it != cfg.detection.end() ? it->second : DetectionConfig();
  }

  DecodeMode modeFor(int serviceId) const {
    DecodeMode m = cfg.allServices;
    auto it = cfg.decode.find(serviceId);
    if (it != cfg.decode.end()) m = std::max(m, it->second);
    return m;
  }

  QSize pictureFor(int serviceId) const {
    auto it = cfg.pictureSize.find(serviceId);
    QSize s = it != cfg.pictureSize.end() ? it->second : cfg.defaultPicture;
    return s.isValid() ? s : QSize(480, 270);
  }

  bool sleepInterruptible(int ms) {
    const int64_t until = monoNs() + int64_t(ms) * 1000000;
    while (!p->stop_.load()) {
      const int64_t now = monoNs();
      if (now >= until) return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(std::min<int64_t>(20, (until - now) / 1000000 + 1)));
    }
    return false;
  }

  // ---------------------------------------------------------------- source
  bool openSource() {
    net::SourceOptions o;
    o.eventSink = &fan;
    o.sourceName = sourceName;
    o.fifoDatagrams = 8192;  // UDP/RTP: receiver thread so decoding never delays the socket
    std::string url = p->url_.toStdString();
    ffmpegFile = false;
    if (p->file_) {
      const QString path = localPath(p->url_);
      int packetSize = 0;
      {
        std::ifstream f(QFileInfo(path).absoluteFilePath().toStdString(), std::ios::binary);
        std::vector<uint8_t> head(188 * 8);
        if (f) {
          f.read(reinterpret_cast<char*>(head.data()), std::streamsize(head.size()));
          packetSize = net::FileSource::detectTsPacketSize(head.data(), size_t(f.gcount()));
        }
      }
      if (packetSize > 0) {
        o.loop = true;
        o.paceFromPcr = true;
        url = path.toStdString();
      } else {
        ffmpegFile = true;
        url = "ffmpeg://" + path.toStdString();
      }
    }
    Status st;
    std::unique_ptr<net::InputSource> s = net::SourceFactory::create(url, o, &st);
    if (!s) {
      p->setState(QStringLiteral("error"), QString::fromStdString(st.message()));
      return false;
    }
    p->setState(QStringLiteral("connecting"), QString::fromStdString(url));
    {
      std::lock_guard<std::mutex> l(srcMutex);
      src = std::move(s);
    }
    st = src->open();
    if (!st.ok()) {
      p->setState(QStringLiteral("error"), QString::fromStdString(st.message()));
      closeSource();
      return false;
    }
    live = src->isLive();
    pacePid = -1;
    paceFirstPcr = paceLastPcr = -1;
    if (auto* fs = dynamic_cast<net::FileSource*>(src.get())) fileLoops = fs->loops();
    return true;
  }

  void closeSource() {
    std::unique_ptr<net::InputSource> old;
    {
      std::lock_guard<std::mutex> l(srcMutex);
      old = std::move(src);
    }
    if (old) old->close();
  }

  void interrupt() {
    std::lock_guard<std::mutex> l(srcMutex);
    if (src) src->interrupt();
  }

  void newAnalyzer() {
    ts::TsAnalyzerOptions ao;
    ao.liveMode = live;
    ao.source = sourceName;
    ao.packetRingSize = 0;
    ao.collectOffsetSeries = false;
    ao.buildTableTrees = false;
    ao.parseEitSchedule = false;
    ao.seriesMaxSamples = 600;
    ao.maxEtr290Occurrences = 1000;
    ao.maxEventsPerSecond = 200;
#if defined(MATS_ENGINE_TELETEXT)
    ao.decodeTeletext = true;  // page 100 for the mosaic teletext tile, subtitle pages for the subtitle tile
#endif
    analyzer.reset(new ts::TsAnalyzer(ao));
    analyzer->setEventSink(&fan);
    updatePesCallback();
  }

  // PCR pacing of remuxed files (FfmpegSource reads as fast as libavformat can demux).
  void paceChunk(const net::DataChunk& c) {
    int64_t pcr = -1;
    for (size_t off = 0; off + 188 <= c.data.size(); off += 188) {
      if (c.data[off] != 0x47) continue;
      int pid = -1;
      int64_t v = 0;
      if (!net::FileSource::extractPcr(&c.data[off], 188, &pid, &v)) continue;
      if (pacePid < 0) pacePid = pid;
      if (pid == pacePid) pcr = v;
    }
    if (pcr < 0) return;
    const int64_t now = monoNs();
    if (paceFirstPcr < 0 || pcr < paceLastPcr || pcr - paceLastPcr > 27000000LL * 5) {
      paceFirstPcr = pcr;
      paceBaseMono = now;
    }
    paceLastPcr = pcr;
    const int64_t target = paceBaseMono + (pcr - paceFirstPcr) * 1000 / 27;
    if (target > now) sleepInterruptible(int((target - now) / 1000000));
  }

  void restartAfterLoop() {
    ++loops;
    graceUntilMono = monoNs() + 3 * kNsPerSec;
    pidTrack.clear();
    missingSince.clear();
    etrTrack.clear();
    analyzer->reset();
#if defined(MATS_ENGINE_DECODE)
    for (auto& v : video) v.second->dec.reset();
    for (auto& a : audio) a.second->dec.reset();
#endif
  }

  // ---------------------------------------------------------------- decoding
  void updatePesCallback() {
#if defined(MATS_ENGINE_DECODE)
    std::vector<uint16_t> pids;
    for (const auto& v : video) pids.push_back(v.second->pid);
    for (const auto& a : audio) pids.push_back(a.first);
    if (pids.empty()) {
      analyzer->setPesCallback(nullptr);
      return;
    }
    analyzer->setPesCallback([this](const ts::PesPacket& pes) { onPes(pes); }, pids);
#endif
  }

#if defined(MATS_ENGINE_DECODE)
  bool openVideo(VideoChain& v) {
    media::VideoDecoderOptions o;
    o.threads = v.mode == DecodeMode::Full ? 0 : 1;
    o.skipLoopFilter = v.mode != DecodeMode::Full;
    o.skipFrame = v.mode == DecodeMode::KeyFrames ? media::SkipFrameMode::NonKey
                                                  : (v.mode == DecodeMode::Reduced ? media::SkipFrameMode::Bidir : media::SkipFrameMode::None);
    // lowres only helps the MPEG family; it is not used when VQ is measured (blocking needs the native 8x8 grid).
    v.lowres = (v.codec == "mpeg2video" || v.codec == "mpeg1video") && v.mode != DecodeMode::Full && !cfg.vq;
    o.lowres = v.lowres ? 1 : 0;
    v.dec.close();
    Status st = v.dec.openRaw(decoderNameFor(v.codec), o);
    if (!st.ok()) {
      mats::Event e;
      e.wallTimeNs = mats::nowWallNs();
      e.source = sourceName;
      e.category = "Video";
      e.code = "video_decoder_open_failed";
      e.severity = Severity::Warning;
      e.serviceId = v.serviceId;
      e.pid = v.pid;
      e.message = "cannot open " + v.codec + " decoder: " + st.message();
      fan.onEvent(e);
      return false;
    }
    return true;
  }

  void configureVideoDetectors(VideoChain& v, const DetectionConfig& d) {
    if (v.detConfigured && d == v.det) return;
    // reconfiguring resets the detectors: a running alarm can no longer end by itself
    clearServiceAlarms(v.serviceId, {alarm::kBlack, alarm::kFreeze, alarm::kAspect});
    v.det = d;
    v.detConfigured = true;
    v.black.reset();
    v.freeze.reset();
    v.aspect.reset();
    if (d.blackEnabled) {
      qc::BlackFrameDetector::Options o;
      o.lumaThreshold = d.blackLuma;
      o.minDurationSec = d.blackSec;
      o.subsample = 2;
      v.black.reset(new qc::BlackFrameDetector(o));
      v.black->setEventSink(&v.sink, sourceName);
    }
    if (d.freezeEnabled) {
      qc::FreezeFrameDetector::Options o;
      o.madThreshold = d.freezeDiff;
      o.minDurationSec = d.freezeSec;
      o.subsample = 2;
      o.blockAverage = 2;
      o.blackLumaThreshold = d.blackLuma;
      v.freeze.reset(new qc::FreezeFrameDetector(o));
      v.freeze->setEventSink(&v.sink, sourceName);
    }
    if (d.aspectEnabled) {
      qc::AspectDetector::Options o;
      o.minDurationSec = d.aspectSec;
      o.subsample = 1;
      o.smoothingFrames = 9;
      v.aspect.reset(new qc::AspectDetector(o));
      v.aspect->setEventSink(&v.sink, sourceName);
    }
  }

  void configureAudioDetectors(AudioChain& a, const DetectionConfig& d) {
    const bool wantLoud = cfg.allAudio;
    if (wantLoud && !a.loud) a.loud.reset(new qc::LoudnessMeter());
    if (!wantLoud) a.loud.reset();
    if (a.detConfigured && d == a.det) return;
    clearServiceAlarms(a.serviceId, {alarm::kSilence});
    a.det = d;
    a.detConfigured = true;
    a.silence.reset();
    if (a.primary && d.silenceEnabled) {
      qc::SilenceDetector::Options o;
      o.thresholdDbfs = d.silenceDbfs;
      o.minDurationSec = d.silenceSec;
      a.silence.reset(new qc::SilenceDetector(o));
      a.silence->setEventSink(&a.sink, sourceName);
    }
  }

  // Creates / updates / removes decoder chains after a service or requirement change.
  void syncChains() {
    bool changed = false;
    std::set<int> wantVideo;
    std::set<uint16_t> wantAudio;
    for (const ServiceDesc& d : descs) {
      const DecodeMode mode = modeFor(d.serviceId);
      if (mode == DecodeMode::Off) continue;
      const DetectionConfig det = detectionFor(d.serviceId);
      if (d.videoPid >= 0 && decodableVideo(d.videoCodec.toStdString())) {
        wantVideo.insert(d.serviceId);
        std::unique_ptr<VideoChain>& v = video[d.serviceId];
        const bool fresh = !v || v->pid != uint16_t(d.videoPid) || v->codec != d.videoCodec.toStdString();
        if (fresh) {
          v.reset(new VideoChain());
          v->serviceId = d.serviceId;
          v->pid = uint16_t(d.videoPid);
          v->codec = d.videoCodec.toStdString();
          v->sink.w = this;
          v->sink.serviceId = d.serviceId;
          v->sink.pid = d.videoPid;
          changed = true;
        }
        const bool vqLowresConflict = v->lowres && cfg.vq;
        if (fresh || v->mode != mode || vqLowresConflict) {
          v->mode = mode;
          openVideo(*v);
        }
        v->maxPicture = pictureFor(d.serviceId);
        configureVideoDetectors(*v, det);
      }
      bool first = true;
      for (const ComponentDesc& c : d.components) {
        if (c.kind != QLatin1String("audio") || !decodableAudio(c.codec.toStdString())) continue;
        if (!first && !cfg.allAudio) break;
        const uint16_t pid = uint16_t(c.pid);
        wantAudio.insert(pid);
        std::unique_ptr<AudioChain>& a = audio[pid];
        if (!a || a->codec != c.codec.toStdString() || a->serviceId != d.serviceId || a->primary != first) {
          a.reset(new AudioChain());
          a->serviceId = d.serviceId;
          a->pid = pid;
          a->codec = c.codec.toStdString();
          a->primary = first;
          a->language = c.language;
          a->label = (QString::fromStdString(ts::codecDisplayName(a->codec)) + QLatin1Char(' ') + c.language).trimmed();
          a->sink.w = this;
          a->sink.serviceId = d.serviceId;
          a->sink.pid = c.pid;
          media::AudioDecoderOptions ao;
          a->dec.openRaw(decoderNameFor(a->codec), ao);
          changed = true;
        }
        configureAudioDetectors(*a, det);
        first = false;
      }
    }
    for (auto it = video.begin(); it != video.end();) {
      if (!wantVideo.count(it->first)) {
        clearServiceAlarms(it->first, {alarm::kBlack, alarm::kFreeze, alarm::kAspect});
        it = video.erase(it);
        changed = true;
      } else {
        ++it;
      }
    }
    for (auto it = audio.begin(); it != audio.end();) {
      if (!wantAudio.count(it->first)) {
        if (it->second->primary) clearServiceAlarms(it->second->serviceId, {alarm::kSilence});
        it = audio.erase(it);
        changed = true;
      } else {
        ++it;
      }
    }
    if (changed) updatePesCallback();
  }

  void onPes(const ts::PesPacket& pes) {
    if (pes.payload.empty()) return;
    for (auto& v : video)
      if (v.second->pid == pes.pid) {
        decodeVideo(*v.second, pes);
        return;
      }
    auto it = audio.find(pes.pid);
    if (it != audio.end()) decodeAudio(*it->second, pes);
  }

  void decodeVideo(VideoChain& v, const ts::PesPacket& pes) {
    if (!v.dec.isOpen()) return;
    const int64_t pts = pes.pts != kInvalidTimestamp ? pes.pts : INT64_MIN;
    v.dec.sendRaw(pes.payload.data(), pes.payload.size(), pts);
    VideoFrame f;
    while (!p->stop_.load()) {
      const media::DecodeResult r = v.dec.receive(&f);
      if (r != media::DecodeResult::Frame) break;
      onVideoFrame(v, f);
    }
  }

  void onVideoFrame(VideoChain& v, VideoFrame& f) {
    const int64_t now = monoNs();
    // frame rate of the decoded pictures (depends on the decode mode)
    if (v.windowStartNs == 0) v.windowStartNs = now;
    ++v.framesWindow;
    if (now - v.windowStartNs >= 2 * kNsPerSec) {
      v.fps = double(v.framesWindow) * 1e9 / double(now - v.windowStartNs);
      v.framesWindow = 0;
      v.windowStartNs = now;
    }
    const double step = v.mode == DecodeMode::KeyFrames ? 0.5 : (v.mode == DecodeMode::Reduced ? 0.12 : 0.04);
    f.timeSec = v.clock.map(f.pts, step);
    const int lr = v.lowres ? 1 : 0;
    v.width = f.width << lr;
    v.height = f.height << lr;
    const double sar = (f.sarNum > 0 && f.sarDen > 0) ? double(f.sarNum) / f.sarDen : 1.0;
    const double dar = f.height > 0 ? double(f.width) * sar / f.height : 16.0 / 9.0;
    v.aspectName = QString::fromStdString(qc::aspectRatioName(dar));

#if defined(MATS_ENGINE_VQ)
    if (cfg.vq && now - v.lastVqNs >= kNsPerSec) {
      v.lastVqNs = now;
      const quality::NoRefScores s = quality::noReferenceScores(f);
      if (s.valid) {
        VqInfo q;
        q.serviceId = v.serviceId;
        q.blocking = s.blockingPct;
        q.blurring = s.blurringPct;
        q.ringing = s.ringingPct;
        q.bitrateBps = v.videoBitrate;
        Q_EMIT p->videoQuality(q);
      }
    }
#endif

    // picture size for detectors and display: display aspect inside maxPicture, even dimensions
    QSize target(int(std::lround(f.width * sar)), f.height);
    target.scale(v.maxPicture.boundedTo(QSize(target.width(), target.height())), Qt::KeepAspectRatio);
    const int tw = std::max(16, target.width() & ~1);
    const int th = std::max(16, target.height() & ~1);
    VideoFrame small;
    if (!v.scaler.convert(f, PixelFormat::YUV420P, tw, th, &small, media::ScaleAlgo::FastBilinear).ok()) return;
    small.sarNum = small.sarDen = 1;
    small.timeSec = f.timeSec;
    if (v.black) v.black->process(small);
    if (v.freeze) v.freeze->process(small);
    if (v.aspect) {
      qc::AspectDetector::SignalledFormat sf;
      sf.dar = dar;
      v.aspect->setSignalledFormat(sf);
      v.aspect->process(small);
    }
    const double interval = v.mode == DecodeMode::Full ? 0.035 : (v.mode == DecodeMode::Reduced ? 0.09 : 0.4);
    if (now - v.lastPictureNs < int64_t(interval * 1e9)) return;
    v.lastPictureNs = now;
    std::vector<uint8_t> bgra;
    int stride = 0;
    if (!v.rgb.toBgra8(small, tw, th, &bgra, &stride, media::ScaleAlgo::Point).ok()) return;
    QImage img(tw, th, QImage::Format_RGB32);
    for (int y = 0; y < th; ++y) std::memcpy(img.scanLine(y), bgra.data() + size_t(y) * size_t(stride), size_t(tw) * 4);
    Q_EMIT p->picture(v.serviceId, img);
  }

  void decodeAudio(AudioChain& a, const ts::PesPacket& pes) {
    if (!a.dec.isOpen()) return;
    const int64_t pts = pes.pts != kInvalidTimestamp ? pes.pts : INT64_MIN;
    a.dec.sendRaw(pes.payload.data(), pes.payload.size(), pts);
    AudioFrame f;
    while (!p->stop_.load()) {
      const media::DecodeResult r = a.dec.receive(&f);
      if (r != media::DecodeResult::Frame) break;
      onAudioFrame(a, f);
    }
  }

  void onAudioFrame(AudioChain& a, AudioFrame& f) {
    if (f.sampleRate <= 0 || f.channels <= 0) return;
    if (a.sampleRate != f.sampleRate) {
      a.sampleRate = f.sampleRate;
      a.samples = 0;
    }
    f.timeSec = double(a.samples) / f.sampleRate;  // gap-free running clock (detector durations)
    a.samples += f.nbSamples;
    if (a.silence) a.silence->process(f);
    if (a.loud) a.loud->process(f);
    if (!a.primary) return;
    if (int(a.peak.size()) != f.channels) a.peak.assign(size_t(f.channels), 0.f);
    for (int i = 0; i < f.nbSamples; ++i)
      for (int c = 0; c < f.channels; ++c) a.peak[size_t(c)] = std::max(a.peak[size_t(c)], std::fabs(f.samples[size_t(i) * size_t(f.channels) + size_t(c)]));
    const int64_t now = monoNs();
    if (now - a.lastLevelsNs < 100000000LL) return;
    a.lastLevelsNs = now;
    QVector<float> db;
    for (float pk : a.peak) db << (pk > 1e-5f ? 20.f * std::log10(pk) : -100.f);
    std::fill(a.peak.begin(), a.peak.end(), 0.f);
    Q_EMIT p->audioLevels(a.serviceId, db);
  }

  void emitLoudness(int64_t now) {
    for (auto& it : audio) {
      AudioChain& a = *it.second;
      if (!a.loud || now - a.lastLoudNs < kNsPerSec) continue;
      a.lastLoudNs = now;
      auto clamp = [](double v) { return std::isfinite(v) ? v : -70.0; };
      LoudnessInfo l;
      l.serviceId = a.serviceId;
      l.pid = a.pid;
      l.label = a.label;
      l.language = a.language;
      l.momentary = clamp(a.loud->momentary());
      l.shortTerm = clamp(a.loud->shortTerm());
      l.integrated = clamp(a.loud->integrated());
      l.range = std::isfinite(a.loud->loudnessRange()) ? a.loud->loudnessRange() : 0.0;
      l.truePeak = clamp(a.loud->truePeak());
      Q_EMIT p->loudness(l);
    }
  }
#endif  // MATS_ENGINE_DECODE

  // ---------------------------------------------------------------- 1 Hz status
  QVector<ServiceDesc> describe(const ts::TsSnapshot& snap) const {
    QVector<ServiceDesc> out;
    for (const ts::ServiceInfo& sv : snap.services) {
      if (sv.programNumber == 0 || !sv.pmtReceived) continue;
      ServiceDesc d;
      d.serviceId = sv.programNumber;
      d.name = QString::fromStdString(sv.name);
      if (d.name.isEmpty()) d.name = QStringLiteral("Service %1").arg(sv.programNumber);
      d.provider = QString::fromStdString(sv.provider);
      d.pmtPid = sv.pmtPid;
      d.pcrPid = sv.pcrPid;
      d.scrambled = sv.scrambled;
      d.eitPresentFollowing = sv.eitPresentFollowing || !sv.presentEventName.empty();
      for (const ts::ServiceComponent& c : sv.components) {
        ComponentDesc cd;
        cd.pid = c.pid;
        cd.kind = QString::fromLatin1(ts::pidKindName(c.kind));
        cd.codec = QString::fromStdString(c.codec);
        cd.language = QString::fromStdString(c.language);
        cd.description = QString::fromStdString(c.description);
        d.components << cd;
        if (c.kind == ts::PidKind::Video && d.videoPid < 0) {
          d.videoPid = c.pid;
          d.videoCodec = cd.codec;
        }
        if (c.kind == ts::PidKind::Audio) d.audioPids << c.pid;
        if (c.kind == ts::PidKind::Subtitle) d.subtitles = true;
        if (c.kind == ts::PidKind::Teletext) d.teletext = true;
        if (c.kind == ts::PidKind::AIT) d.ait = true;
      }
      const uint8_t st = sv.serviceType;
      d.radio = st == 0x02 || st == 0x07 || st == 0x0A || (d.videoPid < 0 && !d.audioPids.isEmpty());
      out << d;
    }
    std::sort(out.begin(), out.end(), [](const ServiceDesc& a, const ServiceDesc& b) { return a.serviceId < b.serviceId; });
    return out;
  }

  void statusTick(int64_t now) {
    const ts::TsSnapshot snap = analyzer->snapshot(false, false);
    const bool inGrace = now < graceUntilMono;
    // services
    QVector<ServiceDesc> d = describe(snap);
    if (!d.isEmpty() && d != descs) {
      descs = d;
      p->setServices(descs);
#if defined(MATS_ENGINE_DECODE)
      syncChains();
#endif
    }
    const bool signal = lastDataMono > 0 && now - lastDataMono < 2 * kNsPerSec;
    // service loss / PID loss / CC / scrambling
    std::set<int> present;
    for (const ts::ServiceInfo& sv : snap.services)
      if (sv.programNumber != 0) present.insert(sv.programNumber);
    std::set<int> watched;
    for (const ServiceDesc& sd : descs) watched.insert(sd.serviceId);
    for (const auto& dm : cfg.decode) watched.insert(dm.first);
    for (int sid : watched) {
      if (sid < 0) continue;
      const DetectionConfig det = detectionFor(sid);
      // service missing
      const bool missing = signal && snap.packets > 0 && !present.count(sid) && !inGrace;
      if (missing) {
        if (!missingSince.count(sid)) missingSince[sid] = now;
        if (det.serviceLossEnabled && now - missingSince[sid] >= int64_t(det.serviceLossSec * 1e9)) {
          setAlarm(sid, alarm::kServiceMissing, true, QStringLiteral("service %1 not in PAT").arg(sid));
          emitQosEvent(Severity::Error, "service_loss", sid, -1, "service " + std::to_string(sid) + " missing from PAT/PMT");
        }
      } else {
        missingSince.erase(sid);
        setAlarm(sid, alarm::kServiceMissing, false, QString());
      }
      if (!det.serviceLossEnabled) setAlarm(sid, alarm::kServiceMissing, false, QString());
      const ts::ServiceInfo* sv = snap.findService(uint16_t(sid));
      if (!sv) continue;
      bool pidLost = false, cc = false;
      int lostPid = -1;
      for (const ts::ServiceComponent& c : sv->components) {
        if (c.kind != ts::PidKind::Video && c.kind != ts::PidKind::Audio) continue;
        const ts::PidInfo* pi = snap.findPid(c.pid);
        PidTrack& t = pidTrack[c.pid];
        const uint64_t pk = pi ? pi->packets : 0;
        if (pk != t.packets || t.lastChangeMono == 0) {
          t.packets = pk;
          t.lastChangeMono = now;
        }
        if (signal && !inGrace && det.pidLossEnabled && now - t.lastChangeMono >= int64_t(std::max(det.pidLossSec, 0.5) * 1e9)) {
          pidLost = true;
          lostPid = c.pid;
        }
        const uint64_t ccNow = pi ? pi->ccErrors : 0;
        if (ccNow > t.cc) t.lastCcMono = now;
        t.cc = ccNow;
        if (t.lastCcMono > 0 && now - t.lastCcMono < 5 * kNsPerSec) cc = true;
      }
      setAlarm(sid, alarm::kPidLoss, pidLost, pidLost ? QStringLiteral("no packets on PID %1").arg(lostPid) : QString());
      if (pidLost) emitQosEvent(Severity::Error, "pid_loss", sid, lostPid, "no packets on PID " + std::to_string(lostPid));
      setAlarm(sid, alarm::kCcErrors, cc, cc ? QStringLiteral("continuity counter errors") : QString());
      setAlarm(sid, alarm::kScrambled, sv->scrambled, sv->scrambled ? QStringLiteral("scrambled") : QString());
    }
    // per service status
    QVector<ServiceStatus> status;
    for (const ServiceDesc& sd : descs) {
      ServiceStatus s;
      s.serviceId = sd.serviceId;
      s.present = present.count(sd.serviceId) > 0;
      s.mode = modeFor(sd.serviceId);
      s.codec = QString::fromStdString(ts::codecDisplayName(sd.videoCodec.toStdString()));
      if (const ts::ServiceInfo* sv = snap.findService(uint16_t(sd.serviceId))) {
        s.bitrateBps = sv->bitrateBps;
        s.nowText = eitText(sv->presentEventStart, sv->presentEventDuration, sv->presentEventName);
        s.nextText = eitText(sv->followingEventStart, sv->followingEventDuration, sv->followingEventName);
      }
      if (sd.videoPid >= 0)
        if (const ts::PidInfo* pi = snap.findPid(uint16_t(sd.videoPid))) s.videoBitrateBps = pi->bitrate.currentBps;
#if defined(MATS_ENGINE_DECODE)
      auto vit = video.find(sd.serviceId);
      if (vit != video.end()) {
        VideoChain& v = *vit->second;
        v.videoBitrate = s.videoBitrateBps;
        s.width = v.width;
        s.height = v.height;
        s.aspect = v.aspectName;
        s.fps = v.fps;
        s.decodeErrors = v.dec.decodeErrors();
      }
#endif
      status << s;
    }
    if (!status.isEmpty()) Q_EMIT p->serviceStatus(status);
    // ETR 290 (an error counts as "active" while it is flagged by the checker or for 5 s after it last occurred)
    QVector<EtrCheck> etr;
    for (const ts::Etr290Status& e : snap.etr290) {
      EtrTrack& t = etrTrack[e.id];
      if (e.count > t.count) t.lastChangeMono = now;
      t.count = e.count;
      EtrCheck c;
      c.code = QString::fromStdString(e.id);
      c.priority = e.priority;
      c.enabled = e.enabled;
      c.implemented = e.implemented;
      c.count = qint64(e.count);
      c.active = e.active || (t.lastChangeMono > 0 && now - t.lastChangeMono < 5 * kNsPerSec);
      c.lastMessage = QString::fromStdString(e.lastMessage);
      etr << c;
    }
    Q_EMIT p->etr290(etr);
    emitQos(now, snap);
#if defined(MATS_ENGINE_TELETEXT)
    teletextTick();
#endif
  }

#if defined(MATS_ENGINE_TELETEXT)
  std::map<int, std::pair<QStringList, QStringList>> lastTeletext;

  static QString cellText(const ts::TeletextPage& pg, int row, bool keepAttributes) {
    QString line;
    for (int col = 0; col < ts::kTeletextCols; ++col) {
      const uint8_t raw = pg.raw[size_t(row)][size_t(col)];
      const ts::TeletextCell& cell = pg.cells[size_t(row * ts::kTeletextCols + col)];
      if (raw < 0x20) {
        line += keepAttributes ? QChar(ushort(raw)) : QChar(QLatin1Char(' '));
      } else {
        const char32_t ch = cell.mosaic ? U'#' : char32_t(cell.ch);
        line += QString::fromUcs4(&ch, 1);
      }
    }
    return line;
  }

  void teletextTick() {
    for (const ServiceDesc& sd : descs) {
      for (const ComponentDesc& c : sd.components) {
        if (c.kind != QLatin1String("teletext")) continue;
        std::shared_ptr<ts::TeletextDecoder> dec = analyzer->teletextDecoder(uint16_t(c.pid));
        if (!dec) continue;
        QStringList rows, subs;
        const ts::TeletextPage pg = dec->page(0x100, -1);
        if (pg.valid && int(pg.cells.size()) >= ts::kTeletextRows * ts::kTeletextCols)
          for (int r = 0; r < ts::kTeletextRows; ++r) rows << cellText(pg, r, true);
        for (const ts::TeletextSubtitleInfo& si : dec->subtitlePages()) {
          if (!si.received) continue;
          const ts::TeletextPage sp = dec->page(si.entry.pageNo, -1);
          if (!sp.valid || int(sp.cells.size()) < ts::kTeletextRows * ts::kTeletextCols) continue;
          for (int r = 1; r < ts::kTeletextRows; ++r) {
            const QString t = cellText(sp, r, false).simplified();
            if (!t.isEmpty()) subs << t;
          }
          break;
        }
        auto& last = lastTeletext[sd.serviceId];
        if (last.first != rows || last.second != subs) {
          last = {rows, subs};
          Q_EMIT p->teletext(sd.serviceId, rows, subs);
        }
        break;
      }
    }
  }
#endif

  void emitQosEvent(Severity sev, const char* code, int sid, int pid, const std::string& msg) {
    mats::Event e;
    e.wallTimeNs = mats::nowWallNs();
    e.source = sourceName;
    e.category = "QoS";
    e.code = code;
    e.severity = sev;
    e.serviceId = sid;
    e.pid = pid;
    e.message = msg;
    fan.onEvent(e);
  }

  void emitQos(int64_t now, const ts::TsSnapshot& snap) {
    QosInfo q;
    q.timeSec = double(now - startMono) / 1e9;
    q.state = p->state();
    q.ccErrorsTotal = qint64(snap.ccErrors);
    mats::Json proto = mats::Json::object();
    proto.set("url", sourceName);
    proto.set("live", live);
    proto.set("loops", loops);
    {
      std::lock_guard<std::mutex> l(srcMutex);
      if (src) {
        const net::InputStats st = src->stats();
        q.bitrateBps = st.bitrateBps;
        proto.set("source", src->description());
        proto.set("input", st.toJson());
        q.hasQos = src->qos() != nullptr;
        if (q.hasQos) {
          const net::QosStats qs = src->qosSnapshot();
          proto.set("qos", qs.toJson());
          if (qs.bitrateBps > 0) q.bitrateBps = qs.bitrateBps;
          q.mdiDfMs = qs.mdi.dfMs;
          q.mdiMlr = qs.mdi.mlr;
          q.iatMeanMs = qs.iat.meanMs;
          q.iatMaxMs = qs.iat.maxMs;
          if (qs.rtp.active) {
            q.jitterMs = qs.rtp.jitterMs;
            const uint64_t exp = havePrevQos ? qs.rtp.expected - std::min(qs.rtp.expected, prevQos.rtp.expected) : qs.rtp.expected;
            const uint64_t lost = havePrevQos ? qs.rtp.lost - std::min(qs.rtp.lost, prevQos.rtp.lost) : qs.rtp.lost;
            q.packets = qint64(exp);
            q.lost = qint64(lost);
          } else {
            q.jitterMs = qs.srt.connected ? qs.srt.rttMs / 2.0 : qs.iat.jitterMs;
            const uint64_t pk = havePrevQos ? qs.tsPackets - std::min(qs.tsPackets, prevQos.tsPackets) : qs.tsPackets;
            const uint64_t cc = havePrevQos ? qs.ccErrors - std::min(qs.ccErrors, prevQos.ccErrors) : qs.ccErrors;
            q.packets = qint64(pk);
            q.lost = qint64(cc);
            if (qs.srt.connected) {
              const int64_t lostSrt = havePrevQos ? qs.srt.pktLost - prevQos.srt.pktLost : qs.srt.pktLost;
              const int64_t recv = havePrevQos ? qs.srt.pktReceived - prevQos.srt.pktReceived : qs.srt.pktReceived;
              q.packets = std::max<int64_t>(0, recv);
              q.lost = std::max<int64_t>(0, lostSrt);
            }
          }
          prevQos = qs;
          havePrevQos = true;
        }
      }
    }
    if (!q.hasQos) {
      q.bitrateBps = q.bitrateBps > 0 ? q.bitrateBps : snap.muxRateBps;
      q.packets = qint64(snap.packets - std::min(snap.packets, prevPackets));
      q.lost = qint64(snap.ccErrors - std::min(snap.ccErrors, prevCc));
    }
    prevPackets = snap.packets;
    prevCc = snap.ccErrors;
    q.lossPercent = q.packets > 0 ? 100.0 * double(q.lost) / double(q.packets + q.lost) : 0.0;
    proto.set("ts", mats::Json::object()
                        .set("packets", int64_t(snap.packets))
                        .set("mux_rate_bps", snap.muxRateBps)
                        .set("cc_errors", int64_t(snap.ccErrors))
                        .set("services", int64_t(snap.services.size()))
                        .set("transport_stream_id", snap.transportStreamId)
                        .set("network", snap.networkName));
    q.protocol = proto;
    Q_EMIT p->qos(q);
  }

  // ---------------------------------------------------------------- main loop
  void run() {
    sourceName = p->url_.toStdString();
    startMono = monoNs();
    int backoffMs = 500;
    net::DataChunk chunk;
    while (!p->stop_.load()) {
      if (!src) {
        if (!openSource()) {
          setAlarm(-1, alarm::kNoSignal, true, p->state());
          if (!sleepInterruptible(backoffMs)) break;
          backoffMs = std::min(backoffMs * 2, 10000);
          continue;
        }
        backoffMs = 500;
        newAnalyzer();
        lastDataMono = 0;
        graceUntilMono = monoNs() + 2 * kNsPerSec;
      }
      // configuration changes from the owners
      const int gen = p->configGeneration_.load();
      if (gen != cfgGen) {
        cfgGen = gen;
        cfg = p->merged();
#if defined(MATS_ENGINE_DECODE)
        syncChains();
#endif
      }
      chunk.clear();
      const Status st = src->read(&chunk, kReadTimeoutMs);
      const int64_t now = monoNs();
      if (!st.ok()) {
        p->setState(QStringLiteral("error"), QString::fromStdString(st.message()));
        setAlarm(-1, alarm::kNoSignal, true, QString::fromStdString(st.message()));
        closeSource();
        continue;
      }
      if (!chunk.data.empty()) {
        if (auto* fs = dynamic_cast<net::FileSource*>(src.get())) {
          if (fs->loops() != fileLoops) {
            fileLoops = fs->loops();
            restartAfterLoop();
          }
        }
        if (ffmpegFile) paceChunk(chunk);
        lastDataMono = now;
        p->setState(QStringLiteral("receiving"), QString());
        setAlarm(-1, alarm::kNoSignal, false, QString());
        analyzer->feed(chunk.data.data(), chunk.data.size(), chunk.arrivalWallNs > 0 ? chunk.arrivalWallNs : mats::nowWallNs());
      } else if (src->eof()) {
        if (ffmpegFile) {  // loop remuxed files by re-opening them
          closeSource();
          if (openSource()) restartAfterLoop();
          continue;
        }
        p->setState(QStringLiteral("ended"), QString());
        if (!sleepInterruptible(200)) break;
      }
      if (lastDataMono > 0 && now - lastDataMono > 2 * kNsPerSec) {
        p->setState(QStringLiteral("no data"), QString());
        setAlarm(-1, alarm::kNoSignal, true, QStringLiteral("no data for %1 s").arg((now - lastDataMono) / kNsPerSec));
      }
      if (live && now - lastTickMono >= 100000000LL) {
        lastTickMono = now;
        analyzer->tick();
      }
      const int64_t statusEvery = descs.isEmpty() ? 250000000LL : kNsPerSec;
      if (now - lastStatusMono >= statusEvery) {
        lastStatusMono = now;
        statusTick(now);
      }
#if defined(MATS_ENGINE_DECODE)
      emitLoudness(now);
#endif
    }
#if defined(MATS_ENGINE_DECODE)
    video.clear();
    audio.clear();
#endif
    analyzer.reset();
    closeSource();
  }
};

#else  // !MATS_ENGINE_TS

struct ChannelProcessor::Worker {
  explicit Worker(ChannelProcessor* proc) : p(proc) {}
  void run() { p->setState(QStringLiteral("unavailable"), QStringLiteral("built without mats_net / mats_ts")); }
  void interrupt() {}
  ChannelProcessor* p;
};

#endif

void ChannelProcessor::start() {
  if (thread_) return;
  stop_.store(false);
  worker_.reset(new Worker(this));
  Worker* w = worker_.get();
  thread_.reset(new std::thread([w]() { w->run(); }));
}

void ChannelProcessor::stop() {
  if (!thread_) return;
  stop_.store(true);
  worker_->interrupt();
  if (thread_->joinable()) thread_->join();
  thread_.reset();
  worker_.reset();
  setState(QStringLiteral("stopped"), QString());
}

}  // namespace mats::gui::engine
