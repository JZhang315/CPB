#include "mats/qc/AspectDetector.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <deque>

#include "LumaUtil.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace qc {

namespace {

constexpr double kAspect4x3 = 4.0 / 3.0;
constexpr double kAspect14x9 = 14.0 / 9.0;
constexpr double kAspect16x9 = 16.0 / 9.0;

// Dark fraction of a row (y fixed, x in [x0, x1)) or of a column (x fixed, y in [y0, y1)).
double rowDarkFraction(const detail::LumaPlane& lp, int y, int x0, int x1, double thr) {
  if (x1 <= x0) return 0.0;
  const uint16_t* row = lp.data.data() + size_t(y) * size_t(lp.width);
  int dark = 0;
  for (int x = x0; x < x1; ++x)
    if (double(row[x]) <= thr) ++dark;
  return double(dark) / double(x1 - x0);
}

double colDarkFraction(const detail::LumaPlane& lp, int x, int y0, int y1, double thr) {
  if (y1 <= y0) return 0.0;
  int dark = 0;
  for (int y = y0; y < y1; ++y)
    if (double(lp.at(x, y)) <= thr) ++dark;
  return double(dark) / double(y1 - y0);
}

// Scans lines from an edge inwards. Fully dark lines extend the bar, partially dark lines (text, logos)
// are skipped over, the first "picture" line stops the scan. Returns the bar size in lines, ending at the
// last fully dark line.
template <typename F>
int scanBar(int maxLines, double fullFraction, double partialFraction, F darkFractionOfLine) {
  int lastDark = -1;
  for (int i = 0; i < maxLines; ++i) {
    const double f = darkFractionOfLine(i);
    if (f >= fullFraction) lastDark = i;
    else if (f < partialFraction) break;
  }
  return lastDark + 1;
}

int medianOf(std::vector<int>& v) {
  if (v.empty()) return 0;
  const size_t mid = (v.size() - 1) / 2;
  std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(mid), v.end());
  return v[mid];
}

}  // namespace

const char* activeLayoutName(ActiveLayout l) {
  switch (l) {
    case ActiveLayout::FullFrame: return "full_frame";
    case ActiveLayout::Letterbox: return "letterbox";
    case ActiveLayout::Pillarbox: return "pillarbox";
    case ActiveLayout::Windowbox: return "windowbox";
    case ActiveLayout::Unknown: break;
  }
  return "unknown";
}

const char* aspectClassName(AspectClass c) {
  switch (c) {
    case AspectClass::Ok: return "ok";
    case AspectClass::Letterboxed: return "letterboxed";
    case AspectClass::Pillarboxed: return "pillarboxed";
    case AspectClass::Windowboxed: return "windowboxed";
    case AspectClass::AspectError: return "aspect_error";
    case AspectClass::Unknown: break;
  }
  return "unknown";
}

const char* aspectErrorReasonName(AspectErrorReason r) {
  switch (r) {
    case AspectErrorReason::AfdFullFrameButBars: return "afd_full_frame_but_bars";
    case AspectErrorReason::AfdMismatch: return "afd_mismatch";
    case AspectErrorReason::UnexpectedWindowbox: return "unexpected_windowbox";
    case AspectErrorReason::LetterboxNotAllowed: return "letterbox_not_allowed";
    case AspectErrorReason::PillarboxNotAllowed: return "pillarbox_not_allowed";
    case AspectErrorReason::LetterboxNotSignalled: return "letterbox_not_signalled";
    case AspectErrorReason::PillarboxNotSignalled: return "pillarbox_not_signalled";
    case AspectErrorReason::None: break;
  }
  return "none";
}

std::string aspectRatioName(double aspect) {
  if (!(aspect > 0.0) || !std::isfinite(aspect)) return "unknown";
  struct Named {
    double value;
    const char* name;
  };
  static const Named kNames[] = {{1.0, "1:1"},     {kAspect4x3, "4:3"}, {kAspect14x9, "14:9"}, {kAspect16x9, "16:9"},
                                 {1.85, "1.85:1"}, {2.0, "2:1"},        {2.39, "2.39:1"},      {9.0 / 16.0, "9:16"}};
  const char* best = nullptr;
  double bestErr = 0.02;
  for (const auto& n : kNames) {
    const double e = std::fabs(aspect - n.value) / n.value;
    if (e <= bestErr) {
      bestErr = e;
      best = n.name;
    }
  }
  return best ? std::string(best) : strf("%.2f:1", aspect);
}

double afdActiveAspect(int afd, double codedDar) {
  switch (afd) {
    case 2: return kAspect16x9;   // box 16:9 (top)
    case 3: return kAspect14x9;   // box 14:9 (top)
    case 4: return -1.0;          // box > 16:9 (centre)
    case 8: return codedDar;      // full frame
    case 9: return kAspect4x3;    // 4:3 (centre)
    case 10: return kAspect16x9;  // 16:9 (centre)
    case 11: return kAspect14x9;  // 14:9 (centre)
    case 13: return kAspect4x3;   // 4:3 with shoot & protect 14:9
    case 14: return kAspect16x9;  // 16:9 with shoot & protect 14:9
    case 15: return kAspect16x9;  // 16:9 with shoot & protect 4:3
    default: break;
  }
  return 0.0;
}

const char* afdDescription(int afd) {
  switch (afd) {
    case 2: return "box 16:9 (top)";
    case 3: return "box 14:9 (top)";
    case 4: return "box > 16:9 (centre)";
    case 8: return "full frame";
    case 9: return "4:3 (centre)";
    case 10: return "16:9 (centre)";
    case 11: return "14:9 (centre)";
    case 13: return "4:3 (shoot & protect 14:9 centre)";
    case 14: return "16:9 (shoot & protect 14:9 centre)";
    case 15: return "16:9 (shoot & protect 4:3 centre)";
    default: break;
  }
  return afd < 0 ? "none" : "undefined";
}

Json AspectDetector::Result::toJson() const {
  Json j = Json::object();
  j["valid"] = valid;
  j["time"] = timeSec;
  j["width"] = width;
  j["height"] = height;
  j["top"] = bars.top;
  j["bottom"] = bars.bottom;
  j["left"] = bars.left;
  j["right"] = bars.right;
  j["activeLeft"] = activeLeft;
  j["activeTop"] = activeTop;
  j["activeWidth"] = activeWidth;
  j["activeHeight"] = activeHeight;
  j["codedDar"] = codedDar;
  j["codedDarName"] = aspectRatioName(codedDar);
  j["activeAspect"] = activeAspect;
  j["activeAspectName"] = aspectRatioName(activeAspect);
  j["afd"] = afd;
  if (afd >= 0) j["afdDescription"] = afdDescription(afd);
  j["layout"] = activeLayoutName(layout);
  j["classification"] = aspectClassName(classification);
  j["reason"] = aspectErrorReasonName(reason);
  j["message"] = message;
  return j;
}

Json AspectDetector::ErrorSegment::toJson() const {
  Json j = segment.toJson();
  j["reason"] = aspectErrorReasonName(reason);
  j["codedDar"] = atStart.codedDar;
  j["activeAspect"] = atStart.activeAspect;
  j["afd"] = atStart.afd;
  j["layout"] = activeLayoutName(atStart.layout);
  j["top"] = atStart.bars.top;
  j["bottom"] = atStart.bars.bottom;
  j["left"] = atStart.bars.left;
  j["right"] = atStart.bars.right;
  j["message"] = atStart.message;
  return j;
}

struct AspectDetector::Impl {
  struct Entry {
    Bars bars;
    double timeSec = 0.0;
    double frameDar = 0.0;
    SignalledFormat signalled;
  };
  detail::LumaPlane luma;
  detail::FrameClock clock;
  std::deque<Entry> hist;
  int width = 0, height = 0;
  std::vector<int> scratch;
  bool inBlackGap = false;   // currently inside a run of black frames
  bool gapEndPending = false;  // first result after a black gap not evaluated yet
  double gapStart = -1.0;
};

AspectDetector::AspectDetector(const Options& opt) : emitter_(nullptr, "", "Video"), impl_(new Impl) { setOptions(opt); }

AspectDetector::AspectDetector() : AspectDetector(Options()) {}

AspectDetector::~AspectDetector() { delete impl_; }

void AspectDetector::setOptions(const Options& opt) {
  opt_ = opt;
  if (opt_.subsample < 1) opt_.subsample = 1;
  if (opt_.smoothingFrames < 1) opt_.smoothingFrames = 1;
  opt_.maxBarFraction = std::min(0.49, std::max(0.0, opt_.maxBarFraction));
  impl_->clock.setFallbackFrameRate(opt_.fallbackFrameRate);
}

void AspectDetector::setEventSink(EventSink* sink, const std::string& source) {
  emitter_.setSink(sink);
  if (!source.empty()) emitter_.setSource(source);
}

void AspectDetector::setFrameRate(double fps) { impl_->clock.setFallbackFrameRate(fps); }

void AspectDetector::setSignalledFormat(const SignalledFormat& sf) {
  signalled_ = sf;
  if (signalled_.afd > 15) signalled_.afd = -1;
}

void AspectDetector::clearSignalledFormat() { signalled_ = SignalledFormat(); }

void AspectDetector::reset() {
  impl_->clock.reset();
  impl_->hist.clear();
  impl_->width = impl_->height = 0;
  impl_->inBlackGap = impl_->gapEndPending = false;
  impl_->gapStart = -1.0;
  result_ = Result();
  inError_ = runReported_ = false;
  runStart_ = -1.0;
  runAspectSum_ = 0.0;
  runFrames_ = 0;
  runStartResult_ = Result();
  haveStable_ = false;
  stableBars_ = Bars();
  stableLayout_ = ActiveLayout::Unknown;
  lastTime_ = -1.0;
  frames_ = blackFrames_ = areaChanges_ = 0;
  segments_.clear();
  errorSegments_.clear();
}

void AspectDetector::classify(Result& r) const {
  const double tol = opt_.aspectTolerance;
  auto near = [tol](double a, double b) { return std::fabs(a - b) <= tol * b; };
  r.afdAspect = r.afd >= 0 ? afdActiveAspect(r.afd, r.codedDar) : 0.0;
  const bool afdValid = r.afdAspect != 0.0;
  // film wider than a >= 16:9 area, letterboxed inside it (1.85:1 / 2.39:1 in 16:9)
  auto scopeInWide = [&](double area) {
    return opt_.allowScopeLetterbox && r.layout == ActiveLayout::Letterbox && area >= kAspect16x9 * (1.0 - tol) &&
           r.activeAspect > area * (1.0 + tol);
  };

  AspectErrorReason reason = AspectErrorReason::None;
  std::string why;
  if (afdValid) {
    if (r.afdAspect < 0.0) {  // AFD 4: box wider than 16:9
      const bool ok = r.activeAspect >= kAspect16x9 * (1.0 + tol) && (r.layout == ActiveLayout::Letterbox || r.layout == ActiveLayout::FullFrame);
      if (!ok) {
        reason = AspectErrorReason::AfdMismatch;
        why = strf("AFD %d (%s) but active area is %s", r.afd, afdDescription(r.afd), aspectRatioName(r.activeAspect).c_str());
      }
    } else if (near(r.afdAspect, r.codedDar)) {
      if (r.layout != ActiveLayout::FullFrame && !scopeInWide(r.afdAspect)) {
        reason = AspectErrorReason::AfdFullFrameButBars;
        why = strf("AFD %d (%s) signals full frame %s but %s bars present (active %s)", r.afd, afdDescription(r.afd),
                   aspectRatioName(r.codedDar).c_str(), activeLayoutName(r.layout), aspectRatioName(r.activeAspect).c_str());
      }
    } else if (!near(r.activeAspect, r.afdAspect) && !scopeInWide(r.afdAspect)) {
      reason = AspectErrorReason::AfdMismatch;
      why = strf("AFD %d (%s) in %s frame but active area is %s (%s)", r.afd, afdDescription(r.afd), aspectRatioName(r.codedDar).c_str(),
                 aspectRatioName(r.activeAspect).c_str(), activeLayoutName(r.layout));
    }
  }
  if (reason == AspectErrorReason::None) {
    if (r.layout == ActiveLayout::Windowbox && !opt_.allowWindowbox) {
      reason = AspectErrorReason::UnexpectedWindowbox;
      why = strf("unexpected windowbox: %s picture inside %s frame", aspectRatioName(r.activeAspect).c_str(), aspectRatioName(r.codedDar).c_str());
    } else if (r.layout == ActiveLayout::Letterbox && !opt_.allowLetterbox) {
      reason = AspectErrorReason::LetterboxNotAllowed;
      why = strf("letterbox not allowed: %s in %s frame", aspectRatioName(r.activeAspect).c_str(), aspectRatioName(r.codedDar).c_str());
    } else if (r.layout == ActiveLayout::Pillarbox && !opt_.allowPillarbox) {
      reason = AspectErrorReason::PillarboxNotAllowed;
      why = strf("pillarbox not allowed: %s in %s frame", aspectRatioName(r.activeAspect).c_str(), aspectRatioName(r.codedDar).c_str());
    } else if (!afdValid && opt_.requireAfd) {
      if (r.layout == ActiveLayout::Letterbox && !scopeInWide(r.codedDar)) {
        reason = AspectErrorReason::LetterboxNotSignalled;
        why = strf("%s letterbox in %s frame without AFD", aspectRatioName(r.activeAspect).c_str(), aspectRatioName(r.codedDar).c_str());
      } else if (r.layout == ActiveLayout::Pillarbox) {
        reason = AspectErrorReason::PillarboxNotSignalled;
        why = strf("%s pillarbox in %s frame without AFD", aspectRatioName(r.activeAspect).c_str(), aspectRatioName(r.codedDar).c_str());
      }
    }
  }
  r.reason = reason;
  if (reason != AspectErrorReason::None) {
    r.classification = AspectClass::AspectError;
    r.message = why;
    return;
  }
  switch (r.layout) {
    case ActiveLayout::FullFrame:
      r.classification = AspectClass::Ok;
      r.message = strf("full frame %s", aspectRatioName(r.codedDar).c_str());
      break;
    case ActiveLayout::Letterbox:
      r.classification = AspectClass::Letterboxed;
      r.message = strf("%s letterboxed in %s frame (bars %d/%d px)", aspectRatioName(r.activeAspect).c_str(), aspectRatioName(r.codedDar).c_str(),
                       r.bars.top, r.bars.bottom);
      break;
    case ActiveLayout::Pillarbox:
      r.classification = AspectClass::Pillarboxed;
      r.message = strf("%s pillarboxed in %s frame (bars %d/%d px)", aspectRatioName(r.activeAspect).c_str(), aspectRatioName(r.codedDar).c_str(),
                       r.bars.left, r.bars.right);
      break;
    case ActiveLayout::Windowbox:
      r.classification = AspectClass::Windowboxed;
      r.message = strf("%s windowboxed in %s frame", aspectRatioName(r.activeAspect).c_str(), aspectRatioName(r.codedDar).c_str());
      break;
    case ActiveLayout::Unknown:
      r.classification = AspectClass::Unknown;
      r.message = "unknown";
      break;
  }
}

Json AspectDetector::details(const Result& r) const {
  Json d = Json::object();
  d["codedDar"] = r.codedDar;
  d["activeAspect"] = r.activeAspect;
  d["top"] = r.bars.top;
  d["bottom"] = r.bars.bottom;
  d["left"] = r.bars.left;
  d["right"] = r.bars.right;
  d["activeWidth"] = r.activeWidth;
  d["activeHeight"] = r.activeHeight;
  d["layout"] = activeLayoutName(r.layout);
  d["afd"] = r.afd;
  d["reason"] = aspectErrorReasonName(r.reason);
  return d;
}

AspectClass AspectDetector::process(const VideoFrame& frame) {
  detail::LumaPlane& lp = impl_->luma;
  if (!detail::extractLuma(frame, opt_.subsample, &lp)) return result_.classification;
  const double t = impl_->clock.timeOf(frame);
  ++frames_;
  lastTime_ = t;
  const double thr = opt_.barLumaThreshold * double(lp.maxValue + 1) / 256.0;
  const int W = lp.width, H = lp.height;

  // fully black frames carry no information about the active area
  {
    size_t dark = 0;
    for (uint16_t v : lp.data)
      if (double(v) <= thr) ++dark;
    if (double(dark) >= opt_.blackFrameFraction * double(lp.data.size())) {
      ++blackFrames_;
      result_.blackFrame = true;
      if (!impl_->inBlackGap) {
        // a black gap separates scenes/programmes: restart smoothing; an error run that does not continue
        // after the gap ends where the gap started
        impl_->inBlackGap = true;
        impl_->gapStart = t;
        impl_->hist.clear();
      }
      return result_.classification;
    }
  }
  if (impl_->inBlackGap) {
    impl_->inBlackGap = false;
    impl_->gapEndPending = true;
  }
  if (frame.width != impl_->width || frame.height != impl_->height) {
    impl_->hist.clear();
    impl_->width = frame.width;
    impl_->height = frame.height;
  }

  // ---- raw bars (in luma samples)
  const double full = opt_.rowDarkFraction, partial = std::min(opt_.rowPartialFraction, opt_.rowDarkFraction);
  const int maxV = int(opt_.maxBarFraction * double(H)), maxH = int(opt_.maxBarFraction * double(W));
  auto scanRows = [&](int x0, int x1, int* top, int* bottom) {
    *top = scanBar(maxV, full, partial, [&](int i) { return rowDarkFraction(lp, i, x0, x1, thr); });
    *bottom = scanBar(maxV, full, partial, [&](int i) { return rowDarkFraction(lp, H - 1 - i, x0, x1, thr); });
  };
  int top = 0, bottom = 0, left = 0, right = 0;
  scanRows(0, W, &top, &bottom);
  {
    const int y0 = top, y1 = H - bottom;
    left = scanBar(maxH, full, partial, [&](int i) { return colDarkFraction(lp, i, y0, y1, thr); });
    right = scanBar(maxH, full, partial, [&](int i) { return colDarkFraction(lp, W - 1 - i, y0, y1, thr); });
  }
  if (left > 0 || right > 0) scanRows(left, W - right, &top, &bottom);  // windowbox: rows inside the pillars

  // ---- to pixels of the coded frame
  const int s = lp.stride;
  Bars raw;
  raw.top = std::min(frame.height, top * s);
  raw.bottom = bottom > 0 ? std::max(0, frame.height - (H - bottom) * s) : 0;
  raw.left = std::min(frame.width, left * s);
  raw.right = right > 0 ? std::max(0, frame.width - (W - right) * s) : 0;

  // ---- symmetry rule
  const bool topAligned = signalled_.afd == 2 || signalled_.afd == 3;  // AFD box (top): bars at the bottom only
  auto symmetrize = [&](int& a, int& b, int dim, bool allowOnlyB) {
    const int minBar = std::max(1, int(std::lround(opt_.minBarFraction * double(dim))));
    const int lo = std::min(a, b), hi = std::max(a, b);
    if (hi < minBar) {
      a = b = 0;
    } else if (lo < minBar) {
      if (allowOnlyB && b >= minBar) a = 0;
      else a = b = 0;  // single sided dark area (night sky, dark floor): not a bar
    } else {
      const int tolPx = std::max(2 * s, int(opt_.symmetryTolerance * double(hi)));
      if (std::abs(a - b) > tolPx && !allowOnlyB) a = b = lo;  // keep the common, symmetric part
    }
  };
  symmetrize(raw.top, raw.bottom, frame.height, topAligned);
  symmetrize(raw.left, raw.right, frame.width, false);

  // ---- temporal median
  const double sar = (frame.sarNum > 0 && frame.sarDen > 0) ? double(frame.sarNum) / double(frame.sarDen) : 1.0;
  {
    Impl::Entry e;
    e.bars = raw;
    e.timeSec = t;
    e.frameDar = double(frame.width) * sar / double(frame.height);
    e.signalled = signalled_;
    impl_->hist.push_back(e);
  }
  while (int(impl_->hist.size()) > opt_.smoothingFrames) impl_->hist.pop_front();
  std::vector<int>& v = impl_->scratch;
  auto median = [&](int Bars::*field) {
    v.clear();
    for (const auto& e : impl_->hist) v.push_back(e.bars.*field);
    return medianOf(v);
  };
  Result r;
  r.valid = true;
  r.width = frame.width;
  r.height = frame.height;
  r.rawBars = raw;
  r.bars.top = median(&Bars::top);
  r.bars.bottom = median(&Bars::bottom);
  r.bars.left = median(&Bars::left);
  r.bars.right = median(&Bars::right);
  // the median describes the centre of the window: time and signalling of that frame
  const int histN = int(impl_->hist.size());
  const Impl::Entry& centre = impl_->hist[size_t(std::max(0, histN - 1 - opt_.smoothingFrames / 2))];
  r.timeSec = centre.timeSec;
  r.activeLeft = r.bars.left;
  r.activeTop = r.bars.top;
  r.activeWidth = std::max(1, frame.width - r.bars.left - r.bars.right);
  r.activeHeight = std::max(1, frame.height - r.bars.top - r.bars.bottom);
  r.codedDar = centre.signalled.dar > 0.0 ? centre.signalled.dar : centre.frameDar;
  r.afd = centre.signalled.afd;
  r.activeAspect = r.codedDar * (double(r.activeWidth) / double(frame.width)) / (double(r.activeHeight) / double(frame.height));
  const bool hasV = r.bars.top > 0 || r.bars.bottom > 0;
  const bool hasH = r.bars.left > 0 || r.bars.right > 0;
  r.layout = hasV && hasH ? ActiveLayout::Windowbox : hasV ? ActiveLayout::Letterbox : hasH ? ActiveLayout::Pillarbox : ActiveLayout::FullFrame;
  classify(r);
  result_ = r;

  // ---- active area changes
  if (!haveStable_) {
    haveStable_ = true;
    stableBars_ = r.bars;
    stableLayout_ = r.layout;
  } else {
    const int tolV = std::max(2 * s, int(opt_.changeTolerance * double(frame.height)));
    const int tolH = std::max(2 * s, int(opt_.changeTolerance * double(frame.width)));
    const bool changed = r.layout != stableLayout_ || std::abs(r.bars.top - stableBars_.top) > tolV ||
                         std::abs(r.bars.bottom - stableBars_.bottom) > tolV || std::abs(r.bars.left - stableBars_.left) > tolH ||
                         std::abs(r.bars.right - stableBars_.right) > tolH;
    if (changed) {
      ++areaChanges_;
      if (opt_.emitEvents) {
        Json d = details(r);
        d["time"] = r.timeSec;
        d["previousLayout"] = activeLayoutName(stableLayout_);
        Json prev = Json::object();
        prev["top"] = stableBars_.top;
        prev["bottom"] = stableBars_.bottom;
        prev["left"] = stableBars_.left;
        prev["right"] = stableBars_.right;
        d["previous"] = prev;
        emitter_.emit(Severity::Info, "active_area_change",
                      strf("active picture area changed at %s: %s -> %s, active %dx%d (%s)", formatHms(r.timeSec).c_str(), activeLayoutName(stableLayout_),
                           activeLayoutName(r.layout), r.activeWidth, r.activeHeight, aspectRatioName(r.activeAspect).c_str()),
                      -1, int64_t(r.timeSec * 1e9), d);
      }
      stableBars_ = r.bars;
      stableLayout_ = r.layout;
    }
  }

  // ---- aspect error runs (same logic as BlackFrameDetector)
  const bool err = r.classification == AspectClass::AspectError;
  if (err && !inError_) {
    inError_ = true;
    runReported_ = false;
    runStart_ = r.timeSec;
    runAspectSum_ = 0.0;
    runFrames_ = 0;
    runStartResult_ = r;
  } else if (!err && inError_) {
    endRun(impl_->gapEndPending ? impl_->gapStart : r.timeSec);
  }
  impl_->gapEndPending = false;
  if (inError_) {
    runAspectSum_ += r.activeAspect;
    ++runFrames_;
    const double runLen = r.timeSec + impl_->clock.frameDuration() - runStart_;
    if (!runReported_ && runLen >= opt_.minDurationSec - 1e-9) {
      runReported_ = true;
      if (opt_.emitEvents) {
        Json d = details(runStartResult_);
        d["start"] = runStart_;
        emitter_.emit(Severity::Warning, "aspect_error_start", strf("aspect error starts at %s: %s", formatHms(runStart_).c_str(), runStartResult_.message.c_str()), -1,
                      int64_t(runStart_ * 1e9), d);
      }
    }
  }
  return r.classification;
}

void AspectDetector::endRun(double endSec) {
  if (!inError_) return;
  inError_ = false;
  const double dur = endSec - runStart_;
  if (dur >= opt_.minDurationSec - 1e-9 || runReported_) {
    if (!runReported_ && opt_.emitEvents) {  // long enough only when closed at the end of the stream
      Json d = details(runStartResult_);
      d["start"] = runStart_;
      emitter_.emit(Severity::Warning, "aspect_error_start", strf("aspect error starts at %s: %s", formatHms(runStart_).c_str(), runStartResult_.message.c_str()), -1,
                    int64_t(runStart_ * 1e9), d);
    }
    ErrorSegment es;
    es.segment.startSec = runStart_;
    es.segment.endSec = endSec;
    es.segment.measure = runFrames_ > 0 ? runAspectSum_ / double(runFrames_) : runStartResult_.activeAspect;
    es.reason = runStartResult_.reason;
    es.atStart = runStartResult_;
    segments_.push_back(es.segment);
    errorSegments_.push_back(es);
    if (opt_.emitEvents) {
      Json d = details(runStartResult_);
      d["start"] = es.segment.startSec;
      d["end"] = es.segment.endSec;
      d["duration"] = es.segment.durationSec();
      emitter_.emit(Severity::Info, "aspect_error_end",
                    strf("aspect error (%s) ended after %.2f s", aspectErrorReasonName(es.reason), es.segment.durationSec()), -1, int64_t(endSec * 1e9), d);
    }
  }
  runReported_ = false;
  runStart_ = -1.0;
  runFrames_ = 0;
  runAspectSum_ = 0.0;
}

void AspectDetector::finish() {
  if (!inError_ || lastTime_ < 0.0) return;
  endRun(impl_->inBlackGap ? impl_->gapStart : lastTime_ + impl_->clock.frameDuration());
}

double AspectDetector::totalErrorSec() const {
  double s = 0.0;
  for (const auto& seg : segments_) s += seg.durationSec();
  return s;
}

Json AspectDetector::toJson() const {
  Json j = Json::object();
  j["frames"] = static_cast<long long>(frames_);
  j["blackFramesSkipped"] = static_cast<long long>(blackFrames_);
  j["activeAreaChanges"] = static_cast<long long>(areaChanges_);
  j["totalErrorSec"] = totalErrorSec();
  j["last"] = result_.toJson();
  Json segs = Json::array();
  for (const auto& e : errorSegments_) segs.push_back(e.toJson());
  j["segments"] = segs;
  if (inError_) {
    Json cur = Json::object();
    cur["start"] = runStart_;
    cur["reason"] = aspectErrorReasonName(runStartResult_.reason);
    cur["open"] = true;
    j["current"] = cur;
  }
  if (signalled_.dar > 0.0 || signalled_.afd >= 0) {
    Json sf = Json::object();
    sf["dar"] = signalled_.dar;
    sf["afd"] = signalled_.afd;
    j["signalled"] = sf;
  }
  return j;
}

}  // namespace qc
}  // namespace mats
