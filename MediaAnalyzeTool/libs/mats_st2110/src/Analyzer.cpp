#include "mats/st2110/Analyzer.h"

#include <algorithm>
#include <cstdlib>
#include <deque>

#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"
#include "mats/st2110/Classifier.h"

namespace mats {
namespace st2110 {

namespace {

// Byte/packet rate over the last second in 100 ms buckets (the current, partial bucket is excluded).
class RateMeter {
 public:
  void add(int64_t t, uint64_t wire, uint64_t payload) {
    advance(t);
    size_t i = size_t(cur_ % kN);
    wire_[i] += wire;
    payload_[i] += payload;
    ++packets_[i];
  }
  void advance(int64_t t) {
    int64_t b = t / kBucketNs;
    if (cur_ == INT64_MIN) {
      cur_ = b;
      return;
    }
    if (b <= cur_) return;
    int64_t steps = std::min<int64_t>(b - cur_, kN);
    for (int64_t k = 1; k <= steps; ++k) {
      size_t i = size_t((cur_ + k) % kN);
      wire_[i] = payload_[i] = packets_[i] = 0;
    }
    cur_ = b;
  }
  void rates(int64_t now, double* wireBps, double* payloadBps, double* pps) {
    advance(now);
    uint64_t w = 0, p = 0, n = 0;
    for (int64_t k = 1; k < kN; ++k) {
      size_t i = size_t((cur_ - k + kN * 4) % kN);
      w += wire_[i];
      p += payload_[i];
      n += packets_[i];
    }
    double span = double(kN - 1) * double(kBucketNs) / 1e9;
    *wireBps = double(w) * 8.0 / span;
    *payloadBps = double(p) * 8.0 / span;
    *pps = double(n) / span;
  }

 private:
  static constexpr int64_t kN = 11;
  static constexpr int64_t kBucketNs = 100000000LL;
  int64_t cur_ = INT64_MIN;
  std::array<uint64_t, kN> wire_{};
  std::array<uint64_t, kN> payload_{};
  std::array<uint64_t, kN> packets_{};
};

bool isRtpBased(FlowProtocol p) {
  switch (p) {
    case FlowProtocol::St2110_20:
    case FlowProtocol::St2110_22:
    case FlowProtocol::St2110_30:
    case FlowProtocol::St2110_31:
    case FlowProtocol::St2110_40:
    case FlowProtocol::St2022_6:
    case FlowProtocol::MpegTsRtp:
    case FlowProtocol::RtpOther:
      return true;
    default:
      return false;
  }
}

bool hasChecks(FlowProtocol p) {
  switch (p) {
    case FlowProtocol::St2110_20:
    case FlowProtocol::St2110_22:
    case FlowProtocol::St2110_30:
    case FlowProtocol::St2110_31:
    case FlowProtocol::St2110_40:
    case FlowProtocol::St2022_6:
    case FlowProtocol::Ptp:
      return true;
    default:
      return false;
  }
}

Json runningJson(const RunningStats& s) {
  Json j = Json::object();
  j["count"] = s.count();
  j["min"] = s.min();
  j["avg"] = s.mean();
  j["max"] = s.max();
  return j;
}

}  // namespace

// ------------------------------------------------------------------------------------------------ JSON helpers

std::string FlowKey::toString() const {
  std::string s = src.toString() + " -> " + dst.toString();
  if (ssrc) s += strf(" ssrc 0x%08X", ssrc);
  return s;
}

Json TsFlowInfo::toJson() const {
  Json j = Json::object();
  j["tsPackets"] = tsPackets;
  j["syncErrors"] = syncErrors;
  j["programs"] = programs;
  j["transportStreamId"] = transportStreamId;
  j["type"] = programs < 0 ? "unknown" : (mpts() ? "MPTS" : "SPTS");
  j["note"] = "reported only; use the MPEG-TS analyser (mats_ts) for ETR 290";
  return j;
}

std::string FlowInfo::displayName() const { return label.empty() ? key.dst.toString() : label; }

Json FlowInfo::toJson(bool includeRecent) const {
  Json j = Json::object();
  j["id"] = id;
  j["name"] = displayName();
  j["protocol"] = protocolName(protocol);
  j["classification"] = classification;
  j["label"] = label;
  if (!sdpMid.empty()) j["mid"] = sdpMid;
  j["source"] = key.src.toString();
  j["destination"] = key.dst.toString();
  j["multicast"] = key.dst.isMulticast();
  j["ssrc"] = strf("0x%08X", key.ssrc);
  j["input"] = inputId;
  if (vlanId >= 0) j["vlan"] = vlanId;
  if (payloadType >= 0) j["payloadType"] = payloadType;
  j["packets"] = packets;
  j["payloadBytes"] = payloadBytes;
  j["wireBytes"] = wireBytes;
  j["firstSeenNs"] = (long long)firstSeenNs;
  j["lastSeenNs"] = (long long)lastSeenNs;
  j["wireBitrate"] = wireBitrate;
  j["payloadBitrate"] = payloadBitrate;
  j["packetRate"] = packetRate;
  if (isRtp) j["rtpSequence"] = rtpSeq.toJson();
  if (rtpErrors) j["rtpErrors"] = rtpErrors;
  j["pitNs"] = runningJson(pitNs);
  j["status"] = flowStatusName(status);
  j["worstStatus"] = flowStatusName(worstStatus);
  Json r = Json::array();
  for (const auto& s : statusReasons) r.push_back(s);
  j["statusReasons"] = r;
  j["monitored"] = monitored;
  j["active"] = active;
  j["timestampsPrecise"] = timestampsPrecise;
  if (seamlessGroup >= 0) {
    j["seamlessGroup"] = seamlessGroup;
    j["seamlessLeg"] = seamlessLeg == 0 ? "A" : "B";
  }
  if (includeRecent) {
    Json rp = Json::array();
    for (const auto& x : recent) {
      Json e = Json::object();
      e["index"] = x.index;
      e["deltaNs"] = (long long)x.deltaNs;
      e["rtpTimestamp"] = x.rtpTimestamp;
      e["sequence"] = (long long)x.sequence;
      e["marker"] = x.marker;
      e["size"] = x.size;
      rp.push_back(e);
    }
    j["recentPackets"] = rp;
  }
  return j;
}

Json FlowSnapshot::toJson(bool includeRecent) const {
  Json j = info.toJson(includeRecent);
  if (video) j["video"] = video->toJson();
  if (timing) j["timing"] = timing->toJson();
  if (audio) j["audio"] = audio->toJson();
  if (anc) j["anc"] = anc->toJson();
  if (jxs) j["jpegxs"] = jxs->toJson();
  if (hbrmt) j["hbrmt"] = hbrmt->toJson();
  if (rtcp) j["rtcp"] = rtcp->toJson();
  if (ts) j["mpegts"] = ts->toJson();
  return j;
}

Json Summary::toJson() const {
  Json j = Json::object();
  j["activeFlows"] = activeFlows;
  j["totalFlows"] = totalFlows;
  j["totalBitrate"] = totalBitrate;
  j["totalBitrateText"] = humanBitrate(totalBitrate);
  j["networks"] = networks;
  j["alerts"] = alerts;
  Json st = Json::object();
  for (int i = 0; i < kFlowStatusCount; ++i) st[flowStatusName(FlowStatus(i))] = statusCounts[size_t(i)];
  j["status"] = st;
  Json pr = Json::object();
  for (int i = 1; i < kProtocolCount; ++i)
    if (protocolCounts[size_t(i)]) pr[protocolName(FlowProtocol(i))] = protocolCounts[size_t(i)];
  if (protocolCounts[0]) pr["Unclassified"] = protocolCounts[0];
  j["protocols"] = pr;
  j["packets"] = packets;
  j["events"] = events;
  j["timestampsPrecise"] = timestampsPrecise;
  return j;
}

// ------------------------------------------------------------------------------------------------ internal state

struct St2110Analyzer::FlowState {
  FlowInfo info;
  bool classified = false;
  bool fromSdp = false;
  std::vector<Packet> pending;
  SequenceTracker seq{16, 4096};
  FlowEventEmitter events;
  std::unique_ptr<VideoAnalyzer> video;
  std::unique_ptr<AudioAnalyzer> audio;
  std::unique_ptr<AncAnalyzer> anc;
  std::unique_ptr<JxsAnalyzer> jxs;
  std::unique_ptr<HbrmtAnalyzer> hbrmt;
  bool hasRtcp = false;
  RtcpInfo rtcp;
  bool hasTs = false;
  TsFlowInfo ts;
  std::deque<RecentPacket> recent;
  int64_t lastRecentTs = INT64_MIN;
  int64_t lastRx = INT64_MIN;
  RateMeter rate;
  std::array<int, 16> ptpLastSeq;
  uint64_t ptpSeqErrors = 0;
  std::optional<VideoFormat> sdpVideo;
  std::optional<AudioFormat> sdpAudio;
  std::vector<std::pair<int, int>> sdpAnc;
  struct Snap {
    uint64_t lost = 0, dup = 0, reord = 0, incomplete = 0, vrxFailed = 0, tsDisc = 0, ancErr = 0, parseErr = 0,
             packets = 0, ptpSeq = 0;
  } snap;
  FlowState() { ptpLastSeq.fill(-1); }
};

struct St2110Analyzer::SdpBinding {
  Endpoint dst;
  uint32_t srcIp = 0;
  FlowProtocol protocol = FlowProtocol::Unknown;
  std::optional<VideoFormat> video;
  std::optional<AudioFormat> audio;
  std::vector<std::pair<int, int>> anc;
  std::string label;
  std::string mid;
};

struct St2110Analyzer::SeamlessGroup {
  std::string name;
  Endpoint dstA, dstB;
  int flowA = -1, flowB = -1;
  bool fromSdp = false;
  SeamlessMerger merger;
  explicit SeamlessGroup(size_t window) : merger(window, 16) {}
};

// ------------------------------------------------------------------------------------------------ analyser

St2110Analyzer::St2110Analyzer(const AnalyzerConfig& cfg) : cfg_(cfg) {
  ptpEvents_.configure(&forward_, "PTP", "PTP");
  systemEvents_.configure(&forward_, "ST2110 probe", "ST2110");
  ptp_.setEvents(&ptpEvents_);
}

St2110Analyzer::~St2110Analyzer() = default;

void St2110Analyzer::setEventSink(EventSink* sink) {
  std::lock_guard<std::mutex> lock(mutex_);
  forward_.setTarget(sink);
}

Status St2110Analyzer::addSdp(const std::string& text) {
  SdpSession s;
  Status st = SdpSession::parse(text, &s);
  if (!st.ok()) return st;
  return addSdp(s);
}

Status St2110Analyzer::addSdp(const SdpSession& sdp) {
  std::lock_guard<std::mutex> lock(mutex_);
  int added = 0;
  for (const SdpMedia& m : sdp.media) {
    auto b = std::make_unique<SdpBinding>();
    if (!sdp.destination(m, &b->dst)) continue;
    m.sourceFilter(nullptr, &b->srcIp);
    b->protocol = protocolFromSdp(m);
    b->mid = m.mid();
    b->label = !m.information.empty() ? m.information : (sdp.name != "-" ? sdp.name : "");
    if (!b->label.empty() && !b->mid.empty() && m.information.empty()) b->label += " (" + b->mid + ")";
    if (b->protocol == FlowProtocol::St2110_20 || b->protocol == FlowProtocol::St2110_22) {
      VideoFormat f;
      bool ok = videoFormatFromSdp(m, &f);
      if (ok || (f.hasRaster() && f.hasRate())) b->video = f;
    } else if (b->protocol == FlowProtocol::St2110_30 || b->protocol == FlowProtocol::St2110_31) {
      AudioFormat a;
      if (audioFormatFromSdp(m, &a)) b->audio = a;
    } else if (b->protocol == FlowProtocol::St2110_40) {
      b->anc = ancDidSdidFromSdp(m);
    }
    // re-bind existing flows
    for (auto& f : flows_) {
      if (f->info.key.dst != b->dst) continue;
      if (b->srcIp && f->info.key.src.ip != b->srcIp) continue;
      applyBinding(*f, *b);
    }
    bindings_.push_back(std::move(b));
    ++added;
  }
  for (const auto& g : sdp.groups("DUP")) {
    if (g.size() < 3) continue;
    const SdpMedia* a = sdp.findMid(g[1]);
    const SdpMedia* b = sdp.findMid(g[2]);
    Endpoint da, db;
    if (!a || !b || !sdp.destination(*a, &da) || !sdp.destination(*b, &db)) continue;
    auto grp = std::make_unique<SeamlessGroup>(cfg_.seamlessWindow);
    grp->name = (sdp.name != "-" ? sdp.name + " " : std::string()) + g[1] + "+" + g[2];
    grp->dstA = da;
    grp->dstB = db;
    grp->fromSdp = true;
    grp->merger.setNames(grp->name, da.toString(), db.toString());
    int gi = int(groups_.size());
    groups_.push_back(std::move(grp));
    for (auto& f : flows_) {
      if (f->info.key.dst == da) {
        f->info.seamlessGroup = gi;
        f->info.seamlessLeg = 0;
        groups_.back()->flowA = f->info.id;
      } else if (f->info.key.dst == db) {
        f->info.seamlessGroup = gi;
        f->info.seamlessLeg = 1;
        groups_.back()->flowB = f->info.id;
      }
    }
  }
  if (added == 0) return Status::Error("SDP contains no usable media section (missing c= address or port)");
  return Status::Ok();
}

void St2110Analyzer::addSeamlessPair(const Endpoint& legA, const Endpoint& legB, const std::string& name) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto grp = std::make_unique<SeamlessGroup>(cfg_.seamlessWindow);
  grp->name = name.empty() ? legA.toString() + " + " + legB.toString() : name;
  grp->dstA = legA;
  grp->dstB = legB;
  grp->merger.setNames(grp->name, legA.toString(), legB.toString());
  int gi = int(groups_.size());
  groups_.push_back(std::move(grp));
  for (auto& f : flows_) {
    if (f->info.key.dst == legA || f->info.key.dst == legB) {
      bool a = f->info.key.dst == legA;
      f->info.seamlessGroup = gi;
      f->info.seamlessLeg = a ? 0 : 1;
      (a ? groups_.back()->flowA : groups_.back()->flowB) = f->info.id;
    }
  }
}

void St2110Analyzer::setProtocol(FlowState& f, FlowProtocol p, const AudioFormat* heuristicAudio) {
  f.info.protocol = p;
  f.classified = true;
  f.video.reset();
  f.audio.reset();
  f.anc.reset();
  f.jxs.reset();
  f.hbrmt.reset();
  f.hasRtcp = p == FlowProtocol::Rtcp;
  f.hasTs = p == FlowProtocol::MpegTsRtp || p == FlowProtocol::MpegTsUdp;
  f.events.configure(&forward_, f.info.displayName(), std::string("ST2110/") + protocolName(p));
  switch (p) {
    case FlowProtocol::St2110_20: {
      VideoAnalyzerConfig vc = cfg_.video;
      vc.timing.clockMode = cfg_.clockMode;
      f.video = std::make_unique<VideoAnalyzer>(vc);
      f.video->setEvents(&f.events);
      if (f.sdpVideo) f.video->setFormat(*f.sdpVideo);
      break;
    }
    case FlowProtocol::St2110_22:
      f.jxs = std::make_unique<JxsAnalyzer>();
      f.jxs->setEvents(&f.events);
      if (f.sdpVideo) f.jxs->setFormat(*f.sdpVideo);
      break;
    case FlowProtocol::St2110_30:
    case FlowProtocol::St2110_31:
      f.audio = std::make_unique<AudioAnalyzer>(cfg_.audioLevelWindowMs);
      f.audio->setEvents(&f.events);
      if (f.sdpAudio) f.audio->setFormat(*f.sdpAudio);
      else if (heuristicAudio) f.audio->setFormat(*heuristicAudio);
      break;
    case FlowProtocol::St2110_40:
      f.anc = std::make_unique<AncAnalyzer>();
      f.anc->setEvents(&f.events);
      f.anc->setDeclared(f.sdpAnc);
      break;
    case FlowProtocol::St2022_6:
      f.hbrmt = std::make_unique<HbrmtAnalyzer>();
      f.hbrmt->setEvents(&f.events);
      break;
    default:
      break;
  }
}

void St2110Analyzer::applyBinding(FlowState& f, const SdpBinding& b) {
  f.fromSdp = true;
  f.info.label = b.label;
  f.info.sdpMid = b.mid;
  f.info.classification = "sdp";
  f.sdpVideo = b.video;
  f.sdpAudio = b.audio;
  f.sdpAnc = b.anc;
  if (b.protocol == FlowProtocol::Unknown) return;
  if (f.classified && f.info.protocol == b.protocol) {
    if (f.video && b.video) f.video->setFormat(*b.video);
    if (f.jxs && b.video) f.jxs->setFormat(*b.video);
    if (f.audio && b.audio) f.audio->setFormat(*b.audio);
    if (f.anc) f.anc->setDeclared(b.anc);
    f.events.configure(&forward_, f.info.displayName(), std::string("ST2110/") + protocolName(b.protocol));
    return;
  }
  setProtocol(f, b.protocol);
  if (!f.pending.empty()) {
    std::vector<Packet> pend = std::move(f.pending);
    f.pending.clear();
    for (const Packet& pk : pend) dispatch(f, pk.view());
  }
}

St2110Analyzer::FlowState* St2110Analyzer::findOrCreate(const PacketView& p, uint32_t ssrc, bool* created) {
  FlowKey key;
  key.dst = p.dst;
  key.src = p.src;
  key.ssrc = ssrc;
  auto it = index_.find(key);
  *created = false;
  if (it != index_.end()) return flows_[size_t(it->second)].get();
  if (ssrc != 0) {
    // limit the number of SSRC sub-flows per 5-tuple (protects against random non-RTP payloads)
    FlowKey lo = key, hi = key;
    lo.ssrc = 0;
    hi.ssrc = 0xFFFFFFFFu;
    int n = 0;
    for (auto i = index_.lower_bound(lo); i != index_.end() && !(hi < i->first); ++i) ++n;
    if (n >= 8) {
      key.ssrc = 0;
      auto z = index_.find(key);
      if (z != index_.end()) return flows_[size_t(z->second)].get();
    }
  }
  auto f = std::make_unique<FlowState>();
  f->info.id = int(flows_.size());
  f->info.key = key;
  f->info.firstSeenNs = p.timestampNs;
  f->info.inputId = p.inputId;
  f->info.vlanId = p.vlanId;
  f->events.configure(&forward_, f->info.displayName(), "ST2110");
  FlowState* raw = f.get();
  index_[key] = raw->info.id;
  flows_.push_back(std::move(f));
  *created = true;
  for (const auto& b : bindings_) {
    if (b->dst != key.dst) continue;
    if (b->srcIp && b->srcIp != key.src.ip) continue;
    applyBinding(*raw, *b);
    break;
  }
  for (size_t gi = 0; gi < groups_.size(); ++gi) {
    SeamlessGroup& g = *groups_[gi];
    if (g.dstA == key.dst && g.flowA < 0) {
      g.flowA = raw->info.id;
      raw->info.seamlessGroup = int(gi);
      raw->info.seamlessLeg = 0;
    } else if (g.dstB == key.dst && g.flowB < 0) {
      g.flowB = raw->info.id;
      raw->info.seamlessGroup = int(gi);
      raw->info.seamlessLeg = 1;
    }
  }
  systemEvents_.emitAlways(Severity::Info, "flow_new", "new flow " + key.toString(), p.timestampNs);
  return raw;
}

void St2110Analyzer::classifyPending(FlowState& f, bool final) {
  ClassifyResult r = classifyFlow(f.pending, final);
  if (!r.decided) return;
  setProtocol(f, r.protocol, r.protocol == FlowProtocol::St2110_30 ? &r.audio : nullptr);
  f.info.classification = r.reason;
  std::vector<Packet> pend = std::move(f.pending);
  f.pending.clear();
  for (const Packet& pk : pend) dispatch(f, pk.view());
  autoPair(f);
}

void St2110Analyzer::onPacket(const PacketView& p) {
  std::lock_guard<std::mutex> lock(mutex_);
  ++packets_;
  if (now_ == INT64_MIN || p.timestampNs > now_) now_ = p.timestampNs;
  networks_.insert(p.inputId);
  precise_ = timestampIsPrecise(p.tsSource);

  uint32_t ssrc = 0;
  bool ptpPort = p.dst.port == kPtpEventPort || p.dst.port == kPtpGeneralPort;
  if (!ptpPort && p.payloadSize >= 12 && (p.payload[0] >> 6) == 2 && !looksLikeRtcp(p.payload, p.payloadSize))
    ssrc = rd32(p.payload + 8);
  bool created = false;
  FlowState* f = findOrCreate(p, ssrc, &created);
  FlowInfo& fi = f->info;
  ++fi.packets;
  fi.payloadBytes += p.payloadSize;
  fi.wireBytes += p.wireBytes();
  fi.lastSeenNs = p.timestampNs;
  fi.active = true;
  fi.timestampsPrecise = timestampIsPrecise(p.tsSource);
  if (f->lastRx != INT64_MIN) fi.pitNs.add(double(p.timestampNs - f->lastRx));
  f->lastRx = p.timestampNs;
  f->rate.add(p.timestampNs, p.wireBytes(), p.payloadSize);

  if (!f->classified) {
    f->pending.push_back(Packet::fromView(p));
    classifyPending(*f, f->pending.size() >= cfg_.classifyMaxPackets);
  } else {
    dispatch(*f, p);
  }
  if (lastTick_ == INT64_MIN || now_ - lastTick_ >= cfg_.tickIntervalNs) tickLocked(now_);
}

namespace {
void inspectTs(TsFlowInfo* ts, const uint8_t* d, size_t n) {
  for (size_t off = 0; off + 188 <= n; off += 188) {
    const uint8_t* b = d + off;
    ++ts->tsPackets;
    if (b[0] != 0x47) {
      ++ts->syncErrors;
      continue;
    }
    int pid = ((b[1] & 0x1F) << 8) | b[2];
    if (pid != 0 || !(b[1] & 0x40)) continue;
    size_t pos = 4;
    int afc = (b[3] >> 4) & 3;
    if (afc == 2) continue;
    if (afc == 3) pos += 1 + size_t(b[4]);
    if (pos >= 188) continue;
    pos += 1 + size_t(b[pos]);  // pointer field
    if (pos + 8 > 188) continue;
    const uint8_t* s = b + pos;
    if (s[0] != 0x00) continue;
    size_t len = size_t(((s[1] & 0x0F) << 8) | s[2]);
    if (len < 9 || pos + 3 + len > 188) continue;
    ts->transportStreamId = rd16(s + 3);
    int programs = 0;
    for (size_t e = 8; e + 4 <= 3 + len - 4; e += 4)
      if (rd16(s + e) != 0) ++programs;
    ts->programs = programs;
  }
}
}  // namespace

void St2110Analyzer::dispatch(FlowState& f, const PacketView& p) {
  FlowInfo& fi = f.info;
  switch (fi.protocol) {
    case FlowProtocol::Ptp: {
      ptp_.onPacket(p);
      if (p.payloadSize >= 34) {
        int type = p.payload[0] & 0x0F;
        uint16_t seq = rd16(p.payload + 30);
        int& last = f.ptpLastSeq[size_t(type)];
        if (last >= 0 && type != 0x9 && type != 0x3 && type != 0xA && seq != uint16_t(last + 1)) ++f.ptpSeqErrors;
        last = seq;
      }
      return;
    }
    case FlowProtocol::Rtcp:
      parseRtcp(p.payload, p.payloadSize, &f.rtcp);
      return;
    case FlowProtocol::MpegTsUdp:
      inspectTs(&f.ts, p.payload, p.payloadSize);
      return;
    case FlowProtocol::UdpOther:
    case FlowProtocol::Unknown:
      return;
    default:
      break;
  }
  RtpHeader h;
  if (!parseRtp(p.payload, p.payloadSize, &h)) {
    ++fi.rtpErrors;
    return;
  }
  fi.isRtp = true;
  fi.payloadType = h.payloadType;
  SequenceTracker::Result res = f.seq.add(h.sequence);
  switch (res) {
    case SequenceTracker::Result::Gap: {
      Json d = Json::object();
      d["missing"] = (long long)f.seq.lastGapSize();
      d["sequence"] = h.sequence;
      f.events.emit(Severity::Warning, "rtp_seq_gap",
                    strf("RTP sequence gap: %lld packet(s) missing before %u", (long long)f.seq.lastGapSize(),
                         unsigned(h.sequence)),
                    p.timestampNs, d);
      break;
    }
    case SequenceTracker::Result::Duplicate:
      f.events.emit(Severity::Warning, "rtp_duplicate", strf("duplicate RTP sequence %u", unsigned(h.sequence)),
                    p.timestampNs);
      break;
    case SequenceTracker::Result::Late:
      f.events.emit(Severity::Info, "rtp_reorder", strf("late (reordered) RTP sequence %u", unsigned(h.sequence)),
                    p.timestampNs);
      break;
    default:
      break;
  }
  RecentPacket rp;
  rp.index = fi.packets;
  rp.timestampNs = p.timestampNs;
  rp.deltaNs = f.lastRecentTs == INT64_MIN ? 0 : p.timestampNs - f.lastRecentTs;
  f.lastRecentTs = p.timestampNs;
  rp.rtpTimestamp = h.timestamp;
  rp.marker = h.marker;
  rp.size = uint32_t(p.payloadSize);
  rp.sequence = h.sequence;
  if ((fi.protocol == FlowProtocol::St2110_20 || fi.protocol == FlowProtocol::St2110_40) && h.payloadSize >= 2)
    rp.sequence = int64_t((uint32_t(rd16(p.payload + h.headerSize)) << 16) | h.sequence);
  f.recent.push_back(rp);
  while (f.recent.size() > cfg_.recentPackets) f.recent.pop_front();

  if (fi.seamlessGroup >= 0 && size_t(fi.seamlessGroup) < groups_.size())
    groups_[size_t(fi.seamlessGroup)]->merger.add(fi.seamlessLeg, h.sequence, p.timestampNs);

  switch (fi.protocol) {
    case FlowProtocol::St2110_20:
      if (f.video) f.video->onPacket(p, h);
      break;
    case FlowProtocol::St2110_22:
      if (f.jxs) f.jxs->onPacket(p, h);
      break;
    case FlowProtocol::St2110_30:
    case FlowProtocol::St2110_31:
      if (f.audio) f.audio->onPacket(p, h);
      break;
    case FlowProtocol::St2110_40:
      if (f.anc) f.anc->onPacket(p, h);
      break;
    case FlowProtocol::St2022_6:
      if (f.hbrmt) f.hbrmt->onPacket(p, h);
      break;
    case FlowProtocol::MpegTsRtp:
      inspectTs(&f.ts, p.payload + h.headerSize, h.payloadSize);
      break;
    default:
      break;
  }
}

void St2110Analyzer::autoPair(FlowState& f) {
  if (!cfg_.autoPairSeamless || f.info.seamlessGroup >= 0 || !isRtpBased(f.info.protocol) || f.info.key.ssrc == 0)
    return;
  for (auto& o : flows_) {
    FlowState& g = *o;
    if (&g == &f || g.info.seamlessGroup >= 0 || g.info.key.ssrc != f.info.key.ssrc) continue;
    if (g.info.protocol != f.info.protocol || g.info.payloadType != f.info.payloadType) continue;
    if (g.info.key.dst == f.info.key.dst) continue;
    if (std::llabs(seqDiff(uint32_t(g.seq.counters().lastSeq), uint32_t(f.seq.counters().lastSeq), 16)) > 1000)
      continue;
    auto grp = std::make_unique<SeamlessGroup>(cfg_.seamlessWindow);
    grp->name = "auto " + g.info.key.dst.toString() + " + " + f.info.key.dst.toString();
    grp->dstA = g.info.key.dst;
    grp->dstB = f.info.key.dst;
    grp->flowA = g.info.id;
    grp->flowB = f.info.id;
    grp->merger.setNames(grp->name, grp->dstA.toString(), grp->dstB.toString());
    int gi = int(groups_.size());
    groups_.push_back(std::move(grp));
    g.info.seamlessGroup = f.info.seamlessGroup = gi;
    g.info.seamlessLeg = 0;
    f.info.seamlessLeg = 1;
    systemEvents_.emitAlways(Severity::Info, "st2022_7_pair",
                             "ST 2022-7 legs paired automatically: " + groups_.back()->name, now_);
    return;
  }
}

void St2110Analyzer::tick(int64_t now) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (now_ == INT64_MIN || now > now_) now_ = now;
  tickLocked(now_);
}

void St2110Analyzer::tickLocked(int64_t now) {
  lastTick_ = now;
  for (auto& fp : flows_) {
    FlowState& f = *fp;
    if (!f.classified && !f.pending.empty() && now - f.info.firstSeenNs > 1000000000LL) classifyPending(f, true);
    if (f.video) f.video->tick(now);
    f.rate.rates(now, &f.info.wireBitrate, &f.info.payloadBitrate, &f.info.packetRate);
    f.info.active = now - f.info.lastSeenNs <= cfg_.inactiveTimeoutNs;
  }
  if (lastStatusEval_ == INT64_MIN || now - lastStatusEval_ >= cfg_.statusWindowNs) {
    for (auto& fp : flows_) evaluateStatus(*fp, now);
    lastStatusEval_ = now;
  }
}

void St2110Analyzer::evaluateStatus(FlowState& f, int64_t now) {
  FlowInfo& fi = f.info;
  FlowState::Snap s;
  const SeqCounters& sc = f.seq.counters();
  s.lost = sc.lost;
  s.dup = sc.duplicates;
  s.reord = sc.reordered;
  s.packets = fi.packets;
  s.parseErr = fi.rtpErrors;
  s.ptpSeq = f.ptpSeqErrors;
  bool frozen = false, black = false;
  const TimingStats* timing = nullptr;
  if (f.video) {
    VideoStats v = f.video->stats();
    s.incomplete = v.integrity.incompleteFrames;
    s.parseErr += v.parseErrors;
    frozen = v.picture.frozenActive;
    black = v.picture.blackActive;
    timing = &f.video->timing();
  }
  if (f.jxs) {
    s.parseErr += f.jxs->stats().parseErrors;
    if (f.jxs->hasTiming()) timing = &f.jxs->timing();
  }
  if (timing && timing->valid) {
    int ev = timing->evaluated == SenderType::N ? 0 : (timing->evaluated == SenderType::W ? 2 : 1);
    s.vrxFailed = timing->models[size_t(ev)].framesFailed;
  }
  if (f.audio) s.tsDisc = f.audio->stats().tsDiscontinuities + f.audio->stats().sizeErrors;
  if (f.anc) s.ancErr = f.anc->stats().checksumErrors + f.anc->stats().parseErrors + f.anc->stats().parityErrors;
  if (f.hbrmt) s.parseErr += f.hbrmt->stats().parseErrors + f.hbrmt->stats().sizeErrors;

  const FlowState::Snap& o = f.snap;
  uint64_t dLost = s.lost - std::min(s.lost, o.lost);
  uint64_t dPk = s.packets - std::min(s.packets, o.packets);
  std::vector<std::string> reasons;
  FlowStatus st = FlowStatus::Ok;
  auto raise = [&st](FlowStatus x) {
    if (int(x) < int(st)) st = x;
  };
  if (!fi.monitored) {
    st = FlowStatus::NotMonitored;
  } else if (!fi.active || now - fi.lastSeenNs > cfg_.inactiveTimeoutNs) {
    st = FlowStatus::NotActive;
    reasons.push_back("no packets");
  } else if (!f.classified || !hasChecks(fi.protocol)) {
    st = FlowStatus::NoChecks;
  } else {
    double ratio = dPk + dLost ? double(dLost) / double(dPk + dLost) : 0.0;
    if (dLost && ratio >= cfg_.criticalLossRatio) {
      raise(FlowStatus::Critical);
      reasons.push_back(strf("packet loss %.2f%%", ratio * 100.0));
    } else if (dLost) {
      raise(FlowStatus::Major);
      reasons.push_back(strf("%llu packet(s) lost", (unsigned long long)dLost));
    }
    if (s.incomplete > o.incomplete) {
      raise(FlowStatus::Major);
      reasons.push_back(strf("%llu incomplete frame(s)", (unsigned long long)(s.incomplete - o.incomplete)));
    }
    if (s.vrxFailed > o.vrxFailed) {
      raise(FlowStatus::Major);
      reasons.push_back("ST 2110-21 compliance failure");
    }
    if (s.parseErr > o.parseErr) {
      raise(FlowStatus::Major);
      reasons.push_back("payload parse errors");
    }
    if (s.dup > o.dup) {
      raise(FlowStatus::Minor);
      reasons.push_back("duplicate packets");
    }
    if (s.reord > o.reord) {
      raise(FlowStatus::Minor);
      reasons.push_back("reordered packets");
    }
    if (s.tsDisc > o.tsDisc) {
      raise(FlowStatus::Minor);
      reasons.push_back("audio timestamp/size errors");
    }
    if (s.ancErr > o.ancErr) {
      raise(FlowStatus::Minor);
      reasons.push_back("ANC parity/checksum errors");
    }
    if (s.ptpSeq > o.ptpSeq) {
      raise(FlowStatus::Minor);
      reasons.push_back("PTP sequence errors");
    }
    if (frozen) {
      raise(FlowStatus::Minor);
      reasons.push_back("frozen picture");
    }
    if (black) {
      raise(FlowStatus::Minor);
      reasons.push_back("black picture");
    }
  }
  if (st != fi.status && f.snap.packets) {
    Severity sev = st == FlowStatus::Critical ? Severity::Critical
                   : st == FlowStatus::Major  ? Severity::Error
                   : st == FlowStatus::Minor  ? Severity::Warning
                                              : Severity::Info;
    Json d = Json::object();
    d["from"] = flowStatusName(fi.status);
    d["to"] = flowStatusName(st);
    f.events.emitAlways(sev, "flow_status", std::string("flow status ") + flowStatusName(st), now, d);
  }
  fi.status = st;
  fi.statusReasons = reasons;
  if (int(st) <= int(FlowStatus::Ok) && int(st) < int(fi.worstStatus)) fi.worstStatus = st;
  f.snap = s;
}

void St2110Analyzer::finish() {
  std::lock_guard<std::mutex> lock(mutex_);
  for (auto& fp : flows_) {
    FlowState& f = *fp;
    if (!f.classified && !f.pending.empty()) classifyPending(f, true);
    if (f.video) f.video->flush();
    if (f.jxs) f.jxs->flush();
    if (f.audio) f.audio->flush();
  }
  for (auto& g : groups_) g->merger.flush();
  if (now_ != INT64_MIN) {
    for (auto& fp : flows_) {
      fp->rate.rates(now_, &fp->info.wireBitrate, &fp->info.payloadBitrate, &fp->info.packetRate);
      evaluateStatus(*fp, now_);
    }
  }
}

void St2110Analyzer::resetErrors() {
  std::lock_guard<std::mutex> lock(mutex_);
  for (auto& fp : flows_) {
    FlowState& f = *fp;
    f.seq.resetCounters();
    f.info.rtpErrors = 0;
    f.info.pitNs.reset();
    f.info.worstStatus = FlowStatus::Ok;
    f.ptpSeqErrors = 0;
    if (f.video) f.video->resetCounters();
    if (f.audio) f.audio->resetCounters();
    if (f.anc) f.anc->resetCounters();
    if (f.jxs) f.jxs->resetCounters();
    if (f.hbrmt) f.hbrmt->resetCounters();
    f.snap = FlowState::Snap();
    f.snap.packets = f.info.packets;
  }
  for (auto& g : groups_) g->merger.resetCounters();
  ptp_.resetCounters();
}

void St2110Analyzer::setMonitored(int id, bool monitored) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (id < 0 || size_t(id) >= flows_.size()) return;
  flows_[size_t(id)]->info.monitored = monitored;
  if (now_ != INT64_MIN) evaluateStatus(*flows_[size_t(id)], now_);
}

FlowSnapshot St2110Analyzer::snapshotLocked(const FlowState& f) const {
  FlowSnapshot s;
  s.info = f.info;
  s.info.rtpSeq = f.seq.counters();
  s.info.recent.assign(f.recent.begin(), f.recent.end());
  if (f.video) {
    s.video = f.video->stats();
    s.timing = f.video->timing();
  }
  if (f.jxs) {
    s.jxs = f.jxs->stats();
    if (f.jxs->hasTiming()) s.timing = f.jxs->timing();
  }
  if (f.audio) s.audio = f.audio->stats();
  if (f.anc) s.anc = f.anc->stats();
  if (f.hbrmt) s.hbrmt = f.hbrmt->stats();
  if (f.hasRtcp) s.rtcp = f.rtcp;
  if (f.hasTs) s.ts = f.ts;
  return s;
}

std::vector<FlowInfo> St2110Analyzer::flows(bool includeRecent) const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<FlowInfo> out;
  out.reserve(flows_.size());
  for (const auto& f : flows_) {
    FlowInfo i = f->info;
    i.rtpSeq = f->seq.counters();
    if (includeRecent) i.recent.assign(f->recent.begin(), f->recent.end());
    out.push_back(std::move(i));
  }
  return out;
}

bool St2110Analyzer::flow(int id, FlowSnapshot* out) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (id < 0 || size_t(id) >= flows_.size()) return false;
  *out = snapshotLocked(*flows_[size_t(id)]);
  return true;
}

bool St2110Analyzer::previewFrame(int id, VideoFrame* out, int maxWidth) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (id < 0 || size_t(id) >= flows_.size()) return false;
  const FlowState& f = *flows_[size_t(id)];
  return f.video && f.video->lastFrame(out, maxWidth);
}

PtpStats St2110Analyzer::ptp() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return ptp_.stats();
}

std::vector<SeamlessStats> St2110Analyzer::seamless() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<SeamlessStats> out;
  for (const auto& g : groups_) out.push_back(g->merger.stats());
  return out;
}

Summary St2110Analyzer::summaryLocked() const {
  Summary s;
  for (const auto& fp : flows_) {
    const FlowInfo& i = fp->info;
    ++s.totalFlows;
    if (i.active) {
      ++s.activeFlows;
      s.totalBitrate += i.wireBitrate;
    }
    ++s.statusCounts[size_t(i.status)];
    ++s.protocolCounts[size_t(i.protocol)];
  }
  s.alerts = s.statusCounts[size_t(FlowStatus::Critical)] + s.statusCounts[size_t(FlowStatus::Major)] +
             s.statusCounts[size_t(FlowStatus::Minor)];
  s.networks = int(networks_.size());
  s.packets = packets_;
  s.events = forward_.count();
  s.nowNs = now_;
  s.timestampsPrecise = precise_;
  return s;
}

Summary St2110Analyzer::summary() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return summaryLocked();
}

Json St2110Analyzer::toJson(bool includeRecent) const {
  std::lock_guard<std::mutex> lock(mutex_);
  Json j = Json::object();
  j["summary"] = summaryLocked().toJson();
  Json fl = Json::array();
  for (const auto& f : flows_) fl.push_back(snapshotLocked(*f).toJson(includeRecent));
  j["flows"] = fl;
  j["ptp"] = ptp_.stats().toJson();
  Json sm = Json::array();
  for (const auto& g : groups_) sm.push_back(g->merger.stats().toJson());
  j["st2022_7"] = sm;
  return j;
}

uint64_t St2110Analyzer::packetsProcessed() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return packets_;
}

int64_t St2110Analyzer::nowNs() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return now_;
}

}  // namespace st2110
}  // namespace mats
