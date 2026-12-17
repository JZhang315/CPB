// SMPTE ST 2022-7 seamless protection switching analysis: merges two legs of the same RTP stream by sequence
// number and reports per-leg loss, merged (unrecoverable) loss and the path differential delay (skew).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/core/Stats.h"

namespace mats {
namespace st2110 {

struct SeamlessLegStats {
  std::string name;
  uint64_t received = 0;     // unique packets received on this leg
  uint64_t duplicates = 0;   // same sequence number twice on the same leg
  uint64_t lost = 0;         // sequence numbers (finalised) missing on this leg
  uint64_t onlyThisLeg = 0;  // packets only this leg delivered (protection events)
  uint64_t firstArrivals = 0;  // packets where this leg was earlier
};

struct SeamlessStats {
  std::string name;
  SeamlessLegStats legs[2];
  uint64_t expected = 0;           // finalised sequence numbers
  uint64_t mergedReceived = 0;     // finalised sequence numbers received on at least one leg
  uint64_t mergedLost = 0;         // finalised sequence numbers missing on both legs
  uint64_t outOfWindow = 0;        // packets older than the merge window (skew larger than the window)
  RunningStats skewNs;             // arrival(leg B) - arrival(leg A) for packets seen on both legs
  double maxAbsSkewNs = 0;
  std::string skewClass;           // ST 2022-7 class (A <= 10 ms, B <= 50 ms; C not evaluated) - informative
  Json toJson() const;
};

class SeamlessMerger {
 public:
  // window: number of sequence numbers kept open before a sequence number is finalised (must cover the skew).
  explicit SeamlessMerger(size_t window = 16384, int seqBits = 16);
  void setNames(const std::string& group, const std::string& legA, const std::string& legB);
  // leg: 0 = A (primary), 1 = B (secondary).
  void add(int leg, uint32_t seq, int64_t arrivalNs);
  // Finalises all pending sequence numbers (end of capture).
  void flush();
  void resetCounters();
  const SeamlessStats& stats() const { return st_; }

 private:
  struct Slot {
    int64_t ext = -1;
    uint8_t mask = 0;
    int64_t t[2] = {0, 0};
  };
  void finalizeUpTo(int64_t extInclusive);
  void finalizeSlot(Slot& s);

  SeamlessStats st_;
  std::vector<Slot> slots_;
  size_t mask_;
  int bits_;
  int64_t highest_ = -1;      // highest extended seq seen on any leg
  int64_t finalized_ = -1;    // all ext <= finalized_ are accounted for
  int64_t first_ = -1;
};

}  // namespace st2110
}  // namespace mats
