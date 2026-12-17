#include "mats/ts/TsAnalyzer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <set>

#include "PsiRepository.h"
#include "mats/core/Crc32.h"
#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"
#include "mats/ts/DvbSubtitle.h"
#include "mats/ts/Epg.h"
#include "mats/ts/Psip.h"
#include "mats/ts/Scte35.h"
#include "mats/ts/StreamFormat.h"
#include "mats/ts/T2mi.h"
#include "mats/ts/Teletext.h"
#include "mats/ts/Tables.h"

namespace mats {
namespace ts {

namespace {

constexpr size_t kMaxScte35Events = 1000;
constexpr size_t kPcrWindowMaxSamples = 256;
constexpr int64_t kPcrWindowSpan = 2 * kPcrClockHz;  // 2 s of PCR
constexpr int64_t kTsBytes = kTsPacketSize;

bool isSectionStreamType(uint8_t st) { return st == 0x05 || (st >= 0x0A && st <= 0x0D) || st == 0x86; }

bool isPesKind(PidKind k) {
  return k == PidKind::Video || k == PidKind::Audio || k == PidKind::Subtitle || k == PidKind::Teletext || k == PidKind::Data;
}

PidKind fixedPidKind(uint16_t pid) {
  switch (pid) {
    case kPidPat: return PidKind::PAT;
    case kPidCat: return PidKind::CAT;
    case kPidTsdt: return PidKind::TSDT;
    case kPidNit: return PidKind::NIT;
    case kPidSdt: return PidKind::SDT_BAT;
    case kPidEit: return PidKind::EIT;
    case kPidRst: return PidKind::RST;
    case kPidTdt: return PidKind::TDT_TOT;
    case kPidAtscBase: return PidKind::PSIP;
    case kPidNull: return PidKind::Null;
    default: return PidKind::Unknown;
  }
}

bool isFixedPid(uint16_t pid) { return pid <= 0x001F || pid == kPidAtscBase || pid == kPidNull; }

double ms(int64_t ns) { return double(ns) / 1e6; }

// Event sink applying the maxEventsPerSecond limit (per second of stream time); excess events are summarised.
class RateLimiter : public EventSink {
 public:
  void configure(EventSink* target, int maxPerSec, const std::string& source) {
    target_ = target;
    max_ = maxPerSec;
    source_ = source;
  }
  void setTarget(EventSink* t) { target_ = t; }
  void setNow(int64_t now) { now_ = now; }
  void onEvent(const Event& e) override {
    if (!target_) return;
    const int64_t t = e.streamTimeNs != kInvalidTimestamp ? e.streamTimeNs : now_;
    if (windowStart_ == kInvalidTimestamp || t < windowStart_ || t - windowStart_ >= kNsPerSec) {
      summarize();
      windowStart_ = t;
      count_ = 0;
    }
    if (max_ <= 0 || count_ < max_) {
      ++count_;
      target_->onEvent(e);
      return;
    }
    ++suppressed_;
    ++totalSuppressed_;
    ++codes_[e.code];
  }
  void summarize() {
    if (!suppressed_ || !target_) {
      suppressed_ = 0;
      codes_.clear();
      return;
    }
    Event s;
    s.wallTimeNs = nowWallNs();
    s.streamTimeNs = windowStart_;
    s.source = source_;
    s.category = "System";
    s.code = "events_suppressed";
    s.severity = Severity::Warning;
    s.message = strf("%llu events suppressed within one second (limit %d events/s)", static_cast<unsigned long long>(suppressed_), max_);
    Json d = Json::object();
    d["suppressed"] = double(suppressed_);
    d["limit_per_second"] = max_;
    Json c = Json::object();
    for (auto& kv : codes_) c[kv.first] = double(kv.second);
    d["codes"] = c;
    s.details = d;
    suppressed_ = 0;
    codes_.clear();
    target_->onEvent(s);
  }
  void reset() {
    windowStart_ = kInvalidTimestamp;
    count_ = 0;
    suppressed_ = 0;
    totalSuppressed_ = 0;
    codes_.clear();
  }
  uint64_t totalSuppressed() const { return totalSuppressed_; }

 private:
  EventSink* target_ = nullptr;
  int max_ = 0;
  std::string source_;
  int64_t now_ = 0;
  int64_t windowStart_ = kInvalidTimestamp;
  int count_ = 0;
  uint64_t suppressed_ = 0;
  uint64_t totalSuppressed_ = 0;
  std::map<std::string, uint64_t> codes_;
};

struct PcrState {
  PcrStats st;
  RunningStats interval;
  RunningStats accuracy;
  int64_t lastPcr = kInvalidTimestamp;
  int64_t lastPos = 0;
  int64_t lastNow = kInvalidTimestamp;
  int64_t ext = 0;                                // unwrapped PCR within the current timebase
  std::deque<std::pair<int64_t, int64_t>> win;    // (TS byte position, unwrapped PCR)
  double rate = 0;                                // bit/s from the window
  std::deque<std::pair<int64_t, int64_t>> jit;    // live: (arrival wall ns, unwrapped PCR ns)
  std::deque<std::pair<int64_t, double>> foHist;  // live: (arrival wall ns, PCR_FO ppm) for PCR_DR
  void resetTimebase() {
    win.clear();
    jit.clear();
    foHist.clear();
    ext = 0;
  }
};

enum class Handler { None, Sections, Pes, T2mi };

struct PidState {
  PidInfo info;
  EsClassification cls;
  bool sniffed = false;          // classification refined from payload
  bool sniffPending = false;
  int pcrPid = -1;               // PCR PID of the (first) service this PID belongs to
  int lastCc = -1;
  int dupCount = 0;
  Handler handler = Handler::None;
  std::unique_ptr<SectionReassembler> sec;
  std::unique_ptr<PesReassembler> pes;
  // bitrate bucket
  uint64_t bucketBytes = 0;
  bool bitrateInit = false;
  // PTS
  int64_t lastPtsNs = kInvalidTimestamp;
  RunningStats ptsInterval;
  bool ptsPcrInit = false;
  // ring of last raw packets
  std::vector<uint8_t> ring;
  size_t ringEntry = 0;
  size_t ringCount = 0;
  size_t ringNext = 0;
};

struct PidWant {
  PidKind kind = PidKind::Unknown;
  uint8_t streamType = 0;
  EsClassification cls;
  bool hasCls = false;
  int pcrPid = -1;
  std::vector<uint16_t> services;
};

}  // namespace

// ================================================================================================= Impl

struct TsAnalyzer::Impl : public TsPacketSink {
  explicit Impl(const Options& o) : opt(o) {
    pids.resize(8192);
    setup();
  }

  // ---- configuration / callbacks
  Options opt;
  Options pendingOpt;
  bool pendingValid = false;
  EventSink* userSink = nullptr;
  RateLimiter limiter;
  mutable std::recursive_mutex mtx;
  PacketCallback packetCb;
  PesCallback pesCb;
  SectionCallback sectionCb;
  TableCallback tableCb;
  Scte35Callback scteCb;
  std::function<void(const uint8_t*, size_t)> t2miTsCb;

  // ---- components
  TsSync sync;
  Etr290Checker etr;
  detail::PsiRepository repo;
  EventEmitter emPsi, emSi, emPes, emScte, emT2mi, emSys;
  T2miParser t2mi;
  std::unique_ptr<TsAnalyzer> inner;

  // ---- state
  std::vector<std::unique_ptr<PidState>> pids;
  std::vector<uint16_t> seenPids;
  std::map<uint16_t, PcrState> pcrs;
  std::map<uint16_t, PidWant> pidMap;
  std::set<uint16_t> userPrivate;
  uint64_t packets = 0, nullPackets = 0, syncLosses = 0, syncByteErrors = 0, ccErrors = 0, teiPackets = 0, crcErrors = 0,
           scrambledPackets = 0;
  int64_t tsPos = 0;       // 188 * TS packets processed (rate base, independent of 192/204 framing)
  int64_t wall = 0;        // arrival wall clock of the current chunk (time its last byte arrived)
  int64_t chunkEnd = 0;    // input byte offset of the end of the current chunk
  int64_t liveBase = kInvalidTimestamp;
  int64_t liveNow = 0;
  int64_t now = 0;         // stream clock (ns)
  bool started = false;
  bool firstSync = true;
  int currentPid = -1;
  std::vector<uint16_t> deferred;
  // reference clock
  int refPid = -1;
  bool refHave = false;
  int64_t refPcr = 0, refPos = 0, refTime = 0;
  // bitrate buckets
  int64_t bucketStart = kInvalidTimestamp;
  uint64_t bucketTotalBytes = 0, bucketNullBytes = 0;
  uint64_t bucketsClosed = 0;
  double totalCurBps = 0, nullCurBps = 0;
  // model
  int tsid = -1, onid = -1, networkId = -1;
  int networkPid = -1;
  std::string networkName, utc, lto;
  int gpsUtcOffset = 18;
  std::set<uint16_t> emmPids, psipPids;
  std::map<uint16_t, ServiceInfo> services;   // from PAT (+PMT)
  std::map<uint16_t, PmtTable> pmts;
  std::map<uint16_t, SdtService> sdtActual;
  std::map<uint16_t, EitEvent> eitPresent, eitFollowing;
  std::map<uint16_t, VctChannel> vct;
  std::deque<Scte35Event> scte;
  // T2-MI
  int t2miPid = -1;
  // series
  TsSeries series;
  // positions / index / offset series
  PacketPositionMap posMap;
  int64_t curOffset = 0;
  int64_t curPacketIdx = -1;
  std::shared_ptr<StreamIndex> index;
  std::map<std::pair<int, int>, OffsetSeries> oseries;
  PesHeaderCallback pesHeaderCb;
  std::set<uint16_t> pesCbPids;
  // content decoders
  std::map<uint16_t, std::shared_ptr<TeletextDecoder>> ttxDecoders;
  std::map<uint16_t, std::shared_ptr<DvbSubtitleDecoder>> subDecoders;
  std::shared_ptr<EpgModel> epgModel;

  void pushSeries(OffsetSeriesType t, int pid, int64_t off, int64_t idx, double v) {
    if (!opt.collectOffsetSeries) return;
    auto key = std::make_pair(int(t), pid);
    auto it = oseries.find(key);
    if (it == oseries.end()) it = oseries.emplace(key, OffsetSeries(opt.offsetSeriesMaxSamples)).first;
    it->second.push(off, idx, v);
  }

  // =============================================================================================== setup
  TimeSeries newSeries() const { return TimeSeries(opt.seriesMaxSamples, opt.seriesMaxSpanSec); }

  void setup() {
    TsSync::Options so;
    so.forcedPacketSize = (opt.packetSize == 188 || opt.packetSize == 192 || opt.packetSize == 204) ? opt.packetSize : 0;
    sync.setOptions(so);
    sync.reset();
    sync.setSink(this);
    limiter.reset();
    limiter.configure(userSink, opt.maxEventsPerSecond, opt.source);
    Etr290Thresholds thr = opt.etr290;
    if (!opt.enableEtr290)
      for (int i = 0; i < kEtr290CheckCount; ++i) thr.enabled[i] = false;
    etr.setThresholds(thr);
    etr.reset();
    etr.setEventSink(&limiter);
    etr.setSource(opt.source);
    emPsi = EventEmitter(&limiter, opt.source, "PSI");
    emSi = EventEmitter(&limiter, opt.source, "SI");
    emPes = EventEmitter(&limiter, opt.source, "PES");
    emScte = EventEmitter(&limiter, opt.source, "SCTE35");
    emT2mi = EventEmitter(&limiter, opt.source, "T2MI");
    emSys = EventEmitter(&limiter, opt.source, "System");
    repo.reset();
    for (auto& p : pids) p.reset();
    seenPids.clear();
    pcrs.clear();
    pidMap.clear();
    userPrivate = std::set<uint16_t>(opt.userPrivatePids.begin(), opt.userPrivatePids.end());
    packets = nullPackets = syncLosses = syncByteErrors = ccErrors = teiPackets = crcErrors = scrambledPackets = 0;
    tsPos = 0;
    wall = 0;
    liveBase = kInvalidTimestamp;
    liveNow = 0;
    now = 0;
    started = false;
    firstSync = true;
    currentPid = -1;
    deferred.clear();
    refPid = -1;
    refHave = false;
    refPcr = refPos = refTime = 0;
    bucketStart = kInvalidTimestamp;
    bucketTotalBytes = bucketNullBytes = bucketsClosed = 0;
    totalCurBps = nullCurBps = 0;
    tsid = onid = networkId = networkPid = -1;
    networkName.clear();
    utc.clear();
    lto.clear();
    gpsUtcOffset = 18;
    emmPids.clear();
    psipPids.clear();
    services.clear();
    pmts.clear();
    sdtActual.clear();
    eitPresent.clear();
    eitFollowing.clear();
    vct.clear();
    scte.clear();
    // T2-MI
    t2mi.reset();
    inner.reset();
    // content decoders (replaced, holders of the old objects keep a consistent final state)
    ttxDecoders.clear();
    subDecoders.clear();
    epgModel.reset();
    if (opt.buildEpg) {
      epgModel = std::make_shared<EpgModel>();
      epgModel->setEventSink(&limiter, opt.source);
    }
    t2miPid = -1;
    if (opt.t2mi.pid >= 0 && opt.t2mi.pid < int(kPidNull)) t2miPid = opt.t2mi.pid;
    t2mi.setPid(t2miPid);
    t2mi.setPlpFilter(opt.t2mi.plp);
    T2miParser::Callbacks cb;
    cb.onError = [this](const std::string& code, const std::string& msg, Json details) {
      emT2mi.emit(Severity::Warning, code, msg, t2miPid, now, std::move(details));
    };
    cb.onTsOutput = [this](uint8_t plpId, const uint8_t* ts, size_t size) { onT2miTs(plpId, ts, size); };
    t2mi.setCallbacks(cb);
    // series
    series = TsSeries();
    series.pcrInterval = newSeries();
    series.pcrAccuracy = newSeries();
    series.pcrJitter = newSeries();
    series.totalBitrate = newSeries();
    series.nullBitrate = newSeries();
    posMap.clear();
    curOffset = 0;
    curPacketIdx = -1;
    oseries.clear();
    index.reset();
    if (opt.buildIndex) index = std::make_shared<StreamIndex>(opt.index);
    etr.setMaxOccurrences(opt.maxEtr290Occurrences);
    etr.setPosition(-1, -1);
    if (index) {
      std::shared_ptr<StreamIndex> idx = index;
      etr.setOccurrenceCallback([idx](const Etr290Occurrence& o) { idx->addError(o.byteOffset, o.packetIndex, o.pid, o.message); });
    } else {
      etr.setOccurrenceCallback(nullptr);
    }
    rebuildPidMap();
  }

  double defaultRate() const { return opt.defaultBitrateBps > 0 ? opt.defaultBitrateBps : 10e6; }

  double refRate() const {
    if (refPid >= 0) {
      auto it = pcrs.find(uint16_t(refPid));
      if (it != pcrs.end() && it->second.rate > 0) return it->second.rate;
    }
    return defaultRate();
  }

  double windowMuxRate() const {
    if (refPid >= 0) {
      auto it = pcrs.find(uint16_t(refPid));
      if (it != pcrs.end()) return it->second.rate;
    }
    return 0;
  }

  // ============================================================================================ clock
  int64_t clockAt(int64_t pos) const {
    if (opt.liveMode) return liveNow;
    if (refHave) return refTime + int64_t(double(pos - refPos) * 8e9 / refRate());
    return int64_t(double(pos) * 8e9 / defaultRate());
  }

  void advanceClock(int64_t pos) {
    int64_t t = clockAt(pos);
    if (t < now) t = now;
    now = t;
    limiter.setNow(now);
  }

  void updateReferenceClock(uint16_t pid, int64_t pcr, bool di, int64_t pos) {
    if (refPid < 0) {
      refPid = pid;
    } else if (pid != refPid) {
      // switch the reference when its PCRs stopped for more than 1 s (of byte time)
      if (!(refHave && double(pos - refPos) * 8.0 / refRate() > 1.0)) return;
      refPid = pid;
      int64_t t = std::max(clockAt(pos), now);
      refHave = true;
      refPcr = pcr;
      refPos = pos;
      refTime = opt.liveMode ? 0 : t;
      return;
    }
    if (opt.liveMode) {
      refHave = true;
      refPcr = pcr;
      refPos = pos;
      return;
    }
    int64_t t;
    if (!refHave) {
      t = clockAt(pos);
    } else {
      int64_t d = pcrDiff(pcr, refPcr);
      if (di || d <= 0 || d > kPcrClockHz) t = clockAt(pos);
      else t = refTime + d * 1000 / 27;
    }
    if (t < now) t = now;
    refHave = true;
    refPcr = pcr;
    refPos = pos;
    refTime = t;
  }

  int64_t currentPcrFor(int pcrPid, int64_t pos) const {
    if (pcrPid < 0 || pcrPid >= int(kPidNull)) pcrPid = refPid;
    if (pcrPid < 0) return kInvalidTimestamp;
    auto it = pcrs.find(uint16_t(pcrPid));
    if (it == pcrs.end() || it->second.lastPcr == kInvalidTimestamp) {
      if (pcrPid != refPid && refPid >= 0) return currentPcrFor(refPid, pos);
      return kInvalidTimestamp;
    }
    const PcrState& s = it->second;
    double rate = s.rate > 0 ? s.rate : windowMuxRate();
    if (rate <= 0) return s.lastPcr;
    int64_t v = s.lastPcr + int64_t(double(pos - s.lastPos) * 8.0 / rate * double(kPcrClockHz));
    v %= kPcrWrap;
    if (v < 0) v += kPcrWrap;
    return v;
  }

  // ============================================================================================ PID map
  PidState& state(uint16_t pid) {
    auto& p = pids[pid];
    if (!p) {
      p.reset(new PidState());
      p->info.pid = pid;
      p->info.kind = fixedPidKind(pid);
      applyWant(pid, *p);
      configurePid(pid);
    }
    return *p;
  }

  void applyWant(uint16_t pid, PidState& ps) {
    PidInfo& info = ps.info;
    PidKind kind = fixedPidKind(pid);
    uint8_t st = 0;
    EsClassification cls;
    bool hasCls = false;
    int pcrPid = -1;
    std::vector<uint16_t> svc;
    auto it = pidMap.find(pid);
    if (it != pidMap.end()) {
      if (kind == PidKind::Unknown || pid > 0x1F) kind = it->second.kind;
      if (fixedPidKind(pid) != PidKind::Unknown && pid != kPidAtscBase) kind = fixedPidKind(pid);
      st = it->second.streamType;
      cls = it->second.cls;
      hasCls = it->second.hasCls;
      pcrPid = it->second.pcrPid;
      svc = it->second.services;
    }
    if (pid == kPidNull) kind = PidKind::Null;
    const bool referenced = it != pidMap.end() || isFixedPid(pid) || userPrivate.count(pid) != 0;
    // keep a payload-sniffed classification while the stream type stays the same
    if (ps.sniffed && st == info.streamType && hasCls) {
      cls = ps.cls;
      kind = cls.kind;
    }
    info.kind = kind;
    info.streamType = st;
    info.serviceIds = svc;
    info.referenced = referenced;
    ps.pcrPid = pcrPid;
    if (hasCls) {
      ps.cls = cls;
      info.codec = cls.codec;
      info.description = cls.description;
      info.language = cls.language;
      ps.sniffPending = !ps.sniffed && cls.codec.empty() && !isSectionStreamType(st) && (kind == PidKind::Data || kind == PidKind::Private);
    } else {
      info.codec.clear();
      info.language.clear();
      info.description = kind == PidKind::Unknown ? std::string() : std::string(pidKindName(kind));
      ps.sniffPending = false;
    }
  }

  Handler wantedHandler(uint16_t pid, const PidState& ps) const {
    const PidKind k = ps.info.kind;
    if (t2miPid >= 0 && pid == uint16_t(t2miPid)) return Handler::T2mi;
    if (k == PidKind::T2MI) return Handler::None;  // a second T2-MI PID is not decoded
    if (k == PidKind::Private) {
      // PMT announced private stream (e.g. stream_type 0x06 without descriptors): PES unless section based
      if (ps.info.streamType == 0) return Handler::None;
      return isSectionStreamType(ps.info.streamType) ? Handler::Sections : Handler::Pes;
    }
    if (k == PidKind::Null || k == PidKind::Unknown || k == PidKind::PCR) return Handler::None;
    if (pidKindIsSection(k)) return Handler::Sections;
    if (k == PidKind::Data && isSectionStreamType(ps.info.streamType)) return Handler::Sections;
    if (isPesKind(k)) return Handler::Pes;
    return Handler::None;
  }

  bool collectPayloadFor(const PidState& ps) const {
    return opt.collectPesPayload || (pesCb && (pesCbPids.empty() || pesCbPids.count(ps.info.pid))) || ps.sniffPending ||
           ttxDecoders.count(ps.info.pid) || subDecoders.count(ps.info.pid);
  }

  void configurePid(uint16_t pid) {
    PidState& ps = *pids[pid];
    Handler want = wantedHandler(pid, ps);
    if (want == ps.handler) {
      if (ps.pes) ps.pes->setCollectPayload(collectPayloadFor(ps));
      return;
    }
    if (int(pid) == currentPid) {
      if (std::find(deferred.begin(), deferred.end(), pid) == deferred.end()) deferred.push_back(pid);
      return;
    }
    if (ps.pes) ps.pes->flush();
    ps.sec.reset();
    ps.pes.reset();
    ps.handler = want;
    if (want == Handler::Sections) {
      ps.sec.reset(new SectionReassembler());
      ps.sec->setPid(pid);
      ps.sec->setCallback([this](const Section& s) { onSection(s); });
    } else if (want == Handler::Pes) {
      ps.pes.reset(new PesReassembler());
      ps.pes->setPid(pid);
      ps.pes->setCollectPayload(collectPayloadFor(ps));
      ps.pes->setRecordLayout(bool(index));
      ps.pes->setHeaderCallback([this, pid](const PesHeader& h, int64_t off, int64_t t, int64_t pcr) { onPesHeader(pid, h, off, t, pcr); });
      ps.pes->setCallback([this](const PesPacket& p) { onPes(p); });
    }
  }

  void applyDeferred() {
    while (!deferred.empty()) {
      std::vector<uint16_t> d;
      d.swap(deferred);
      for (uint16_t pid : d)
        if (pids[pid]) configurePid(pid);
    }
  }

  // Recomputes the PID -> kind/stream type/service map from PAT, PMTs, CAT and MGT.
  void rebuildPidMap() {
    std::map<uint16_t, PidWant> want;
    if (networkPid >= 0 && networkPid != kPidNit && networkPid < int(kPidNull)) want[uint16_t(networkPid)].kind = PidKind::Network;
    for (uint16_t p : emmPids) want[p].kind = PidKind::EMM;
    for (uint16_t p : psipPids) want[p].kind = PidKind::PSIP;
    if (t2miPid >= 0) want[uint16_t(t2miPid)].kind = PidKind::T2MI;
    for (auto& kv : services) {
      const ServiceInfo& sv = kv.second;
      PidWant& pw = want[sv.pmtPid];
      pw.kind = PidKind::PMT;
      pw.services.push_back(sv.programNumber);
      auto pit = pmts.find(sv.programNumber);
      if (pit == pmts.end()) continue;
      const PmtTable& pmt = pit->second;
      for (auto& es : pmt.streams) {
        PidWant& w = want[es.pid];
        if (w.kind == PidKind::Unknown || w.kind == PidKind::PCR || (w.kind == PidKind::T2MI && es.classification.kind == PidKind::T2MI)) {
          w.kind = es.classification.kind;
          w.streamType = es.streamType;
          w.cls = es.classification;
          w.hasCls = true;
          w.pcrPid = pmt.pcrPid;
        }
        if (std::find(w.services.begin(), w.services.end(), sv.programNumber) == w.services.end()) w.services.push_back(sv.programNumber);
      }
      if (pmt.pcrPid != kPidNull) {
        PidWant& w = want[pmt.pcrPid];
        if (w.kind == PidKind::Unknown) w.kind = PidKind::PCR;
        if (std::find(w.services.begin(), w.services.end(), sv.programNumber) == w.services.end()) w.services.push_back(sv.programNumber);
      }
      for (auto& ca : pmt.ecmPids) {
        PidWant& w = want[ca.pid];
        if (w.kind == PidKind::Unknown || w.kind == PidKind::PCR) w.kind = PidKind::ECM;
        if (std::find(w.services.begin(), w.services.end(), sv.programNumber) == w.services.end()) w.services.push_back(sv.programNumber);
      }
    }
    for (uint16_t p : userPrivate)
      if (!want.count(p)) want[p].kind = PidKind::Private;
    pidMap.swap(want);
    for (uint16_t pid : seenPids) {
      PidState& ps = *pids[pid];
      applyWant(pid, ps);
      configurePid(pid);
    }
  }

  // ============================================================================================ TsPacketSink
  void onSyncAcquired(int64_t byteOffset, int packetSize, int64_t skippedBytes) override {
    etr.onSyncAcquired(now, byteOffset);
    if (firstSync) {
      firstSync = false;
      if (skippedBytes > 0) {
        Json d = Json::object();
        d["skipped_bytes"] = double(skippedBytes);
        d["packet_size"] = packetSize;
        emSys.emit(Severity::Info, "sync_acquired", strf("TS synchronisation acquired at byte offset %lld (%d byte packets, %lld bytes skipped)",
                                                         static_cast<long long>(byteOffset), packetSize, static_cast<long long>(skippedBytes)),
                   -1, now, d);
      }
    }
  }

  void onSyncLost(int64_t byteOffset) override {
    ++syncLosses;
    etr.onSyncLost(now, byteOffset);
  }

  void onTsPacket(const uint8_t* pkt, int packetSize, const uint8_t* prefix, int64_t off, bool syncOk) override {
    ++packets;
    const int64_t pos = tsPos;
    tsPos += kTsBytes;
    curOffset = off;
    curPacketIdx = posMap.onPacket(off, packetSize);
    etr.setPosition(off, curPacketIdx);
    if (!started) {
      started = true;
      advanceClock(pos);
      etr.setStartTime(now);
    }
    if (!syncOk) {
      ++syncByteErrors;
      if (index) index->onPacket(off, packetSize, nullptr);
      advanceClock(pos);
      etr.onSyncByteError(now, off);
      etr.tick(now);
      return;
    }
    TsPacket p;
    const bool ok = parseTsPacket(pkt, &p, packetSize);
    p.prefix = prefix;
    if (index) index->onPacket(off, packetSize, &p);
    const uint16_t pid = p.pid;
    const bool pcrUsable = ok && p.af.hasPcr && !p.tei;
    if (pcrUsable) updateReferenceClock(pid, p.af.pcr, p.af.discontinuity, pos);
    advanceClock(pos);
    rollBuckets();
    bucketTotalBytes += kTsBytes;
    PidState& ps = state(pid);
    PidInfo& info = ps.info;
    if (info.packets == 0) {
      info.firstSeenNs = now;
      if (std::find(seenPids.begin(), seenPids.end(), pid) == seenPids.end()) seenPids.push_back(pid);
      if (userPrivate.count(pid)) etr.onPidReferenced(now, pid);
    }
    ++info.packets;
    info.lastSeenNs = now;
    info.lastSeenWallNs = wall;
    ps.bucketBytes += kTsBytes;
    currentPid = pid;
    if (p.tei) {
      ++teiPackets;
      ++info.teiPackets;
      etr.onTransportError(now, pid, off);
    }
    if (pid == kPidNull) {
      ++nullPackets;
      bucketNullBytes += kTsBytes;
    } else {
      if (!p.tei && ok) {
        checkCc(ps, p, off);
      }
      if (p.scrambling) {
        ++scrambledPackets;
        ++info.scrambledPackets;
        info.scrambled = true;
      } else if (p.hasPayload()) {
        info.scrambled = false;
      }
      etr.onPidPacket(now, pid, info.kind, p.scrambling, false);
      if (pcrUsable) handlePcr(ps, p, pos);
      if (ok && !p.tei && p.hasPayload() && p.payloadSize > 0) dispatch(ps, p, off, pos);
      storeRing(ps, pkt, packetSize, prefix);
    }
    if (packetCb) packetCb(p, now, off);
    currentPid = -1;
    if (!deferred.empty()) applyDeferred();
    etr.tick(now);
  }

  void checkCc(PidState& ps, const TsPacket& p, int64_t off) {
    if (!p.hasPayload()) return;  // continuity_counter only increments with payload
    if (ps.lastCc < 0 || p.af.discontinuity) {
      ps.lastCc = p.cc;
      ps.dupCount = 0;
      return;
    }
    if (p.cc == ps.lastCc) {
      // one duplicate is allowed; a packet occurring more than twice is an error
      if (++ps.dupCount >= 2) {
        ++ccErrors;
        ++ps.info.ccErrors;
        etr.onCcError(now, p.pid, (ps.lastCc + 1) & 0x0F, p.cc, off);
      }
      return;
    }
    const int expected = (ps.lastCc + 1) & 0x0F;
    if (p.cc != expected) {
      ++ccErrors;
      ++ps.info.ccErrors;
      etr.onCcError(now, p.pid, expected, p.cc, off);
    }
    ps.lastCc = p.cc;
    ps.dupCount = 0;
  }

  void dispatch(PidState& ps, const TsPacket& p, int64_t off, int64_t pos) {
    switch (ps.handler) {
      case Handler::Sections:
        if (ps.sec) ps.sec->feed(p, off, now, wall);
        break;
      case Handler::Pes:
        if (ps.pes && !p.scrambling) {
          const uint64_t before = ps.pes->headerErrors();
          ps.pes->feed(p, off, now, wall, currentPcrFor(ps.pcrPid, pos));
          if (ps.pes && ps.pes->headerErrors() != before)
            emPes.emit(Severity::Warning, "pes_header_error", strf("invalid PES header on PID 0x%04X", p.pid), p.pid, now);
        }
        break;
      case Handler::T2mi:
        t2mi.setStreamTime(now);
        t2mi.feedTsPacket(p);
        break;
      case Handler::None:
        break;
    }
  }

  void storeRing(PidState& ps, const uint8_t* pkt, int packetSize, const uint8_t* prefix) {
    if (opt.packetRingSize <= 0) return;
    const size_t n = size_t(opt.packetRingSize);
    const size_t entry = prefix ? size_t(kTsPacketSize) + 4 : size_t(packetSize == kTsPacketSize204 ? kTsPacketSize204 : kTsPacketSize);
    if (ps.ringEntry != entry || ps.ring.size() != n * entry) {
      ps.ring.assign(n * entry, 0);
      ps.ringEntry = entry;
      ps.ringCount = 0;
      ps.ringNext = 0;
    }
    uint8_t* dst = ps.ring.data() + ps.ringNext * entry;
    if (prefix) {
      std::memcpy(dst, prefix, 4);
      std::memcpy(dst + 4, pkt, size_t(kTsPacketSize));
    } else {
      std::memcpy(dst, pkt, entry);
    }
    ps.ringNext = (ps.ringNext + 1) % n;
    if (ps.ringCount < n) ++ps.ringCount;
  }

  // ============================================================================================ bitrate
  int64_t bucketNs() const {
    double s = opt.bitrateBucketSec > 0.01 ? opt.bitrateBucketSec : 1.0;
    return int64_t(s * 1e9);
  }

  void rollBuckets() {
    const int64_t bns = bucketNs();
    if (bucketStart == kInvalidTimestamp) {
      bucketStart = now;
      return;
    }
    if (now - bucketStart < bns) return;
    closeBucket(bns);
    bucketStart += bns;
    if (now - bucketStart >= bns) bucketStart = now;  // gap in the stream clock: restart
  }

  void closeBucket(int64_t durNs) {
    if (durNs <= 0) return;
    const double sec = double(durNs) / 1e9;
    const double t = double(bucketStart + durNs) / 1e9;
    totalCurBps = double(bucketTotalBytes) * 8.0 / sec;
    nullCurBps = double(bucketNullBytes) * 8.0 / sec;
    series.totalBitrate.push(t, totalCurBps);
    series.nullBitrate.push(t, nullCurBps);
    pushSeries(OffsetSeriesType::Bitrate, -1, curOffset, curPacketIdx, totalCurBps);
    pushSeries(OffsetSeriesType::Bitrate, int(kPidNull), curOffset, curPacketIdx, nullCurBps);
    for (uint16_t pid : seenPids) {
      PidState& ps = *pids[pid];
      const double bps = double(ps.bucketBytes) * 8.0 / sec;
      BitrateStats& b = ps.info.bitrate;
      b.currentBps = bps;
      // a PID first seen within this bucket has a partial first bucket: keep it out of min/max
      if (ps.info.firstSeenNs <= bucketStart || ps.bitrateInit) {
        if (!ps.bitrateInit) {
          b.minBps = b.maxBps = bps;
          ps.bitrateInit = true;
        } else {
          b.minBps = std::min(b.minBps, bps);
          b.maxBps = std::max(b.maxBps, bps);
        }
      }
      auto it = series.pidBitrate.find(pid);
      if (it == series.pidBitrate.end()) it = series.pidBitrate.emplace(pid, newSeries()).first;
      it->second.push(t, bps);
      if (pid != kPidNull) pushSeries(OffsetSeriesType::Bitrate, pid, curOffset, curPacketIdx, bps);
      ps.bucketBytes = 0;
    }
    bucketTotalBytes = bucketNullBytes = 0;
    ++bucketsClosed;
  }

  // ============================================================================================ PCR
  // Least-squares fit y = a + b*x over the window; returns the residual of the last sample (in y units).
  template <typename It>
  static bool lastResidual(It first, It last, double* residual, double* slope) {
    const size_t n = size_t(std::distance(first, last));
    if (n < 3) return false;
    const double x0 = double(first->first), y0 = double(first->second);
    double mx = 0, my = 0;
    for (It i = first; i != last; ++i) {
      mx += double(i->first) - x0;
      my += double(i->second) - y0;
    }
    mx /= double(n);
    my /= double(n);
    double sxx = 0, sxy = 0;
    for (It i = first; i != last; ++i) {
      const double dx = double(i->first) - x0 - mx, dy = double(i->second) - y0 - my;
      sxx += dx * dx;
      sxy += dx * dy;
    }
    if (sxx <= 0) return false;
    const double b = sxy / sxx;
    It back = last;
    --back;
    const double xl = double(back->first) - x0 - mx, yl = double(back->second) - y0 - my;
    *residual = yl - b * xl;
    if (slope) *slope = b;
    return true;
  }

  void handlePcr(PidState& ps, const TsPacket& p, int64_t pos) {
    const uint16_t pid = p.pid;
    PcrState& s = pcrs[pid];
    s.st.pid = pid;
    ps.info.hasPcr = true;
    const int64_t pcr = p.af.pcr;
    const bool di = p.af.discontinuity;
    const Etr290Thresholds& thr = etr.thresholds();
    ++s.st.count;
    if (s.st.firstPcr == kInvalidTimestamp) s.st.firstPcr = pcr;
    const bool isRef = int(pid) == refPid;
    const double t = double(now) / 1e9;
    pushSeries(OffsetSeriesType::Pcr, pid, curOffset, curPacketIdx, double(pcr));
    bool havePrev = false, jump = false;
    double intervalMs = 0, valueMs = 0;
    if (s.lastPcr != kInvalidTimestamp) {
      havePrev = true;
      const int64_t d = pcrDiff(pcr, s.lastPcr);
      valueMs = double(d) / 27000.0;
      const double rate = s.rate > 0 ? s.rate : windowMuxRate();
      const double byteMs = rate > 0 ? double(pos - s.lastPos) * 8.0 / rate * 1000.0 : ms(now - s.lastNow);
      const bool sane = !di && d >= 0 && valueMs <= 1000.0;
      intervalMs = sane ? valueMs : byteMs;
      jump = !di && (d < 0 || valueMs > thr.pcrDiscontinuityMs);
      if (di) ++s.st.signalledDiscontinuities;
      else if (jump) ++s.st.discontinuities;
      if (!di) {
        s.interval.add(intervalMs);
        s.st.interval.set(s.interval);
        if (intervalMs > thr.pcrMaxIntervalMs) ++s.st.repetitionErrors;
        if (isRef) series.pcrInterval.push(t, intervalMs);
        pushSeries(OffsetSeriesType::PcrInterval, pid, curOffset, curPacketIdx, intervalMs);
      }
      if (di || jump) s.resetTimebase();
      else s.ext += d;
    }
    // window of (TS byte position, unwrapped PCR) since the last discontinuity
    s.win.emplace_back(pos, s.ext);
    while (s.win.size() > kPcrWindowMaxSamples || (s.win.size() > 2 && s.win.back().second - s.win.front().second > kPcrWindowSpan)) s.win.pop_front();
    if (s.win.size() >= 2) {
      const int64_t span = s.win.back().second - s.win.front().second;
      const int64_t bytes = s.win.back().first - s.win.front().first;
      if (span > 0 && bytes > 0) s.rate = double(bytes) * 8.0 * double(kPcrClockHz) / double(span);
    }
    s.st.muxRateBps = s.rate;
    // PCR_AC (TR 101 290 5.3.2 / annex I): deviation of the PCR from the constant-bitrate line fitted through the
    // PCR values vs. byte position of the window (current sample included).
    double accNs = 0;
    bool accValid = false;
    if (havePrev && !di && !jump && s.win.size() >= 4 && s.win.back().second - s.win.front().second >= kPcrClockHz / 10) {
      double res = 0;
      if (lastResidual(s.win.begin(), s.win.end(), &res, nullptr)) {
        accNs = res * 1000.0 / 27.0;
        accValid = true;
        s.accuracy.add(accNs);
        s.st.accuracyLastNs = accNs;
        s.st.accuracyMinNs = s.accuracy.min();
        s.st.accuracyMaxNs = s.accuracy.max();
        s.st.accuracyAvgNs = s.accuracy.mean();
        if (std::fabs(accNs) > thr.pcrAccuracyNs) ++s.st.accuracyErrors;
        if (isRef) series.pcrAccuracy.push(t, accNs);
        pushSeries(OffsetSeriesType::PcrAccuracy, pid, curOffset, curPacketIdx, accNs);
      }
    }
    if (havePrev) etr.onPcr(now, pid, intervalMs, valueMs, di, accNs, accValid);
    // live: PCR_OJ / PCR_FO / PCR_DR against the arrival clock (TR 101 290 annex I)
    if (opt.liveMode) {
      // arrival of this packet: interpolated back from the chunk stamp (last byte) with the mux rate
      const double r = windowMuxRate() > 0 ? windowMuxRate() : defaultRate();
      const int64_t arrival = wall - int64_t(double(chunkEnd - (curOffset + kTsBytes)) * 8e9 / r);
      const int64_t pcrNs = s.ext * 1000 / 27;
      s.jit.emplace_back(arrival, pcrNs - arrival);
      while (s.jit.size() > 2 && s.jit.back().first - s.jit.front().first > 10 * kNsPerSec) s.jit.pop_front();
      double res = 0, slope = 0;
      if (s.jit.size() >= 10 && s.jit.back().first - s.jit.front().first >= 5 * kNsPerSec && lastResidual(s.jit.begin(), s.jit.end(), &res, &slope)) {
        s.st.clockMeasurementsValid = true;
        s.st.jitterLastNs = res;
        s.st.jitterMaxNs = std::max(s.st.jitterMaxNs, std::fabs(res));
        s.st.frequencyOffsetPpm = slope * 1e6;
        if (s.foHist.empty() || arrival - s.foHist.back().first >= kNsPerSec) s.foHist.emplace_back(arrival, s.st.frequencyOffsetPpm);
        while (s.foHist.size() > 2 && s.foHist.back().first - s.foHist.front().first > 60 * kNsPerSec) s.foHist.pop_front();
        if (s.foHist.size() >= 2 && s.foHist.back().first - s.foHist.front().first >= 30 * kNsPerSec) {
          const double hours = double(s.foHist.back().first - s.foHist.front().first) / 3.6e12;
          if (hours > 0) s.st.driftRatePpmPerHour = (s.foHist.back().second - s.foHist.front().second) / hours;
        }
        if (isRef) series.pcrJitter.push(t, res);
      }
    }
    s.lastPcr = pcr;
    s.lastPos = pos;
    s.lastNow = now;
    s.st.lastPcr = pcr;
  }

  // ============================================================================================ PES
  void onPesHeader(uint16_t pid, const PesHeader& h, int64_t off, int64_t t, int64_t pcr) {
    if (index) index->addPes(pid, h, off);
    if (pesHeaderCb) pesHeaderCb(pid, h, off, t);
    if (!h.hasPts) return;
    if (opt.collectOffsetSeries) {
      const int64_t idx = posMap.packetIndexOf(off);
      pushSeries(OffsetSeriesType::Pts, pid, off, idx, double(h.pts));
      if (h.hasDts) pushSeries(OffsetSeriesType::Dts, pid, off, idx, double(h.dts));
      if (pcr != kInvalidTimestamp) {
        pushSeries(OffsetSeriesType::PtsMinusPcr, pid, off, idx, double(ptsDiff(h.pts, pcr / 300)) / 90.0);
        pushSeries(OffsetSeriesType::DtsMinusPcr, pid, off, idx, double(ptsDiff(h.hasDts ? h.dts : h.pts, pcr / 300)) / 90.0);
      }
    }
    PidState& ps = *pids[pid];
    PidInfo& info = ps.info;
    PtsStats& st = info.pts;
    const Etr290Thresholds& thr = etr.thresholds();
    info.hasPts = true;
    ++st.ptsCount;
    if (h.hasDts) {
      info.hasDts = true;
      ++st.dtsCount;
      if (st.firstDts == kInvalidTimestamp) st.firstDts = h.dts;
      st.lastDts = h.dts;
      st.dtsPtsDeltaMs = double(ptsDiff(h.pts, h.dts)) / 90.0;
      if (st.dtsPtsDeltaMs < 0) ++st.dtsPtsErrors;
    }
    if (st.firstPts == kInvalidTimestamp) st.firstPts = h.pts;
    if (st.lastPts != kInvalidTimestamp) {
      const int64_t d = ptsDiff(h.pts, st.lastPts);
      const double absMs = std::fabs(double(d) / 90.0);
      if (d < 0) ++st.reorderCount;
      if (absMs > 1000.0) ++st.discontinuities;
      else ps.ptsInterval.add(absMs);
      st.ptsInterval.set(ps.ptsInterval);
    }
    st.lastPts = h.pts;
    if (pcr != kInvalidTimestamp) {
      const double delta = double(ptsDiff(h.pts, pcr / 300)) / 90.0;
      st.ptsPcrDeltaMs = delta;
      if (!ps.ptsPcrInit) {
        st.ptsPcrDeltaMinMs = st.ptsPcrDeltaMaxMs = delta;
        ps.ptsPcrInit = true;
      } else {
        st.ptsPcrDeltaMinMs = std::min(st.ptsPcrDeltaMinMs, delta);
        st.ptsPcrDeltaMaxMs = std::max(st.ptsPcrDeltaMaxMs, delta);
      }
      auto it = series.ptsPcrDelta.find(pid);
      if (it == series.ptsPcrDelta.end()) it = series.ptsPcrDelta.emplace(pid, newSeries()).first;
      it->second.push(double(t) / 1e9, delta);
    }
    const bool hasPrev = ps.lastPtsNs != kInvalidTimestamp;
    const double intervalMs = hasPrev ? ms(t - ps.lastPtsNs) : 0.0;
    if (hasPrev && intervalMs > thr.ptsMaxIntervalMs) ++st.repetitionErrors;
    ps.lastPtsNs = t;
    if (info.kind == PidKind::Video || info.kind == PidKind::Audio) {
      const int64_t decodeTs = h.hasDts ? h.dts : h.pts;
      const bool delayValid = pcr != kInvalidTimestamp;
      const double delayMs = delayValid ? double(ptsDiff(decodeTs, pcr / 300)) / 90.0 : 0.0;
      etr.onPts(t, pid, intervalMs, hasPrev, delayMs, delayValid);
    }
  }

  void onPes(const PesPacket& pkt) {
    PidState* ps = pids[pkt.pid].get();
    if (!ps) return;
    ++ps->info.pesCount;
    if (ps->sniffPending && pkt.payload.size() >= 4) {
      EsClassification c = ps->cls;
      if (sniffEsPayload(pkt.payload.data(), pkt.payload.size(), &c)) {
        ps->cls = c;
        ps->sniffed = true;
        ps->info.kind = c.kind;
        ps->info.codec = c.codec;
        ps->info.description = c.description;
        updateComponentClassification(pkt.pid, c);
      }
      ps->sniffPending = false;
      if (ps->pes) ps->pes->setCollectPayload(collectPayloadFor(*ps));
    }
    if (pesCb && (pesCbPids.empty() || pesCbPids.count(pkt.pid))) {
      if (index && !pkt.layout.empty()) index->addEsLayout(pkt);
      pesCb(pkt);
    }
    if (!pkt.payload.empty()) {
      if (!ttxDecoders.empty()) {
        auto it = ttxDecoders.find(pkt.pid);
        if (it != ttxDecoders.end()) it->second->feedPes(pkt);
      }
      if (!subDecoders.empty()) {
        auto it = subDecoders.find(pkt.pid);
        if (it != subDecoders.end()) it->second->feedPes(pkt);
      }
    }
  }

  // Creates / updates the teletext and DVB subtitle decoders of a PMT elementary stream.
  void attachContentDecoders(const PmtStream& es) {
    const std::string src = opt.source.empty() ? strf("PID 0x%04X", es.pid) : opt.source;
    if (opt.decodeTeletext && es.classification.kind == PidKind::Teletext) {
      std::vector<TeletextDescriptorEntry> entries;
      for (const Descriptor& d : es.descriptors())
        if (d.tag == 0x56 || d.tag == 0x46) {
          auto e = parseTeletextDescriptor(d.payload().data, d.payload().size);
          entries.insert(entries.end(), e.begin(), e.end());
        }
      auto& dec = ttxDecoders[es.pid];
      if (!dec) {
        dec = std::make_shared<TeletextDecoder>();
        dec->setEventSink(&limiter, src, es.pid);
      }
      dec->setDescriptorEntries(entries);
    }
    if (opt.decodeSubtitles && es.classification.kind == PidKind::Subtitle && es.classification.codec == "dvb_subtitle") {
      DvbSubtitleDecoder::Options so;
      for (const Descriptor& d : es.descriptors())
        if (d.tag == 0x59) {
          auto e = parseSubtitlingDescriptor(d.payload().data, d.payload().size);
          if (!e.empty()) {
            so.compositionPageId = e[0].compositionPageId;
            so.ancillaryPageId = e[0].ancillaryPageId != e[0].compositionPageId ? int(e[0].ancillaryPageId) : -1;
          }
          break;
        }
      auto& dec = subDecoders[es.pid];
      if (!dec) {
        dec = std::make_shared<DvbSubtitleDecoder>(so);
        dec->setEventSink(&limiter, src, es.pid);
      } else {
        const DvbSubtitleDecoder::Options cur = dec->options();
        if (cur.compositionPageId != so.compositionPageId || cur.ancillaryPageId != so.ancillaryPageId) dec->setOptions(so);
      }
    }
  }

  void updateComponentClassification(uint16_t pid, const EsClassification& c) {
    for (auto& kv : services)
      for (auto& comp : kv.second.components)
        if (comp.pid == pid) {
          comp.kind = c.kind;
          comp.codec = c.codec;
          comp.description = c.description;
        }
  }

  // ============================================================================================ sections
  void onSection(const Section& s) {
    const uint16_t pid = s.pid;
    PidState& ps = *pids[pid];
    ++ps.info.sectionCount;
    bool crcOk = s.crcValid;
    if (!s.syntaxIndicator && (s.tableId == kTidTot || s.tableId == kTidScte35) && s.raw.size() >= 7)
      crcOk = crc32Mpeg2(s.raw.data(), s.raw.size()) == 0;
    etr.onSection(now, s, ps.info.kind);
    if (index) index->addSection(s, crcOk);
    if (sectionCb) sectionCb(s);
    if (!crcOk) {
      ++crcErrors;
      ++ps.info.crcErrors;
      repo.countCrcError(s);
      if (s.tableId == kTidScte35) {
        emScte.emit(Severity::Warning, "scte35_crc_error", strf("SCTE-35 splice_info_section with CRC error on PID 0x%04X", pid), pid, now);
      } else if (!s.syntaxIndicator && s.tableId == kTidTot) {
        // already reported as CRC_error by the ETR 290 checker
      }
      return;
    }
    if (s.syntaxIndicator && !s.currentNext) return;  // next version announcement
    if (s.tableId == kTidSt) return;                   // stuffing table
    if (epgModel && (pid == kPidEit || pid == kPidSdt || pid == kPidTdt)) epgModel->addSection(s);
    const bool eitSchedule = s.tableId >= kTidEitSchedActualFirst && s.tableId <= kTidEitSchedOtherLast;
    if (eitSchedule && !opt.parseEitSchedule) return;
    const bool keep = opt.buildTableTrees || !eitSchedule;
    detail::PsiRepository::Update u = repo.add(s, now, wall, keep);
    if (!u.table || !u.completedNow) return;
    decodeTable(s, *u.table, u);
    if (tableCb) {
      TableInfo ti = u.table->info;
      if (opt.buildTableTrees) ti.tree = detail::PsiRepository::buildTree(*u.table);
      tableCb(ti);
    }
  }

  void versionEvent(const detail::PsiRepository::Update& u, const Section& s, bool psi) {
    if (!u.versionChanged) return;
    const TableInfo& ti = u.table->info;
    Json d = Json::object();
    d["table_id"] = strf("0x%02X", s.tableId);
    d["table_id_extension"] = int(s.tableIdExtension);
    d["old_version"] = u.previousVersion;
    d["new_version"] = ti.version;
    std::string msg = strf("%s (table_id_extension %d) version %d -> %d on PID 0x%04X", ti.name.c_str(), s.tableIdExtension, u.previousVersion,
                           ti.version, s.pid);
    int svc = s.tableId == kTidPmt ? int(s.tableIdExtension) : -1;
    (psi ? emPsi : emSi).emit(Severity::Info, "table_version_change", msg, s.pid, now, d, svc);
  }

  void decodeTable(const Section& s, const detail::PsiRepository::SubTable& t, const detail::PsiRepository::Update& u) {
    const uint16_t pid = s.pid;
    const uint8_t tid = s.tableId;
    std::vector<const Section*> secs = t.completeSections();
    if (secs.empty()) secs.push_back(&s);
    if (pid == kPidPat && tid == kTidPat) {
      PatTable pat;
      if (parsePat(secs, &pat)) handlePat(pat);
      versionEvent(u, s, true);
      return;
    }
    if (pid == kPidCat && tid == kTidCat) {
      CatTable cat;
      if (parseCat(secs, &cat)) {
        emmPids.clear();
        for (auto& c : cat.caSystems) emmPids.insert(c.pid);
        etr.onCatTable(now);
        rebuildPidMap();
      }
      versionEvent(u, s, true);
      return;
    }
    const PidKind kind = pids[pid] ? pids[pid]->info.kind : PidKind::Unknown;
    if (tid == kTidPmt && kind == PidKind::PMT) {
      PmtTable pmt;
      if (parsePmt(s, &pmt)) handlePmt(pid, pmt);
      versionEvent(u, s, true);
      return;
    }
    if (tid == kTidScte35) {
      handleScte35(s);
      return;
    }
    if ((pid == kPidNit || (networkPid >= 0 && pid == uint16_t(networkPid))) && tid == kTidNitActual) {
      NitTable nit;
      if (parseNit(secs, &nit)) {
        networkId = nit.networkId;
        networkName = nit.networkName;
      }
      versionEvent(u, s, false);
      return;
    }
    if (pid == kPidSdt && tid == kTidSdtActual) {
      SdtTable sdt;
      if (parseSdt(secs, &sdt)) {
        onid = sdt.originalNetworkId;
        sdtActual.clear();
        for (auto& sv : sdt.services) sdtActual[sv.serviceId] = sv;
      }
      versionEvent(u, s, false);
      return;
    }
    if (pid == kPidSdt && tid == kTidBat) {
      versionEvent(u, s, false);
      return;
    }
    if (pid == kPidEit && tid == kTidEitPfActual) {
      for (const Section* sp : secs) {
        EitTable eit;
        if (!parseEit(*sp, &eit)) continue;
        auto& target = eit.sectionNumber == 0 ? eitPresent : eitFollowing;
        if (eit.sectionNumber > 1) continue;
        if (eit.events.empty()) target.erase(eit.serviceId);
        else target[eit.serviceId] = eit.events[0];
      }
      return;
    }
    if (pid == kPidTdt && tid == kTidTdt) {
      TdtTable tdt;
      if (parseTdt(s, &tdt)) utc = tdt.utc;
      return;
    }
    if (pid == kPidTdt && tid == kTidTot) {
      TotTable tot;
      if (parseTot(s, &tot)) {
        utc = tot.utc;
        lto = localTimeOffsetText(tot.descriptorsRaw);
      }
      return;
    }
    if (kind == PidKind::PSIP) {
      decodePsip(s);
      return;
    }
  }

  static std::string localTimeOffsetText(const std::vector<uint8_t>& raw) {
    std::string out;
    auto descs = parseDescriptors(raw.data(), raw.size());
    for (auto& d : descs) {
      if (d.tag != 0x58) continue;
      ByteView p = d.payload();
      for (size_t i = 0; i + 13 <= p.size; i += 13) {
        const uint8_t* e = p.data + i;
        const bool negative = (e[3] & 0x01) != 0;
        const int hh = (e[4] >> 4) * 10 + (e[4] & 0x0F);
        const int mm = (e[5] >> 4) * 10 + (e[5] & 0x0F);
        if (!out.empty()) out += ", ";
        out += countryCodeString(e) + strf(" %c%02d:%02d", negative ? '-' : '+', hh, mm);
      }
    }
    return out;
  }

  void decodePsip(const Section& s) {
    switch (s.tableId) {
      case kTidAtscMgt: {
        MgtTable mgt;
        if (parseMgt(s, &mgt)) {
          std::set<uint16_t> p;
          for (auto& e : mgt.tables)
            if (e.pid != kPidAtscBase && e.pid < kPidNull) p.insert(e.pid);
          if (p != psipPids) {
            psipPids = p;
            rebuildPidMap();
          }
        }
        break;
      }
      case kTidAtscTvct:
      case kTidAtscCvct: {
        VctTable v;
        if (parseVct(s, &v)) {
          if (tsid < 0) tsid = v.transportStreamId;
          for (auto& c : v.channels) vct[c.programNumber] = c;
        }
        break;
      }
      case kTidAtscStt: {
        SttTable stt;
        if (parseStt(s, &stt)) {
          utc = stt.utc;
          gpsUtcOffset = stt.gpsUtcOffset;
        }
        break;
      }
      default:
        break;
    }
  }

  void handlePat(const PatTable& pat) {
    tsid = pat.transportStreamId;
    std::set<uint16_t> progs;
    networkPid = -1;
    for (auto& p : pat.programs) {
      if (p.programNumber == 0) {
        networkPid = p.pid;
        continue;
      }
      ServiceInfo& sv = services[p.programNumber];
      sv.programNumber = p.programNumber;
      if (sv.pmtPid != p.pid && sv.pmtReceived) {
        sv.pmtReceived = false;
        sv.components.clear();
        pmts.erase(p.programNumber);
      }
      sv.pmtPid = p.pid;
      progs.insert(p.programNumber);
    }
    for (auto it = services.begin(); it != services.end();) {
      if (!progs.count(it->first)) {
        pmts.erase(it->first);
        it = services.erase(it);
      } else {
        ++it;
      }
    }
    etr.onPatTable(now, pat);
    rebuildPidMap();
  }

  void handlePmt(uint16_t pid, const PmtTable& pmt) {
    auto it = services.find(pmt.programNumber);
    if (it == services.end() || it->second.pmtPid != pid) return;  // not announced in the PAT on this PID
    ServiceInfo& sv = it->second;
    sv.pmtReceived = true;
    sv.pmtVersion = pmt.version;
    sv.pcrPid = pmt.pcrPid;
    sv.ecmPids = pmt.ecmPids;
    sv.registration = pmt.registration;
    DescriptorContext ctx;
    ctx.table = TableContext::Mpeg;
    ctx.registration = pmt.registration;
    sv.programDescriptors = descriptorsToJson(pmt.programDescriptorsRaw.data(), pmt.programDescriptorsRaw.size(), ctx);
    sv.components.clear();
    for (auto& es : pmt.streams) {
      ServiceComponent c;
      c.pid = es.pid;
      c.streamType = es.streamType;
      c.kind = es.classification.kind;
      c.codec = es.classification.codec;
      c.description = es.classification.description;
      c.language = es.classification.language;
      PidState* ps = pids[es.pid].get();
      if (ps && ps->sniffed && ps->info.streamType == es.streamType) {
        c.kind = ps->cls.kind;
        c.codec = ps->cls.codec;
        c.description = ps->cls.description;
      }
      DescriptorContext ectx;
      ectx.table = TableContext::Mpeg;
      ectx.streamType = es.streamType;
      ectx.registration = pmt.registration;
      c.descriptors = descriptorsToJson(es.descriptorsRaw.data(), es.descriptorsRaw.size(), ectx);
      sv.components.push_back(std::move(c));
      if (es.classification.kind == PidKind::T2MI && opt.t2mi.pid == -1 && t2miPid < 0) {
        t2miPid = es.pid;
        t2mi.setPid(t2miPid);
      }
    }
    if (opt.decodeTeletext || opt.decodeSubtitles)
      for (auto& es : pmt.streams) attachContentDecoders(es);
    pmts[pmt.programNumber] = pmt;
    etr.onPmtTable(now, pid, pmt);
    rebuildPidMap();
  }

  int serviceOfPid(uint16_t pid) const {
    for (auto& kv : services)
      for (auto& c : kv.second.components)
        if (c.pid == pid) return kv.first;
    return -1;
  }

  void handleScte35(const Section& s) {
    SpliceInfoSection sis;
    if (!parseSpliceInfoSection(s, &sis)) {
      emScte.emit(Severity::Warning, "scte35_parse_error", strf("malformed SCTE-35 splice_info_section on PID 0x%04X", s.pid), s.pid, now);
      return;
    }
    if (sis.spliceCommandType == 0x00) return;  // splice_null heartbeat
    Scte35Event ev;
    ev.streamTimeNs = now;
    ev.wallNs = s.arrivalWallNs;
    ev.byteOffset = s.startOffset;
    ev.pid = s.pid;
    const int svc = serviceOfPid(s.pid);
    ev.serviceId = svc >= 0 ? uint16_t(svc) : 0;
    ev.commandType = sis.spliceCommandType;
    ev.command = sis.commandName.empty() ? scte35CommandName(sis.spliceCommandType) : sis.commandName;
    if (sis.spliceCommandType == 0x05) {
      const Scte35SpliceInsert& si = sis.spliceInsert;
      ev.eventId = si.spliceEventId;
      ev.cancel = si.cancel;
      ev.outOfNetwork = si.outOfNetwork;
      ev.immediate = si.spliceImmediate;
      if (si.breakDuration.present) {
        ev.duration90k = si.breakDuration.duration;
        ev.autoReturn = si.breakDuration.autoReturn;
      }
      ev.uniqueProgramId = si.uniqueProgramId;
      ev.availNum = si.availNum;
      ev.availsExpected = si.availsExpected;
    }
    for (auto& seg : sis.segmentations) {
      ev.segmentationTypes.push_back(seg.typeName.empty() ? scte35SegmentationTypeName(seg.typeId) : seg.typeName);
      if (!seg.upid.empty() || seg.upidType != 0) ev.upids.push_back((seg.upidTypeName.empty() ? scte35UpidTypeName(seg.upidType) : seg.upidTypeName) + ":" + seg.upidText);
      if (sis.spliceCommandType == 0x06 && ev.eventId == 0) {
        ev.eventId = seg.eventId;
        ev.cancel = seg.cancel;
        if (seg.durationFlag && ev.duration90k < 0) ev.duration90k = seg.duration;
      }
    }
    ev.splicePts = sis.effectiveSplicePts();
    ev.pcrAtArrival = currentPcrFor(pcrPidForService(svc), tsPos - kTsBytes);
    if (ev.splicePts != kInvalidTimestamp && ev.pcrAtArrival != kInvalidTimestamp) {
      ev.preRollMs = double(ptsDiff(ev.splicePts, ev.pcrAtArrival / 300)) / 90.0;
      ev.preRollValid = true;
    }
    ev.crcValid = sis.crcValid;
    ev.details = sis.toJson();
    std::string msg = strf("%s", ev.command.c_str());
    if (sis.spliceCommandType == 0x05) {
      msg += strf(" event 0x%08X%s%s%s", ev.eventId, ev.cancel ? " cancel" : "", ev.outOfNetwork ? " out-of-network" : " return-to-network",
                  ev.immediate ? " immediate" : "");
    }
    if (!ev.segmentationTypes.empty()) msg += " [" + join(ev.segmentationTypes, ", ") + "]";
    if (ev.splicePts != kInvalidTimestamp) msg += " at PTS " + ptsToString(ev.splicePts);
    if (ev.preRollValid) msg += strf(" (pre-roll %.0f ms)", ev.preRollMs);
    if (ev.duration90k >= 0) msg += strf(" duration %.3f s", double(ev.duration90k) / 90000.0);
    msg += strf(" on PID 0x%04X", s.pid);
    Json d = Json::object();
    d["command_type"] = strf("0x%02X", ev.commandType);
    d["event_id"] = double(ev.eventId);
    d["splice_pts"] = ev.splicePts == kInvalidTimestamp ? Json() : Json(double(ev.splicePts));
    if (ev.preRollValid) d["pre_roll_ms"] = ev.preRollMs;
    if (ev.duration90k >= 0) d["duration_s"] = double(ev.duration90k) / 90000.0;
    std::string code = ev.command;
    for (auto& c : code)
      if (c == ' ' || c == '-') c = '_';
    emScte.emit(Severity::Info, code.empty() ? std::string("scte35_command") : code, msg, s.pid, now, d, svc);
    scte.push_back(ev);
    while (scte.size() > kMaxScte35Events) scte.pop_front();
    if (scteCb) scteCb(scte.back());
  }

  int pcrPidForService(int svc) const {
    if (svc < 0) return refPid;
    auto it = services.find(uint16_t(svc));
    if (it == services.end() || it->second.pcrPid == kPidNull) return refPid;
    return it->second.pcrPid;
  }

  // ============================================================================================ T2-MI
  void onT2miTs(uint8_t plpId, const uint8_t* ts, size_t size) {
    (void)plpId;
    if (t2miTsCb) t2miTsCb(ts, size);
    if (!opt.t2mi.analyzeInnerTs) return;
    if (!inner) {
      TsAnalyzerOptions io = opt;
      io.packetSize = kTsPacketSize;
      io.t2mi.pid = int(kPidNull);
      io.source = opt.source + " [T2-MI PLP " + std::to_string(int(plpId)) + "]";
      io.collectPesPayload = false;
      io.buildIndex = false;
      inner.reset(new TsAnalyzer(io));
      inner->setEventSink(&limiter);
    }
    inner->feed(ts, size, wall);
  }

  // ============================================================================================ snapshot
  TsSnapshot snapshot(bool includeSeries, bool includeTrees) const {
    TsSnapshot s;
    s.source = opt.source;
    s.wallNs = nowWallNs();
    s.packetSize = sync.packetSize();
    s.synced = sync.synced();
    s.packets = packets;
    s.bytes = uint64_t(sync.bytesIn());
    s.nullPackets = nullPackets;
    s.syncLosses = syncLosses;
    s.syncByteErrors = syncByteErrors;
    s.ccErrors = ccErrors;
    s.teiPackets = teiPackets;
    s.crcErrors = crcErrors;
    s.scrambledPackets = scrambledPackets;
    s.streamTimeNs = now;
    s.durationNs = now;
    const double durSec = double(now) / 1e9;
    const double totalTsBytes = double(packets) * double(kTsBytes);
    const double avgRate = durSec > 0 ? totalTsBytes * 8.0 / durSec : 0.0;
    const double winRate = windowMuxRate();
    s.muxRateBps = winRate > 0 ? winRate : avgRate;
    s.nullRateBps = bucketsClosed ? nullCurBps : (durSec > 0 ? double(nullPackets) * kTsBytes * 8.0 / durSec : 0.0);
    s.nullSharePercent = packets ? double(nullPackets) * 100.0 / double(packets) : 0.0;
    s.transportStreamId = tsid;
    s.originalNetworkId = onid;
    s.networkId = networkId;
    s.networkName = networkName;
    s.utcTime = utc;
    s.localTimeOffset = lto;
    // PIDs
    std::vector<uint16_t> sorted = seenPids;
    std::sort(sorted.begin(), sorted.end());
    for (uint16_t pid : sorted) {
      const PidState& ps = *pids[pid];
      PidInfo pi = ps.info;
      pi.bitrate.bytes = pi.packets * uint64_t(kTsBytes);
      pi.bitrate.avgBps = durSec > 0 ? double(pi.bitrate.bytes) * 8.0 / durSec : 0.0;
      if (!bucketsClosed) pi.bitrate.currentBps = pi.bitrate.avgBps;
      pi.bitrate.sharePercent = totalTsBytes > 0 ? double(pi.bitrate.bytes) * 100.0 / totalTsBytes : 0.0;
      auto pit = pcrs.find(pid);
      if (pit != pcrs.end()) pi.pcr = pit->second.st;
      if (ps.pes) pi.pesErrors = ps.pes->headerErrors() + ps.pes->lengthMismatches();
      s.pids.push_back(std::move(pi));
    }
    // services
    for (auto& kv : services) {
      ServiceInfo sv = kv.second;
      auto sd = sdtActual.find(kv.first);
      if (sd != sdtActual.end()) {
        sv.name = sd->second.name;
        sv.provider = sd->second.provider;
        sv.serviceType = sd->second.serviceType;
        sv.serviceTypeName = serviceTypeName(sd->second.serviceType);
        sv.runningStatus = sd->second.runningStatus;
        sv.freeCaMode = sd->second.freeCaMode;
        sv.eitSchedule = sd->second.eitSchedule;
        sv.eitPresentFollowing = sd->second.eitPresentFollowing;
      } else {
        auto vc = vct.find(kv.first);
        if (vc != vct.end()) {
          sv.name = vc->second.shortName;
          sv.serviceType = vc->second.serviceType;
          sv.serviceTypeName = atscServiceTypeName(vc->second.serviceType);
          sv.provider = strf("%u.%u", unsigned(vc->second.majorChannel), unsigned(vc->second.minorChannel));
        }
      }
      auto pe = eitPresent.find(kv.first);
      if (pe != eitPresent.end()) {
        sv.presentEventName = pe->second.name;
        sv.presentEventStart = pe->second.startTimeUtc;
        sv.presentEventDuration = pe->second.durationSeconds;
      }
      auto fe = eitFollowing.find(kv.first);
      if (fe != eitFollowing.end()) {
        sv.followingEventName = fe->second.name;
        sv.followingEventStart = fe->second.startTimeUtc;
        sv.followingEventDuration = fe->second.durationSeconds;
      }
      std::set<uint16_t> svcPids;
      svcPids.insert(sv.pmtPid);
      if (sv.pcrPid != kPidNull) svcPids.insert(sv.pcrPid);
      for (auto& c : sv.components) svcPids.insert(c.pid);
      for (auto& e : sv.ecmPids) svcPids.insert(e.pid);
      double br = 0;
      bool scr = false;
      for (uint16_t p : svcPids) {
        const PidState* ps = pids[p].get();
        if (!ps) continue;
        br += bucketsClosed ? ps->info.bitrate.currentBps : (durSec > 0 ? double(ps->info.packets) * kTsBytes * 8.0 / durSec : 0.0);
        scr = scr || ps->info.scrambled;
      }
      sv.bitrateBps = br;
      sv.scrambled = scr;
      s.services.push_back(std::move(sv));
    }
    s.tables = repo.list(includeTrees);
    s.etr290 = etr.status();
    // timing
    TimingInfo& tm = s.timing;
    tm.referencePcrPid = refPid;
    tm.clockSource = opt.liveMode ? "arrival" : (refHave ? "pcr" : (packets ? "bitrate" : "none"));
    tm.muxRateBps = winRate;
    tm.muxRateAvgBps = avgRate;
    tm.streamTimeNs = now;
    tm.durationNs = now;
    if (refPid >= 0) {
      auto it = pcrs.find(uint16_t(refPid));
      if (it != pcrs.end()) {
        tm.firstPcr = it->second.st.firstPcr;
        tm.lastPcr = it->second.st.lastPcr;
      }
      tm.currentPcr = currentPcrFor(refPid, tsPos);
    }
    for (auto& kv : pcrs) tm.pcrPids.push_back(kv.second.st);
    s.scte35.assign(scte.begin(), scte.end());
    if (t2miPid >= 0) {
      s.t2mi = t2mi.snapshot();
      s.t2mi.pid = t2miPid;
    }
    if (inner) s.t2miInner = std::make_shared<TsSnapshot>(inner->snapshot(includeSeries, includeTrees));
    if (includeSeries) {
      s.hasSeries = true;
      s.series = series;
    }
    return s;
  }

  void flush() {
    for (uint16_t pid : seenPids) {
      PidState& ps = *pids[pid];
      if (ps.pes) ps.pes->flush();
    }
    for (auto& kv : ttxDecoders) kv.second->flush();
    if (bucketStart != kInvalidTimestamp) {
      const int64_t elapsed = now - bucketStart;
      if (elapsed >= bucketNs() / 2 && elapsed > 0) {
        closeBucket(elapsed);
        bucketStart = now;
      }
    }
    sync.flush();
    if (inner) inner->flush();
    limiter.summarize();
  }
};

// ================================================================================================= TsAnalyzer

TsAnalyzer::TsAnalyzer(const Options& options) : impl_(new Impl(options)) {}
TsAnalyzer::~TsAnalyzer() = default;

void TsAnalyzer::setOptions(const Options& options) {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  if (impl_->packets == 0 && impl_->sync.bytesIn() == 0) {
    impl_->opt = options;
    impl_->setup();
    return;
  }
  impl_->pendingOpt = options;
  impl_->pendingValid = true;
}

const TsAnalyzer::Options& TsAnalyzer::options() const { return impl_->opt; }

void TsAnalyzer::setEventSink(EventSink* sink) {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  impl_->userSink = sink;
  impl_->limiter.setTarget(sink);
}

void TsAnalyzer::feed(const uint8_t* data, size_t size, int64_t arrivalWallNs) {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  Impl& m = *impl_;
  m.wall = arrivalWallNs;
  if (m.opt.liveMode) {
    if (m.liveBase == kInvalidTimestamp) m.liveBase = arrivalWallNs;
    int64_t t = arrivalWallNs - m.liveBase;
    if (t > m.liveNow) m.liveNow = t;
  }
  m.chunkEnd = m.sync.bytesIn() + int64_t(size);
  if (data && size) m.sync.feed(data, size);
}

void TsAnalyzer::tick(int64_t wallNs) {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  Impl& m = *impl_;
  if (!m.opt.liveMode || m.liveBase == kInvalidTimestamp) return;
  int64_t t = wallNs - m.liveBase;
  if (t > m.liveNow) m.liveNow = t;
  if (m.liveNow > m.now) {
    m.now = m.liveNow;
    m.limiter.setNow(m.now);
  }
  m.etr.tick(m.now);
}

void TsAnalyzer::flush() {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  impl_->flush();
}

void TsAnalyzer::reset() {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  if (impl_->pendingValid) {
    impl_->opt = impl_->pendingOpt;
    impl_->pendingValid = false;
  }
  impl_->setup();
}

TsSnapshot TsAnalyzer::snapshot(bool includeSeries, bool includeTableTrees) const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  return impl_->snapshot(includeSeries, includeTableTrees);
}

Json TsAnalyzer::tableTree(uint16_t pid, uint8_t tableId, uint16_t tableIdExtension) const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  return impl_->repo.tree(pid, tableId, tableIdExtension);
}

std::vector<std::vector<uint8_t>> TsAnalyzer::lastPackets(uint16_t pid) const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  std::vector<std::vector<uint8_t>> out;
  if (pid >= 8192 || !impl_->pids[pid]) return out;
  const PidState& ps = *impl_->pids[pid];
  if (!ps.ringCount || !ps.ringEntry) return out;
  const size_t n = ps.ring.size() / ps.ringEntry;
  size_t idx = (ps.ringNext + n - ps.ringCount) % n;
  for (size_t k = 0; k < ps.ringCount; ++k) {
    const uint8_t* p = ps.ring.data() + idx * ps.ringEntry;
    out.emplace_back(p, p + ps.ringEntry);
    idx = (idx + 1) % n;
  }
  return out;
}

std::shared_ptr<TeletextDecoder> TsAnalyzer::teletextDecoder(uint16_t pid) const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  auto it = impl_->ttxDecoders.find(pid);
  return it == impl_->ttxDecoders.end() ? nullptr : it->second;
}

std::vector<uint16_t> TsAnalyzer::teletextPids() const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  std::vector<uint16_t> out;
  for (auto& kv : impl_->ttxDecoders) out.push_back(kv.first);
  return out;
}

std::shared_ptr<DvbSubtitleDecoder> TsAnalyzer::subtitleDecoder(uint16_t pid) const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  auto it = impl_->subDecoders.find(pid);
  return it == impl_->subDecoders.end() ? nullptr : it->second;
}

std::vector<uint16_t> TsAnalyzer::subtitlePids() const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  std::vector<uint16_t> out;
  for (auto& kv : impl_->subDecoders) out.push_back(kv.first);
  return out;
}

std::shared_ptr<EpgModel> TsAnalyzer::epg() const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  return impl_->epgModel;
}

void TsAnalyzer::setPacketCallback(PacketCallback cb) {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  impl_->packetCb = std::move(cb);
}

void TsAnalyzer::setPesCallback(PesCallback cb, const std::vector<uint16_t>& onlyPids) {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  impl_->pesCb = std::move(cb);
  impl_->pesCbPids = std::set<uint16_t>(onlyPids.begin(), onlyPids.end());
  for (uint16_t pid : impl_->seenPids) {
    PidState& ps = *impl_->pids[pid];
    if (ps.pes) ps.pes->setCollectPayload(impl_->collectPayloadFor(ps));
  }
}

void TsAnalyzer::setSectionCallback(SectionCallback cb) {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  impl_->sectionCb = std::move(cb);
}

void TsAnalyzer::setTableCallback(TableCallback cb) {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  impl_->tableCb = std::move(cb);
}

void TsAnalyzer::setScte35Callback(Scte35Callback cb) {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  impl_->scteCb = std::move(cb);
}

void TsAnalyzer::setT2miTsCallback(std::function<void(const uint8_t*, size_t)> cb) {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  impl_->t2miTsCb = std::move(cb);
}

void TsAnalyzer::setPesHeaderCallback(PesHeaderCallback cb) {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  impl_->pesHeaderCb = std::move(cb);
}

std::shared_ptr<StreamIndex> TsAnalyzer::index() const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  return impl_->index;
}

size_t TsAnalyzer::etr290OccurrenceCount() const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  return impl_->etr.occurrences().size();
}

std::vector<Etr290Occurrence> TsAnalyzer::etr290Occurrences(size_t first, size_t maxCount) const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  const auto& o = impl_->etr.occurrences();
  std::vector<Etr290Occurrence> v;
  for (size_t i = first; i < o.size() && v.size() < maxCount; ++i) v.push_back(o[i]);
  return v;
}

uint64_t TsAnalyzer::etr290DroppedOccurrences() const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  return impl_->etr.droppedOccurrences();
}

void TsAnalyzer::setEtr290CheckEnabled(Etr290Check check, bool enabled) {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  impl_->etr.setCheckEnabled(check, enabled);
  impl_->opt.etr290.enabled[int(check)] = enabled;
}

std::vector<OffsetSample> TsAnalyzer::offsetSeries(OffsetSeriesType type, int pid) const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  auto get = [&](OffsetSeriesType t) -> const std::vector<OffsetSample>* {
    auto it = impl_->oseries.find(std::make_pair(int(t), pid));
    return it == impl_->oseries.end() ? nullptr : &it->second.samples();
  };
  if (type == OffsetSeriesType::PtsDelta) {
    const auto* v = get(OffsetSeriesType::Pts);
    return v ? presentationOrderDeltas(*v) : std::vector<OffsetSample>();
  }
  if (type == OffsetSeriesType::DtsDelta) {
    const auto* v = get(OffsetSeriesType::Dts);
    if (!v || v->empty()) v = get(OffsetSeriesType::Pts);
    return v ? decodeOrderDeltas(*v) : std::vector<OffsetSample>();
  }
  const auto* v = get(type);
  return v ? *v : std::vector<OffsetSample>();
}

std::vector<int> TsAnalyzer::offsetSeriesPids(OffsetSeriesType type) const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  OffsetSeriesType base = type;
  if (type == OffsetSeriesType::PtsDelta || type == OffsetSeriesType::DtsDelta) base = OffsetSeriesType::Pts;
  std::vector<int> v;
  for (auto& kv : impl_->oseries)
    if (kv.first.first == int(base)) v.push_back(kv.first.second);
  return v;
}

int64_t TsAnalyzer::packetIndexOf(int64_t byteOffset) const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  return impl_->posMap.packetIndexOf(byteOffset);
}

TsAnalyzer* TsAnalyzer::innerT2miAnalyzer() const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  return impl_->inner.get();
}

int64_t TsAnalyzer::streamTimeNs() const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  return impl_->now;
}

uint64_t TsAnalyzer::packetCount() const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  return impl_->packets;
}

uint64_t TsAnalyzer::byteCount() const {
  std::lock_guard<std::recursive_mutex> lock(impl_->mtx);
  return uint64_t(impl_->sync.bytesIn());
}

// ================================================================================================= TsFileAnalyzer

namespace {
class CollectingSink : public EventSink {
 public:
  CollectingSink(std::vector<Event>* out, EventSink* extra, size_t maxEvents) : out_(out), extra_(extra), max_(maxEvents) {}
  void onEvent(const Event& e) override {
    if (out_->size() < max_) out_->push_back(e);
    if (extra_) extra_->onEvent(e);
  }

 private:
  std::vector<Event>* out_;
  EventSink* extra_;
  size_t max_;
};
}  // namespace

Status TsFileAnalyzer::analyzeFile(const std::string& path, const TsAnalyzer::Options& options, ProgressCallback progress, EventSink* extraSink) {
  path_ = path;
  events_.clear();
  snapshot_ = TsSnapshot();
  elapsedSec_ = 0;
  format_.clear();
  if (!fileExists(path)) return Status::Error("file not found: " + path);
  fileSize_ = fileSize(path);
  StreamFormat f = detectStreamFormatFile(path);
  format_ = streamFormatName(f);
  if (!streamFormatIsTs(f) && options.packetSize == 0)
    return Status::Error("not an MPEG transport stream (detected: " + format_ + "): " + path);
  std::ifstream in(path, std::ios::binary);
  if (!in) return Status::Error("cannot open " + path);
  TsAnalyzer::Options o = options;
  if (o.source.empty()) o.source = fileName(path);
  if (o.packetSize == 0) o.packetSize = tsPacketSizeFor(f);
  TsAnalyzer analyzer(o);
  CollectingSink sink(&events_, extraSink, 1000000);
  analyzer.setEventSink(&sink);
  Stopwatch sw;
  std::vector<uint8_t> buf(1u << 20);
  uint64_t done = 0;
  bool aborted = false;
  for (;;) {
    in.read(reinterpret_cast<char*>(buf.data()), std::streamsize(buf.size()));
    const std::streamsize n = in.gcount();
    if (n <= 0) break;
    analyzer.feed(buf.data(), size_t(n), nowWallNs());
    done += uint64_t(n);
    if (progress && !progress(done, fileSize_)) {
      aborted = true;
      break;
    }
  }
  analyzer.flush();
  snapshot_ = analyzer.snapshot(true, true);
  elapsedSec_ = sw.elapsedSec();
  if (aborted) return Status::Error("analysis aborted");
  return Status::Ok();
}

Json TsFileAnalyzer::report(bool includeSeries, bool includeTableTrees) const {
  Json j = Json::object();
  j["file"] = path_;
  j["format"] = format_;
  j["file_size"] = double(fileSize_);
  j["snapshot"] = snapshot_.toJson(includeSeries, includeTableTrees);
  Json ev = Json::array();
  for (auto& e : events_) ev.push_back(e.toJson());
  j["events"] = ev;
  Json sum = Json::object();
  sum["packets"] = double(snapshot_.packets);
  sum["duration_s"] = double(snapshot_.durationNs) / 1e9;
  sum["mux_rate_bps"] = snapshot_.muxRateBps;
  sum["mux_rate_human"] = humanBitrate(snapshot_.muxRateBps);
  sum["services"] = int(snapshot_.services.size());
  sum["pids"] = int(snapshot_.pids.size());
  sum["tables"] = int(snapshot_.tables.size());
  sum["cc_errors"] = double(snapshot_.ccErrors);
  sum["crc_errors"] = double(snapshot_.crcErrors);
  sum["sync_losses"] = double(snapshot_.syncLosses);
  uint64_t prio[3] = {0, 0, 0};
  for (auto& st : snapshot_.etr290)
    if (st.priority >= 1 && st.priority <= 3) prio[st.priority - 1] += st.count;
  Json e290 = Json::object();
  e290["priority1"] = double(prio[0]);
  e290["priority2"] = double(prio[1]);
  e290["priority3"] = double(prio[2]);
  sum["etr290"] = e290;
  uint64_t sev[4] = {0, 0, 0, 0};
  for (auto& e : events_) sev[int(e.severity)] += 1;
  Json evs = Json::object();
  evs["total"] = double(events_.size());
  evs["info"] = double(sev[0]);
  evs["warning"] = double(sev[1]);
  evs["error"] = double(sev[2]);
  evs["critical"] = double(sev[3]);
  sum["events"] = evs;
  sum["scte35_events"] = int(snapshot_.scte35.size());
  sum["analysis_time_s"] = elapsedSec_;
  if (elapsedSec_ > 0) sum["analysis_rate_bps"] = double(fileSize_) * 8.0 / elapsedSec_;
  j["summary"] = sum;
  return j;
}

}  // namespace ts
}  // namespace mats
