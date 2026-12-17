#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Frame.h"
#include "mats/core/Json.h"
#include "mats/core/Stats.h"
#include "mats/qc/Segment.h"

namespace mats {
namespace qc {

// Video error / property detectors (category "Video"):
//  - timing            "video_frame_drop" (gap > 1.5 intervals), "video_frame_duplicate" (same timestamp),
//                      "video_pts_discontinuity" (backwards or > maxJumpSec jump)
//  - format changes    "video_resolution_change", "video_pixel_format_change", "video_sar_change", "video_scan_type_change"
//  - luma levels       "video_illegal_levels" (fraction of luma samples outside 16..235 (scaled) above threshold)
//  - letterbox/pillarbox "video_letterbox" / "video_pillarbox" (black bars > minBarPx sustained)
//  - interlace         "video_combing" (strong combing metric)
//  - decode errors     "video_decode_error" (caller supplies totals via noteDecodeErrors())
//  - flashes           "video_flash_warning" (>= 3 mean-luma swings > 20/255 within 1 s, simplified Harding test)
//  - scene cuts        "video_scene_cut" (optional info events) + counter
//  - statistics        mean luma / contrast (stddev) per second as TimeSeries (8-bit equivalent units)
class VideoErrorDetector {
 public:
  struct Options {
    double frameRate = 0.0;          // expected fps (0 = estimate from timestamps / fallback 25)
    double dropToleranceFrac = 0.5;  // gap > (1 + frac) * interval counts as dropped frame(s)
    double maxJumpSec = 10.0;        // larger jumps are reported as discontinuity instead of drops
    int subsample = 2;
    // levels
    double legalMinFrac = 16.0 / 255.0;
    double legalMaxFrac = 235.0 / 255.0;
    double maxIllegalFraction = 0.01;  // per frame
    double levelsSustainSec = 0.2;
    bool levelsCheckFullRange = false;  // when frame.colorRange == full range, skip the check unless true
    // letterbox
    double barLumaThreshold = 24.0 / 255.0;
    int minBarPx = 8;
    double barSustainSec = 1.0;
    // combing
    double combingPixelThreshold = 10.0 / 255.0;  // per-pixel comb amplitude considered combing
    double combingFraction = 0.05;                // fraction of samples that must comb
    int combingSustainFrames = 3;
    // flash
    double flashSwingFrac = 20.0 / 255.0;
    int flashCount = 3;
    double flashWindowSec = 1.0;
    // scene cut
    double sceneCutThreshold = 0.5;  // histogram difference 0..1
    bool emitSceneCuts = false;
    bool emitEvents = true;
    size_t timeSeriesMaxSamples = 100000;
  };

  struct ActivePicture {
    int left = 0, top = 0, width = 0, height = 0;  // active rectangle (pixels)
    int barTop = 0, barBottom = 0, barLeft = 0, barRight = 0;
    bool valid = false;
  };

  VideoErrorDetector();
  explicit VideoErrorDetector(const Options& opt);
  ~VideoErrorDetector();
  VideoErrorDetector(const VideoErrorDetector&) = delete;
  VideoErrorDetector& operator=(const VideoErrorDetector&) = delete;
  const Options& options() const { return opt_; }
  void setOptions(const Options& opt);
  void setEventSink(EventSink* sink, const std::string& source = std::string());
  void setFrameRate(double fps) { opt_.frameRate = fps; }

  void process(const VideoFrame& frame);
  // Supply the running decode error total (e.g. FrameSource::decodeErrors()); deltas are reported.
  void noteDecodeErrors(int64_t total);
  void finish();
  void reset();

  // counters
  int64_t framesProcessed() const { return frames_; }
  int64_t droppedFrames() const { return dropped_; }
  int64_t duplicateFrames() const { return duplicates_; }
  int64_t discontinuities() const { return discontinuities_; }
  int64_t resolutionChanges() const { return resolutionChanges_; }
  int64_t pixelFormatChanges() const { return formatChanges_; }
  int64_t sarChanges() const { return sarChanges_; }
  int64_t scanTypeChanges() const { return scanChanges_; }
  int64_t decodeErrors() const { return decodeErrors_; }
  int64_t sceneCuts() const { return sceneCuts_; }
  int64_t flashWarnings() const { return flashWarnings_; }
  int64_t illegalLevelFrames() const { return illegalFrames_; }
  double maxIllegalFraction() const { return maxIllegal_; }
  double lastIllegalFraction() const { return lastIllegal_; }
  double lastCombingFraction() const { return lastCombing_; }
  int64_t combingFrames() const { return combingFrames_; }
  const ActivePicture& activePicture() const { return active_; }
  double estimatedFrameRate() const;
  const std::vector<Segment>& illegalLevelSegments() const { return levelSegments_; }
  const std::vector<Segment>& letterboxSegments() const { return letterboxSegments_; }
  const std::vector<Segment>& pillarboxSegments() const { return pillarboxSegments_; }
  const std::vector<Segment>& combingSegments() const { return combingSegments_; }
  const TimeSeries& meanLumaSeries() const { return lumaSeries_; }   // 8-bit units, one sample per second
  const TimeSeries& contrastSeries() const { return contrastSeries_; }
  Json toJson() const;

 private:
  struct Sustain {
    bool active = false, reported = false;
    double start = -1.0;
    double measureSum = 0.0;
    int64_t frames = 0;
  };
  void sustain(Sustain& s, bool cond, double measure, double t, double frameDur, double sustainSec, std::vector<Segment>& segs,
               const char* code, Severity sev, const std::string& msg, Json details);
  void closeSustain(Sustain& s, double endSec, std::vector<Segment>& segs);
  void emitSimple(Severity sev, const char* code, const std::string& msg, double t, Json details);

  Options opt_;
  EventEmitter emitter_;
  struct Impl;
  Impl* impl_;
  int64_t frames_ = 0;
  int64_t dropped_ = 0, duplicates_ = 0, discontinuities_ = 0;
  int64_t resolutionChanges_ = 0, formatChanges_ = 0, sarChanges_ = 0, scanChanges_ = 0;
  int64_t decodeErrors_ = 0, lastDecodeTotal_ = 0;
  int64_t sceneCuts_ = 0, flashWarnings_ = 0, illegalFrames_ = 0, combingFrames_ = 0;
  double maxIllegal_ = 0.0, lastIllegal_ = 0.0, lastCombing_ = 0.0;
  ActivePicture active_;
  Sustain levels_, letterbox_, pillarbox_, combing_;
  std::vector<Segment> levelSegments_, letterboxSegments_, pillarboxSegments_, combingSegments_;
  TimeSeries lumaSeries_, contrastSeries_;
  // per second stats accumulation
  double statSecStart_ = -1.0;
  double statLumaSum_ = 0.0, statContrastSum_ = 0.0;
  int statFrames_ = 0;
  // previous frame
  bool havePrev_ = false;
  int prevW_ = 0, prevH_ = 0, prevSarN_ = 0, prevSarD_ = 0;
  PixelFormat prevFormat_ = PixelFormat::Unknown;
  bool prevInterlaced_ = false;
  double prevTime_ = -1.0;
  double prevMean_ = -1.0;
  std::vector<float> prevHist_;
  std::deque<double> swingTimes_;
  double lastFlashReport_ = -1e9;
  double lastTime_ = -1.0;
  double frameDur_ = 0.0;
};

}  // namespace qc
}  // namespace mats
