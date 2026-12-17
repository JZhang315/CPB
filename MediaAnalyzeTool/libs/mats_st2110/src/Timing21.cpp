#include "mats/st2110/Timing21.h"

#include <algorithm>
#include <cmath>

namespace mats {
namespace st2110 {

// ------------------------------------------------------------------------------------------------ LogHistogram

LogHistogram::LogHistogram(double minAbsNs, double maxAbsNs, int binsPerDecade)
    : minAbs_(minAbsNs > 0 ? minAbsNs : 1.0), maxAbs_(maxAbsNs), perDecade_(binsPerDecade > 0 ? binsPerDecade : 1) {
  double decades = std::log10(maxAbs_ / minAbs_);
  binsPerSide_ = std::max(1, int(std::ceil(decades * perDecade_ - 1e-9)));
  counts_.assign(size_t(2 * binsPerSide_ + 1), 0);
}

void LogHistogram::clear() {
  std::fill(counts_.begin(), counts_.end(), uint64_t(0));
  total_ = 0;
}

void LogHistogram::add(double v) {
  ++total_;
  double a = std::fabs(v);
  if (a < minAbs_) {
    ++counts_[size_t(binsPerSide_)];
    return;
  }
  int idx = int(std::floor(std::log10(a / minAbs_) * perDecade_));
  if (idx < 0) idx = 0;
  if (idx >= binsPerSide_) idx = binsPerSide_ - 1;
  if (v > 0) ++counts_[size_t(binsPerSide_ + 1 + idx)];
  else ++counts_[size_t(binsPerSide_ - 1 - idx)];
}

std::vector<LogHistogram::Bin> LogHistogram::bins(bool nonEmptyOnly) const {
  std::vector<Bin> out;
  auto edge = [this](int i) { return minAbs_ * std::pow(10.0, double(i) / perDecade_); };
  for (int k = 0; k < int(counts_.size()); ++k) {
    Bin b;
    if (k < binsPerSide_) {
      int idx = binsPerSide_ - 1 - k;
      b.lowNs = -edge(idx + 1);
      b.highNs = -edge(idx);
    } else if (k == binsPerSide_) {
      b.lowNs = -minAbs_;
      b.highNs = minAbs_;
    } else {
      int idx = k - binsPerSide_ - 1;
      b.lowNs = edge(idx);
      b.highNs = edge(idx + 1);
    }
    b.count = counts_[size_t(k)];
    if (nonEmptyOnly && b.count == 0) continue;
    out.push_back(b);
  }
  return out;
}

Json LogHistogram::toJson() const {
  Json arr = Json::array();
  for (const Bin& b : bins(true)) {
    Json j = Json::object();
    j["lo"] = b.lowNs;
    j["hi"] = b.highNs;
    j["count"] = b.count;
    arr.push_back(j);
  }
  return arr;
}

// ------------------------------------------------------------------------------------------------ parameters

double ractiveFor(const VideoFormat& f) {
  int lines = f.height;
  if (lines >= 2160) return 2160.0 / 2250.0;
  if (lines >= 1080) return 1080.0 / 1125.0;
  if (lines == 720 && !f.interlaced) return 720.0 / 750.0;
  if (lines == 576) return 576.0 / 625.0;
  if (lines == 486 || lines == 480) return 487.0 / 525.0;
  return 1080.0 / 1125.0;
}

double troDefaultFor(const VideoFormat& f) {
  double t = f.framePeriodNs();
  int lines = f.height;
  if (!f.interlaced) {
    if (lines == 720) return 28.0 / 750.0 * t;
    return 43.0 / 1125.0 * t;  // 1080p, 2160p (86/2250) and other rasters
  }
  if (lines == 576) return 26.0 / 625.0 * t;
  if (lines == 486 || lines == 480) return 20.0 / 525.0 * t;
  return 22.0 / 1125.0 * t;
}

TimingParams computeTimingParams(SenderType type, const VideoFormat& f, int npackets) {
  TimingParams p;
  p.type = type;
  p.gapped = type == SenderType::N;
  p.npackets = std::max(1, npackets);
  p.unitNs = f.framePeriodNs() / (f.interlaced ? 2.0 : 1.0);
  p.ractive = ractiveFor(f);
  double unitSec = p.unitNs / 1e9;
  double n = double(p.npackets);
  p.trsNs = p.gapped ? p.unitNs * p.ractive / n : p.unitNs / n;
  p.troDefaultNs = troDefaultFor(f);
  if (f.troffUs >= 0) p.troDefaultNs = double(f.troffUs) * 1000.0;
  p.tdrainNs = p.unitNs / n / 1.1;
  if (type == SenderType::W) {
    p.vrxFull = std::max(720, int(std::floor(n / (300.0 * unitSec))));
    p.cmax = std::max(16, int(std::floor(n / (21600.0 * unitSec))));
  } else {
    p.vrxFull = std::max(8, int(std::floor(n / (27000.0 * unitSec))));
    p.cmax = std::max(4, int(std::floor(n / (43200.0 * p.ractive * unitSec))));
  }
  return p;
}

Json TimingParams::toJson() const {
  Json j = Json::object();
  j["type"] = senderTypeName(type);
  j["gapped"] = gapped;
  j["npackets"] = npackets;
  j["unitNs"] = unitNs;
  j["ractive"] = ractive;
  j["trsNs"] = trsNs;
  j["troDefaultNs"] = troDefaultNs;
  j["tdrainNs"] = tdrainNs;
  j["vrxFull"] = vrxFull;
  j["cmax"] = cmax;
  return j;
}

Json VrxModelResult::toJson() const {
  Json j = Json::object();
  j["params"] = params.toJson();
  j["vrxPeak"] = vrxPeak;
  j["cinstPeak"] = cinstPeak;
  j["vrxViolations"] = vrxViolations;
  j["cinstViolations"] = cinstViolations;
  j["framesEvaluated"] = framesEvaluated;
  j["framesFailed"] = framesFailed;
  j["pass"] = pass;
  return j;
}

const char* clockModeName(ClockMode m) {
  switch (m) {
    case ClockMode::Auto: return "auto";
    case ClockMode::Tai: return "TAI";
    case ClockMode::Utc: return "UTC+leap";
    case ClockMode::Relative: return "relative";
  }
  return "?";
}

namespace {
Json statsJson(const RunningStats& s, double scale = 1.0) {
  Json j = Json::object();
  j["count"] = s.count();
  j["min"] = s.min() * scale;
  j["avg"] = s.mean() * scale;
  j["max"] = s.max() * scale;
  j["stddev"] = s.stddev() * scale;
  return j;
}
}  // namespace

Json TimingStats::toJson() const {
  Json j = Json::object();
  j["valid"] = valid;
  j["estimated"] = estimated;
  j["clockMode"] = clockMode;
  j["timestampSource"] = timestampSourceName(tsSource);
  j["clockOffsetNs"] = (long long)clockOffsetNs;
  j["framesAnalyzed"] = framesAnalyzed;
  j["troNs"] = statsJson(troNs);
  j["troDefaultNs"] = troDefaultNs;
  j["troHistogram"] = troHist.toJson();
  j["deviationHistogram"] = deviationHist.toJson();
  j["pitNs"] = statsJson(pitNs);
  j["rtpOffsetUs"] = statsJson(rtpOffsetUs);
  j["interFrameGapNs"] = statsJson(interFrameGapNs);
  j["gapped"] = gapped;
  Json m = Json::object();
  m["N"] = models[0].toJson();
  m["NL"] = models[1].toJson();
  m["W"] = models[2].toJson();
  j["models"] = m;
  j["detected"] = senderTypeName(detected);
  j["declared"] = senderTypeName(declared);
  j["evaluated"] = senderTypeName(evaluated);
  j["compliant"] = compliant;
  j["status"] = valid ? (compliant ? "PASS" : "FAIL") : "N/A";
  j["vrxPeak"] = vrxPeak;
  j["vrxLimit"] = vrxLimit;
  j["vrxFillPercent"] = vrxFillPercent;
  j["cinstPeak"] = cinstPeak;
  j["cmax"] = cmax;
  return j;
}

// ------------------------------------------------------------------------------------------------ analyser

TimingAnalyzer::TimingAnalyzer(const TimingConfig& cfg) : cfg_(cfg) {
  stats_.models[0].params.type = SenderType::N;
  stats_.models[1].params.type = SenderType::NL;
  stats_.models[2].params.type = SenderType::W;
}

void TimingAnalyzer::resetCounters() {
  TimingStats fresh;
  fresh.models[0].params.type = SenderType::N;
  fresh.models[1].params.type = SenderType::NL;
  fresh.models[2].params.type = SenderType::W;
  fresh.clockMode = stats_.clockMode;
  fresh.clockOffsetNs = stats_.clockOffsetNs;
  fresh.tsSource = stats_.tsSource;
  fresh.estimated = stats_.estimated;
  stats_ = fresh;
  gappedVotes_ = linearVotes_ = 0;
  cinstLevel_ = 0;
  cinstBase_ = INT64_MIN;
  lastArrival_ = INT64_MIN;
}


int64_t TimingAnalyzer::frameEpochNs(const VideoFormat& fmt, uint32_t rtpTs, int64_t taiRef,
                                     int64_t* rtpOffsetTicks) const {
  int64_t k = fmt.interlaced ? 2 : 1;
  int64_t unitsNum = int64_t(fmt.rateNum) * k;
  int64_t expected = mediaTicksAt(taiRef, 90000);
  int32_t diff = int32_t(rtpTs - uint32_t(uint64_t(expected) & 0xFFFFFFFFu));
  if (rtpOffsetTicks) *rtpOffsetTicks = diff;
  int64_t rtpAbs = expected + diff;
  int64_t n = std::llround(double(rtpAbs) * double(unitsNum) / (90000.0 * double(fmt.rateDen)));
  return unitIndexToNs(n, unitsNum, fmt.rateDen);
}

bool TimingAnalyzer::resolveClock(const VideoFormat& fmt, uint32_t rtpTs, int64_t first) {
  double unitNs = fmt.framePeriodNs() / (fmt.interlaced ? 2.0 : 1.0);
  std::vector<std::pair<ClockMode, int64_t>> candidates;
  if (cfg_.clockMode == ClockMode::Auto || cfg_.clockMode == ClockMode::Tai) candidates.push_back({ClockMode::Tai, 0});
  if (cfg_.clockMode == ClockMode::Auto || cfg_.clockMode == ClockMode::Utc)
    candidates.push_back({ClockMode::Utc, cfg_.taiUtcOffsetSec * 1000000000LL});
  for (const auto& c : candidates) {
    int64_t epoch = frameEpochNs(fmt, rtpTs, first + c.second, nullptr);
    double tro = double(first + c.second - epoch);
    if ((tro > -unitNs / 4 && tro < unitNs) || cfg_.clockMode != ClockMode::Auto) {
      effective_ = c.first;
      offsetNs_ = c.second;
      clockResolved_ = true;
      return true;
    }
  }
  effective_ = ClockMode::Relative;
  offsetNs_ = 0;
  relBaseNs_ = first - int64_t(troDefaultFor(fmt));
  relRtpAbs_ = 0;
  relLastRtp_ = rtpTs;
  clockResolved_ = true;
  return true;
}

void TimingAnalyzer::onFrame(const VideoFormat& fmt, uint32_t rtpTs, const std::vector<int64_t>& arrivals,
                             int npacketsNominal, TimestampSource src, bool startsAtFrameBegin) {
  if (arrivals.empty()) return;
  stats_.tsSource = src;
  // PIT and inter-frame gap are independent of the format
  int64_t prevLast = lastArrival_;
  for (int64_t a : arrivals) {
    if (lastArrival_ != INT64_MIN) stats_.pitNs.add(double(a - lastArrival_));
    lastArrival_ = a;
  }
  if (!fmt.hasRate()) return;
  if (!clockResolved_) {
    if (!startsAtFrameBegin) return;
    resolveClock(fmt, rtpTs, arrivals.front());
  }
  int npk = npacketsNominal > 0 ? npacketsNominal : int(arrivals.size());
  double unitNs = fmt.framePeriodNs() / (fmt.interlaced ? 2.0 : 1.0);

  int64_t epochRx;
  int64_t rtpOffTicks = 0;
  if (effective_ == ClockMode::Relative) {
    relRtpAbs_ += int32_t(rtpTs - relLastRtp_);
    relLastRtp_ = rtpTs;
    double unitTicks = 90000.0 * double(fmt.rateDen) / (double(fmt.rateNum) * (fmt.interlaced ? 2.0 : 1.0));
    int64_t n = std::llround(double(relRtpAbs_) / unitTicks);
    epochRx = relBaseNs_ + int64_t(std::llround(double(n) * unitNs));
  } else {
    epochRx = frameEpochNs(fmt, rtpTs, arrivals.front() + offsetNs_, &rtpOffTicks) - offsetNs_;
    stats_.rtpOffsetUs.add(double(rtpOffTicks) * 1e6 / 90000.0);
  }
  stats_.clockMode = clockModeName(effective_);
  stats_.clockOffsetNs = offsetNs_;
  stats_.estimated = !timestampIsPrecise(src) || effective_ == ClockMode::Relative;
  stats_.troDefaultNs = troDefaultFor(fmt);
  if (!startsAtFrameBegin) return;  // TRO/VRX need the complete frame start

  ++stats_.framesAnalyzed;
  stats_.valid = true;
  int64_t first = arrivals.front();
  double tro = double(first - epochRx);
  stats_.troNs.add(tro);
  stats_.troHist.add(tro);

  double ractive = ractiveFor(fmt);
  if (prevLast != INT64_MIN) {
    double gap = double(first - prevLast);
    if (gap < 2.0 * unitNs) {
      stats_.interFrameGapNs.add(gap);
      double threshold = 0.5 * (1.0 - ractive) * unitNs;
      double trsLinear = unitNs / double(npk);
      if (ractive < 1.0 && gap > threshold && gap > 4.0 * trsLinear) ++gappedVotes_;
      else ++linearVotes_;
    }
  }

  TimingParams params[3];
  const SenderType types[3] = {SenderType::N, SenderType::NL, SenderType::W};
  for (int m = 0; m < 3; ++m) {
    params[m] = computeTimingParams(types[m], fmt, npk);
    if (fmt.cmax > 0 && cfg_.declared == types[m]) params[m].cmax = fmt.cmax;
  }

  // CINST: leaky bucket drained every TDRAIN, continuous across frames.
  int frameCinstPeak = 0;
  std::vector<int> cinstPerPacket(arrivals.size());
  double tdrain = params[1].tdrainNs;
  if (cinstBase_ == INT64_MIN) cinstBase_ = arrivals.front();
  for (size_t i = 0; i < arrivals.size(); ++i) {
    double a = double(arrivals[i] - cinstBase_);
    if (cinstLevel_ > 0) {
      double k = std::floor((a - cinstRef_) / tdrain);
      if (k >= cinstLevel_) cinstLevel_ = 0;
      else if (k > 0) {
        cinstLevel_ -= k;
        cinstRef_ += k * tdrain;
      }
    }
    if (cinstLevel_ <= 0) {
      cinstLevel_ = 0;
      cinstRef_ = a;
    }
    cinstLevel_ += 1;
    cinstPerPacket[i] = int(cinstLevel_);
    frameCinstPeak = std::max(frameCinstPeak, int(cinstLevel_));
  }

  // VRX per model.
  for (int m = 0; m < 3; ++m) {
    VrxModelResult& r = stats_.models[size_t(m)];
    r.params = params[m];
    // all times relative to the frame epoch: absolute ns values do not fit a double exactly
    double drain0 = params[m].troDefaultNs;
    double trs = params[m].trsNs;
    int64_t level = 0, nextSlot = 0, peak = 0;
    uint64_t vrxViol = 0, cinstViol = 0;
    for (size_t i = 0; i < arrivals.size(); ++i) {
      double a = double(arrivals[i] - epochRx);
      if (a >= drain0) {
        int64_t due = int64_t(std::floor((a - drain0) / trs)) + 1;
        if (due > nextSlot) {
          int64_t avail = due - nextSlot;
          level -= std::min(level, avail);
          nextSlot = due;
        }
      }
      ++level;
      peak = std::max(peak, level);
      if (level > params[m].vrxFull) ++vrxViol;
      if (cinstPerPacket[i] > params[m].cmax) ++cinstViol;
    }
    r.vrxPeak = std::max(r.vrxPeak, int(peak));
    r.cinstPeak = std::max(r.cinstPeak, frameCinstPeak);
    r.vrxViolations += vrxViol;
    r.cinstViolations += cinstViol;
    ++r.framesEvaluated;
    if (vrxViol || cinstViol) ++r.framesFailed;
    r.pass = r.framesFailed == 0;
  }

  finishDetection();

  // per-packet deviation from the ideal schedule of the evaluated model
  int ev = stats_.evaluated == SenderType::N ? 0 : (stats_.evaluated == SenderType::W ? 2 : 1);
  for (size_t i = 0; i < arrivals.size(); ++i)
    stats_.deviationHist.add(double(arrivals[i] - epochRx) - (params[ev].troDefaultNs + double(i) * params[ev].trsNs));
}

void TimingAnalyzer::finishDetection() {
  stats_.gapped = gappedVotes_ > linearVotes_;
  const VrxModelResult& n = stats_.models[0];
  const VrxModelResult& nl = stats_.models[1];
  const VrxModelResult& w = stats_.models[2];
  if (stats_.gapped) stats_.detected = n.pass ? SenderType::N : (w.pass ? SenderType::W : SenderType::Unknown);
  else stats_.detected = nl.pass ? SenderType::NL : (w.pass ? SenderType::W : SenderType::Unknown);
  stats_.declared = cfg_.declared;
  if (cfg_.declared != SenderType::Unknown) stats_.evaluated = cfg_.declared;
  else if (stats_.detected != SenderType::Unknown) stats_.evaluated = stats_.detected;
  else stats_.evaluated = SenderType::W;
  int ev = stats_.evaluated == SenderType::N ? 0 : (stats_.evaluated == SenderType::W ? 2 : 1);
  const VrxModelResult& r = stats_.models[size_t(ev)];
  stats_.compliant = r.pass && stats_.valid;
  stats_.vrxPeak = r.vrxPeak;
  stats_.vrxLimit = r.params.vrxFull;
  stats_.vrxFillPercent = r.params.vrxFull > 0 ? 100.0 * double(r.vrxPeak) / double(r.params.vrxFull) : 0.0;
  stats_.cinstPeak = r.cinstPeak;
  stats_.cmax = r.params.cmax;
}

}  // namespace st2110
}  // namespace mats
