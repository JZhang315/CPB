#include "mats/qc/FreezeFrameDetector.h"

#include <algorithm>
#include <cmath>

#include "LumaUtil.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace qc {

struct FreezeFrameDetector::Impl {
  detail::LumaPlane luma;
  detail::FrameClock clock;
  std::vector<float> prevGrid;  // block averaged grid of previous frame (normalised 0..1)
  std::vector<float> curGrid;
  int prevW = 0, prevH = 0;
  int prevFrameW = 0, prevFrameH = 0;
  PixelFormat prevFormat = PixelFormat::Unknown;
  bool havePrev = false;

  // Builds the block averaged grid; returns grid dims.
  void buildGrid(const detail::LumaPlane& lp, int block, std::vector<float>* out, int* gw, int* gh) {
    if (block < 1) block = 1;
    const int w = lp.width / block, h = lp.height / block;
    *gw = std::max(1, w);
    *gh = std::max(1, h);
    out->assign(size_t(*gw) * size_t(*gh), 0.0f);
    const float inv = 1.0f / (float(block) * float(block) * float(lp.maxValue));
    if (w < 1 || h < 1) {  // tiny picture: a single cell = mean of everything
      double s = 0.0;
      for (uint16_t v : lp.data) s += v;
      (*out)[0] = float(lp.normalize(s / double(lp.data.size())));
      return;
    }
    for (int gy = 0; gy < h; ++gy) {
      for (int gx = 0; gx < w; ++gx) {
        uint32_t sum = 0;
        for (int by = 0; by < block; ++by) {
          const uint16_t* row = lp.data.data() + size_t(gy * block + by) * size_t(lp.width) + size_t(gx * block);
          for (int bx = 0; bx < block; ++bx) sum += row[bx];
        }
        (*out)[size_t(gy) * size_t(w) + size_t(gx)] = float(sum) * inv;
      }
    }
  }
};

FreezeFrameDetector::FreezeFrameDetector(const Options& opt) : opt_(opt), emitter_(nullptr, "", "Video"), impl_(new Impl) {
  if (opt_.subsample < 1) opt_.subsample = 1;
  if (opt_.blockAverage < 1) opt_.blockAverage = 1;
  impl_->clock.setFallbackFrameRate(opt_.fallbackFrameRate);
}

FreezeFrameDetector::FreezeFrameDetector() : FreezeFrameDetector(Options()) {}

FreezeFrameDetector::~FreezeFrameDetector() { delete impl_; }

void FreezeFrameDetector::setOptions(const Options& opt) {
  opt_ = opt;
  if (opt_.subsample < 1) opt_.subsample = 1;
  if (opt_.blockAverage < 1) opt_.blockAverage = 1;
  impl_->clock.setFallbackFrameRate(opt_.fallbackFrameRate);
}

void FreezeFrameDetector::setEventSink(EventSink* sink, const std::string& source) {
  emitter_.setSink(sink);
  if (!source.empty()) emitter_.setSource(source);
}

void FreezeFrameDetector::setFrameRate(double fps) { impl_->clock.setFallbackFrameRate(fps); }

void FreezeFrameDetector::reset() {
  impl_->clock.reset();
  impl_->havePrev = false;
  impl_->prevGrid.clear();
  inFreeze_ = false;
  runReported_ = false;
  runStart_ = -1.0;
  runMadSum_ = 0.0;
  runFrames_ = 0;
  lastMad_ = -1.0;
  lastTime_ = prevTime_ = -1.0;
  frames_ = frozenFrames_ = 0;
  segments_.clear();
}

bool FreezeFrameDetector::process(const VideoFrame& frame) {
  if (!detail::extractLuma(frame, opt_.subsample, &impl_->luma)) return false;
  const double t = impl_->clock.timeOf(frame);
  ++frames_;
  const detail::LumaPlane& lp = impl_->luma;

  bool isBlack = false;
  if (opt_.ignoreBlackFrames) {
    detail::LumaStats st = detail::lumaStats(lp, opt_.blackLumaThreshold * double(lp.maxValue));
    isBlack = st.darkFraction >= opt_.blackDarkFraction;
  }

  int gw = 0, gh = 0;
  impl_->buildGrid(lp, opt_.blockAverage, &impl_->curGrid, &gw, &gh);

  bool comparable = impl_->havePrev && impl_->prevW == gw && impl_->prevH == gh && impl_->prevFrameW == frame.width &&
                    impl_->prevFrameH == frame.height && impl_->prevFormat == frame.format;
  bool frozen = false;
  if (comparable) {
    double acc = 0.0;
    const size_t n = impl_->curGrid.size();
    for (size_t i = 0; i < n; ++i) acc += std::fabs(double(impl_->curGrid[i]) - double(impl_->prevGrid[i]));
    lastMad_ = n ? acc / double(n) : 0.0;
    frozen = lastMad_ < opt_.madThreshold && !isBlack;
  } else {
    lastMad_ = -1.0;  // resolution / format change or first frame: no comparison
  }

  if (frozen) {
    ++frozenFrames_;
    if (!inFreeze_) {
      inFreeze_ = true;
      runReported_ = false;
      // the run started with the previous (identical) frame
      runStart_ = prevTime_ >= 0.0 ? prevTime_ : t;
      runMadSum_ = 0.0;
      runFrames_ = 0;
    }
    runMadSum_ += lastMad_;
    ++runFrames_;
    const double runLen = t + impl_->clock.frameDuration() - runStart_;
    if (!runReported_ && runLen >= opt_.minDurationSec - 1e-9) {
      runReported_ = true;
      if (opt_.emitEvents) {
        Json d = Json::object();
        d["start"] = runStart_;
        d["mad"] = lastMad_;
        emitter_.emit(Severity::Warning, "freeze_frame_start", strf("frozen picture starts at %s", formatHms(runStart_).c_str()), -1,
                      int64_t(runStart_ * 1e9), d);
      }
    }
  } else if (inFreeze_) {
    endRun(t);
  }

  std::swap(impl_->prevGrid, impl_->curGrid);
  impl_->prevW = gw;
  impl_->prevH = gh;
  impl_->prevFrameW = frame.width;
  impl_->prevFrameH = frame.height;
  impl_->prevFormat = frame.format;
  impl_->havePrev = true;
  prevTime_ = t;
  lastTime_ = t;
  return frozen;
}

void FreezeFrameDetector::endRun(double endSec) {
  if (!inFreeze_) return;
  inFreeze_ = false;
  const double dur = endSec - runStart_;
  if (dur >= opt_.minDurationSec - 1e-9 || runReported_) {
    Segment s;
    s.startSec = runStart_;
    s.endSec = endSec;
    s.measure = runFrames_ > 0 ? runMadSum_ / double(runFrames_) : 0.0;
    segments_.push_back(s);
    if (opt_.emitEvents) {
      Json d = Json::object();
      d["start"] = s.startSec;
      d["end"] = s.endSec;
      d["duration"] = s.durationSec();
      d["mad"] = s.measure;
      emitter_.emit(Severity::Info, "freeze_frame_end", strf("frozen picture ended after %.2f s", s.durationSec()), -1,
                    int64_t(endSec * 1e9), d);
    }
  }
  runReported_ = false;
  runStart_ = -1.0;
  runFrames_ = 0;
  runMadSum_ = 0.0;
}

void FreezeFrameDetector::finish() {
  if (inFreeze_ && lastTime_ >= 0.0) endRun(lastTime_ + impl_->clock.frameDuration());
}

double FreezeFrameDetector::totalFrozenSec() const {
  double s = 0.0;
  for (const auto& seg : segments_) s += seg.durationSec();
  return s;
}

Json FreezeFrameDetector::toJson() const {
  Json j = Json::object();
  j["frames"] = static_cast<long long>(frames_);
  j["frozenFrames"] = static_cast<long long>(frozenFrames_);
  j["totalFrozenSec"] = totalFrozenSec();
  j["segments"] = segmentsToJson(segments_);
  if (inFreeze_) {
    Json cur = Json::object();
    cur["start"] = runStart_;
    cur["open"] = true;
    j["current"] = cur;
  }
  return j;
}

}  // namespace qc
}  // namespace mats
