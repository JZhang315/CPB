#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "mats/core/FrameSource.h"
#include "mats/core/Status.h"
#include "mats/quality/FrameMetrics.h"
#include "mats/quality/Vmaf.h"

namespace mats {
namespace quality {

struct ComparerOptions {
  MetricSet metrics = MetricSet::Default;
  // Frame offset of the distorted stream relative to the reference: +k means distorted frame k is compared
  // with reference frame 0 (k frames of the distorted stream are skipped), -k skips k reference frames.
  int frameOffset = 0;
  // Search the offset in [-alignSearchRange, +alignSearchRange] minimising the mean luma MSE of the first
  // alignFrames pairs (overrides frameOffset when a better one is found).
  bool autoAlign = false;
  int alignSearchRange = 5;
  int alignFrames = 5;
  int64_t maxFrames = 0;  // 0 = all
  // Region of interest (in reference pixels); w/h = 0 means full frame.
  int roiX = 0, roiY = 0, roiW = 0, roiH = 0;
  // Convert distorted frames to the reference pixel format when they differ (mats_yuv convertFormat).
  bool convertFormat = true;
  int threads = 0;
  int worstN = 10;
  SsimOptions ssim;
  VmafOptions vmaf;
};

// Called after each frame pair. total is the expected number of pairs (0 if unknown).
using ProgressFn = std::function<void(int64_t frameIndex, int64_t total, const FrameMetrics& metrics)>;

// Drives two frame sources and computes per-frame + sequence metrics.
class QualityComparer {
 public:
  Status run(FrameSource& reference, FrameSource& distorted, const ComparerOptions& options,
             const ProgressFn& progress = ProgressFn(), std::atomic<bool>* cancel = nullptr);

  const std::vector<FrameMetrics>& results() const { return results_; }
  const SequenceMetrics& sequence() const { return sequence_; }
  // Offset actually applied (after auto alignment).
  int appliedOffset() const { return appliedOffset_; }
  // Status of the VMAF backend (ok when VMAF was computed, explanatory error otherwise).
  const Status& vmafStatus() const { return vmafStatus_; }
  bool cancelled() const { return cancelled_; }
  // Static helper: finds the offset in [-range, range] minimising the mean luma MSE over `frames` pairs.
  // Returns the best offset and its MSE; the frames are read from the sources (which are consumed).
  static int findAlignmentOffset(const std::vector<VideoFrame>& ref, const std::vector<VideoFrame>& dist, int range, int frames, double* bestMse);

 private:
  std::vector<FrameMetrics> results_;
  SequenceMetrics sequence_;
  int appliedOffset_ = 0;
  Status vmafStatus_;
  bool cancelled_ = false;
};

}  // namespace quality
}  // namespace mats
