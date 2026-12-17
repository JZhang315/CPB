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

// Detects frozen pictures: consecutive frames whose mean absolute luma difference (MAD) on a
// sub-sampled grid is below a threshold. To make the comparison robust against re-encoding noise
// at GOP boundaries the sub-sampled grid is additionally averaged over `blockAverage` x `blockAverage`
// cells before the MAD is computed (1 disables the averaging).
// Black frames are reported by BlackFrameDetector and therefore ignored here by default
// (`ignoreBlackFrames`), so a black run followed by a frozen picture yields one black and one freeze segment.
// Events (category "Video"): "freeze_frame_start" / "freeze_frame_end".
class FreezeFrameDetector {
 public:
  struct Options {
    double madThreshold = 0.5 / 255.0;  // fraction of full scale (scaled by bit depth)
    double minDurationSec = 2.0;
    int subsample = 4;                  // every n-th pixel in x and y ("1/4 grid")
    int blockAverage = 4;               // average cells of n x n grid samples before differencing
    bool ignoreBlackFrames = true;
    double blackLumaThreshold = 0.10;  // keep equal to BlackFrameDetector::Options::lumaThreshold
    double blackDarkFraction = 0.98;
    double fallbackFrameRate = 25.0;
    bool emitEvents = true;
  };

  FreezeFrameDetector();
  explicit FreezeFrameDetector(const Options& opt);
  ~FreezeFrameDetector();
  FreezeFrameDetector(const FreezeFrameDetector&) = delete;
  FreezeFrameDetector& operator=(const FreezeFrameDetector&) = delete;
  const Options& options() const { return opt_; }
  void setOptions(const Options& opt);
  void setEventSink(EventSink* sink, const std::string& source = std::string());
  void setFrameRate(double fps);

  // Returns true if this frame is identical (within threshold) to the previous one.
  bool process(const VideoFrame& frame);
  void finish();
  void reset();

  bool isFrozen() const { return inFreeze_; }
  double lastMad() const { return lastMad_; }  // normalised 0..1 (-1 if no comparison was possible)
  double currentRunStartSec() const { return runStart_; }
  const std::vector<Segment>& segments() const { return segments_; }
  int64_t framesProcessed() const { return frames_; }
  int64_t frozenFrames() const { return frozenFrames_; }
  double totalFrozenSec() const;
  Json toJson() const;

 private:
  void endRun(double endSec);
  Options opt_;
  EventEmitter emitter_;
  struct Impl;
  Impl* impl_;
  bool inFreeze_ = false;
  bool runReported_ = false;
  double runStart_ = -1.0;
  double runMadSum_ = 0.0;
  int64_t runFrames_ = 0;
  double lastMad_ = -1.0;
  double lastTime_ = -1.0;
  double prevTime_ = -1.0;
  int64_t frames_ = 0;
  int64_t frozenFrames_ = 0;
  std::vector<Segment> segments_;
};

}  // namespace qc
}  // namespace mats
