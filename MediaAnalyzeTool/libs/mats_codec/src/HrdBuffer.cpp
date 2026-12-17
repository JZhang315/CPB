#include "mats/codec/HrdBuffer.h"

#include <algorithm>
#include <cmath>

#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

const char* cpbTimingSourceName(CpbTimingSource s) {
  switch (s) {
    case CpbTimingSource::Hrd: return "HRD";
    case CpbTimingSource::Vbv: return "VBV";
    default: return "estimated";
  }
}

static const char* arrivalName(CpbArrival a) {
  switch (a) {
    case CpbArrival::Cbr: return "CBR";
    case CpbArrival::HrdVbr: return "VBR";
    default: return "VBR (fill until full)";
  }
}

Json CpbConfig::toJson() const {
  Json j = Json::object();
  j.set("source", cpbTimingSourceName(source));
  j.set("arrival", arrivalName(arrival));
  j.set("bit_rate_bps", bitRateBps);
  j.set("buffer_size_bits", bufferSizeBits);
  j.set("initial_delay_sec", initialDelaySec);
  j.set("frame_rate", frameRate);
  j.set("clock_tick_sec", clockTickSec);
  j.set("use_sei_timing", useSeiTiming);
  j.set("description", description);
  return j;
}

Json CpbSimulation::toJson(bool includeSamples) const {
  Json j = Json::object();
  j.set("config", config.toJson());
  j.set("underflows", Json(static_cast<long long>(underflowCount)));
  j.set("overflows", Json(static_cast<long long>(overflowCount)));
  j.set("min_fullness_bits", minFullnessBits);
  j.set("max_fullness_bits", maxFullnessBits);
  if (includeSamples) {
    Json arr = Json::array();
    for (const auto& s : samples) {
      Json e = Json::object();
      e.set("decode_index", Json(static_cast<long long>(s.decodeIndex)));
      e.set("type", std::string(1, static_cast<char>(s.type)));
      e.set("bits", Json(static_cast<long long>(s.bits)));
      e.set("arrival_start_sec", s.arrivalStartSec);
      e.set("arrival_end_sec", s.arrivalEndSec);
      e.set("removal_sec", s.removalSec);
      e.set("fullness_before_bits", s.fullnessBeforeBits);
      e.set("fullness_after_bits", s.fullnessAfterBits);
      if (s.underflow) e.set("underflow", true);
      if (s.overflow) e.set("overflow", true);
      arr.push_back(e);
    }
    j.set("samples", arr);
  }
  return j;
}

CpbSimulation simulateCpb(const std::vector<CpbPictureInput>& pics, const CpbConfig& config, mats::EventSink* sink,
                          const std::string& source) {
  CpbSimulation sim;
  CpbConfig c = config;
  const double fps = c.frameRate > 0 ? c.frameRate : 25.0;
  c.frameRate = fps;
  int64_t totalBits = 0, maxBits = 0, shown = 0;
  for (const auto& p : pics) {
    totalBits += p.bits;
    maxBits = std::max(maxBits, p.bits);
    if (p.shown) ++shown;
  }
  double duration = double(std::max<int64_t>(shown, 1)) / fps;
  bool estimated = false;
  if (c.bitRateBps <= 0) {
    c.bitRateBps = totalBits > 0 ? double(totalBits) / duration : 1.0;
    estimated = true;
  }
  if (c.bufferSizeBits <= 0) {
    c.bufferSizeBits = std::max(c.bitRateBps, 1.5 * double(maxBits));
    estimated = true;
  }
  const double R = c.bitRateBps;
  const double B = c.bufferSizeBits;
  sim.config = c;
  if (pics.empty()) return sim;

  // ---- removal times
  std::vector<double> tr(pics.size(), 0.0);
  std::vector<double> earliest(pics.size(), -1e30);  // HRD VBR earliest initial arrival
  bool seiTiming = c.useSeiTiming && c.source == CpbTimingSource::Hrd && pics.front().hasBufferingPeriod &&
                   c.clockTickSec > 0;
  if (seiTiming) {
    bool anyDelay = false;
    for (const auto& p : pics) anyDelay |= p.hasCpbRemovalDelay;
    seiTiming = anyDelay;
  }
  double init = c.initialDelaySec;
  if (seiTiming) {
    if (init < 0) init = double(pics.front().initialCpbRemovalDelay) / 90000.0;
    double base = init;
    double bpInit = double(pics.front().initialCpbRemovalDelay) / 90000.0;
    double bpOffset = double(pics.front().initialCpbRemovalDelayOffset) / 90000.0;
    for (size_t n = 0; n < pics.size(); ++n) {
      const CpbPictureInput& p = pics[n];
      double t;
      if (n == 0) {
        t = init;
      } else if (p.hasCpbRemovalDelay) {
        t = base + c.clockTickSec * double(p.cpbRemovalDelay);
      } else {
        t = tr[n - 1] + (pics[n - 1].shown ? 1.0 / fps : 0.0);
      }
      if (n > 0 && t < tr[n - 1]) t = tr[n - 1];
      tr[n] = t;
      if (p.hasBufferingPeriod) {
        if (n > 0) base = t;
        bpInit = double(p.initialCpbRemovalDelay) / 90000.0;
        bpOffset = double(p.initialCpbRemovalDelayOffset) / 90000.0;
        earliest[n] = t - bpInit;
      } else {
        earliest[n] = t - (bpInit + bpOffset);
      }
    }
  } else {
    if (init < 0) {
      int vbv = pics.front().vbvDelay;
      if (c.source == CpbTimingSource::Vbv && vbv >= 0 && vbv != 0xFFFF) init = double(vbv) / 90000.0;
      else if (c.arrival == CpbArrival::FillUntilFull) init = B / R;
      else init = 0.9 * B / R;
    }
    double slot = 0.0;
    for (size_t n = 0; n < pics.size(); ++n) {
      tr[n] = init + slot / fps;
      if (pics[n].shown) slot += 1.0;
    }
    if (c.arrival == CpbArrival::HrdVbr) c.arrival = CpbArrival::Cbr;  // no initial delay information per AU
  }
  sim.config.initialDelaySec = init;
  sim.config.arrival = c.arrival;
  if (sim.config.description.empty()) {
    sim.config.description = strf("%s, %s, %.0f kbit/s, buffer %.0f kbit%s%s", cpbTimingSourceName(c.source),
                                  arrivalName(c.arrival), R / 1000.0, B / 1000.0, seiTiming ? ", SEI timing" : "",
                                  estimated ? " (estimated)" : "");
  }

  // ---- arrival and fullness
  sim.samples.reserve(pics.size());
  double removed = 0.0;
  double prevEnd = 0.0;
  std::vector<double> tai(pics.size()), taf(pics.size());
  if (c.arrival != CpbArrival::FillUntilFull) {
    for (size_t n = 0; n < pics.size(); ++n) {
      double start = n == 0 ? 0.0 : prevEnd;
      if (c.arrival == CpbArrival::HrdVbr) start = std::max(start, earliest[n]);
      if (n == 0) start = std::max(0.0, c.arrival == CpbArrival::HrdVbr ? earliest[0] : 0.0);
      tai[n] = start;
      taf[n] = start + double(pics[n].bits) / R;
      prevEnd = taf[n];
    }
  }
  size_t k = 0;            // first AU not completely arrived
  double cumArrived = 0.0; // bits of AUs completely arrived before k
  double fill = 0.0;       // FillUntilFull state
  double lastT = 0.0;
  bool first = true;
  for (size_t n = 0; n < pics.size(); ++n) {
    const CpbPictureInput& p = pics[n];
    CpbSample s;
    s.decodeIndex = p.decodeIndex;
    s.type = p.type;
    s.bits = p.bits;
    s.removalSec = tr[n];
    double before;
    if (c.arrival == CpbArrival::FillUntilFull) {
      double dt = tr[n] - lastT;
      if (dt > 0) fill = std::min(B, fill + R * dt);  // arrival stops while the buffer is full
      lastT = tr[n];
      before = fill;
      s.arrivalStartSec = tr[n] - double(p.bits) / R;
      s.arrivalEndSec = tr[n];
      s.underflow = before + 0.5 < double(p.bits);
      fill = before - double(p.bits);
      s.fullnessBeforeBits = before;
      s.fullnessAfterBits = fill;
    } else {
      double t = tr[n];
      while (k < pics.size() && taf[k] <= t + 1e-12) {
        cumArrived += double(pics[k].bits);
        ++k;
      }
      double partial = (k < pics.size() && tai[k] < t) ? (t - tai[k]) * R : 0.0;
      before = cumArrived + partial - removed;
      s.arrivalStartSec = tai[n];
      s.arrivalEndSec = taf[n];
      s.underflow = taf[n] > t + 1e-9;
      s.overflow = before > B + 0.5;
      removed += double(p.bits);
      s.fullnessBeforeBits = before;
      s.fullnessAfterBits = before - double(p.bits);
    }
    if (first) {
      sim.minFullnessBits = std::min(s.fullnessAfterBits, s.fullnessBeforeBits);
      sim.maxFullnessBits = s.fullnessBeforeBits;
      first = false;
    } else {
      sim.minFullnessBits = std::min(sim.minFullnessBits, s.fullnessAfterBits);
      sim.maxFullnessBits = std::max(sim.maxFullnessBits, s.fullnessBeforeBits);
    }
    auto emit = [&](const char* code, const std::string& msg) {
      mats::Event e;
      e.category = "HRD";
      e.code = code;
      e.severity = mats::Severity::Error;
      e.source = source;
      e.streamTimeNs = int64_t(std::llround(s.removalSec * 1e9));
      e.message = msg;
      Json d = Json::object();
      d.set("decode_index", Json(static_cast<long long>(s.decodeIndex)));
      d.set("fullness_before_bits", s.fullnessBeforeBits);
      d.set("buffer_size_bits", B);
      d.set("au_bits", Json(static_cast<long long>(s.bits)));
      e.details = d;
      sim.events.push_back(e);
      if (sink) sink->onEvent(e);
    };
    if (s.underflow) {
      ++sim.underflowCount;
      emit("cpb_underflow", strf("picture %lld: %s buffer underflow (%.0f of %lld bits available at removal time %.3f s)",
                                 static_cast<long long>(s.decodeIndex), cpbTimingSourceName(c.source),
                                 std::max(0.0, s.fullnessBeforeBits), static_cast<long long>(s.bits), s.removalSec));
    }
    if (s.overflow) {
      ++sim.overflowCount;
      emit("cpb_overflow", strf("picture %lld: %s buffer overflow (%.0f bits > buffer size %.0f)",
                                static_cast<long long>(s.decodeIndex), cpbTimingSourceName(c.source),
                                s.fullnessBeforeBits, B));
    }
    sim.samples.push_back(s);
  }
  return sim;
}

}  // namespace codec
}  // namespace mats
