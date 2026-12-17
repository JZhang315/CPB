#include "mats/st2110/Seamless7.h"

#include <algorithm>
#include <cmath>

#include "mats/st2110/Rtp.h"

namespace mats {
namespace st2110 {

Json SeamlessStats::toJson() const {
  Json j = Json::object();
  j["name"] = name;
  Json legsJ = Json::array();
  for (const auto& l : legs) {
    Json x = Json::object();
    x["name"] = l.name;
    x["received"] = l.received;
    x["duplicates"] = l.duplicates;
    x["lost"] = l.lost;
    x["onlyThisLeg"] = l.onlyThisLeg;
    x["firstArrivals"] = l.firstArrivals;
    legsJ.push_back(x);
  }
  j["legs"] = legsJ;
  j["expected"] = expected;
  j["mergedReceived"] = mergedReceived;
  j["mergedLost"] = mergedLost;
  j["outOfWindow"] = outOfWindow;
  Json sk = Json::object();
  sk["count"] = skewNs.count();
  sk["minNs"] = skewNs.min();
  sk["avgNs"] = skewNs.mean();
  sk["maxNs"] = skewNs.max();
  sk["maxAbsNs"] = maxAbsSkewNs;
  j["skew"] = sk;
  j["skewClass"] = skewClass;
  return j;
}

SeamlessMerger::SeamlessMerger(size_t window, int seqBits) : bits_(seqBits) {
  size_t n = 64;
  while (n < window * 2) n <<= 1;
  slots_.assign(n, Slot());
  mask_ = n - 1;
  st_.legs[0].name = "A";
  st_.legs[1].name = "B";
}

void SeamlessMerger::setNames(const std::string& group, const std::string& a, const std::string& b) {
  st_.name = group;
  st_.legs[0].name = a;
  st_.legs[1].name = b;
}

void SeamlessMerger::resetCounters() {
  SeamlessStats fresh;
  fresh.name = st_.name;
  fresh.legs[0].name = st_.legs[0].name;
  fresh.legs[1].name = st_.legs[1].name;
  st_ = fresh;
}

void SeamlessMerger::finalizeSlot(Slot& s) {
  ++st_.expected;
  if (s.mask) ++st_.mergedReceived;
  if (s.mask == 1) {
    ++st_.legs[1].lost;
    ++st_.legs[0].onlyThisLeg;
  } else if (s.mask == 2) {
    ++st_.legs[0].lost;
    ++st_.legs[1].onlyThisLeg;
  }
  s.ext = -1;
  s.mask = 0;
}

void SeamlessMerger::finalizeUpTo(int64_t x) {
  for (int64_t e = finalized_ + 1; e <= x; ++e) {
    Slot& s = slots_[size_t(e) & mask_];
    if (e < first_) {
      if (s.ext == e) s = Slot();
      continue;
    }
    if (s.ext == e) {
      finalizeSlot(s);
    } else {
      ++st_.expected;
      ++st_.mergedLost;
      ++st_.legs[0].lost;
      ++st_.legs[1].lost;
    }
  }
  if (x > finalized_) finalized_ = x;
}

void SeamlessMerger::add(int leg, uint32_t seq, int64_t t) {
  if (leg < 0 || leg > 1) return;
  int64_t window = int64_t((mask_ + 1) / 2);
  if (highest_ < 0) {
    // start in the middle of a large virtual range so early packets of the other leg map to positive values
    highest_ = (int64_t(1) << 40) + int64_t(seq);
    first_ = highest_;
    finalized_ = highest_ - 1 - window / 2;
  }
  uint64_t mod = bits_ >= 32 ? (uint64_t(1) << 32) : (uint64_t(1) << bits_);
  uint32_t hiLow = uint32_t(uint64_t(highest_) & (mod - 1));
  int64_t ext = highest_ + seqDiff(seq, hiLow, bits_);
  if (ext <= finalized_) {
    ++st_.outOfWindow;
    return;
  }
  if (ext < first_) first_ = ext;
  if (ext > highest_) {
    finalizeUpTo(ext - window);
    highest_ = ext;
  }
  Slot& s = slots_[size_t(ext) & mask_];
  if (s.ext != ext) {
    s = Slot();
    s.ext = ext;
  }
  uint8_t bit = uint8_t(1u << leg);
  if (s.mask & bit) {
    ++st_.legs[leg].duplicates;
    return;
  }
  s.mask = uint8_t(s.mask | bit);
  s.t[leg] = t;
  ++st_.legs[leg].received;
  if (s.mask == 3) {
    double skew = double(s.t[1] - s.t[0]);
    st_.skewNs.add(skew);
    st_.maxAbsSkewNs = std::max(st_.maxAbsSkewNs, std::fabs(skew));
    if (s.t[0] <= s.t[1]) ++st_.legs[0].firstArrivals;
    else ++st_.legs[1].firstArrivals;
    double ms = st_.maxAbsSkewNs / 1e6;
    st_.skewClass = ms <= 10.0 ? "A (low skew, <= 10 ms)"
                               : (ms <= 50.0 ? "B (moderate skew, <= 50 ms)"
                                             : (ms <= 450.0 ? "C (high skew, <= 450 ms)" : "beyond class C"));
  }
}

void SeamlessMerger::flush() {
  if (highest_ >= 0) finalizeUpTo(highest_);
}

}  // namespace st2110
}  // namespace mats
