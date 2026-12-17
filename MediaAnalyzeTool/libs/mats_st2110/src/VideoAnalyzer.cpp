#include "mats/st2110/VideoAnalyzer.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "mats/core/StringUtil.h"

namespace mats {
namespace st2110 {

// ------------------------------------------------------------------------------------------------ episodes

const char* episodeKindName(EpisodeKind k) {
  switch (k) {
    case EpisodeKind::Frozen: return "frozen";
    case EpisodeKind::Black: return "black";
    case EpisodeKind::NoSignal: return "no_signal";
  }
  return "?";
}

Json Episode::toJson() const {
  Json j = Json::object();
  j["kind"] = episodeKindName(kind);
  j["startNs"] = (long long)startNs;
  j["endNs"] = (long long)endNs;
  j["frames"] = frames;
  j["ongoing"] = ongoing();
  if (!ongoing()) j["durationMs"] = double(endNs - startNs) / 1e6;
  return j;
}

Episode* EpisodeHistory::ongoing(EpisodeKind k) {
  for (auto it = list_.rbegin(); it != list_.rend(); ++it)
    if (it->kind == k && it->ongoing()) return &*it;
  return nullptr;
}

void EpisodeHistory::start(EpisodeKind k, int64_t t) {
  if (ongoing(k)) return;
  Episode e;
  e.kind = k;
  e.startNs = t;
  e.frames = k == EpisodeKind::NoSignal ? 0 : 1;
  list_.push_back(e);
  while (list_.size() > max_) list_.pop_front();
}

void EpisodeHistory::extend(EpisodeKind k) {
  if (Episode* e = ongoing(k)) ++e->frames;
}

void EpisodeHistory::end(EpisodeKind k, int64_t t) {
  if (Episode* e = ongoing(k)) e->endNs = std::max(t, e->startNs);
}

bool EpisodeHistory::active(EpisodeKind k) const {
  for (auto it = list_.rbegin(); it != list_.rend(); ++it)
    if (it->kind == k && it->ongoing()) return true;
  return false;
}

void EpisodeHistory::prune(int64_t now) {
  while (!list_.empty() && !list_.front().ongoing() && now - list_.front().endNs > span_) list_.pop_front();
}

Json PictureCheckStats::toJson() const {
  Json j = Json::object();
  j["enabled"] = enabled;
  j["supported"] = supported;
  j["framesChecked"] = framesChecked;
  j["frozenFrames"] = frozenFrames;
  j["blackFrames"] = blackFrames;
  j["frozenEpisodes"] = frozenEpisodes;
  j["blackEpisodes"] = blackEpisodes;
  j["noSignalEpisodes"] = noSignalEpisodes;
  j["frozenActive"] = frozenActive;
  j["blackActive"] = blackActive;
  j["noSignalActive"] = noSignalActive;
  j["lastLumaMean8"] = lastLumaMean8;
  Json e = Json::array();
  for (const auto& x : episodes) e.push_back(x.toJson());
  j["episodes"] = e;
  return j;
}

Json FrameIntegrity::toJson() const {
  Json j = Json::object();
  j["totalFrames"] = totalFrames;
  j["completeFrames"] = completeFrames;
  j["incompleteFrames"] = incompleteFrames;
  j["framesWithMissingLines"] = framesWithMissingLines;
  j["missingLines"] = missingLines;
  j["partialLines"] = partialLines;
  j["outOfOrderFrames"] = outOfOrderFrames;
  j["markerMissing"] = markerMissing;
  j["missingPackets"] = missingPackets;
  j["latePackets"] = latePackets;
  j["lastFrameMissingLines"] = lastFrameMissingLines;
  j["lastFrameMissingPackets"] = lastFrameMissingPackets;
  j["lastFrameComplete"] = lastFrameComplete;
  return j;
}

Json VideoStats::toJson() const {
  Json j = Json::object();
  j["format"] = format.toJson();
  Json pg = Json::object();
  pg["bytes"] = pgroup.bytes;
  pg["pixels"] = pgroup.pixels;
  j["pgroup"] = pg;
  j["formatFromSdp"] = formatFromSdp;
  j["reconstructionSupported"] = reconstructionSupported;
  j["packets"] = packets;
  j["parseErrors"] = parseErrors;
  Json ppf = Json::object();
  ppf["cur"] = packetsPerFrameCur;
  ppf["min"] = packetsPerFrameMin;
  ppf["max"] = packetsPerFrameMax;
  j["packetsPerFrame"] = ppf;
  Json srd = Json::object();
  uint64_t tot = srdCountHist[1] + srdCountHist[2] + srdCountHist[3] + srdCountHist[4];
  for (int i = 1; i <= 4; ++i) {
    Json b = Json::object();
    b["count"] = srdCountHist[size_t(i)];
    b["percent"] = tot ? 100.0 * double(srdCountHist[size_t(i)]) / double(tot) : 0.0;
    srd[i == 4 ? std::string("more") : std::to_string(i)] = b;
  }
  j["srdDistribution"] = srd;
  Json sl = Json::object();
  sl["min"] = srdLengthMin;
  sl["max"] = srdLengthMax;
  sl["last"] = srdLengthLast;
  j["srdLength"] = sl;
  j["payloadMin"] = payloadMin;
  j["payloadMax"] = payloadMax;
  j["packingDetected"] = packingName(packingDetected);
  j["multiLinePackets"] = multiLinePackets;
  j["measuredFrameRate"] = measuredFrameRate;
  j["lastRtpTimestamp"] = lastRtpTimestamp;
  Json seq = extSeq.toJson();
  seq["lastExtSeq"] = lastExtSeq;
  seq["lastExtSeqHex"] = strf("0x%08X", lastExtSeq);
  j["extendedSequence"] = seq;
  j["integrity"] = integrity.toJson();
  j["picture"] = picture.toJson();
  return j;
}

// ------------------------------------------------------------------------------------------------ analyser

VideoAnalyzer::VideoAnalyzer(const VideoAnalyzerConfig& cfg)
    : cfg_(cfg), timing_(cfg.timing), history_(cfg.picture.historySpanNs) {
  st_.picture.enabled = cfg.picture.enabled;
}

void VideoAnalyzer::setTimingConfig(const TimingConfig& t) {
  cfg_.timing = t;
  timing_.setConfig(t);
}

void VideoAnalyzer::setFormat(const VideoFormat& f) {
  st_.format = f;
  st_.formatFromSdp = f.source == "sdp";
  st_.pgroup = pgroupFor(f.sampling, f.depth);
  st_.reconstructionSupported = reconstructionFormat(f.sampling, f.depth) != PixelFormat::Unknown;
  st_.picture.supported = st_.reconstructionSupported && cfg_.reconstruct;
  haveFormat_ = f.hasRaster() && st_.pgroup.valid();
  TimingConfig tc = cfg_.timing;
  if (f.senderType != SenderType::Unknown) tc.declared = f.senderType;
  setTimingConfig(tc);
  ensureBuffers();
}

int VideoAnalyzer::linesPerUnit() const {
  if (!haveFormat_) return 0;
  return st_.format.interlaced ? (st_.format.height + 1) / 2 : st_.format.height;
}

namespace {
void fillBlack(VideoFrame* f, int depth) {
  const PixelFormatInfo& info = pixelFormatInfo(f->format);
  if (info.packed) return;  // RGB: zero is black
  int y = 16 << (depth - 8), c = 128 << (depth - 8);
  for (int p = 0; p < info.planes; ++p) {
    int v = p == 0 ? y : c;
    int w = f->planeWidth(p), h = f->planeHeight(p);
    for (int yy = 0; yy < h; ++yy) {
      uint8_t* r = f->row(p, yy);
      if (info.bytesPerSample == 1) {
        std::fill(r, r + w, uint8_t(v));
      } else {
        for (int x = 0; x < w; ++x) {
          r[2 * x] = uint8_t(v & 0xFF);
          r[2 * x + 1] = uint8_t(v >> 8);
        }
      }
    }
  }
}
}  // namespace

void VideoAnalyzer::ensureBuffers() {
  if (!haveFormat_ || !cfg_.reconstruct) return;
  PixelFormat pf = reconstructionFormat(st_.format.sampling, st_.format.depth);
  if (pf == PixelFormat::Unknown) return;
  if (building_.width != st_.format.width || building_.height != st_.format.height || building_.format != pf) {
    building_.allocate(st_.format.width, st_.format.height, pf);
    fillBlack(&building_, st_.format.depth);
    building_.interlaced = st_.format.interlaced;
  }
}

void VideoAnalyzer::onPacket(const PacketView& p, const RtpHeader& h) {
  const uint8_t* pl = p.payload + h.headerSize;
  size_t n = h.payloadSize;
  Rfc4175Packet r;
  if (!parseRfc4175(pl, n, &r)) {
    ++st_.parseErrors;
    return;
  }
  int64_t t = p.timestampNs;
  tsSource_ = p.tsSource;
  ++st_.packets;
  if (st_.picture.noSignalActive) {
    st_.picture.noSignalActive = false;
    history_.end(EpisodeKind::NoSignal, t);
    if (events_) events_->emitAlways(Severity::Info, "no_signal_end", "video flow resumed", t);
  }
  lastPacketNs_ = t;
  st_.lastRtpTimestamp = h.timestamp;

  uint32_t ext32 = (uint32_t(r.extSeqHigh) << 16) | h.sequence;
  SequenceTracker::Result res = extSeq_.add(ext32);
  st_.lastExtSeq = ext32;

  int c = r.srdCount;
  ++st_.srdCountHist[size_t(c <= 3 ? c : 4)];
  if (c >= 2) st_.multiLinePackets = true;
  int ps = int(n);
  if (st_.packets == 1 || ps < st_.payloadMin) st_.payloadMin = ps;
  if (ps > st_.payloadMax) st_.payloadMax = ps;
  for (int i = 0; i < c; ++i) {
    int len = r.srd[i].length;
    if (st_.srdLengthMin == 0 || len < st_.srdLengthMin) st_.srdLengthMin = len;
    if (len > st_.srdLengthMax) st_.srdLengthMax = len;
    st_.srdLengthLast = len;
    if (r.srd[i].field) st_.fieldBitSeen = true;
  }

  // late packet of an already finished frame (reordered across the frame boundary)
  if (lastFinishedValid_ && h.timestamp == lastFinishedTs_ && !(cur_.active && cur_.rtpTs == h.timestamp)) {
    ++st_.integrity.latePackets;
    return;
  }
  if (cur_.active && h.timestamp != cur_.rtpTs) finishFrame(t);
  if (!cur_.active) startFrame(h, p, r);

  ++cur_.packets;
  cur_.lastRx = t;
  cur_.arrivals.push_back(t);
  bool dup = res == SequenceTracker::Result::Duplicate;
  if (dup) ++cur_.duplicates;
  if (res == SequenceTracker::Result::Late) cur_.outOfOrder = true;
  int64_t ext = extSeq_.lastExtended();
  if (!dup) {
    cur_.minExt = std::min(cur_.minExt, ext);
    cur_.maxExt = std::max(cur_.maxExt, ext);
  }
  if (h.marker) cur_.marker = true;
  else if (r.dataBytes % 180 != 0) bpmCandidate_ = false;
  if (dup) return;

  const uint8_t* data = pl + r.dataOffset;
  bool unpack = cfg_.reconstruct && building_.valid();
  int lines = linesPerUnit();
  for (int i = 0; i < c; ++i) {
    const SrdHeader& s = r.srd[i];
    int64_t pos = int64_t(s.row) * 65536 + s.offset;
    if (pos < cur_.lastPos) cur_.outOfOrder = true;
    cur_.lastPos = pos;
    if (s.row > maxRowSeen_) maxRowSeen_ = s.row;
    if (!st_.formatFromSdp) {
      if (s.row == lastSrdRow_ && s.offset > lastSrdOffset_ && lastSrdLen_ > 0) {
        double ratio = double(lastSrdLen_) / double(s.offset - lastSrdOffset_);
        static const double kRatios[8] = {1.5, 2.0, 2.5, 3.0, 3.75, 4.0, 4.5, 6.0};
        for (int k = 0; k < 8; ++k)
          if (std::fabs(ratio - kRatios[k]) < 0.01) ++ratioVotes_[size_t(k)];
      }
      lastSrdRow_ = s.row;
      lastSrdOffset_ = s.offset;
      lastSrdLen_ = s.length;
      if (!haveFormat_) {
        if (size_t(s.row) >= rowBytes_.size()) rowBytes_.resize(size_t(s.row) + 1, 0);
        rowBytes_[s.row] += s.length;
      }
    }
    if (haveFormat_ && st_.pgroup.valid()) {
      int pixels = int(s.length) / st_.pgroup.bytes * st_.pgroup.pixels;
      if (s.row < lines && size_t(s.row) < rowPixels_.size()) rowPixels_[s.row] += pixels;
      if (unpack) {
        int frameRow = st_.format.interlaced ? int(s.row) * 2 + (s.field ? 1 : 0) : int(s.row);
        unpackPixels(data, st_.format.sampling, st_.format.depth, pixels, &building_, s.offset, frameRow);
      }
    }
    data += s.length;
  }
}

void VideoAnalyzer::startFrame(const RtpHeader& h, const PacketView& p, const Rfc4175Packet& r) {
  cur_ = CurFrame();
  cur_.active = true;
  cur_.rtpTs = h.timestamp;
  cur_.firstRx = p.timestampNs;
  cur_.field = r.srd[0].field;
  cur_.startsAtBegin = r.srd[0].row == 0 && r.srd[0].offset == 0;
  cur_.minExt = INT64_MAX;
  cur_.maxExt = INT64_MIN;
  cur_.arrivals.reserve(size_t(std::max(64, st_.packetsPerFrameMax + 16)));
  if (haveFormat_) rowPixels_.assign(size_t(linesPerUnit()), 0);
  else std::fill(rowBytes_.begin(), rowBytes_.end(), 0);
  ensureBuffers();
  if (havePrevFrameTs_) {
    uint32_t d = h.timestamp - prevFrameTs_;
    if (d > 0 && d < 90000u * 2) frameIntervalTicks_.add(double(d));
    if (frameIntervalTicks_.count() > 0) {
      double unit = 90000.0 / frameIntervalTicks_.mean();
      st_.measuredFrameRate = st_.fieldBitSeen || st_.format.interlaced ? unit / 2.0 : unit;
    }
  }
  prevFrameTs_ = h.timestamp;
  havePrevFrameTs_ = true;
}

void VideoAnalyzer::finishFrame(int64_t now) {
  (void)now;
  if (!cur_.active) return;
  cur_.active = false;
  lastFinishedTs_ = cur_.rtpTs;
  lastFinishedValid_ = true;
  bool countIt = !(firstUnit_ && !cur_.startsAtBegin);
  firstUnit_ = false;

  if (!haveFormat_) {
    for (int b : rowBytes_) maxLineBytes_ = std::max(maxLineBytes_, b);
  }

  if (countIt) {
    FrameIntegrity& I = st_.integrity;
    ++I.totalFrames;
    int packets = cur_.packets;
    st_.packetsPerFrameCur = packets;
    if (I.totalFrames == 1 || packets < st_.packetsPerFrameMin) st_.packetsPerFrameMin = packets;
    if (packets > st_.packetsPerFrameMax) st_.packetsPerFrameMax = packets;

    int64_t unique = cur_.packets - cur_.duplicates;
    int64_t span = cur_.maxExt >= cur_.minExt ? cur_.maxExt - cur_.minExt + 1 : 0;
    int missingPk = int(std::max<int64_t>(0, span - unique));
    int missingLines = 0, partialLines = 0;
    if (haveFormat_) {
      for (int px : rowPixels_) {
        if (px == 0) ++missingLines;
        else if (px < st_.format.width) ++partialLines;
      }
    }
    bool complete = cur_.marker && missingPk == 0 && missingLines == 0 && partialLines == 0;
    if (!cur_.marker) ++I.markerMissing;
    if (cur_.outOfOrder) ++I.outOfOrderFrames;
    I.missingPackets += uint64_t(missingPk);
    I.missingLines += uint64_t(missingLines);
    I.partialLines += uint64_t(partialLines);
    if (missingLines) ++I.framesWithMissingLines;
    I.lastFrameMissingLines = missingLines;
    I.lastFrameMissingPackets = missingPk;
    I.lastFrameComplete = complete;
    if (complete) ++I.completeFrames;
    else {
      ++I.incompleteFrames;
      if (events_) {
        Json d = Json::object();
        d["missingPackets"] = missingPk;
        d["missingLines"] = missingLines;
        d["partialLines"] = partialLines;
        d["marker"] = cur_.marker;
        d["rtpTimestamp"] = cur_.rtpTs;
        events_->emit(Severity::Warning, "frame_incomplete",
                      strf("incomplete frame: %d packet(s), %d line(s) missing", missingPk, missingLines),
                      cur_.firstRx, d);
      }
    }
  }

  if (haveFormat_ && st_.format.hasRate()) {
    int nominal = std::max(st_.packetsPerFrameMax, cur_.packets);
    timing_.onFrame(st_.format, cur_.rtpTs, cur_.arrivals, nominal, tsSource_, cur_.startsAtBegin && countIt);
  }

  bool pictureDone = !st_.format.interlaced || cur_.field;
  if (haveFormat_ && pictureDone && building_.valid()) runPictureChecks(cur_.firstRx);

  if (!haveFormat_ && cur_.marker) {
    ++framesForInference_;
    if (framesForInference_ >= 2) inferFormat();
  }
  st_.packingDetected = bpmCandidate_ ? Packing::BPM : Packing::GPM;
}

void VideoAnalyzer::inferFormat() {
  static const Sampling kS[8] = {Sampling::YCbCr420, Sampling::YCbCr422, Sampling::YCbCr422, Sampling::YCbCr422,
                                 Sampling::YCbCr444, Sampling::YCbCr422, Sampling::YCbCr444, Sampling::YCbCr444};
  static const int kD[8] = {8, 8, 10, 12, 10, 16, 12, 16};
  int best = 2;
  uint64_t bestVotes = 0;
  for (int k = 0; k < 8; ++k)
    if (ratioVotes_[size_t(k)] > bestVotes) {
      bestVotes = ratioVotes_[size_t(k)];
      best = k;
    }
  VideoFormat f;
  f.sampling = kS[best];
  f.depth = kD[best];
  PgroupInfo pg = pgroupFor(f.sampling, f.depth);
  f.interlaced = st_.fieldBitSeen;
  f.height = (maxRowSeen_ + 1) * (f.interlaced ? 2 : 1);
  f.width = pg.valid() ? maxLineBytes_ / pg.bytes * pg.pixels : 0;
  if (st_.measuredFrameRate > 0) {
    int num = 0, den = 1;
    if (nearestStandardRate(st_.measuredFrameRate, &num, &den)) {
      f.rateNum = num;
      f.rateDen = den;
    }
  }
  f.packing = bpmCandidate_ ? Packing::BPM : Packing::GPM;
  f.source = "heuristic";
  if (f.width <= 0 || f.height <= 0) return;
  setFormat(f);
}

namespace {
inline int lumaAt(const VideoFrame& f, int x, int y, int shift, bool rgb) {
  if (rgb) {
    const uint8_t* p = f.row(0, y) + 3 * x;
    return (2126 * p[0] + 7152 * p[1] + 722 * p[2]) / 10000;
  }
  const uint8_t* r = f.row(0, y);
  if (pixelFormatInfo(f.format).bytesPerSample == 1) return r[x];
  return (r[2 * x] | (r[2 * x + 1] << 8)) >> shift;
}
}  // namespace

void VideoAnalyzer::runPictureChecks(int64_t t) {
  building_.pts = cur_.rtpTs;
  building_.frameIndex = framesReconstructed_;
  building_.displayIndex = framesReconstructed_;
  ++framesReconstructed_;
  if (cfg_.picture.enabled) {
    PictureCheckStats& P = st_.picture;
    ++P.framesChecked;
    const PixelFormatInfo& info = pixelFormatInfo(building_.format);
    bool rgb = info.isRgb;
    int shift = std::max(0, info.bitDepth - 8);
    int step = std::max(1, std::min(building_.width, building_.height) / 64);
    double sum = 0, madSum = 0;
    int peak = 0;
    uint64_t cnt = 0;
    for (int y = 0; y < building_.height; y += step)
      for (int x = 0; x < building_.width; x += step) {
        int v = lumaAt(building_, x, y, shift, rgb);
        sum += v;
        peak = std::max(peak, v);
        if (haveComplete_ && cfg_.picture.freezeMadMax8 > 0) madSum += std::abs(v - lumaAt(complete_, x, y, shift, rgb));
        ++cnt;
      }
    double mean = cnt ? sum / double(cnt) : 0.0;
    P.lastLumaMean8 = mean;
    bool black = mean <= cfg_.picture.blackMeanMax8 && peak <= cfg_.picture.blackPeakMax8;
    bool frozen = false;
    if (haveComplete_ && complete_.format == building_.format && complete_.width == building_.width &&
        complete_.height == building_.height) {
      if (cfg_.picture.freezeMadMax8 > 0) frozen = cnt && madSum / double(cnt) <= cfg_.picture.freezeMadMax8;
      else frozen = building_.planes == complete_.planes;
    }
    if (black) {
      ++P.blackFrames;
      if (!P.blackActive) {
        P.blackActive = true;
        ++P.blackEpisodes;
        history_.start(EpisodeKind::Black, t);
        if (events_) events_->emitAlways(Severity::Warning, "black_start", "black picture detected", t);
      } else {
        history_.extend(EpisodeKind::Black);
      }
    } else if (P.blackActive) {
      P.blackActive = false;
      history_.end(EpisodeKind::Black, t);
      if (events_) events_->emitAlways(Severity::Info, "black_end", "black picture ended", t);
    }
    if (frozen) {
      ++P.frozenFrames;
      ++freezeRun_;
      if (!P.frozenActive && freezeRun_ >= cfg_.picture.freezeMinFrames) {
        P.frozenActive = true;
        ++P.frozenEpisodes;
        history_.start(EpisodeKind::Frozen, t);
        if (events_) events_->emitAlways(Severity::Warning, "frozen_start", "frozen picture detected", t);
      } else if (P.frozenActive) {
        history_.extend(EpisodeKind::Frozen);
      }
    } else {
      freezeRun_ = 0;
      if (P.frozenActive) {
        P.frozenActive = false;
        history_.end(EpisodeKind::Frozen, t);
        if (events_) events_->emitAlways(Severity::Info, "frozen_end", "frozen picture ended", t);
      }
    }
  }
  std::swap(building_, complete_);
  haveComplete_ = true;
  ensureBuffers();
}

void VideoAnalyzer::tick(int64_t now) {
  if (cur_.active && cur_.marker && haveFormat_ && st_.format.hasRate()) {
    // finish a frame whose marker was seen once no packet arrived for half a frame period
    if (double(now - cur_.lastRx) > st_.format.framePeriodNs() / 2.0) finishFrame(now);
  }
  if (lastPacketNs_ != INT64_MIN && !st_.picture.noSignalActive &&
      now - lastPacketNs_ > cfg_.picture.noSignalTimeoutNs) {
    if (cur_.active) finishFrame(now);
    st_.picture.noSignalActive = true;
    ++st_.picture.noSignalEpisodes;
    history_.start(EpisodeKind::NoSignal, lastPacketNs_);
    if (events_)
      events_->emitAlways(Severity::Error, "no_signal_start",
                          strf("no packets for %.0f ms", double(now - lastPacketNs_) / 1e6), now);
  }
  history_.prune(now);
}

void VideoAnalyzer::flush() {
  if (cur_.active) finishFrame(cur_.lastRx);
}

void VideoAnalyzer::resetCounters() {
  st_.packets = 0;
  st_.parseErrors = 0;
  st_.packetsPerFrameCur = st_.packetsPerFrameMin = st_.packetsPerFrameMax = 0;
  st_.srdCountHist = {{0, 0, 0, 0, 0}};
  st_.srdLengthMin = st_.srdLengthMax = 0;
  st_.payloadMin = st_.payloadMax = 0;
  st_.integrity = FrameIntegrity();
  PictureCheckStats& P = st_.picture;
  P.framesChecked = P.frozenFrames = P.blackFrames = 0;
  P.frozenEpisodes = P.blackEpisodes = P.noSignalEpisodes = 0;
  extSeq_.resetCounters();
  timing_.resetCounters();
  history_.clear();
}

VideoStats VideoAnalyzer::stats() const {
  VideoStats s = st_;
  s.extSeq = extSeq_.counters();
  s.picture.episodes = history_.episodes();
  return s;
}

bool VideoAnalyzer::lastFrame(VideoFrame* out, int maxWidth) const {
  if (!haveComplete_ || !complete_.valid()) return false;
  *out = maxWidth > 0 ? downscaleFrame(complete_, maxWidth) : complete_;
  return true;
}

}  // namespace st2110
}  // namespace mats
