#include "mats/qc/BlackFrameDetector.h"

#include <algorithm>

#include "LumaUtil.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace qc {

struct BlackFrameDetector::Impl {
  detail::LumaPlane luma;
  detail::FrameClock clock;
};

BlackFrameDetector::BlackFrameDetector(const Options& opt) : opt_(opt), emitter_(nullptr, "", "Video"), impl_(new Impl) {
  impl_->clock.setFallbackFrameRate(opt_.fallbackFrameRate);
  if (opt_.subsample < 1) opt_.subsample = 1;
}

BlackFrameDetector::BlackFrameDetector() : BlackFrameDetector(Options()) {}

BlackFrameDetector::~BlackFrameDetector() { delete impl_; }

void BlackFrameDetector::setOptions(const Options& opt) {
  opt_ = opt;
  if (opt_.subsample < 1) opt_.subsample = 1;
  impl_->clock.setFallbackFrameRate(opt_.fallbackFrameRate);
}

void BlackFrameDetector::setEventSink(EventSink* sink, const std::string& source) {
  emitter_.setSink(sink);
  if (!source.empty()) emitter_.setSource(source);
}

void BlackFrameDetector::setFrameRate(double fps) { impl_->clock.setFallbackFrameRate(fps); }

void BlackFrameDetector::reset() {
  impl_->clock.reset();
  inBlack_ = false;
  runReported_ = false;
  runStart_ = -1.0;
  runDarkSum_ = 0.0;
  runFrames_ = 0;
  lastDark_ = lastMean_ = 0.0;
  lastTime_ = -1.0;
  frames_ = blackFrames_ = 0;
  segments_.clear();
}

bool BlackFrameDetector::process(const VideoFrame& frame) {
  if (!detail::extractLuma(frame, opt_.subsample, &impl_->luma)) return false;
  const double t = impl_->clock.timeOf(frame);
  ++frames_;
  const detail::LumaPlane& lp = impl_->luma;
  const double thr = opt_.lumaThreshold * double(lp.maxValue);
  detail::LumaStats st = detail::lumaStats(lp, thr);
  lastDark_ = st.darkFraction;
  lastMean_ = lp.normalize(st.mean);
  const bool black = st.darkFraction >= opt_.minDarkFraction;
  if (black) ++blackFrames_;

  if (black && !inBlack_) {
    inBlack_ = true;
    runReported_ = false;
    runStart_ = t;
    runDarkSum_ = 0.0;
    runFrames_ = 0;
  } else if (!black && inBlack_) {
    endRun(t);
  }
  if (inBlack_) {
    runDarkSum_ += st.darkFraction;
    ++runFrames_;
    // report start as soon as the run is long enough (end of this frame counts)
    const double runLen = t + impl_->clock.frameDuration() - runStart_;
    if (!runReported_ && runLen >= opt_.minDurationSec - 1e-9) {
      runReported_ = true;
      if (opt_.emitEvents) {
        Json d = Json::object();
        d["start"] = runStart_;
        d["darkFraction"] = st.darkFraction;
        emitter_.emit(Severity::Warning, "black_frame_start", strf("black picture starts at %s", formatHms(runStart_).c_str()), -1,
                      int64_t(runStart_ * 1e9), d);
      }
    }
  }
  lastTime_ = t;
  return black;
}

void BlackFrameDetector::endRun(double endSec) {
  if (!inBlack_) return;
  inBlack_ = false;
  const double dur = endSec - runStart_;
  if (dur >= opt_.minDurationSec - 1e-9 || runReported_) {
    Segment s;
    s.startSec = runStart_;
    s.endSec = endSec;
    s.measure = runFrames_ > 0 ? runDarkSum_ / double(runFrames_) : 0.0;
    segments_.push_back(s);
    if (opt_.emitEvents) {
      Json d = Json::object();
      d["start"] = s.startSec;
      d["end"] = s.endSec;
      d["duration"] = s.durationSec();
      d["darkFraction"] = s.measure;
      emitter_.emit(Severity::Info, "black_frame_end", strf("black picture ended after %.2f s", s.durationSec()), -1,
                    int64_t(endSec * 1e9), d);
    }
  }
  runReported_ = false;
  runStart_ = -1.0;
  runFrames_ = 0;
  runDarkSum_ = 0.0;
}

void BlackFrameDetector::finish() {
  if (inBlack_ && lastTime_ >= 0.0) endRun(lastTime_ + impl_->clock.frameDuration());
}

double BlackFrameDetector::totalBlackSec() const {
  double s = 0.0;
  for (const auto& seg : segments_) s += seg.durationSec();
  return s;
}

Json BlackFrameDetector::toJson() const {
  Json j = Json::object();
  j["frames"] = static_cast<long long>(frames_);
  j["blackFrames"] = static_cast<long long>(blackFrames_);
  j["totalBlackSec"] = totalBlackSec();
  j["segments"] = segmentsToJson(segments_);
  if (inBlack_) {
    Json cur = Json::object();
    cur["start"] = runStart_;
    cur["open"] = true;
    j["current"] = cur;
  }
  return j;
}

}  // namespace qc
}  // namespace mats
