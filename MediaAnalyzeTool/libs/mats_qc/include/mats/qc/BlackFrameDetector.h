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

// Detects runs of black (or near black) frames.
// A frame is black when at least `minDarkFraction` of the (sub-sampled) luma samples are below
// `lumaThreshold` (fraction of full scale, scaled by the bit depth of the frame).
// Events (category "Video"): "black_frame_start" when a run reaches `minDurationSec`,
// "black_frame_end" when it ends (details: start, end, duration, darkFraction).
class BlackFrameDetector {
 public:
  struct Options {
    double lumaThreshold = 0.10;          // fraction of full scale; 0.10 (~Y 25 of 255) treats broadcast black (Y=16) plus noise as black
    double minDarkFraction = 0.98;        // fraction of samples that must be below the threshold
    double minDurationSec = 0.5;          // shorter runs are ignored
    int subsample = 2;                    // analyse every n-th pixel horizontally and vertically (>= 1)
    double fallbackFrameRate = 25.0;      // used when frames carry no timing
    bool emitEvents = true;
  };

  BlackFrameDetector();
  explicit BlackFrameDetector(const Options& opt);
  ~BlackFrameDetector();
  BlackFrameDetector(const BlackFrameDetector&) = delete;
  BlackFrameDetector& operator=(const BlackFrameDetector&) = delete;

  const Options& options() const { return opt_; }
  void setOptions(const Options& opt);
  void setEventSink(EventSink* sink, const std::string& source = std::string());
  void setFrameRate(double fps);  // improves timing when frames lack timestamps

  // Feed frames in presentation order. Returns true if this frame was classified as black.
  bool process(const VideoFrame& frame);
  // Close an open run at the end of the stream.
  void finish();
  void reset();

  // Current state
  bool isBlack() const { return inBlack_; }
  double lastDarkFraction() const { return lastDark_; }
  double lastMeanLuma() const { return lastMean_; }  // normalised 0..1
  double currentRunStartSec() const { return runStart_; }
  // Completed segments (runs >= minDurationSec)
  const std::vector<Segment>& segments() const { return segments_; }
  int64_t framesProcessed() const { return frames_; }
  int64_t blackFrames() const { return blackFrames_; }
  double totalBlackSec() const;
  Json toJson() const;

 private:
  void endRun(double endSec);
  Options opt_;
  EventEmitter emitter_;
  // runtime
  struct Impl;
  Impl* impl_;
  bool inBlack_ = false;
  bool runReported_ = false;
  double runStart_ = -1.0;
  double runDarkSum_ = 0.0;
  int64_t runFrames_ = 0;
  double lastDark_ = 0.0;
  double lastMean_ = 0.0;
  double lastTime_ = -1.0;
  int64_t frames_ = 0;
  int64_t blackFrames_ = 0;
  std::vector<Segment> segments_;
};

}  // namespace qc
}  // namespace mats
