#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Frame.h"
#include "mats/core/Json.h"
#include "mats/qc/Segment.h"

namespace mats {
namespace qc {

// Audio error detectors (category "Audio"):
//  - clipping          "audio_clipping"          >= clipMinRun consecutive samples with |x| >= clipThreshold
//  - DC offset         "audio_dc_offset"         |mean| over 1 s blocks above dcOffsetThreshold
//  - channel imbalance "audio_channel_imbalance" |RMS(L) - RMS(R)| > imbalanceDb sustained imbalanceSustainSec
//  - phase inversion   "audio_phase_inverted"    normalised cross-correlation L/R < phaseCorrThreshold sustained
//  - mono              "audio_mono"              L ~= R (correlation > monoCorrThreshold, level diff < 0.5 dB) sustained
//  - dropouts          "audio_dropout"           sudden silence between dropoutMinSec and dropoutMaxSec
//  - timestamp gaps    "audio_gap" / "audio_overlap"  (from AudioFrame::timeSec, or pts with ptsTimeBaseHz)
// Sustained conditions are reported once when they begin (plus a Segment with start/end) and closed on finish().
class AudioErrorDetector {
 public:
  struct Options {
    double clipThreshold = 0.999;
    int clipMinRun = 3;
    double dcOffsetThreshold = 0.02;      // fraction of full scale
    double dcBlockSec = 1.0;
    double imbalanceDb = 6.0;
    double imbalanceSustainSec = 1.0;
    double imbalanceMinLevelDbfs = -50.0;  // ignore imbalance when both channels are very quiet
    double phaseCorrThreshold = -0.9;
    double phaseSustainSec = 1.0;
    double monoCorrThreshold = 0.99;
    double monoLevelDiffDb = 0.5;
    double monoSustainSec = 10.0;
    double monoMinLevelDbfs = -60.0;
    double dropoutMinSec = 0.005;
    double dropoutMaxSec = 1.0;
    double dropoutThresholdDbfs = -60.0;   // level considered "silent" for a dropout
    double dropoutContextDbfs = -40.0;     // level required right before the dropout ("sudden")
    double dropoutBlockSec = 0.005;
    double gapToleranceSec = 0.002;
    double ptsTimeBaseHz = 90000.0;        // used when timeSec is unknown but pts is set
    double analysisBlockSec = 0.1;
    bool emitEvents = true;
  };

  struct ClippingStats {
    int64_t runs = 0;             // clipping events (runs >= clipMinRun)
    int64_t clippedSamples = 0;
    int64_t maxRun = 0;
    double totalDurationSec = 0.0;  // clipped samples / sample rate (per channel summed)
  };

  AudioErrorDetector();
  explicit AudioErrorDetector(const Options& opt);
  const Options& options() const { return opt_; }
  void setOptions(const Options& opt);
  void setEventSink(EventSink* sink, const std::string& source = std::string());

  void process(const AudioFrame& frame);
  void finish();
  void reset();

  const ClippingStats& clipping() const { return clip_; }
  const std::vector<Segment>& clippingSegments() const { return clipSegments_; }
  const std::vector<Segment>& dcOffsetSegments() const { return dcSegments_; }
  const std::vector<Segment>& imbalanceSegments() const { return imbalanceSegments_; }
  const std::vector<Segment>& phaseInvertedSegments() const { return phaseSegments_; }
  const std::vector<Segment>& monoSegments() const { return monoSegments_; }
  const std::vector<Segment>& dropouts() const { return dropouts_; }
  int64_t gapCount() const { return gaps_; }
  int64_t overlapCount() const { return overlaps_; }
  double totalGapSec() const { return gapSec_; }
  double maxDcOffset() const { return maxDc_; }
  double lastCorrelation() const { return lastCorr_; }
  bool isMono() const { return monoActive_; }
  double processedSec() const { return processedSec_; }
  Json toJson() const;

 private:
  struct Sustain {  // tracks a boolean condition over analysis blocks
    bool active = false;
    bool reported = false;
    double start = -1.0;
    double measureSum = 0.0;
    int64_t blocks = 0;
  };
  void blockDone(double blockStart, double blockEnd);
  void updateSustain(Sustain& s, bool cond, double measure, double blockStart, double blockEnd, double sustainSec,
                     std::vector<Segment>& segs, const char* code, Severity sev, const char* what, const char* unit);
  void closeSustain(Sustain& s, double endSec, std::vector<Segment>& segs, const char* code, const char* what);
  void dropoutBlockDone(double blockStart, double blockEnd, double peak);

  Options opt_;
  EventEmitter emitter_;
  int sampleRate_ = 0;
  int channels_ = 0;
  // clock
  bool clockValid_ = false;
  double nextTime_ = 0.0;
  double processedSec_ = 0.0;
  // clipping
  ClippingStats clip_;
  std::vector<int64_t> clipRun_;
  bool clipInBlock_ = false;
  Sustain clipSustain_;
  std::vector<Segment> clipSegments_;
  // analysis blocks (100 ms)
  int64_t blockSamples_ = 0, blockFill_ = 0;
  double blockStart_ = 0.0;
  std::vector<double> sum_, sumSq_;
  double sumLR_ = 0.0;
  // 1 s DC accumulation
  std::vector<double> dcSum_;
  int64_t dcSamples_ = 0;
  double dcStart_ = 0.0;
  Sustain dcSustain_;
  std::vector<Segment> dcSegments_;
  double maxDc_ = 0.0;
  Sustain imbalance_;
  std::vector<Segment> imbalanceSegments_;
  Sustain phase_;
  std::vector<Segment> phaseSegments_;
  Sustain mono_;
  bool monoActive_ = false;
  std::vector<Segment> monoSegments_;
  double lastCorr_ = 0.0;
  // dropouts (5 ms blocks)
  int64_t dropBlockSamples_ = 0, dropBlockFill_ = 0;
  double dropBlockStart_ = 0.0;
  double dropBlockPeak_ = 0.0;
  double prevDropBlockPeak_ = 0.0;
  bool inDrop_ = false;
  double dropStart_ = 0.0;
  bool dropContextOk_ = false;
  std::vector<Segment> dropouts_;
  // timestamps
  bool haveLastEnd_ = false;
  double lastEnd_ = 0.0;
  int64_t gaps_ = 0, overlaps_ = 0;
  double gapSec_ = 0.0;
};

}  // namespace qc
}  // namespace mats
