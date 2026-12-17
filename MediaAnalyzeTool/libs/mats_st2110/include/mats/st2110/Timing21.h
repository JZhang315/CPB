// ST 2110-21 traffic shaping / timing analysis: TRO, PIT, CINST (network compatibility model) and the VRX
// (virtual receiver buffer) simulation for Narrow (gapped), Narrow Linear and Wide senders.
//
// The analysis works on receive timestamps. Results are only as good as those timestamps: with software timestamps
// every number is an estimate (flag TimingStats::estimated). See docs/ST2110.md for the formulas.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/core/Stats.h"
#include "mats/st2110/Packet.h"
#include "mats/st2110/Types.h"

namespace mats {
namespace st2110 {

// Signed logarithmic histogram (ns values). Bins: |v| < minAbs -> centre bin; otherwise binsPerDecade bins per decade
// up to maxAbs (values beyond are clamped into the outermost bins).
class LogHistogram {
 public:
  struct Bin {
    double lowNs;
    double highNs;
    uint64_t count;
  };
  explicit LogHistogram(double minAbsNs = 10.0, double maxAbsNs = 1e8, int binsPerDecade = 4);
  void add(double ns);
  void clear();
  uint64_t total() const { return total_; }
  std::vector<Bin> bins(bool nonEmptyOnly = false) const;
  Json toJson() const;   // non-empty bins: [{"lo":..,"hi":..,"count":..}]

 private:
  double minAbs_, maxAbs_;
  int perDecade_;
  int binsPerSide_;
  std::vector<uint64_t> counts_;  // [negative bins (outermost first)] [zero] [positive bins]
  uint64_t total_ = 0;
};

// Timing parameters of one ST 2110-21 sender model for a given format and packet count.
struct TimingParams {
  SenderType type = SenderType::Unknown;
  bool gapped = false;
  int npackets = 0;          // packets per frame (per field for interlace)
  double unitNs = 0;         // frame (or field) period
  double ractive = 1.0;
  double trsNs = 0;          // nominal packet spacing
  double troDefaultNs = 0;   // default first packet offset (TRO_DEFAULT)
  double tdrainNs = 0;       // network compatibility model drain interval
  int vrxFull = 0;
  int cmax = 0;
  Json toJson() const;
};

// RACTIVE and TRO_DEFAULT per ST 2110-21 (1080/720/2160 rasters; other rasters use the 1080-line ratios).
double ractiveFor(const VideoFormat& f);
double troDefaultFor(const VideoFormat& f);  // ns
TimingParams computeTimingParams(SenderType type, const VideoFormat& f, int npackets);

struct VrxModelResult {
  TimingParams params;
  int vrxPeak = 0;
  int cinstPeak = 0;
  uint64_t vrxViolations = 0;      // packets that arrived while the buffer level exceeded VRX_FULL
  uint64_t cinstViolations = 0;    // packets with CINST > CMAX
  uint64_t framesEvaluated = 0;
  uint64_t framesFailed = 0;
  bool pass = true;
  Json toJson() const;
};

enum class ClockMode {
  Auto,      // try TAI, then UTC (+37 s); if neither aligns with the RTP clock fall back to Relative
  Tai,       // receive timestamps are TAI (PTP time scale; typical for capture NICs)
  Utc,       // receive timestamps are UTC (system clock); TAI = UTC + 37 s
  Relative,  // clocks unrelated: the first frame is assumed to have TRO = TRO_DEFAULT
};
const char* clockModeName(ClockMode m);

struct TimingConfig {
  ClockMode clockMode = ClockMode::Auto;
  int64_t taiUtcOffsetSec = kTaiUtcOffsetSec;
  SenderType declared = SenderType::Unknown;   // from SDP TP=
};

struct TimingStats {
  bool valid = false;               // at least one frame analysed
  bool estimated = true;            // software timestamps or relative clock mode
  std::string clockMode;            // effective clock mode
  TimestampSource tsSource = TimestampSource::Unknown;
  int64_t clockOffsetNs = 0;        // added to receive timestamps to get TAI
  uint64_t framesAnalyzed = 0;
  // TRO: first packet time - frame epoch (TAI time of the RTP timestamp)
  RunningStats troNs;
  double troDefaultNs = 0;
  LogHistogram troHist{100.0, 1e8, 4};
  // per-packet deviation from the ideal schedule (epoch + TRO_DEFAULT + k*TRS) of the evaluated model
  LogHistogram deviationHist{10.0, 1e8, 4};
  // inter packet time
  RunningStats pitNs;
  // RTP timestamp vs. arrival (TAI) of the first packet of each frame, in microseconds (negative = RTP in the past)
  RunningStats rtpOffsetUs;
  // gap between the last packet of a frame and the first packet of the next one
  RunningStats interFrameGapNs;
  bool gapped = false;
  std::array<VrxModelResult, 3> models;   // N, NL, W
  SenderType detected = SenderType::Unknown;
  SenderType declared = SenderType::Unknown;
  SenderType evaluated = SenderType::Unknown;
  bool compliant = false;           // against the evaluated (declared or detected) model
  int vrxPeak = 0;
  int vrxLimit = 0;
  double vrxFillPercent = 0;
  int cinstPeak = 0;
  int cmax = 0;
  Json toJson() const;
};

// Per-flow timing analyser fed once per frame (or field) with the arrival timestamps of its packets.
class TimingAnalyzer {
 public:
  explicit TimingAnalyzer(const TimingConfig& cfg = TimingConfig());
  void setConfig(const TimingConfig& cfg) { cfg_ = cfg; }
  // arrivalsNs: receive timestamps in arrival order. npacketsNominal: expected packets per frame/field (0 = size of
  // arrivals). startsAtFrameBegin: false for a frame whose start was not observed (TRO is then not evaluated).
  void onFrame(const VideoFormat& fmt, uint32_t rtpTimestamp, const std::vector<int64_t>& arrivalsNs,
               int npacketsNominal, TimestampSource src, bool startsAtFrameBegin);
  const TimingStats& stats() const { return stats_; }
  void resetCounters();

 private:
  bool resolveClock(const VideoFormat& fmt, uint32_t rtpTs, int64_t firstArrival);
  int64_t frameEpochNs(const VideoFormat& fmt, uint32_t rtpTs, int64_t taiRef, int64_t* rtpOffsetTicks) const;
  void finishDetection();

  TimingConfig cfg_;
  TimingStats stats_;
  bool clockResolved_ = false;
  ClockMode effective_ = ClockMode::Auto;
  int64_t offsetNs_ = 0;
  // relative mode reference
  int64_t relBaseNs_ = 0;
  int64_t relRtpAbs_ = 0;
  uint32_t relLastRtp_ = 0;
  // CINST leaky bucket state (continuous across frames)
  double cinstLevel_ = 0;
  double cinstRef_ = 0;          // relative to cinstBase_ (keeps doubles small and exact)
  int64_t cinstBase_ = INT64_MIN;
  int64_t lastArrival_ = INT64_MIN;
  uint64_t gappedVotes_ = 0;
  uint64_t linearVotes_ = 0;
};

}  // namespace st2110
}  // namespace mats
