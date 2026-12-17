#include "mats/qc/VideoErrorDetector.h"

#include <algorithm>
#include <cmath>

#include "LumaUtil.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace qc {

struct VideoErrorDetector::Impl {
  detail::LumaPlane luma;
  detail::FrameClock clock;
  std::vector<float> hist;
};

VideoErrorDetector::VideoErrorDetector() : VideoErrorDetector(Options()) {}

VideoErrorDetector::VideoErrorDetector(const Options& opt)
    : opt_(opt), emitter_(nullptr, "", "Video"), impl_(new Impl), lumaSeries_(opt.timeSeriesMaxSamples), contrastSeries_(opt.timeSeriesMaxSamples) {
  if (opt_.subsample < 1) opt_.subsample = 1;
  if (opt_.frameRate > 0) impl_->clock.setFallbackFrameRate(opt_.frameRate);
}

void VideoErrorDetector::setOptions(const Options& opt) {
  opt_ = opt;
  if (opt_.subsample < 1) opt_.subsample = 1;
  if (opt_.frameRate > 0) impl_->clock.setFallbackFrameRate(opt_.frameRate);
}

void VideoErrorDetector::setEventSink(EventSink* sink, const std::string& source) {
  emitter_.setSink(sink);
  if (!source.empty()) emitter_.setSource(source);
}

VideoErrorDetector::~VideoErrorDetector() { delete impl_; }

void VideoErrorDetector::reset() {
  impl_->clock.reset();
  impl_->hist.clear();
  frames_ = dropped_ = duplicates_ = discontinuities_ = 0;
  resolutionChanges_ = formatChanges_ = sarChanges_ = scanChanges_ = 0;
  decodeErrors_ = lastDecodeTotal_ = 0;
  sceneCuts_ = flashWarnings_ = illegalFrames_ = combingFrames_ = 0;
  maxIllegal_ = lastIllegal_ = lastCombing_ = 0.0;
  active_ = ActivePicture();
  levels_ = letterbox_ = pillarbox_ = combing_ = Sustain();
  levelSegments_.clear();
  letterboxSegments_.clear();
  pillarboxSegments_.clear();
  combingSegments_.clear();
  lumaSeries_.clear();
  contrastSeries_.clear();
  statSecStart_ = -1.0;
  statLumaSum_ = statContrastSum_ = 0.0;
  statFrames_ = 0;
  havePrev_ = false;
  prevW_ = prevH_ = prevSarN_ = prevSarD_ = 0;
  prevFormat_ = PixelFormat::Unknown;
  prevInterlaced_ = false;
  prevTime_ = prevMean_ = -1.0;
  prevHist_.clear();
  swingTimes_.clear();
  lastFlashReport_ = -1e9;
  lastTime_ = -1.0;
  frameDur_ = 0.0;
}

double VideoErrorDetector::estimatedFrameRate() const {
  if (opt_.frameRate > 0) return opt_.frameRate;
  const double d = impl_->clock.frameDuration();
  return d > 0 ? 1.0 / d : 0.0;
}

void VideoErrorDetector::emitSimple(Severity sev, const char* code, const std::string& msg, double t, Json details) {
  if (!opt_.emitEvents) return;
  emitter_.emit(sev, code, msg, -1, int64_t(t * 1e9), std::move(details));
}

void VideoErrorDetector::sustain(Sustain& s, bool cond, double measure, double t, double frameDur, double sustainSec,
                                 std::vector<Segment>& segs, const char* code, Severity sev, const std::string& msg, Json details) {
  if (cond) {
    if (!s.active) {
      s.active = true;
      s.reported = false;
      s.start = t;
      s.measureSum = 0.0;
      s.frames = 0;
    }
    s.measureSum += measure;
    ++s.frames;
    if (!s.reported && t + frameDur - s.start >= sustainSec - 1e-9) {
      s.reported = true;
      details["start"] = s.start;
      details["measure"] = measure;
      emitSimple(sev, code, msg, s.start, details);
    }
  } else if (s.active) {
    closeSustain(s, t, segs);
  }
}

void VideoErrorDetector::closeSustain(Sustain& s, double endSec, std::vector<Segment>& segs) {
  if (!s.active) return;
  s.active = false;
  if (s.reported) {
    Segment seg;
    seg.startSec = s.start;
    seg.endSec = endSec;
    seg.measure = s.frames > 0 ? s.measureSum / double(s.frames) : 0.0;
    segs.push_back(seg);
  }
  s.reported = false;
}

void VideoErrorDetector::process(const VideoFrame& frame) {
  if (!detail::extractLuma(frame, opt_.subsample, &impl_->luma)) return;
  const double t = impl_->clock.timeOf(frame);
  const double expected = opt_.frameRate > 0 ? 1.0 / opt_.frameRate : impl_->clock.frameDuration();
  frameDur_ = expected;
  ++frames_;
  const detail::LumaPlane& lp = impl_->luma;
  const double maxV = double(lp.maxValue);

  // ---- timing
  if (havePrev_ && prevTime_ >= 0.0) {
    const double dt = t - prevTime_;
    if (dt < -1e-6 || dt > opt_.maxJumpSec) {
      ++discontinuities_;
      Json d = Json::object();
      d["previous"] = prevTime_;
      d["current"] = t;
      d["deltaSec"] = dt;
      emitSimple(Severity::Warning, "video_pts_discontinuity", strf("video timestamp discontinuity (%.3f s -> %.3f s)", prevTime_, t), t, d);
    } else if (dt <= expected * 0.1) {
      ++duplicates_;
      Json d = Json::object();
      d["time"] = t;
      emitSimple(Severity::Warning, "video_frame_duplicate", strf("duplicate frame timestamp at %s", formatHms(t).c_str()), t, d);
    } else if (dt > expected * (1.0 + opt_.dropToleranceFrac)) {
      const int64_t n = std::max<int64_t>(1, int64_t(std::llround(dt / expected)) - 1);
      dropped_ += n;
      Json d = Json::object();
      d["count"] = static_cast<long long>(n);
      d["gapSec"] = dt;
      d["expectedSec"] = expected;
      emitSimple(Severity::Warning, "video_frame_drop", strf("%lld frame(s) missing at %s (gap %.1f ms)", static_cast<long long>(n),
                                                            formatHms(t).c_str(), dt * 1000.0),
                 t, d);
    }
  }

  // ---- format changes
  if (havePrev_) {
    if (frame.width != prevW_ || frame.height != prevH_) {
      ++resolutionChanges_;
      Json d = Json::object();
      d["from"] = strf("%dx%d", prevW_, prevH_);
      d["to"] = strf("%dx%d", frame.width, frame.height);
      emitSimple(Severity::Warning, "video_resolution_change", strf("resolution changed %dx%d -> %dx%d", prevW_, prevH_, frame.width, frame.height), t, d);
    }
    if (frame.format != prevFormat_) {
      ++formatChanges_;
      Json d = Json::object();
      d["from"] = pixelFormatInfo(prevFormat_).name;
      d["to"] = pixelFormatInfo(frame.format).name;
      emitSimple(Severity::Warning, "video_pixel_format_change",
                 strf("pixel format changed %s -> %s", pixelFormatInfo(prevFormat_).name, pixelFormatInfo(frame.format).name), t, d);
    }
    if (frame.sarNum != prevSarN_ || frame.sarDen != prevSarD_) {
      ++sarChanges_;
      Json d = Json::object();
      d["from"] = strf("%d:%d", prevSarN_, prevSarD_);
      d["to"] = strf("%d:%d", frame.sarNum, frame.sarDen);
      emitSimple(Severity::Warning, "video_sar_change", strf("sample aspect ratio changed %d:%d -> %d:%d", prevSarN_, prevSarD_, frame.sarNum, frame.sarDen), t, d);
    }
    if (frame.interlaced != prevInterlaced_) {
      ++scanChanges_;
      Json d = Json::object();
      d["interlaced"] = frame.interlaced;
      emitSimple(Severity::Info, "video_scan_type_change", frame.interlaced ? "scan type changed to interlaced" : "scan type changed to progressive", t, d);
    }
  }

  // ---- statistics + levels + histogram in one pass
  const size_t n = lp.data.size();
  const double lo = opt_.legalMinFrac * maxV, hi = opt_.legalMaxFrac * maxV;
  double sum = 0.0, sumSq = 0.0;
  size_t illegal = 0;
  std::vector<float>& hist = impl_->hist;
  hist.assign(64, 0.0f);
  const int shift = std::max(0, lp.bitDepth - 6);
  for (size_t i = 0; i < n; ++i) {
    const double v = lp.data[i];
    sum += v;
    sumSq += v * v;
    if (v < lo || v > hi) ++illegal;
    hist[size_t(std::min(63, int(lp.data[i] >> shift)))] += 1.0f;
  }
  const double mean = sum / double(n);
  const double var = std::max(0.0, sumSq / double(n) - mean * mean);
  const double stddev = std::sqrt(var);
  const double mean8 = mean * 255.0 / maxV, contrast8 = stddev * 255.0 / maxV;
  for (float& h : hist) h /= float(n);

  // per-second stats
  if (statSecStart_ < 0.0) statSecStart_ = std::floor(t);
  if (t >= statSecStart_ + 1.0 && statFrames_ > 0) {
    lumaSeries_.push(statSecStart_, statLumaSum_ / statFrames_);
    contrastSeries_.push(statSecStart_, statContrastSum_ / statFrames_);
    statLumaSum_ = statContrastSum_ = 0.0;
    statFrames_ = 0;
    statSecStart_ = std::floor(t);
  }
  statLumaSum_ += mean8;
  statContrastSum_ += contrast8;
  ++statFrames_;

  // illegal levels (limited range content only unless requested)
  const bool fullRange = frame.colorRange == 2;
  lastIllegal_ = double(illegal) / double(n);
  if (!fullRange || opt_.levelsCheckFullRange) {
    maxIllegal_ = std::max(maxIllegal_, lastIllegal_);
    const bool bad = lastIllegal_ > opt_.maxIllegalFraction;
    if (bad) ++illegalFrames_;
    Json d = Json::object();
    d["fraction"] = lastIllegal_;
    sustain(levels_, bad, lastIllegal_, t, expected, opt_.levelsSustainSec, levelSegments_, "video_illegal_levels", Severity::Warning,
            strf("%.1f%% of luma samples outside the legal range at %s", lastIllegal_ * 100.0, formatHms(t).c_str()), d);
  }

  // ---- scene cuts / flash
  if (havePrev_ && prevHist_.size() == hist.size() && prevW_ == frame.width && prevH_ == frame.height) {
    double diff = 0.0;
    for (size_t i = 0; i < hist.size(); ++i) diff += std::fabs(double(hist[i]) - double(prevHist_[i]));
    diff *= 0.5;
    if (diff > opt_.sceneCutThreshold) {
      ++sceneCuts_;
      if (opt_.emitSceneCuts) {
        Json d = Json::object();
        d["histogramDiff"] = diff;
        emitSimple(Severity::Info, "video_scene_cut", strf("scene cut at %s", formatHms(t).c_str()), t, d);
      }
    }
    if (prevMean_ >= 0.0 && std::fabs(mean - prevMean_) / maxV > opt_.flashSwingFrac) {
      swingTimes_.push_back(t);
      while (!swingTimes_.empty() && t - swingTimes_.front() > opt_.flashWindowSec) swingTimes_.pop_front();
      if (int(swingTimes_.size()) >= opt_.flashCount && t - lastFlashReport_ > opt_.flashWindowSec) {
        ++flashWarnings_;
        lastFlashReport_ = t;
        Json d = Json::object();
        d["swings"] = int(swingTimes_.size());
        d["windowStart"] = swingTimes_.front();
        emitSimple(Severity::Warning, "video_flash_warning",
                   strf("%d large luminance changes within %.1f s ending at %s (flash risk)", int(swingTimes_.size()), opt_.flashWindowSec,
                        formatHms(t).c_str()),
                   t, d);
      }
    }
  }

  // ---- letterbox / pillarbox (skip black frames)
  const bool frameBlack = mean8 < 20.0 && contrast8 < 4.0;
  {
    const double barThr = opt_.barLumaThreshold * maxV;
    int top = 0, bottom = 0, left = 0, right = 0;
    if (!frameBlack) {
      auto rowDark = [&](int y) {
        double s = 0.0;
        for (int x = 0; x < lp.width; ++x) s += lp.at(x, y);
        return s / lp.width < barThr;
      };
      auto colDark = [&](int x) {
        double s = 0.0;
        for (int y = 0; y < lp.height; ++y) s += lp.at(x, y);
        return s / lp.height < barThr;
      };
      while (top < lp.height / 2 && rowDark(top)) ++top;
      while (bottom < lp.height / 2 && rowDark(lp.height - 1 - bottom)) ++bottom;
      while (left < lp.width / 2 && colDark(left)) ++left;
      while (right < lp.width / 2 && colDark(lp.width - 1 - right)) ++right;
      active_.barTop = top * lp.stride;
      active_.barBottom = bottom * lp.stride;
      active_.barLeft = left * lp.stride;
      active_.barRight = right * lp.stride;
      active_.left = active_.barLeft;
      active_.top = active_.barTop;
      active_.width = std::max(0, frame.width - active_.barLeft - active_.barRight);
      active_.height = std::max(0, frame.height - active_.barTop - active_.barBottom);
      active_.valid = true;
    }
    const bool lb = !frameBlack && (active_.barTop > opt_.minBarPx || active_.barBottom > opt_.minBarPx);
    const bool pb = !frameBlack && (active_.barLeft > opt_.minBarPx || active_.barRight > opt_.minBarPx);
    Json dl = Json::object();
    dl["top"] = active_.barTop;
    dl["bottom"] = active_.barBottom;
    dl["activeHeight"] = active_.height;
    sustain(letterbox_, lb, double(active_.barTop + active_.barBottom), t, expected, opt_.barSustainSec, letterboxSegments_, "video_letterbox",
            Severity::Info, strf("letterbox detected (bars %d/%d px, active %dx%d)", active_.barTop, active_.barBottom, active_.width, active_.height), dl);
    Json dp = Json::object();
    dp["left"] = active_.barLeft;
    dp["right"] = active_.barRight;
    dp["activeWidth"] = active_.width;
    sustain(pillarbox_, pb, double(active_.barLeft + active_.barRight), t, expected, opt_.barSustainSec, pillarboxSegments_, "video_pillarbox",
            Severity::Info, strf("pillarbox detected (bars %d/%d px, active %dx%d)", active_.barLeft, active_.barRight, active_.width, active_.height), dp);
  }

  // ---- combing (needs consecutive source lines: only meaningful when subsample == 1 vertically; we use the
  // sub-sampled grid which still exposes field alternation when the stride is odd; for even strides use full-res rows)
  {
    double combFrac = 0.0;
    if (frame.height >= 6 && !frameBlack) {
      detail::LumaPlane full;
      const detail::LumaPlane* src = &lp;
      if (opt_.subsample % 2 == 0) {
        // extract a horizontally sub-sampled but vertically complete plane for a band of rows
        if (detail::extractLuma(frame, 1, &full)) src = &full;
      }
      const double thr = opt_.combingPixelThreshold * maxV;
      const double thr2 = thr * thr;
      size_t comb = 0, total = 0;
      const int xs = std::max(1, opt_.subsample);
      for (int y = 1; y + 1 < src->height; y += 2) {
        for (int x = 0; x < src->width; x += xs) {
          const double a = src->at(x, y - 1), b = src->at(x, y), c = src->at(x, y + 1);
          const double prod = (b - a) * (b - c);  // positive when the line differs from both neighbours in the same direction
          if (prod > thr2) ++comb;
          ++total;
        }
      }
      combFrac = total ? double(comb) / double(total) : 0.0;
    }
    lastCombing_ = combFrac;
    const bool combing = combFrac > opt_.combingFraction;
    if (combing) ++combingFrames_;
    Json d = Json::object();
    d["fraction"] = combFrac;
    d["interlacedFlag"] = frame.interlaced;
    sustain(combing_, combing, combFrac, t, expected, expected * opt_.combingSustainFrames, combingSegments_, "video_combing", Severity::Warning,
            strf("interlace combing artefacts (%.1f%% of samples) at %s%s", combFrac * 100.0, formatHms(t).c_str(),
                 frame.interlaced ? "" : " on a frame flagged progressive"),
            d);
  }

  // ---- remember
  havePrev_ = true;
  prevW_ = frame.width;
  prevH_ = frame.height;
  prevFormat_ = frame.format;
  prevSarN_ = frame.sarNum;
  prevSarD_ = frame.sarDen;
  prevInterlaced_ = frame.interlaced;
  prevTime_ = t;
  prevMean_ = mean;
  prevHist_ = hist;
  lastTime_ = t;
}

void VideoErrorDetector::noteDecodeErrors(int64_t total) {
  if (total > lastDecodeTotal_) {
    const int64_t delta = total - lastDecodeTotal_;
    decodeErrors_ += delta;
    Json d = Json::object();
    d["count"] = static_cast<long long>(delta);
    d["total"] = static_cast<long long>(total);
    emitSimple(Severity::Error, "video_decode_error", strf("%lld decode error(s)", static_cast<long long>(delta)), std::max(0.0, lastTime_), d);
  }
  lastDecodeTotal_ = total;
}

void VideoErrorDetector::finish() {
  const double end = lastTime_ >= 0.0 ? lastTime_ + frameDur_ : 0.0;
  closeSustain(levels_, end, levelSegments_);
  closeSustain(letterbox_, end, letterboxSegments_);
  closeSustain(pillarbox_, end, pillarboxSegments_);
  closeSustain(combing_, end, combingSegments_);
  if (statFrames_ > 0) {
    lumaSeries_.push(statSecStart_, statLumaSum_ / statFrames_);
    contrastSeries_.push(statSecStart_, statContrastSum_ / statFrames_);
    statFrames_ = 0;
  }
}

Json VideoErrorDetector::toJson() const {
  Json j = Json::object();
  j["frames"] = static_cast<long long>(frames_);
  j["droppedFrames"] = static_cast<long long>(dropped_);
  j["duplicateFrames"] = static_cast<long long>(duplicates_);
  j["discontinuities"] = static_cast<long long>(discontinuities_);
  j["resolutionChanges"] = static_cast<long long>(resolutionChanges_);
  j["pixelFormatChanges"] = static_cast<long long>(formatChanges_);
  j["sarChanges"] = static_cast<long long>(sarChanges_);
  j["scanTypeChanges"] = static_cast<long long>(scanChanges_);
  j["decodeErrors"] = static_cast<long long>(decodeErrors_);
  j["sceneCuts"] = static_cast<long long>(sceneCuts_);
  j["flashWarnings"] = static_cast<long long>(flashWarnings_);
  j["illegalLevelFrames"] = static_cast<long long>(illegalFrames_);
  j["maxIllegalFraction"] = maxIllegal_;
  j["combingFrames"] = static_cast<long long>(combingFrames_);
  j["estimatedFrameRate"] = estimatedFrameRate();
  Json ap = Json::object();
  ap["valid"] = active_.valid;
  ap["left"] = active_.left;
  ap["top"] = active_.top;
  ap["width"] = active_.width;
  ap["height"] = active_.height;
  ap["barTop"] = active_.barTop;
  ap["barBottom"] = active_.barBottom;
  ap["barLeft"] = active_.barLeft;
  ap["barRight"] = active_.barRight;
  j["activePicture"] = ap;
  j["illegalLevelSegments"] = segmentsToJson(levelSegments_);
  j["letterboxSegments"] = segmentsToJson(letterboxSegments_);
  j["pillarboxSegments"] = segmentsToJson(pillarboxSegments_);
  j["combingSegments"] = segmentsToJson(combingSegments_);
  Json luma = Json::array(), contrast = Json::array();
  for (const auto& s : lumaSeries_.samples()) luma.push_back(Json::array({s.t, s.v}));
  for (const auto& s : contrastSeries_.samples()) contrast.push_back(Json::array({s.t, s.v}));
  j["meanLumaPerSec"] = luma;
  j["contrastPerSec"] = contrast;
  return j;
}

}  // namespace qc
}  // namespace mats
