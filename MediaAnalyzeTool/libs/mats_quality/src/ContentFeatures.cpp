#include "mats/quality/ContentFeatures.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "PlaneAccess.h"

namespace mats {
namespace quality {

using detail::FloatPlane;
using detail::PlaneRef;

Json ContentFeatures::toJson() const {
  Json j = Json::object();
  j.set("frame", Json(double(frameIndex)));
  j.set("meanLuma", meanLuma);
  j.set("si", si);
  j.set("ti", ti);
  j.set("meanAbsDiff", meanAbsDiff);
  return j;
}

struct ContentAnalyzer::Impl {
  FloatPlane prev;
  bool havePrev = false;
};

ContentAnalyzer::ContentAnalyzer() : impl_(new Impl()) {}
ContentAnalyzer::~ContentAnalyzer() = default;

void ContentAnalyzer::reset() {
  impl_->havePrev = false;
  impl_->prev = FloatPlane();
  frames_ = tiFrames_ = 0;
  siMax_ = tiMax_ = siSum_ = tiSum_ = lumaSum_ = 0;
}

namespace {
// Welford-free two-pass helpers on doubles
struct MeanStd {
  double sum = 0, sumSq = 0;
  int64_t n = 0;
  void add(double v) {
    sum += v;
    sumSq += v * v;
    ++n;
  }
  double mean() const { return n ? sum / double(n) : 0.0; }
  double stddev() const {
    if (n < 2) return 0.0;
    const double m = mean();
    return std::sqrt(std::max(0.0, sumSq / double(n) - m * m));
  }
};
}  // namespace

bool ContentAnalyzer::process(const VideoFrame& frame, ContentFeatures* out) {
  PlaneRef ref;
  if (!frame.valid() || !detail::planeRef(frame, 0, &ref)) return false;
  FloatPlane p;
  detail::toFloat(ref, &p);
  if (p.w < 3 || p.h < 3) return false;
  const double scale = 255.0 / double((1 << frame.bitDepth()) - 1);

  ContentFeatures f;
  f.frameIndex = frames_;
  // mean luma
  double lsum = 0;
  for (int y = 0; y < p.h; ++y) {
    const float* r = p.row(y);
    for (int x = 0; x < p.w; ++x) lsum += r[x];
  }
  f.meanLuma = lsum / (double(p.w) * double(p.h)) * scale;
  // SI: std-dev of the Sobel magnitude
  MeanStd si;
  for (int y = 1; y < p.h - 1; ++y) {
    const float* rm = p.row(y - 1);
    const float* r = p.row(y);
    const float* rp = p.row(y + 1);
    for (int x = 1; x < p.w - 1; ++x) {
      const double gx = (rm[x + 1] + 2.0 * r[x + 1] + rp[x + 1]) - (rm[x - 1] + 2.0 * r[x - 1] + rp[x - 1]);
      const double gy = (rp[x - 1] + 2.0 * rp[x] + rp[x + 1]) - (rm[x - 1] + 2.0 * rm[x] + rm[x + 1]);
      si.add(std::sqrt(gx * gx + gy * gy) * scale);
    }
  }
  f.si = si.stddev();
  // TI and mean absolute difference against the previous frame
  if (impl_->havePrev && impl_->prev.w == p.w && impl_->prev.h == p.h) {
    MeanStd ti;
    double absSum = 0;
    for (int y = 0; y < p.h; ++y) {
      const float* r = p.row(y);
      const float* q = impl_->prev.row(y);
      for (int x = 0; x < p.w; ++x) {
        const double d = (double(r[x]) - double(q[x])) * scale;
        ti.add(d);
        absSum += std::fabs(d);
      }
    }
    f.ti = ti.stddev();
    f.meanAbsDiff = absSum / (double(p.w) * double(p.h));
    f.hasPrevious = true;
    tiMax_ = std::max(tiMax_, f.ti);
    tiSum_ += f.ti;
    ++tiFrames_;
  }
  impl_->prev = std::move(p);
  impl_->havePrev = true;

  ++frames_;
  siMax_ = std::max(siMax_, f.si);
  siSum_ += f.si;
  lumaSum_ += f.meanLuma;
  if (out) *out = f;
  return true;
}

Json ContentAnalyzer::summaryJson() const {
  Json j = Json::object();
  j.set("frames", Json(double(frames_)));
  j.set("siMax", siMax_);
  j.set("siAvg", siAvg());
  j.set("tiMax", tiMax_);
  j.set("tiAvg", tiAvg());
  j.set("meanLumaAvg", meanLumaAvg());
  return j;
}

double estimatePsnrFromQp(const std::string& codec, double avgQp, int bitDepth) {
  if (!(codec == "h264" || codec == "hevc" || codec == "vvc") || !std::isfinite(avgQp) || bitDepth < 8 || bitDepth > 16)
    return std::numeric_limits<double>::quiet_NaN();
  // QP is offset by 6*(bitDepth-8) for high bit depth in these codecs; Qstep in the 8-bit domain is therefore
  // derived from QP - 6*(bitDepth-8) and PSNR is computed against the 8-bit peak.
  const double qp8 = avgQp - 6.0 * double(bitDepth - 8);
  const double qstep = std::pow(2.0, (qp8 - 4.0) / 6.0);
  const double mse = std::max(1e-6, qstep * qstep / 12.0 * 0.5);
  return 10.0 * std::log10(255.0 * 255.0 / mse);
}

}  // namespace quality
}  // namespace mats
