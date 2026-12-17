#pragma once
// Timing / bitrate series indexed by file offset (for "Graphics" and "Time Dynamics" style plots).
#include <cstddef>
#include <cstdint>
#include <vector>

#include "mats/core/Json.h"

namespace mats {
namespace ts {

struct OffsetSample {
  int64_t offset = 0;       // file offset of the packet (PCR / PES start)
  int64_t packetIndex = 0;  // index of that TS packet in the input
  double value = 0;
};

enum class OffsetSeriesType {
  Pcr,           // PCR value (27 MHz) per PCR PID
  PcrAccuracy,   // PCR_AC (ns) per PCR PID
  PcrInterval,   // ms between consecutive PCRs per PID
  Pts,           // PTS value (90 kHz) per PES PID
  Dts,           // DTS value (90 kHz) per PES PID (only PES with DTS)
  PtsMinusPcr,   // "PTS dynamics": PTS - PCR at PES arrival (ms) = buffer delay / latency
  DtsMinusPcr,   // DTS (or PTS) - PCR at arrival (ms)
  PtsDelta,      // "PTS/DTS dynamics": PTS(n) - PTS(n-1) in presentation order (ms), at the offset of PES n
  DtsDelta,      // DTS(n) - DTS(n-1) in decode order (ms; PTS when no DTS)
  Bitrate        // bit/s per bitrate bucket (pid -1 = total mux, 0x1FFF = null packets), at the bucket end offset
};
const char* offsetSeriesTypeName(OffsetSeriesType t);

// Append-only bounded series. When maxSamples is exceeded every second sample is dropped and only every 2nd (4th,
// ...) new sample is kept, so the whole stream stays covered with a bounded memory footprint.
class OffsetSeries {
 public:
  explicit OffsetSeries(size_t maxSamples = 4000000) : max_(maxSamples < 16 ? 16 : maxSamples) {}
  void push(int64_t offset, int64_t packetIndex, double value);
  const std::vector<OffsetSample>& samples() const { return s_; }
  size_t size() const { return s_.size(); }
  bool empty() const { return s_.empty(); }
  size_t stride() const { return stride_; }  // 1 = every sample kept
  void clear() {
    s_.clear();
    stride_ = 1;
    skip_ = 0;
  }

 private:
  std::vector<OffsetSample> s_;
  size_t max_;
  size_t stride_ = 1;
  size_t skip_ = 0;
};

// Plot decimation: splits [fromOffset, toOffset] into `buckets` equal offset ranges and keeps, per bucket, the
// minimum and the maximum sample (in offset order) - spikes survive. Returns the samples sorted by offset.
std::vector<OffsetSample> decimateMinMax(const std::vector<OffsetSample>& samples, size_t buckets, int64_t fromOffset = 0,
                                         int64_t toOffset = INT64_MAX);
// PTS deltas in presentation order: sorts the PTS samples (values in 90 kHz, wrap-aware unwrapping in arrival
// order), computes PTS(n) - PTS(n-1) in ms and reports it at the file offset of PES n; result sorted by offset.
std::vector<OffsetSample> presentationOrderDeltas(const std::vector<OffsetSample>& ptsSamples);
// Consecutive differences in arrival (decode) order, 90 kHz values -> ms.
std::vector<OffsetSample> decodeOrderDeltas(const std::vector<OffsetSample>& tsSamples);
Json offsetSamplesToJson(const std::vector<OffsetSample>& samples);  // [[offset, packetIndex, value], ...]

}  // namespace ts
}  // namespace mats
