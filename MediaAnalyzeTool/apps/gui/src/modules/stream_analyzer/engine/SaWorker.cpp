#include "modules/stream_analyzer/engine/SaWorker.h"

#include <QDateTime>
#include <QMetaObject>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

#include "mats/core/Time.h"
#include "mats/net/InputSource.h"
#include "mats/ts/Psip.h"
#include "mats/ts/StreamTypes.h"
#include "mats/ts/Tables.h"

#if defined(MATS_GUI_HAVE_CODEC)
#include "mats/codec/AudioEsParser.h"
#include "mats/codec/SyntaxTrace.h"
#include "mats/codec/VideoEsAnalyzer.h"
#endif
#if defined(MATS_GUI_HAVE_MEDIA)
#include "mats/media/AudioDecoder.h"
#include "mats/media/Scaler.h"
#include "mats/media/VideoDecoder.h"
#endif
#if defined(MATS_GUI_HAVE_QC)
#include "mats/qc/LoudnessMeter.h"
#endif


namespace mats::gui::sa {

namespace {

constexpr int64_t kMs = 1000000;
constexpr int64_t kThumbIntervalNs = 2000 * kMs;
constexpr size_t kMaxEventsPerUpdate = 300;
constexpr size_t kMaxRawSectionBytes = size_t(48) << 20;
constexpr size_t kMaxUnclassifiedPes = 256;
constexpr int kThumbWidth = 320;
constexpr int kMaxAudioDecoders = 16;

int64_t monoNs() { return mats::nowMonotonicNs(); }

QString codecShort(const std::string& c) {
  if (c == "h264") return QStringLiteral("H264");
  if (c == "hevc") return QStringLiteral("HEVC");
  if (c == "vvc") return QStringLiteral("VVC");
  if (c == "av1") return QStringLiteral("AV1");
  if (c == "mpeg2video") return QStringLiteral("MPEG2");
  if (c == "mpeg1video") return QStringLiteral("MPEG1");
  if (c == "aac" || c == "latm") return QStringLiteral("AAC");
  if (c == "ac3") return QStringLiteral("AC-3");
  if (c == "eac3") return QStringLiteral("E-AC-3");
  if (c == "mp2" || c == "mp1" || c == "mp3") return QStringLiteral("MPEG Audio");
  return QString::fromStdString(c).toUpper();
}

QString codecDisplay(const std::string& c) {
  if (c == "h264") return QStringLiteral("H.264");
  if (c == "hevc") return QStringLiteral("HEVC");
  if (c == "vvc") return QStringLiteral("VVC");
  if (c == "av1") return QStringLiteral("AV1");
  if (c == "mpeg2video") return QStringLiteral("MPEG-2");
  if (c == "mpeg1video") return QStringLiteral("MPEG-1");
  if (c == "aac") return QStringLiteral("AAC");
  if (c == "latm") return QStringLiteral("AAC (LATM)");
  if (c == "ac3") return QStringLiteral("AC-3");
  if (c == "eac3") return QStringLiteral("E-AC-3");
  if (c == "mp2") return QStringLiteral("MPEG-1 Layer II");
  if (c == "mp1") return QStringLiteral("MPEG-1 Layer I");
  if (c == "mp3") return QStringLiteral("MPEG-1 Layer III");
  return QString::fromStdString(c);
}

[[maybe_unused]] std::string ffmpegVideoName(const std::string& c) {
  if (c == "mpeg4video") return "mpeg4";
  return c;  // h264, hevc, vvc, av1, mpeg2video, mpeg1video
}

[[maybe_unused]] std::string ffmpegAudioName(const std::string& c) {
  if (c == "latm") return "aac_latm";
  return c;  // aac, ac3, eac3, mp2, mp1, mp3
}

// True when the PES payload starts a random access point (parameter sets / sequence header / IRAP NAL / AV1 sequence
// header): a decoder can produce a picture from this PES alone.
[[maybe_unused]] bool isKeyPes(const std::string& codec, const std::vector<uint8_t>& d) {
  const size_t n = std::min<size_t>(d.size(), 4096);
  if (codec == "av1") {
    for (size_t i = 0; i + 1 < n && i < 64; ++i)
      if (((d[i] >> 3) & 0x0F) == 1 && (d[i] & 0x80) == 0) return true;  // OBU_SEQUENCE_HEADER
    return false;
  }
  for (size_t i = 0; i + 3 < n; ++i) {
    if (d[i] != 0 || d[i + 1] != 0 || d[i + 2] != 1) continue;
    const uint8_t b = d[i + 3];
    if (codec == "h264") {
      const int t = b & 0x1F;
      if (t == 5 || t == 7) return true;
    } else if (codec == "hevc") {
      const int t = (b >> 1) & 0x3F;
      if ((t >= 16 && t <= 21) || t == 32 || t == 33) return true;
    } else if (codec == "vvc") {
      if (i + 4 < n) {
        const int t = (d[i + 4] >> 3) & 0x1F;
        if ((t >= 7 && t <= 9) || t == 14 || t == 15) return true;
      }
    } else if (codec == "mpeg2video" || codec == "mpeg1video" || codec == "mpeg4video") {
      if (b == 0xB3 || b == 0xB0 || b == 0xB8) return true;
    }
  }
  return false;
}

QStringList channelLabels(int channels) {
  switch (channels) {
    case 1: return {QStringLiteral("M")};
    case 2: return {QStringLiteral("L"), QStringLiteral("R")};
    case 3: return {QStringLiteral("L"), QStringLiteral("R"), QStringLiteral("C")};
    case 6: return {QStringLiteral("L"), QStringLiteral("R"), QStringLiteral("C"), QStringLiteral("LFE"), QStringLiteral("Ls"), QStringLiteral("Rs")};
    case 8:
      return {QStringLiteral("L"), QStringLiteral("R"), QStringLiteral("C"), QStringLiteral("LFE"), QStringLiteral("Ls"), QStringLiteral("Rs"), QStringLiteral("Lb"),
              QStringLiteral("Rb")};
    default: break;
  }
  QStringList l;
  for (int i = 0; i < channels; ++i) l << QStringLiteral("Ch%1").arg(i + 1);
  return l;
}

QString paramValue(const std::vector<std::pair<std::string, std::string>>& list, const char* name) {
  for (const auto& kv : list)
    if (kv.first == name) return QString::fromStdString(kv.second);
  return QString();
}

}  // namespace

// ================================================================================================ ES tracks

struct RecentPicture {
  int64_t decodeIndex = 0;
  int64_t offset = 0;
  int64_t size = 0;
  char type = 'P';
  int64_t pts = INT64_MIN, dts = INT64_MIN;
  int slices = 0;
};

struct VideoTrack {
  uint16_t pid = 0;
  std::string codec;
#if defined(MATS_GUI_HAVE_CODEC)
  std::unique_ptr<mats::codec::VideoEsAnalyzer> es;
  mats::codec::CodecId codecId = mats::codec::CodecId::Unknown;
#endif
  int64_t esBase = -1;
  int64_t expectedEs = -1;
  int64_t lastUnit = -1;
  std::deque<RecentPicture> recent;
  std::vector<std::pair<int64_t, std::string>> pendingVcl;  // (unit offset, type name)
  std::vector<GopPicture> gopOut;
  int64_t ptsBase = INT64_MIN;
  bool live = false;
  qint64 anchorMs = 0;
  int64_t lastThumbNs = INT64_MIN / 2;
  int thumbFailures = 0;
  QImage thumb;
  bool thumbDirty = false;
  int64_t lastSummaryNs = 0;
  VideoSummary summary;
  bool summaryValid = false;
};

struct AudioTrack {
  uint16_t pid = 0;
  std::string codec;
  std::string language;
#if defined(MATS_GUI_HAVE_CODEC)
  std::unique_ptr<mats::codec::AudioEsAnalyzer> es;
#endif
  int64_t esBase = -1;
  int64_t expectedEs = -1;
  size_t framesDone = 0;
  int64_t frameNo = 0;
#if defined(MATS_GUI_HAVE_MEDIA)
  std::unique_ptr<mats::media::AudioDecoder> dec;
#endif
#if defined(MATS_GUI_HAVE_QC)
  std::unique_ptr<mats::qc::LoudnessMeter> loud;
#endif
  bool decodeFailed = false;
  int sampleRate = 0, channels = 0;
  std::vector<double> sumSq;
  std::vector<float> peak;
  int64_t accSamples = 0;
  std::vector<float> lastLevel, lastPeak;
};

struct EpgState {
  bool dirty = false;
  uint64_t lastDvbUpdates = 0;  // EpgModel::stats().updates of the analyzer's EPG (TsAnalyzerOptions::buildEpg)
  // ATSC PSIP (A/65) EPG: VCT source_id -> program, EIT-k events per source_id
  std::map<uint16_t, int> sourceToProgram;
  std::map<uint16_t, std::map<uint16_t, mats::ts::AtscEvent>> atscEvents;
  int gpsUtcOffset = 18;
};

// ================================================================================================ SaUpdate

void SaUpdate::merge(SaUpdate&& o) {
  if (o.hasTransport) {
    hasTransport = true;
    tsId = o.tsId;
    onid = o.onid;
    networkName = o.networkName;
  }
  if (o.hasPids) {
    hasPids = true;
    pids = std::move(o.pids);
  }
  if (o.hasServices) {
    hasServices = true;
    services = std::move(o.services);
  }
  if (o.hasSi) {
    hasSi = true;
    si = std::move(o.si);
  }
  if (o.hasEpg) {
    hasEpg = true;
    epg = std::move(o.epg);
  }
  if (o.hasTeletext) {
    hasTeletext = true;
    teletext = std::move(o.teletext);
  }
  if (o.hasAudio) {
    hasAudio = true;
    audio = std::move(o.audio);
  }
  bitrate += o.bitrate;
  pcr += o.pcr;
  for (const Etr290State& e : o.etr290) {
    bool replaced = false;
    for (Etr290State& x : etr290)
      if (x.code == e.code) {
        x = e;
        replaced = true;
      }
    if (!replaced) etr290.append(e);
  }
  events += o.events;
  for (auto it = o.gop.begin(); it != o.gop.end(); ++it) gop[it.key()] += it.value();
  for (auto it = o.thumbnails.begin(); it != o.thumbnails.end(); ++it) thumbnails.insert(it.key(), it.value());
  if (o.hasStatus) {
    hasStatus = true;
    status = o.status;
  }
  if (o.progress >= 0) progress = o.progress;
  if (o.streamTimeSec >= 0) streamTimeSec = o.streamTimeSec;
  finished = finished || o.finished;
  if (!o.error.isEmpty()) error = o.error;
  demoTeletext = demoTeletext || o.demoTeletext;
  demoEpg = demoEpg || o.demoEpg;
}

// ================================================================================================ worker

SaWorker::SaWorker(StreamAnalyzerController* controller, const ControllerConfig& config, std::unique_ptr<mats::net::InputSource> source,
                   std::shared_ptr<mats::ts::TsAnalyzer> outer, bool live, int64_t fileSize, quint64 generation)
    : controller_(controller), cfg_(config), source_(std::move(source)), outer_(std::move(outer)), live_(live), fileSize_(fileSize) {
  generation_ = generation;
  sliceNs_ = int64_t(std::max(100, cfg_.timesliceMs)) * kMs;
  epg_.reset(new EpgState());
  if (cfg_.mode == 1) {
    mats::ts::TsAnalyzer::Options io = outer_->options();
    io.buildIndex = false;
    io.collectOffsetSeries = false;
    io.source = io.source + " (T2-MI PLP)";
    io.t2mi.pid = 0x1FFF;
    io.packetSize = 188;
    inner_.reset(new mats::ts::TsAnalyzer(io));
    content_ = inner_.get();
    outer_->setT2miTsCallback([this](const uint8_t* d, size_t n) { inner_->feed(d, n, live_ ? mats::nowWallNs() : 0); });
  } else {
    content_ = outer_.get();
  }
#if defined(MATS_GUI_HAVE_CODEC)
  esIndexing_ = cfg_.buildIndex && content_ == outer_.get() && outer_->index() != nullptr;
#endif
  const QString src = cfg_.source;
  inputLabel_ = live_ ? src : QString::fromStdString(outer_->options().source);
  static const char* kTypes[] = {"File", "UDP/Multicast", "RTP", "SRT", "HTTP / HLS"};
  inputType_ = QLatin1String(kTypes[qBound(0, cfg_.inputType, 4)]);
  setupCallbacks();
}

SaWorker::~SaWorker() {
  requestStop();
  join();
  if (recordFile_) std::fclose(recordFile_);
  outer_->setPacketCallback(nullptr);
  outer_->setPesCallback(nullptr);
  outer_->setSectionCallback(nullptr);
  outer_->setT2miTsCallback(nullptr);
  outer_->setEventSink(nullptr);
}

void SaWorker::start() { thread_ = std::thread([this]() { run(); }); }

void SaWorker::requestStop() {
  stop_ = true;
  if (source_) source_->interrupt();  // thread-safe: aborts a blocking open()/read() (network connects, timeouts)
}

void SaWorker::join() {
  if (thread_.joinable()) thread_.join();
}

void SaWorker::setRecording(const QString& path) {
  std::lock_guard<std::mutex> lock(recordMutex_);
  recordPath_ = path;
  recordChanged_ = true;
}

bool SaWorker::hasTeletextDecoder() const { return MATS_SA_HAVE_TELETEXT != 0; }
bool SaWorker::hasEpgModel() const { return MATS_SA_HAVE_EPG != 0; }

void SaWorker::onEvent(const mats::Event& e) {
  std::lock_guard<std::mutex> lock(eventMutex_);
  if (events_.size() >= 4 * kMaxEventsPerUpdate) {
    ++eventsDropped_;
    return;
  }
  events_.push_back(e);
}

void SaWorker::setupCallbacks() {
  outer_->setEventSink(this);
  if (inner_) inner_->setEventSink(this);
  // bitrate / stuffing of the received (carrier) TS, also in T2-MI mode
  outer_->setPacketCallback([this](const mats::ts::TsPacket& p, int64_t t, int64_t) { onPacket(p, t); });
  content_->setPesCallback([this](const mats::ts::PesPacket& p) { pesQueue_.push_back(p); });
  content_->setSectionCallback([this](const mats::ts::Section& s) { onSection(s); });
}

// ------------------------------------------------------------------------------------------------ callbacks

void SaWorker::onPacket(const mats::ts::TsPacket& p, int64_t t) {
  if (t == mats::kInvalidTimestamp || t < 0) return;
  const int64_t idx = t / sliceNs_;
  if (sliceIndex_ < 0) sliceIndex_ = idx;
  if (idx != sliceIndex_) {
    if (idx > sliceIndex_ && slicePackets_ > 0) {
      const double sec = double(sliceNs_) / 1e9;
      BitrateSample s;
      s.timeSec = double((sliceIndex_ + 1) * sliceNs_) / 1e9;
      s.tsBps = double(slicePackets_) * 188.0 * 8.0 / sec;
      s.stuffingBps = double(sliceNull_) * 188.0 * 8.0 / sec;
      s.payloadBps = s.tsBps - s.stuffingBps;
      bitrate_.push_back(s);
    }
    sliceIndex_ = idx;
    slicePackets_ = sliceNull_ = 0;
  }
  ++slicePackets_;
  if (p.pid == 0x1FFF) ++sliceNull_;
}

void SaWorker::onSection(const mats::ts::Section& s) {
  {
    const SectionKey key = sectionKey(s.pid, s.tableId, s.syntaxIndicator ? s.tableIdExtension : 0);
    std::lock_guard<std::mutex> lock(sectionMutex_);
    auto it = rawSections_.find(key);
    if (it != rawSections_.end() || rawSectionBytes_ < kMaxRawSectionBytes) {
      std::vector<uint8_t>& slot = rawSections_[key][s.sectionNumber];
      if (slot.size() != s.raw.size() || slot != s.raw) {
        rawSectionBytes_ += s.raw.size();
        rawSectionBytes_ -= std::min(rawSectionBytes_, slot.size());
        slot = s.raw;
      }
    }
  }
  if (!s.crcValid) return;
  // ATSC PSIP EPG (always parsed: only present in ATSC streams)
  if (s.tableId == mats::ts::kTidAtscTvct || s.tableId == mats::ts::kTidAtscCvct) {
    mats::ts::VctTable v;
    if (mats::ts::parseVct(s, &v))
      for (const mats::ts::VctChannel& c : v.channels) epg_->sourceToProgram[c.sourceId] = c.programNumber;
  } else if (s.tableId == mats::ts::kTidAtscStt) {
    mats::ts::SttTable st;
    if (mats::ts::parseStt(s, &st)) epg_->gpsUtcOffset = st.gpsUtcOffset;
  } else if (s.tableId == mats::ts::kTidAtscEit) {
    mats::ts::AtscEitTable e;
    if (mats::ts::parseAtscEit(s, &e, epg_->gpsUtcOffset)) {
      auto& m = epg_->atscEvents[e.sourceId];
      for (const mats::ts::AtscEvent& ev : e.events) m[ev.eventId] = ev;
      epg_->dirty = true;
    }
  }
}

// ------------------------------------------------------------------------------------------------ PES

void SaWorker::refreshClassification(bool force) {
  const int64_t now = monoNs();
  if (!force && now - lastClassifyNs_ < 100 * kMs) return;
  lastClassifyNs_ = now;
  classifyFrom(content_->snapshot(false, false));
}

void SaWorker::classifyFrom(const mats::ts::TsSnapshot& snap) {
  bool allPmts = !snap.services.empty();
  for (const mats::ts::ServiceInfo& s : snap.services) allPmts = allPmts && s.pmtReceived;
  // PMT components first: a PID is known as soon as its PMT arrived, even before its first packet.
  for (const mats::ts::ServiceInfo& s : snap.services)
    for (const mats::ts::ServiceComponent& c : s.components) {
      if (c.kind != mats::ts::PidKind::Video && c.kind != mats::ts::PidKind::Audio) continue;
      PidClass& cl = classes_[c.pid];
      cl.kind = c.kind;
      if (!c.codec.empty()) cl.codec = c.codec;
      if (!c.language.empty()) cl.language = c.language;
      if (pidProgram_.find(c.pid) == pidProgram_.end()) pidProgram_[c.pid] = s.programNumber;
    }
  for (const mats::ts::PidInfo& p : snap.pids) {
    if (p.kind != mats::ts::PidKind::Video && p.kind != mats::ts::PidKind::Audio) {
      // Not an ES we process: classify it once it is referenced (or all PMTs are known) so its PES are dropped.
      if ((!p.serviceIds.empty() || allPmts || p.kind != mats::ts::PidKind::Unknown) && classes_.find(p.pid) == classes_.end()) {
        PidClass c;
        c.kind = p.kind;
        classes_[p.pid] = c;
      }
      continue;
    }
    PidClass& c = classes_[p.pid];
    c.kind = p.kind;
    if (!p.codec.empty()) c.codec = p.codec;  // refined by payload sniffing
    if (!p.language.empty()) c.language = p.language;
    if (!p.serviceIds.empty()) pidProgram_[p.pid] = p.serviceIds.front();
  }
  allPmtsKnown_ = allPmts;
  updatePesPidFilter();
}

void SaWorker::updatePesPidFilter() {
  std::vector<uint16_t> wanted;
  for (const auto& kv : classes_)
    if (kv.second.kind == mats::ts::PidKind::Video || kv.second.kind == mats::ts::PidKind::Audio)
      wanted.push_back(kv.first);
  // Payload collection is narrowed only once every PMT is known (until then all PES PIDs are delivered).
  if (!allPmtsKnown_ || wanted.empty() || wanted == pesPids_) return;
  pesPids_ = wanted;
  content_->setPesCallback([this](const mats::ts::PesPacket& p) { pesQueue_.push_back(p); }, wanted);
}

void SaWorker::processPes() {
  if (pesQueue_.empty() && unclassified_.empty()) return;
  std::vector<mats::ts::PesPacket> q;
  q.swap(pesQueue_);
  bool needClassify = false;
  for (mats::ts::PesPacket& p : q) {
    auto it = classes_.find(p.pid);
    if (it == classes_.end()) {
      std::deque<mats::ts::PesPacket>& u = unclassified_[p.pid];
      if (u.size() < kMaxUnclassifiedPes) u.push_back(std::move(p));
      needClassify = true;
      continue;
    }
    processOnePes(p);
  }
  if (needClassify || !unclassified_.empty()) {
    refreshClassification(false);
    for (auto it = unclassified_.begin(); it != unclassified_.end();) {
      if (classes_.find(it->first) == classes_.end()) {
        ++it;
        continue;
      }
      for (const mats::ts::PesPacket& p : it->second) processOnePes(p);
      it = unclassified_.erase(it);
    }
  }
}

void SaWorker::processOnePes(const mats::ts::PesPacket& pes) {
  const PidClass& cls = classes_[pes.pid];
  if (pes.payload.empty()) return;
  const int64_t now = monoNs();
  (void)now;
  if (cls.kind == mats::ts::PidKind::Video) {
    std::unique_ptr<VideoTrack>& tp = video_[pes.pid];
    if (!tp) {
      tp.reset(new VideoTrack());
      tp->pid = pes.pid;
      tp->codec = cls.codec;
      tp->live = live_;
      tp->anchorMs = QDateTime::currentMSecsSinceEpoch();
    }
    VideoTrack& t = *tp;
#if defined(MATS_GUI_HAVE_CODEC)
    auto makeAnalyzer = [&]() {
      mats::codec::VideoEsAnalyzer::Options o;
      o.maxStoredPictures = 256;
      o.keepSeiJson = false;
      o.collectSyntaxUnits = esIndexing_;
      o.maxStoredUnits = 8192;
      o.retainStreamBytes = false;
      o.collectDpb = false;
      o.maxStoredSnapshots = 16;
      t.codecId = mats::codec::codecIdFromName(t.codec);
      t.es.reset(new mats::codec::VideoEsAnalyzer(t.codecId, o));
      t.esBase = -1;
      t.lastUnit = -1;
      t.recent.clear();
      t.pendingVcl.clear();
      VideoTrack* tr = &t;
      t.es->setPictureCallback([tr](const mats::codec::PictureInfo& pic) {
        RecentPicture r;
        r.decodeIndex = pic.decodeIndex;
        r.offset = pic.byteOffset;
        r.size = pic.sizeBytes;
        r.type = pic.typeChar() == '?' ? 'P' : pic.typeChar();
        if (r.type == 'i') r.type = 'I';
        if (r.type == 'p' || r.type == 'S') r.type = 'P';
        if (r.type == 'b') r.type = 'B';
        r.pts = pic.pts;
        r.dts = pic.dts;
        tr->recent.push_back(r);
        while (tr->recent.size() > 96) tr->recent.pop_front();
        GopPicture g;
        g.decodeIndex = pic.decodeIndex;
        g.type = r.type;
        g.sizeBytes = int(std::min<int64_t>(pic.sizeBytes, 0x7FFFFFFF));
        g.structure = pic.fieldStructure == mats::codec::FieldStructure::TopField ? 1 : pic.fieldStructure == mats::codec::FieldStructure::BottomField ? 2 : 0;
        g.randomAccess = pic.isKeyFrame;
        const double fps = tr->es ? tr->es->frameRate() : 0.0;
        const int64_t frameDur = fps > 1.0 ? int64_t(std::llround(90000.0 / fps)) : 3600;
        if (pic.pts != INT64_MIN) {
          if (tr->ptsBase == INT64_MIN) tr->ptsBase = pic.pts;
          g.presentationIndex = qint64(std::llround(double(mats::ptsDiff(pic.pts, tr->ptsBase)) / double(frameDur)));
          g.ptsSec = double(pic.pts) / 90000.0;
        } else {
          g.presentationIndex = pic.decodeIndex;
        }
        // live: arrival time; files: stream time (PTS) relative to the first picture, anchored at the analysis start
        g.wallTime = tr->live || pic.pts == INT64_MIN ? QDateTime::currentDateTimeUtc()
                                                      : QDateTime::fromMSecsSinceEpoch(tr->anchorMs + qint64(mats::ptsDiff(pic.pts, tr->ptsBase) / 90));
        tr->gopOut.push_back(g);
      });
    };
    if (!t.es) makeAnalyzer();
    if (t.expectedEs >= 0 && pes.esOffset != t.expectedEs) makeAnalyzer();  // ES gap (CC error / truncated PES): restart
    if (t.esBase < 0) t.esBase = pes.esOffset;
    t.expectedEs = pes.esOffset + int64_t(pes.payload.size());
    t.es->feedPes(pes.payload.data(), pes.payload.size(), pes.pts == mats::kInvalidTimestamp ? INT64_MIN : pes.pts,
                  pes.dts == mats::kInvalidTimestamp ? INT64_MIN : pes.dts, pes.byteOffset);
    // ES items for the syntax index (SPS / PPS / SEI / slices at their exact file offsets)
    if (esIndexing_) {
      std::shared_ptr<mats::ts::StreamIndex> idx = outer_->index();
      const std::vector<mats::codec::SyntaxUnit>& units = t.es->syntaxUnits();
      size_t start = units.size();
      while (start > 0 && units[start - 1].index > t.lastUnit) --start;
      const QString prefix = codecShort(t.codec);
      for (size_t i = start; i < units.size(); ++i) {
        const mats::codec::SyntaxUnit& u = units[i];
        t.lastUnit = u.index;
        const std::string typeName = mats::codec::syntaxUnitTypeName(t.codecId, u);
        if (u.isVcl) {
          t.pendingVcl.emplace_back(u.offset, typeName);
          continue;
        }
        mats::ts::IndexColor color = mats::ts::IndexColor::Other;
        const QString tn = QString::fromStdString(typeName);
        if (u.isHeader || tn.contains(QLatin1String("PS")) || tn.contains(QLatin1String("sequence"), Qt::CaseInsensitive) ||
            tn.contains(QLatin1String("SEQUENCE")))
          color = mats::ts::IndexColor::ParameterSet;
        else if (tn.contains(QLatin1String("SEI")) || tn.contains(QLatin1String("user_data")) || tn.contains(QLatin1String("METADATA")))
          color = mats::ts::IndexColor::Sei;
        idx->addEsItem(pes.pid, t.esBase + u.offset, (prefix + QLatin1Char(' ') + tn).toStdString(), color);
      }
      // resolve slices against completed pictures
      std::vector<std::pair<int64_t, std::string>> still;
      for (const auto& pv : t.pendingVcl) {
        RecentPicture* pic = nullptr;
        for (RecentPicture& r : t.recent)
          if (pv.first >= r.offset && pv.first < r.offset + r.size) pic = &r;
        if (!pic) {
          still.push_back(pv);
          continue;
        }
        const mats::ts::IndexColor color = pic->type == 'I' ? mats::ts::IndexColor::SliceI : pic->type == 'B' ? mats::ts::IndexColor::SliceB : mats::ts::IndexColor::SliceP;
        const QString label = QStringLiteral("%1 %2 Frame #%3 slice #%4 (%5)").arg(prefix).arg(QLatin1Char(pic->type)).arg(pic->decodeIndex).arg(pic->slices++).arg(QString::fromStdString(pv.second));
        idx->addEsItem(pes.pid, t.esBase + pv.first, label.toStdString(), color, pic->pts == INT64_MIN ? mats::kInvalidTimestamp : pic->pts,
                       pic->dts == INT64_MIN ? mats::kInvalidTimestamp : pic->dts);
      }
      if (still.size() > 512) {  // never matched (parse problem): emit them unlabelled
        for (const auto& pv : still) idx->addEsItem(pes.pid, t.esBase + pv.first, (prefix + QStringLiteral(" slice (") + QString::fromStdString(pv.second) + QLatin1Char(')')).toStdString(), mats::ts::IndexColor::SliceP);
        still.clear();
      }
      t.pendingVcl.swap(still);
    }
    // codec summary for the service badges (every 2 s)
    if (now - t.lastSummaryNs > 2000 * kMs && t.es->pictureCount() > 0) {
      t.lastSummaryNs = now;
      const auto params = t.es->encoderParameters();
      VideoSummary s;
      s.codec = codecDisplay(t.codec);
      const int w = t.es->width(), h = t.es->height();
      const QString scan = paramValue(params, "Scan").isEmpty() ? paramValue(params, "Source scan") : paramValue(params, "Scan");
      if (w > 0 && h > 0) s.resolution = QStringLiteral("%1x%2%3").arg(w).arg(h).arg(scan.contains(QLatin1String("interlace"), Qt::CaseInsensitive) ? QLatin1Char('i') : QLatin1Char('p'));
      // "High (profile_idc 100, ...)" + "3.0" / "Main 10 (general_profile_idc 2)" + "Main @ L3.1" / MPEG-2 "Main@Main"
      auto beforeParen = [](const QString& text) { return text.section(QStringLiteral(" ("), 0, 0).trimmed(); };
      QString profile = beforeParen(paramValue(params, "Profile"));
      QString level = beforeParen(paramValue(params, "Level"));
      const QString tierLevel = paramValue(params, "Tier / Level");
      if (level.isEmpty() && tierLevel.contains(QLatin1String("@ L"))) level = tierLevel.section(QStringLiteral("@ L"), 1).trimmed();
      if (profile.isEmpty() || profile.startsWith(QLatin1String("not signalled"))) {
        profile = paramValue(params, "Profile / Level");
        level.clear();
      }
      s.profileLevel = level.isEmpty() ? profile : profile + QLatin1Char('@') + level;
      const QString chroma = paramValue(params, "Chroma format");
      const QString depth = paramValue(params, "Bit depth");
      s.chroma = (chroma.section(QLatin1Char(' '), 0, 0) + QLatin1Char(' ') + (depth.isEmpty() ? QString() : depth.section(QLatin1Char(' '), 0, 0) + QStringLiteral(" bit"))).trimmed();
      s.frameRate = std::round(t.es->frameRate() * 100.0) / 100.0;
      t.summary = s;
      t.summaryValid = true;
      videoSummary_.insert(int(t.pid), s);
    }
#endif
#if defined(MATS_GUI_HAVE_MEDIA)
    // thumbnail: decode one random access picture about every 2 s
    if (cfg_.thumbnails && t.thumbFailures < 8 && now - t.lastThumbNs >= kThumbIntervalNs && isKeyPes(t.codec, pes.payload)) {
      t.lastThumbNs = now;
      mats::media::VideoDecoder dec;
      mats::media::VideoDecoderOptions o;
      o.threads = 1;
      bool got = false;
      if (dec.openRaw(ffmpegVideoName(t.codec), o).ok()) {
        dec.sendRaw(pes.payload.data(), pes.payload.size(), pes.pts == mats::kInvalidTimestamp ? INT64_MIN : pes.pts);
        dec.sendRaw(nullptr, 0);
        dec.flush();
        mats::VideoFrame f;
        for (int k = 0; k < 8; ++k) {
          const mats::media::DecodeResult r = dec.receive(&f);
          if (r == mats::media::DecodeResult::Frame) {
            got = f.valid();
            break;
          }
          if (r != mats::media::DecodeResult::NeedInput) break;
        }
        if (got) {
          double dar = double(f.width) / double(std::max(1, f.height));
          if (f.sarNum > 0 && f.sarDen > 0) dar = dar * double(f.sarNum) / double(f.sarDen);
          const int tw = kThumbWidth;
          const int th = std::max(16, int(std::lround(double(tw) / std::max(0.1, dar))) & ~1);
          mats::media::Scaler scaler;
          std::vector<uint8_t> bgra;
          int stride = 0;
          if (scaler.toBgra8(f, tw, th, &bgra, &stride).ok() && !bgra.empty()) {
            t.thumb = QImage(bgra.data(), tw, th, stride, QImage::Format_ARGB32).copy();
            t.thumbDirty = true;
            t.thumbFailures = 0;
          }
        }
      }
      if (!got) ++t.thumbFailures;
    }
#endif
    return;
  }
  if (cls.kind == mats::ts::PidKind::Audio) {
    std::unique_ptr<AudioTrack>& ap = audio_[pes.pid];
    if (!ap) {
      ap.reset(new AudioTrack());
      ap->pid = pes.pid;
      ap->codec = cls.codec;
      ap->language = cls.language;
    }
    AudioTrack& a = *ap;
#if defined(MATS_GUI_HAVE_CODEC)
    if (esIndexing_) {
      if (!a.es || (a.expectedEs >= 0 && pes.esOffset != a.expectedEs) || a.es->frames().size() > 20000) {
        a.es.reset(new mats::codec::AudioEsAnalyzer(mats::codec::codecIdFromName(a.codec == "latm" ? "aac_latm" : a.codec)));
        a.esBase = -1;
        a.framesDone = 0;
      }
      if (a.esBase < 0) a.esBase = pes.esOffset;
      a.expectedEs = pes.esOffset + int64_t(pes.payload.size());
      a.es->feed(pes.payload.data(), pes.payload.size(), pes.pts == mats::kInvalidTimestamp ? INT64_MIN : pes.pts);
      const auto& frames = a.es->frames();
      std::shared_ptr<mats::ts::StreamIndex> idx = outer_->index();
      const QString prefix = codecShort(a.codec);
      for (size_t i = a.framesDone; i < frames.size(); ++i) {
        const mats::codec::AudioFrameInfo& f = frames[i];
        idx->addEsItem(pes.pid, a.esBase + f.offset, QStringLiteral("%1 Audio Frame #%2").arg(prefix).arg(a.frameNo++).toStdString(),
                       mats::ts::IndexColor::AudioFrame, f.pts == INT64_MIN ? mats::kInvalidTimestamp : f.pts);
      }
      a.framesDone = frames.size();
    }
#endif
#if defined(MATS_GUI_HAVE_MEDIA)
    // levels + loudness: every audio PID of a program (bounded number of decoders; the selected service first)
    const int sel = selectedService_.load();
    const auto pit = pidProgram_.find(pes.pid);
    int decoders = 0;
    for (const auto& kv : audio_)
      if (kv.second->dec) ++decoders;
    const bool selected = sel >= 0 && pit != pidProgram_.end() && pit->second == sel;
    const bool wanted = pit != pidProgram_.end() && (a.dec != nullptr || decoders < kMaxAudioDecoders || selected);
    if (!wanted) {
      if (a.dec) {
        a.dec.reset();
#if defined(MATS_GUI_HAVE_QC)
        a.loud.reset();
#endif
        a.accSamples = 0;
      }
      return;
    }
    if (!a.dec && !a.decodeFailed) {
      a.dec.reset(new mats::media::AudioDecoder());
      if (!a.dec->openRaw(ffmpegAudioName(a.codec)).ok()) {
        a.dec.reset();
        a.decodeFailed = true;
        return;
      }
    }
    if (!a.dec) return;
    a.dec->sendRaw(pes.payload.data(), pes.payload.size(), pes.pts == mats::kInvalidTimestamp ? INT64_MIN : pes.pts);
    mats::AudioFrame fr;
    while (a.dec->receive(&fr) == mats::media::DecodeResult::Frame) {
      if (fr.channels <= 0 || fr.nbSamples <= 0) continue;
      if (fr.channels != a.channels || fr.sampleRate != a.sampleRate) {
        a.channels = fr.channels;
        a.sampleRate = fr.sampleRate;
        a.sumSq.assign(size_t(a.channels), 0.0);
        a.peak.assign(size_t(a.channels), 0.f);
        a.accSamples = 0;
#if defined(MATS_GUI_HAVE_QC)
        a.loud.reset(new mats::qc::LoudnessMeter());
#endif
      }
      for (int i = 0; i < fr.nbSamples; ++i)
        for (int c = 0; c < fr.channels; ++c) {
          const float v = fr.samples[size_t(i) * size_t(fr.channels) + size_t(c)];
          a.sumSq[size_t(c)] += double(v) * double(v);
          a.peak[size_t(c)] = std::max(a.peak[size_t(c)], std::fabs(v));
        }
      a.accSamples += fr.nbSamples;
#if defined(MATS_GUI_HAVE_QC)
      if (a.loud) a.loud->process(fr);
#endif
    }
#endif
    return;
  }
}

void SaWorker::finishTracks() {
#if defined(MATS_GUI_HAVE_CODEC)
  for (auto& kv : video_)
    if (kv.second->es) kv.second->es->flush();
#endif
}

// ------------------------------------------------------------------------------------------------ recording

void SaWorker::handleRecording(const uint8_t* data, size_t size) {
  {
    std::lock_guard<std::mutex> lock(recordMutex_);
    if (recordChanged_) {
      recordChanged_ = false;
      if (recordFile_) {
        std::fclose(recordFile_);
        recordFile_ = nullptr;
      }
      if (!recordPath_.isEmpty()) {
#ifdef _WIN32
        recordFile_ = _wfopen(reinterpret_cast<const wchar_t*>(recordPath_.utf16()), L"wb");
#else
        recordFile_ = std::fopen(recordPath_.toLocal8Bit().constData(), "wb");
#endif
        mats::Event e;
        e.wallTimeNs = mats::nowWallNs();
        e.source = cfg_.source.toStdString();
        e.category = "System";
        e.code = recordFile_ ? "record_started" : "record_failed";
        e.severity = recordFile_ ? mats::Severity::Info : mats::Severity::Error;
        e.message = (recordFile_ ? "recording to " : "cannot open record file ") + recordPath_.toStdString();
        onEvent(e);
      }
    }
  }
  if (recordFile_ && size > 0) std::fwrite(data, 1, size, recordFile_);
}

// ------------------------------------------------------------------------------------------------ main loop

void SaWorker::run() {
  QString error;
  bool ok = true;
  const int64_t startNs = monoNs();
  mats::Status st = source_->open();
  if (!st.ok()) {
    ok = false;
    error = QString::fromStdString(st.message());
  }
  const int64_t publishNs = live_ ? int64_t(qBound(200, cfg_.timesliceMs, 1000)) * kMs : 300 * kMs;
  int64_t lastTick = monoNs();
  lastPublishWallNs_ = monoNs();
  mats::net::DataChunk chunk;
  while (ok && !stop_) {
    if (paused_ && !live_) {
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      continue;
    }
    chunk.data.clear();
    const mats::Status rs = source_->read(&chunk, 100);
    if (!rs.ok()) {
      ok = false;
      error = QString::fromStdString(rs.message());
      break;
    }
    if (!chunk.data.empty()) {
      handleRecording(chunk.data.data(), chunk.data.size());
      outer_->feed(chunk.data.data(), chunk.data.size(), live_ ? chunk.arrivalWallNs : mats::nowWallNs());
      bytesRead_ += chunk.data.size();
      processPes();
    } else {
      handleRecording(nullptr, 0);
      if (source_->eof()) break;
    }
    const int64_t now = monoNs();
    if (live_ && now - lastTick >= 100 * kMs) {
      lastTick = now;
      outer_->tick();
      if (inner_) inner_->tick();
    }
    if (now - lastPublishWallNs_ >= publishNs && !paused_) publish(false);
    else {
      std::lock_guard<std::mutex> lock(carryMutex_);
      if (carry_ && !*inFlight_) post(nullptr);
    }
  }
  outer_->flush();
  if (inner_) inner_->flush();
  processPes();
  finishTracks();
  processPes();
  if (!ok && error.isEmpty()) error = QStringLiteral("input error");
  // Final update (end of input): wait (bounded) for the GUI to consume the previous one so nothing stays in the carry.
  // On a stop request the GUI thread is waiting in join() and drops late updates anyway: no final publish.
  if (!stop_) {
    for (int i = 0; i < 300 && *inFlight_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    *inFlight_ = false;
    publish(true);
  }
  source_->close();
  if (recordFile_) {
    std::fclose(recordFile_);
    recordFile_ = nullptr;
  }
  const double secs = double(monoNs() - startNs) / 1e9;
  const QString stats = QStringLiteral("%1 MB in %2 s, %3 MB/s").arg(double(bytesRead_) / 1e6, 0, 'f', 1).arg(secs, 0, 'f', 2).arg(secs > 0 ? double(bytesRead_) / 1e6 / secs : 0.0, 0, 'f', 1);
  const QString message = ok ? (stop_ ? QStringLiteral("stopped, ") : QStringLiteral("end of input, ")) + stats : error;
  StreamAnalyzerController* ctl = controller_;
  const quint64 gen = generation_;
  QMetaObject::invokeMethod(ctl, [ctl, ok, message, gen]() { ctl->onWorkerFinished(ok, message, gen); }, Qt::QueuedConnection);
}

void SaWorker::post(std::shared_ptr<SaUpdate> u) {
  // carryMutex_ is held by the caller when u == nullptr
  if (u) {
    if (carry_)
      carry_->merge(std::move(*u));
    else
      carry_ = std::move(u);
  }
  if (!carry_ || *inFlight_) return;
  *inFlight_ = true;
  std::shared_ptr<SaUpdate> send = std::move(carry_);
  carry_.reset();
  StreamAnalyzerController* ctl = controller_;
  std::shared_ptr<std::atomic<bool>> flag = inFlight_;
  const quint64 gen = generation_;
  QMetaObject::invokeMethod(ctl, [ctl, send, flag, gen]() {
    ctl->applyUpdate(send, gen);
    flag->store(false);
  }, Qt::QueuedConnection);
}

// ------------------------------------------------------------------------------------------------ publish

void SaWorker::publish(bool final) {
  const int64_t now = monoNs();
  const double wallDt = double(now - lastPublishWallNs_) / 1e9;
  lastPublishWallNs_ = now;
  auto u = std::make_shared<SaUpdate>();
  u->finished = final;

  mats::ts::TsSnapshot snap = content_->snapshot(true, false);
  classifyFrom(snap);  // new PIDs / PMT versions
  const mats::ts::TsSnapshot outerSnap = inner_ ? outer_->snapshot(false, false) : mats::ts::TsSnapshot();
  const bool useOuterView = inner_ && snap.packets == 0;  // T2-MI mode before any inner TS: show the carrier
  const mats::ts::TsSnapshot& view = useOuterView ? outerSnap : snap;

  // transport + PIDs + services
  u->hasTransport = true;
  u->tsId = std::max(0, view.transportStreamId);
  u->onid = std::max(0, view.originalNetworkId);
  u->networkName = qs(view.networkName);
  u->hasPids = true;
  u->pids = convertPids(view);
  u->hasServices = true;
  u->services = convertServices(view, videoSummary_);

  // SI tables
  fillSiTables(view, u.get());

  // ETR 290 (changed states only)
  for (const mats::ts::Etr290Status& s : view.etr290) {
    const Etr290State e = convertEtr290(s);
    const auto it = sentEtr_.find(e.code);
    if (it == sentEtr_.end() || it->count != e.count || it->active != e.active || it->implemented != e.implemented) {
      sentEtr_.insert(e.code, e);
      u->etr290.append(e);
    }
  }

  // bitrate per timeslice + PCR samples (reference PCR PID, stream time)
  for (const BitrateSample& b : bitrate_) u->bitrate.append(b);
  bitrate_.clear();
  if (snap.hasSeries) {
    const auto& iv = snap.series.pcrInterval.samples();
    const auto& ac = snap.series.pcrAccuracy.samples();
    auto ai = ac.begin();
    double lastAcc = 0;
    double maxT = lastPcrSeriesT_;
    for (const mats::TimeSample& s : iv) {
      if (s.t <= lastPcrSeriesT_) continue;
      while (ai != ac.end() && ai->t < s.t) {
        lastAcc = ai->v;
        ++ai;
      }
      if (ai != ac.end() && ai->t == s.t) lastAcc = ai->v;
      PcrSample p;
      p.timeSec = s.t;
      p.intervalMs = s.v;
      p.accuracyNs = lastAcc;
      u->pcr.append(p);
      maxT = std::max(maxT, s.t);
    }
    lastPcrSeriesT_ = maxT;
  }

  // GOP pictures + thumbnails
  for (auto& kv : video_) {
    VideoTrack& t = *kv.second;
    const auto pp = pidProgram_.find(t.pid);
    if (pp == pidProgram_.end()) {
      t.gopOut.clear();
      continue;
    }
    // every program that uses this PID gets the pictures (normally exactly one)
    for (const ServiceInfo& s : u->services) {
      if (s.videoPid != int(t.pid)) continue;
      if (!t.gopOut.empty()) u->gop[s.programNumber] += QVector<GopPicture>(t.gopOut.begin(), t.gopOut.end());
      if (t.thumbDirty) u->thumbnails.insert(s.programNumber, t.thumb);
    }
    t.gopOut.clear();
    t.thumbDirty = false;
  }

  fillAudio(u.get(), view);
  fillEpg(u.get());
  fillTeletext(u.get());

  // events
  {
    std::lock_guard<std::mutex> lock(eventMutex_);
    const size_t n = std::min(events_.size(), kMaxEventsPerUpdate);
    for (size_t i = 0; i < n; ++i) u->events.append(events_[i]);
    const uint64_t extra = uint64_t(events_.size() - n) + eventsDropped_;
    events_.clear();
    eventsDropped_ = 0;
    if (extra > 0) {
      mats::Event e;
      e.wallTimeNs = mats::nowWallNs();
      e.source = cfg_.source.toStdString();
      e.category = "System";
      e.code = "events_suppressed";
      e.severity = mats::Severity::Info;
      e.message = "Stream Analyzer: " + std::to_string(extra) + " further events in this update not listed (see ETR 290 / TR 101 290 panels)";
      u->events.append(e);
    }
  }

  // status
  u->hasStatus = true;
  AnalyzerStatus& st = u->status;
  st.inputAddress = inputLabel_;
  st.inputType = inputType_;
  static const char* kModes[] = {"Raw TS", "DVB-T2 (T2-MI)", "ATSC"};
  st.mode = QLatin1String(kModes[qBound(0, cfg_.mode, 2)]);
  if (inner_) {
    st.mode += outerSnap.t2mi.detected ? QStringLiteral(" PID %1, PLP %2").arg(outerSnap.t2mi.pid).arg(outerSnap.t2mi.extractedPlp)
                                       : QStringLiteral(" - no T2-MI stream found yet");
  }
  const mats::ts::TsSnapshot& tsView = inner_ ? outerSnap : snap;
  st.tsBitrateBps = tsView.muxRateBps;
  if (live_)
    st.packetsPerSecond = wallDt > 0 ? double(int64_t(tsView.packets) - lastPublishPackets_) / wallDt : 0.0;
  else
    st.packetsPerSecond = tsView.muxRateBps / (188.0 * 8.0);
  lastPublishPackets_ = int64_t(tsView.packets);
  st.pcrOk = true;
  for (const mats::ts::Etr290Status& s : tsView.etr290)
    if (s.active && (s.id == "PCR_error" || s.id == "PCR_repetition_error" || s.id == "PCR_accuracy_error" || s.id == "PCR_discontinuity_indicator_error")) st.pcrOk = false;
  if (tsView.timing.referencePcrPid < 0) st.pcrOk = false;
  st.running = !final;
  st.paused = paused_;
  st.recording = recordFile_ != nullptr;
  if (!live_ && fileSize_ > 0) {
    u->progress = std::min(1.0, double(bytesRead_) / double(fileSize_));
    st.progress = final ? 1.0 : u->progress;
  }
  if (live_) {
    const mats::net::QosStats q = source_->qosSnapshot();
    const mats::net::InputStats is = source_->stats();
    QStringList parts;
    parts << QStringLiteral("in %1").arg(AnalyzerModel::formatBitrate(is.bitrateBps));
    if (q.rtp.active) parts << QStringLiteral("RTP lost %1, jitter %2 ms").arg(qulonglong(q.rtp.lost)).arg(q.rtp.jitterMs, 0, 'f', 2);
    if (q.mdi.active) parts << QStringLiteral("MDI %1:%2").arg(q.mdi.dfMs, 0, 'f', 1).arg(q.mdi.mlr, 0, 'f', 0);
    st.qos = parts.join(QStringLiteral(", "));
  }
  st.packets = qint64(tsView.packets);
  u->streamTimeSec = double(snap.streamTimeNs) / 1e9;
  firstPublish_ = false;
  std::lock_guard<std::mutex> lock(carryMutex_);
  post(u);
}

void SaWorker::fillSiTables(const mats::ts::TsSnapshot& snap, SaUpdate* u) {
  bool changed = firstPublish_;
  std::map<SectionKey, std::pair<int, uint64_t>> sig;
  for (const mats::ts::TableInfo& t : snap.tables) sig[sectionKey(t.pid, t.tableId, t.tableIdExtension)] = {t.version, uint64_t(t.sectionsReceived) | (uint64_t(t.crcErrors) << 16)};
  if (sig != siSignature_) changed = true;
  // repetition statistics (labels) are refreshed every 5 s even without a structural change
  const int64_t now = monoNs();
  if (!changed && now - lastSiRefreshNs_ < 5000 * kMs) return;
  lastSiRefreshNs_ = now;
  // group -> nodes
  struct Group {
    int order = 0;
    QString label;
    QVector<SiNode> children;
    std::set<uint16_t> pids;
  };
  std::map<QString, Group> groups;
  for (const mats::ts::TableInfo& t : snap.tables) {
    const SectionKey key = sectionKey(t.pid, t.tableId, t.tableIdExtension);
    QByteArray section;
    {
      std::lock_guard<std::mutex> lock(sectionMutex_);
      const auto it = rawSections_.find(key);
      if (it != rawSections_.end() && !it->second.empty())
        section = QByteArray(reinterpret_cast<const char*>(it->second.begin()->second.data()), int(it->second.begin()->second.size()));
    }
    const auto prev = siSignature_.find(key);
    const bool tableChanged = prev == siSignature_.end() || prev->second != sig[key] || siCache_.find(key) == siCache_.end();
    SiNode node;
    if (tableChanged) {
      const mats::Json tree = content_->tableTree(t.pid, t.tableId, t.tableIdExtension);
      // The tree's first level is the section header + one decoded table object: show the table object first.
      node = tableNode(t, tree, section);
      siCache_[key] = node;
    } else {
      node = tableNode(t, mats::Json(), section);  // fresh value / repetition line
      SiNode cached = siCache_[key];
      cached.value = node.value;
      if (!cached.children.isEmpty() && !node.children.isEmpty()) cached.children[0] = node.children[0];
      node = cached;
    }
    const QString gl = tableGroupLabel(t.tableId, t.pid, t.name);
    Group& g = groups[gl];
    g.label = gl;
    g.order = tableGroupOrder(t.tableId);
    g.pids.insert(t.pid);
    g.children.append(node);
  }
  siSignature_ = sig;
  std::vector<Group*> ordered;
  for (auto& kv : groups) ordered.push_back(&kv.second);
  std::sort(ordered.begin(), ordered.end(), [](const Group* a, const Group* b) { return a->order != b->order ? a->order < b->order : a->label < b->label; });
  u->hasSi = true;
  for (Group* g : ordered) {
    SiNode n;
    n.label = g->label;
    if (g->pids.size() == 1)
      n.value = QStringLiteral("PID 0x%1, %2 sub-table(s)").arg(*g->pids.begin(), 4, 16, QLatin1Char('0')).arg(g->children.size());
    else
      n.value = QStringLiteral("%1 sub-tables on %2 PIDs").arg(g->children.size()).arg(g->pids.size());
    std::sort(g->children.begin(), g->children.end(), [](const SiNode& a, const SiNode& b) { return a.label < b.label; });
    n.children = g->children;
    if (!n.children.isEmpty()) n.sectionData = n.children.first().sectionData;
    u->si.append(n);
  }
  if (inner_) {
    const mats::ts::TsSnapshot o = outer_->snapshot(false, false);
    SiNode t2 = jsonToSiNode(QStringLiteral("T2-MI"), o.t2mi.toJson(), QByteArray());
    t2.value = o.t2mi.detected ? QStringLiteral("PID 0x%1, %2 PLP(s)").arg(o.t2mi.pid, 4, 16, QLatin1Char('0')).arg(o.t2mi.plps.size()) : QStringLiteral("not detected");
    u->si.prepend(t2);
  }
}

void SaWorker::fillEpg(SaUpdate* u) {
  const int64_t now = monoNs();
#if MATS_SA_HAVE_EPG
  const std::shared_ptr<mats::ts::EpgModel> dvbEpg = content_->epg();
  if (dvbEpg) {
    const uint64_t updates = dvbEpg->stats().updates;
    if (updates != epg_->lastDvbUpdates) {
      epg_->lastDvbUpdates = updates;
      epg_->dirty = true;
    }
  }
#else
  if (firstPublish_) u->demoEpg = true;
#endif
  if (!epg_->dirty || now - lastEpgPublishNs_ < 1000 * kMs) return;
  lastEpgPublishNs_ = now;
  epg_->dirty = false;
  u->hasEpg = true;
#if MATS_SA_HAVE_EPG
  auto toEvent = [](const mats::ts::EpgEvent& e, const mats::ts::EpgServiceKey& key, bool pf, bool following) {
    EpgEvent o;
    o.serviceId = key.sid;
    o.eventId = e.eventId;
    o.tableId = e.tableId != 0 ? e.tableId : 0x4E;
    o.eitPid = 0x12;
    o.tsId = key.tsid;
    o.start = e.startUnix >= 0 ? QDateTime::fromSecsSinceEpoch(e.startUnix).toUTC() : QDateTime();
    o.durationSec = std::max(0, e.durationSec);
    o.title = qs(e.name);
    o.shortText = qs(e.shortText);
    o.description = qs(e.extendedText.empty() ? e.shortText : e.extendedText);
    o.language = qs(e.language);
    o.genre = e.content.empty() ? QString() : qs(e.content.front().name());
    o.runningStatus = e.runningStatus;
    o.presentFollowing = pf;
    o.following = following;
    return o;
  };
  for (const mats::ts::EpgServiceInfo& si : dvbEpg ? dvbEpg->serviceInfos() : std::vector<mats::ts::EpgServiceInfo>()) {
    mats::ts::EpgNowNext nn;
    std::set<uint16_t> pfIds;
    if (dvbEpg->nowNext(si.key, &nn)) {
      if (nn.hasPresent) {
        EpgEvent e = toEvent(nn.present, si.key, true, false);
        e.tableId = si.actual ? 0x4E : 0x4F;
        u->epg.append(e);
        pfIds.insert(nn.present.eventId);
      }
      if (nn.hasFollowing) {
        EpgEvent e = toEvent(nn.following, si.key, true, true);
        e.tableId = si.actual ? 0x4E : 0x4F;
        u->epg.append(e);
        pfIds.insert(nn.following.eventId);
      }
    }
    for (const mats::ts::EpgEvent& ev : dvbEpg->events(si.key, 0, INT64_MAX / 4)) {
      if (pfIds.count(ev.eventId)) continue;
      u->epg.append(toEvent(ev, si.key, false, false));
    }
  }
#endif
  for (const auto& src : epg_->atscEvents) {
    const auto pit = epg_->sourceToProgram.find(src.first);
    const int program = pit != epg_->sourceToProgram.end() ? pit->second : int(src.first);
    for (const auto& kv : src.second) {
      const mats::ts::AtscEvent& ev = kv.second;
      EpgEvent o;
      o.serviceId = program;
      o.eventId = ev.eventId;
      o.tableId = mats::ts::kTidAtscEit;
      o.eitPid = 0x1FFB;
      o.start = QDateTime::fromSecsSinceEpoch(mats::ts::gpsSecondsToUnix(ev.startTimeGps, epg_->gpsUtcOffset)).toUTC();
      o.durationSec = int(ev.lengthSeconds);
      o.title = qs(ev.title);
      o.presentFollowing = false;
      u->epg.append(o);
    }
  }
}

void SaWorker::fillTeletext(SaUpdate* u) {
#if MATS_SA_HAVE_TELETEXT
  const int64_t now = monoNs();
  if (now - lastTeletextPublishNs_ < 2000 * kMs) return;
  std::vector<std::pair<uint16_t, std::shared_ptr<mats::ts::TeletextDecoder>>> decoders;
  for (uint16_t pid : content_->teletextPids())
    if (std::shared_ptr<mats::ts::TeletextDecoder> d = content_->teletextDecoder(pid)) decoders.emplace_back(pid, d);
  if (decoders.empty()) return;
  uint64_t completed = 0;
  for (const auto& kv : decoders) completed += kv.second->stats().pagesCompleted;
  if (completed == teletextPagesSeen_) return;
  teletextPagesSeen_ = completed;
  lastTeletextPublishNs_ = now;
  u->hasTeletext = true;
  int budget = 3000;
  for (const auto& kv : decoders) {
    const mats::ts::TeletextDecoder& dec = *kv.second;
    for (const mats::ts::TeletextPageEntry& pe : dec.pageList()) {
      const int subCount = int(std::min<size_t>(pe.subcodes.size(), 16));
      for (int si = 0; si < std::max(1, subCount) && budget > 0; ++si, --budget) {
        const mats::ts::TeletextPage pg = dec.page(pe.pageNo, pe.subcodes.empty() ? -1 : int(pe.subcodes[size_t(si)]));
        if (!pg.valid || pg.cells.size() < size_t(mats::ts::kTeletextRows * mats::ts::kTeletextCols)) continue;
        TeletextPage o;
        o.pid = kv.first;
        o.magazinePage = pe.pageNo;
        o.subpage = si;
        o.subpageCount = std::max(1, subCount);
        for (int r = 0; r < mats::ts::kTeletextRows; ++r) {
          QString row;
          row.reserve(40);
          for (int c = 0; c < mats::ts::kTeletextCols; ++c) {
            const mats::ts::TeletextCell& cell = pg.cell(r, c);
            ushort ch = ' ';
            if (r == 0 && c < 8) {
              const QString hdr = QStringLiteral(" P%1   ").arg(QString::fromStdString(mats::ts::teletextPageString(pe.pageNo)));
              ch = c < hdr.size() ? hdr.at(c).unicode() : ushort(' ');
            } else if (cell.control) {
              ch = ushort(pg.raw[size_t(r)][size_t(c)] & 0x1F);
            } else if (cell.lowerHalf) {
              ch = ' ';
            } else if (cell.mosaic) {
              int bits = 0;
              for (int b = 0; b < 6; ++b) bits += (cell.mosaicPattern >> b) & 1;
              ch = bits == 0 ? ushort(' ') : bits >= 4 ? ushort(0x2588) : ushort(0x2592);
            } else {
              ch = cell.ch <= 0xFFFF && cell.ch >= 0x20 ? ushort(cell.ch) : ushort(' ');
            }
            row.append(QChar(ch));
          }
          o.rows.append(row);
        }
        u->teletext.append(o);
      }
    }
  }
#else
  (void)u;
  if (firstPublish_) u->demoTeletext = true;
#endif
}

void SaWorker::fillAudio(SaUpdate* u, const mats::ts::TsSnapshot& snap) {
  if (audio_.empty()) return;
  u->hasAudio = true;
  for (auto& kv : audio_) {
    AudioTrack& a = *kv.second;
    const auto pit = pidProgram_.find(a.pid);
    if (pit == pidProgram_.end()) continue;
    AudioInfo info;
    info.serviceId = pit->second;
    info.pid = a.pid;
    info.codec = codecDisplay(a.codec);
    info.language = qs(a.language);
    info.sampleRate = a.sampleRate > 0 ? a.sampleRate : 48000;
    if (const mats::ts::PidInfo* p = snap.findPid(a.pid)) info.bitrateBps = p->bitrate.currentBps > 0 ? p->bitrate.currentBps : p->bitrate.avgBps;
    if (a.accSamples > 0 && a.channels > 0) {
      a.lastLevel.assign(size_t(a.channels), -90.f);
      a.lastPeak.assign(size_t(a.channels), -90.f);
      for (int c = 0; c < a.channels; ++c) {
        const double rms = std::sqrt(a.sumSq[size_t(c)] / double(a.accSamples));
        a.lastLevel[size_t(c)] = float(std::max(-90.0, 20.0 * std::log10(std::max(rms, 1e-9))));
        a.lastPeak[size_t(c)] = float(std::max(-90.0, 20.0 * std::log10(std::max(double(a.peak[size_t(c)]), 1e-9))));
      }
      std::fill(a.sumSq.begin(), a.sumSq.end(), 0.0);
      std::fill(a.peak.begin(), a.peak.end(), 0.f);
      a.accSamples = 0;
    }
    const QStringList labels = channelLabels(a.channels);
    for (int c = 0; c < a.channels; ++c) {
      AudioChannel ch;
      ch.label = labels.value(c);
      ch.levelDb = c < int(a.lastLevel.size()) ? a.lastLevel[size_t(c)] : -90.f;
      ch.peakDb = c < int(a.lastPeak.size()) ? a.lastPeak[size_t(c)] : -90.f;
      info.channels.append(ch);
    }
#if defined(MATS_GUI_HAVE_QC)
    if (a.loud) {
      info.momentary = std::max(-70.0, a.loud->momentary());
      info.shortTerm = std::max(-70.0, a.loud->shortTerm());
      info.integrated = std::max(-70.0, a.loud->integrated());
    }
#endif
#if defined(MATS_GUI_HAVE_MEDIA)
    info.running = a.dec != nullptr && a.channels > 0;
#endif
    u->audio.append(info);
  }
}

}  // namespace mats::gui::sa
