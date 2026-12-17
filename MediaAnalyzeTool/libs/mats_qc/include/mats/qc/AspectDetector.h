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

// Layout of the active picture inside the coded frame.
enum class ActiveLayout {
  Unknown = 0,  // nothing analysed yet (or only black frames)
  FullFrame,    // no bars
  Letterbox,    // top + bottom bars
  Pillarbox,    // left + right bars
  Windowbox,    // bars on all four sides ("postage stamp")
};

// Overall classification of the frame / current state.
enum class AspectClass {
  Unknown = 0,
  Ok,           // full frame, consistent with the signalled format
  Letterboxed,  // letterbox, acceptable (e.g. 16:9 in 4:3, or 2.39:1 film in 16:9)
  Pillarboxed,  // pillarbox, acceptable (e.g. 4:3 in 16:9)
  Windowboxed,  // windowbox, acceptable (only when Options::allowWindowbox)
  AspectError,  // mismatch between picture and signalling / profile policy (see AspectErrorReason)
};

enum class AspectErrorReason {
  None = 0,
  AfdFullFrameButBars,    // AFD signals the full coded frame (or an aspect equal to the coded DAR) but bars are present
  AfdMismatch,            // AFD signals a boxed format whose aspect differs from the measured active area
  UnexpectedWindowbox,    // windowbox while Options::allowWindowbox == false
  LetterboxNotAllowed,    // letterbox while Options::allowLetterbox == false
  PillarboxNotAllowed,    // pillarbox while Options::allowPillarbox == false
  LetterboxNotSignalled,  // letterbox without AFD while Options::requireAfd (e.g. 16:9 letterbox in a 4:3 frame, no AFD)
  PillarboxNotSignalled,  // pillarbox without AFD while Options::requireAfd
};

const char* activeLayoutName(ActiveLayout l);          // "unknown", "full_frame", "letterbox", "pillarbox", "windowbox"
const char* aspectClassName(AspectClass c);            // "unknown", "ok", "letterboxed", "pillarboxed", "windowboxed", "aspect_error"
const char* aspectErrorReasonName(AspectErrorReason r);  // "none", "afd_full_frame_but_bars", "afd_mismatch", ...
// Nominal name of an aspect ratio: "4:3", "14:9", "16:9", "1.85:1", "2.39:1" (within 2 %), else "1.67:1".
std::string aspectRatioName(double aspect);
// Active image aspect described by an AFD code (ETSI TS 101 154 Annex B / SMPTE ST 2016-1 active_format, 4 bits)
// for a coded frame with display aspect `codedDar`:
//   8 -> codedDar (full frame), 9/13 -> 4:3, 10/14/15 -> 16:9, 11 -> 14:9, 2 -> 16:9 (top), 3 -> 14:9 (top),
//   4 -> wider than 16:9 (returns -1.0). Reserved/undefined codes (0, 1, 5, 6, 7, 12) and out-of-range values return 0.0.
double afdActiveAspect(int afd, double codedDar);
const char* afdDescription(int afd);  // "16:9 (centre)", "full frame", ... ("undefined" for reserved codes)

// Detects the active picture area (letterbox / pillarbox / windowbox bars), derives the active-area aspect
// ratio and checks it against the coded display aspect ratio and the signalled AFD.
//
// Bar detection: rows/columns are scanned from each edge inwards. A row is "dark" when at least
// `rowDarkFraction` of its luma samples are <= `barLumaThreshold` (8-bit scale, Y<=32 by default,
// scaled to the frame bit depth). Rows with at least `rowPartialFraction` dark samples (subtitles, logos,
// burnt-in captions in the bar) do not stop the scan, but the bar always ends at the last fully dark row.
// Bars must be symmetric (top/bottom, left/right) within `symmetryTolerance`; asymmetric bars are reduced
// to their common (symmetric) part, single-sided dark areas (night sky, dark floor) are ignored.
// Per-side medians over `smoothingFrames` analysed frames suppress short dark scenes. Fully black frames
// are skipped (they neither start nor end a run).
//
// Pixels cannot reveal anamorphic stretching (e.g. 4:3 content stretched to a 16:9 coded frame without
// pillarbox); that case is not detected.
//
// Events (category "Video"):
//   "aspect_error_start" (Warning) when an aspect error lasted `minDurationSec`
//   "aspect_error_end"   (Info) when it ends (only if the start was reported)
//   "active_area_change" (Info) when the (smoothed) active area / layout changes
// Details: codedDar, activeAspect, top, bottom, left, right (px), activeWidth, activeHeight, layout, afd, reason.
class AspectDetector {
 public:
  struct Options {
    double barLumaThreshold = 32.0;    // luma <= threshold (8-bit scale, scaled by 2^(bitDepth-8)) counts as bar black
    double rowDarkFraction = 0.95;     // a row/column is a bar row when this fraction of its samples is dark
    double rowPartialFraction = 0.60;  // rows with at least this dark fraction (text/logo in the bar) don't end the scan
    double minBarFraction = 0.02;      // bars thinner than this fraction of the frame dimension are ignored
    double maxBarFraction = 0.40;      // bars are searched up to this fraction of the dimension per side
    double symmetryTolerance = 0.25;   // |a - b| <= max(2 * subsample px, tolerance * max(a, b))
    double blackFrameFraction = 0.98;  // frames with this fraction of dark samples are skipped as black
    int smoothingFrames = 15;          // per-side median window (>= 1)
    int subsample = 2;                 // analyse every n-th pixel (>= 1); bar sizes are quantised to n px
    double aspectTolerance = 0.05;     // relative tolerance for aspect ratio comparisons
    double minDurationSec = 2.0;       // aspect errors shorter than this are not reported
    double changeTolerance = 0.01;     // active-area changes below max(2 * subsample px, fraction * dimension) are ignored
    bool allowLetterbox = true;        // letterbox (unless AFD contradicts it) is acceptable
    bool allowPillarbox = true;        // pillarbox (unless AFD contradicts it) is acceptable
    bool allowWindowbox = false;       // windowbox is an error unless allowed
    bool allowScopeLetterbox = true;   // letterbox wider than a >= 16:9 signalled area (1.85/2.39 film) is never an AFD error
    bool requireAfd = false;           // letterbox/pillarbox must be described by a valid AFD code
    double fallbackFrameRate = 25.0;
    bool emitEvents = true;
  };

  // Signalled picture format (not carried by mats::VideoFrame). Supplied by the caller from the
  // elementary stream (MPEG-2 sequence header aspect_ratio_information, AVC/HEVC VUI) and from AFD
  // (ETSI TS 101 154 user data / SMPTE ST 2016-3 ANC).
  struct SignalledFormat {
    double dar = 0.0;  // signalled display aspect ratio of the coded frame; <= 0: derive from width/height * SAR
    int afd = -1;      // active_format 0..15; -1 = no AFD present
  };

  struct Bars {
    int top = 0, bottom = 0, left = 0, right = 0;  // pixels of the coded frame
    bool operator==(const Bars& o) const { return top == o.top && bottom == o.bottom && left == o.left && right == o.right; }
    bool operator!=(const Bars& o) const { return !(*this == o); }
  };

  struct Result {
    bool valid = false;       // at least one non-black frame analysed
    bool blackFrame = false;  // last processed frame was black and skipped
    double timeSec = -1.0;    // time the smoothed result refers to (centre of the median window)
    int width = 0, height = 0;
    Bars rawBars;             // bars of the last analysed frame (after the symmetry rule)
    Bars bars;                // smoothed bars (median over smoothingFrames)
    int activeLeft = 0, activeTop = 0, activeWidth = 0, activeHeight = 0;
    double codedDar = 0.0;    // signalled DAR, else width/height * SAR
    double activeAspect = 0.0;
    int afd = -1;
    double afdAspect = 0.0;   // aspect described by the AFD (see afdActiveAspect)
    ActiveLayout layout = ActiveLayout::Unknown;
    AspectClass classification = AspectClass::Unknown;
    AspectErrorReason reason = AspectErrorReason::None;
    std::string message;      // human readable description of the classification
    Json toJson() const;
  };

  // A completed (or open, see toJson()) aspect error run.
  struct ErrorSegment {
    Segment segment;  // measure = mean active aspect
    AspectErrorReason reason = AspectErrorReason::None;  // reason at the start of the run
    Result atStart;   // result when the run started
    Json toJson() const;
  };

  AspectDetector();
  explicit AspectDetector(const Options& opt);
  ~AspectDetector();
  AspectDetector(const AspectDetector&) = delete;
  AspectDetector& operator=(const AspectDetector&) = delete;

  const Options& options() const { return opt_; }
  void setOptions(const Options& opt);
  void setEventSink(EventSink* sink, const std::string& source = std::string());
  void setFrameRate(double fps);  // improves timing when frames lack timestamps

  // Signalled DAR / AFD; applies to the following frames until changed. clearSignalledFormat() = none.
  void setSignalledFormat(const SignalledFormat& sf);
  void clearSignalledFormat();
  const SignalledFormat& signalledFormat() const { return signalled_; }

  // Feed frames in presentation order. Returns the classification of the current (smoothed) state.
  AspectClass process(const VideoFrame& frame);
  // Close an open error run at the end of the stream.
  void finish();
  void reset();

  const Result& lastResult() const { return result_; }
  bool inError() const { return inError_; }
  // Completed aspect error runs that reached minDurationSec.
  const std::vector<Segment>& segments() const { return segments_; }
  const std::vector<ErrorSegment>& errorSegments() const { return errorSegments_; }
  int64_t framesProcessed() const { return frames_; }
  int64_t blackFramesSkipped() const { return blackFrames_; }
  int64_t activeAreaChanges() const { return areaChanges_; }
  double totalErrorSec() const;
  Json toJson() const;

 private:
  struct Impl;
  void classify(Result& r) const;
  void endRun(double endSec);
  Json details(const Result& r) const;

  Options opt_;
  EventEmitter emitter_;
  Impl* impl_;
  SignalledFormat signalled_;
  Result result_;
  bool inError_ = false;
  bool runReported_ = false;
  double runStart_ = -1.0;
  double runAspectSum_ = 0.0;
  int64_t runFrames_ = 0;
  Result runStartResult_;
  bool haveStable_ = false;
  Bars stableBars_;
  ActiveLayout stableLayout_ = ActiveLayout::Unknown;
  double lastTime_ = -1.0;
  int64_t frames_ = 0;
  int64_t blackFrames_ = 0;
  int64_t areaChanges_ = 0;
  std::vector<Segment> segments_;
  std::vector<ErrorSegment> errorSegments_;
};

}  // namespace qc
}  // namespace mats
