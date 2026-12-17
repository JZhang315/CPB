#include "mats/quality/QualityComparer.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>

#include "mats/core/Log.h"
#include "mats/core/StringUtil.h"
#include "mats/quality/Metrics.h"
#include "mats/yuv/YuvConvert.h"

namespace mats {
namespace quality {

namespace {

// Pulls frames from a FrameSource with a look-ahead buffer (needed for alignment).
class BufferedSource {
 public:
  explicit BufferedSource(FrameSource& src) : src_(src) {}
  bool next(VideoFrame* out) {
    if (!buffer_.empty()) {
      *out = std::move(buffer_.front());
      buffer_.pop_front();
      return true;
    }
    if (eof_) return false;
    if (!src_.nextVideo(out)) {
      eof_ = true;
      return false;
    }
    return true;
  }
  // Ensures at least n frames are buffered; returns the number available.
  size_t fill(size_t n) {
    while (buffer_.size() < n && !eof_) {
      VideoFrame f;
      if (!src_.nextVideo(&f)) {
        eof_ = true;
        break;
      }
      buffer_.push_back(std::move(f));
    }
    return buffer_.size();
  }
  const std::deque<VideoFrame>& buffer() const { return buffer_; }
  void drop(size_t n) {
    while (n-- && !buffer_.empty()) buffer_.pop_front();
  }
  bool skip(int n) {
    VideoFrame f;
    for (int i = 0; i < n; ++i)
      if (!next(&f)) return false;
    return true;
  }

 private:
  FrameSource& src_;
  std::deque<VideoFrame> buffer_;
  bool eof_ = false;
};

double lumaMse(const VideoFrame& a, const VideoFrame& b, int threads) {
  MetricsOptions o;
  o.threads = threads;
  if (a.width != b.width || a.height != b.height) return std::numeric_limits<double>::infinity();
  if (a.format != b.format) {
    VideoFrame conv;
    if (!yuv::convertFormat(b, a.format, &conv).ok()) return std::numeric_limits<double>::infinity();
    return mse(a, conv, 0, o);
  }
  return mse(a, b, 0, o);
}

}  // namespace

int QualityComparer::findAlignmentOffset(const std::vector<VideoFrame>& ref, const std::vector<VideoFrame>& dist, int range, int frames, double* bestMse) {
  int best = 0;
  double bestVal = std::numeric_limits<double>::infinity();
  for (int off = -range; off <= range; ++off) {
    double sum = 0;
    int n = 0;
    for (int i = 0; i < frames; ++i) {
      int ri = off < 0 ? i - off : i;   // negative offset: skip reference frames
      int di = off > 0 ? i + off : i;   // positive offset: skip distorted frames
      if (ri >= int(ref.size()) || di >= int(dist.size())) break;
      sum += lumaMse(ref[size_t(ri)], dist[size_t(di)], 1);
      ++n;
    }
    if (n == 0) continue;
    double m = sum / n;
    if (m < bestVal - 1e-9 || (std::fabs(m - bestVal) <= 1e-9 && std::abs(off) < std::abs(best))) {
      bestVal = m;
      best = off;
    }
  }
  if (bestMse) *bestMse = bestVal;
  return best;
}

Status QualityComparer::run(FrameSource& reference, FrameSource& distorted, const ComparerOptions& options,
                            const ProgressFn& progress, std::atomic<bool>* cancel) {
  results_.clear();
  sequence_.reset();
  sequence_.worstN = options.worstN;
  cancelled_ = false;
  vmafStatus_ = Status::Ok();
  appliedOffset_ = options.frameOffset;

  BufferedSource ref(reference);
  BufferedSource dist(distorted);
  MetricsOptions mopt;
  mopt.threads = options.threads;

  // --- alignment
  if (options.autoAlign) {
    int range = std::max(0, options.alignSearchRange);
    int k = std::max(1, options.alignFrames);
    size_t need = size_t(k + range);
    ref.fill(need);
    dist.fill(need);
    std::vector<VideoFrame> rb(ref.buffer().begin(), ref.buffer().end());
    std::vector<VideoFrame> db(dist.buffer().begin(), dist.buffer().end());
    if (rb.empty() || db.empty()) return Status::Error("QualityComparer: empty input");
    double bestMse = 0;
    appliedOffset_ = findAlignmentOffset(rb, db, range, k, &bestMse);
    MATS_LOG_INFO("quality", "auto-align: offset %d (luma MSE %.3f)", appliedOffset_, bestMse);
  }
  if (appliedOffset_ > 0) {
    if (!dist.skip(appliedOffset_)) return Status::Error("QualityComparer: distorted stream shorter than the frame offset");
  } else if (appliedOffset_ < 0) {
    if (!ref.skip(-appliedOffset_)) return Status::Error("QualityComparer: reference stream shorter than the frame offset");
  }

  // --- expected total
  int64_t total = 0;
  if (const StreamDescriptor* v = reference.descriptor().firstVideo()) total = v->frameCount;
  if (total > 0 && appliedOffset_ < 0) total -= -appliedOffset_;
  if (options.maxFrames > 0 && (total == 0 || options.maxFrames < total)) total = options.maxFrames;

  // --- VMAF
  const bool wantVmaf = has(options.metrics, MetricSet::Vmaf);
  VmafScorer vmafScorer;
  bool vmafActive = false;
  if (wantVmaf) {
    vmafStatus_ = vmafScorer.open(options.vmaf);
    vmafActive = vmafStatus_.ok();
    if (!vmafActive) MATS_LOG_WARN("quality", "%s", vmafStatus_.message().c_str());
  }
  MetricSet localSet = options.metrics & ~MetricSet::Vmaf;

  // --- main loop
  int64_t index = 0;
  VideoFrame rf, df;
  bool roi = options.roiW > 0 && options.roiH > 0;
  while (true) {
    if (cancel && cancel->load()) {
      cancelled_ = true;
      break;
    }
    if (options.maxFrames > 0 && index >= options.maxFrames) break;
    if (!ref.next(&rf)) break;
    if (!dist.next(&df)) break;
    const VideoFrame* a = &rf;
    const VideoFrame* b = &df;
    VideoFrame ra, rb, conv;
    if (roi) {
      Status s = yuv::cropFrame(rf, options.roiX, options.roiY, options.roiW, options.roiH, &ra);
      if (!s.ok()) return s;
      s = yuv::cropFrame(df, options.roiX, options.roiY, options.roiW, options.roiH, &rb);
      if (!s.ok()) return s;
      a = &ra;
      b = &rb;
    }
    if (a->format != b->format) {
      if (!options.convertFormat)
        return Status::Error(std::string("QualityComparer: pixel format mismatch (") + pixelFormatInfo(a->format).name + " vs " + pixelFormatInfo(b->format).name + ")");
      Status s = yuv::convertFormat(*b, a->format, &conv);
      if (!s.ok()) return s;
      b = &conv;
    }
    if (a->width != b->width || a->height != b->height)
      return Status::Error(strf("QualityComparer: frame size mismatch %dx%d vs %dx%d (scale the distorted input first)", a->width, a->height, b->width, b->height));
    FrameMetrics fm;
    Status s = computeFrameMetrics(*a, *b, localSet, &fm, mopt, options.ssim);
    if (!s.ok()) return s;
    fm.index = index;
    fm.timeSec = rf.timeSec;
    if (vmafActive) {
      Status vs = vmafScorer.pushPair(*a, *b, index);
      if (!vs.ok()) {
        vmafStatus_ = vs;
        vmafActive = false;
        MATS_LOG_WARN("quality", "VMAF disabled: %s", vs.message().c_str());
      }
    }
    results_.push_back(fm);
    if (!vmafActive) sequence_.add(fm);
    if (progress) progress(index, total, fm);
    ++index;
  }

  if (vmafActive) {
    Status vs = vmafScorer.finish();
    if (vs.ok()) {
      for (FrameMetrics& fm : results_) fm.vmaf = vmafScorer.scoreAt(fm.index);
    } else {
      vmafStatus_ = vs;
    }
    for (const FrameMetrics& fm : results_) sequence_.add(fm);
    if (vs.ok()) {
      if (hasValue(vmafScorer.pooledMean())) sequence_.vmafPooledMean = vmafScorer.pooledMean();
      if (hasValue(vmafScorer.pooledHarmonicMean())) sequence_.vmafHarmonicMean = vmafScorer.pooledHarmonicMean();
    }
  }
  sequence_.finish();
  if (results_.empty() && !cancelled_) return Status::Error("QualityComparer: no frame pairs compared");
  return Status::Ok();
}

}  // namespace quality
}  // namespace mats
