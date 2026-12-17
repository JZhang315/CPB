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

// Detects silence: RMS per channel over 100 ms blocks below `thresholdDbfs` on all channels
// (or any channel with `anyChannel`), lasting at least `minDurationSec`. `digitalSilence` requires
// exact zero samples instead of the RMS threshold.
// Events (category "Audio"): "silence_start" (when the run reaches minDurationSec) / "silence_end".
class SilenceDetector {
 public:
  struct Options {
    double thresholdDbfs = -60.0;
    double minDurationSec = 1.0;
    double blockSec = 0.1;
    bool anyChannel = false;      // false: all channels must be silent; true: one silent channel is enough
    bool digitalSilence = false;  // exact zeros only
    bool emitEvents = true;
  };

  SilenceDetector();
  explicit SilenceDetector(const Options& opt);
  const Options& options() const { return opt_; }
  void setOptions(const Options& opt);
  void setEventSink(EventSink* sink, const std::string& source = std::string());

  void process(const AudioFrame& frame);
  void finish();
  void reset();

  bool isSilent() const { return inSilence_; }
  double currentRunStartSec() const { return runStart_; }
  // Level of the last completed block (dBFS, max over channels)
  double lastBlockLevelDbfs() const { return lastLevelDbfs_; }
  const std::vector<double>& lastBlockLevelsDbfs() const { return lastLevels_; }
  const std::vector<Segment>& segments() const { return segments_; }
  double totalSilenceSec() const;
  double processedSec() const { return processedSec_; }
  Json toJson() const;

 private:
  void blockDone(double blockStartSec, double blockEndSec);
  void endRun(double endSec);
  Options opt_;
  EventEmitter emitter_;
  int sampleRate_ = 0;
  int channels_ = 0;
  int64_t blockSamples_ = 0;
  int64_t blockFill_ = 0;
  std::vector<double> sumSq_;
  std::vector<bool> allZero_;
  double blockStart_ = 0.0;
  double nextTime_ = 0.0;  // running clock in seconds (from timestamps when available)
  bool clockValid_ = false;
  bool inSilence_ = false;
  bool runReported_ = false;
  double runStart_ = -1.0;
  double runLevelSum_ = 0.0;
  int64_t runBlocks_ = 0;
  double lastLevelDbfs_ = -200.0;
  std::vector<double> lastLevels_;
  double lastBlockEnd_ = -1.0;
  double processedSec_ = 0.0;
  std::vector<Segment> segments_;
};

}  // namespace qc
}  // namespace mats
