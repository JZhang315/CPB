// Metric definitions and the comparison run of the Video Quality Estimator.
//
// Comparisons: with a RAW reference, "A - RAW" and (when B is set) "B - RAW"; without RAW, "B - A" (A is the
// reference). Every distorted frame is adapted to the reference geometry / pixel format (FFmpeg scaler when
// available, else mats_yuv), cropped to the ROI (reference pixels, rounded to the chroma grid) and measured with
// mats::quality::computeFrameMetrics. VMAF uses mats::quality::VmafScorer (libvmaf or ffmpeg+libvmaf) when
// available. Sequence values (averages, APSNR = PSNR of the mean MSE) come from mats::quality::SequenceMetrics.
#pragma once
#include <QRect>
#include <QString>
#include <QStringList>
#include <atomic>
#include <functional>
#include <vector>

#include "mats/core/Frame.h"
#include "mats/core/Status.h"
#include "mats/quality/FrameMetrics.h"
#include "modules/vq_estimator/model/VqInput.h"

namespace mats::gui::vq {

enum class Metric { Psnr = 0, Ssim, MsSsim, Mse, Msad, Vqm, Nqi, Vmaf, Count };
constexpr int kMetricCount = int(Metric::Count);

QString metricName(Metric m);
bool higherIsBetter(Metric m);
bool hasPlanes(Metric m);  // Y/U/V values (PSNR, SSIM, MSE, MSAD); others are luma only
int metricDecimals(Metric m);
mats::quality::MetricSet metricFlag(Metric m);
bool vmafAvailable();
// comp: 0..2 = Y/U/V, 3 = average (plane-size weighted for MSAD, the library average for PSNR/SSIM/MSE,
// the luma value for luma-only metrics). NaN when not computed.
// chromaWeight = area of one chroma plane relative to luma (0.25 for 4:2:0) for the MSAD average.
double metricValue(const mats::quality::FrameMetrics& fm, Metric m, int comp, double chromaWeight = 0.25);
// Sequence value: average over frames (comp as above); for PSNR `apsnr` selects the sequence PSNR (APSNR).
double sequenceValue(const mats::quality::SequenceMetrics& s, Metric m, int comp, bool apsnr = false, double chromaWeight = 0.25);

struct RunConfig {
  InputSpec raw, a, b;
  unsigned metrics = 0;  // bit (1 << int(Metric))
  QRect roi;             // reference pixels; null = full frame
  int64_t maxFrames = 0; // 0 = all
};

struct RunResult {
  QStringList names;  // "A - RAW", "B - RAW" / "B - A"
  QList<int> distInput;  // per comparison: 0 = A, 1 = B
  std::vector<std::vector<mats::quality::FrameMetrics>> frames;  // [comparison][frame]
  std::vector<mats::quality::SequenceMetrics> sequence;
  int64_t framesCompared = 0;
  int refWidth = 0, refHeight = 0;
  double fps = 25.0;
  double chromaWeight = 0.25;  // reference chroma plane area / luma area
  QRect roi;               // ROI actually applied (after chroma alignment / clipping)
  QString vmafStatus;
  QStringList notes;       // "B scaled from 640x360 to 320x240", ...
  bool cancelled = false;
  unsigned metrics = 0;
};

using FrameCallback = std::function<void(int64_t index, int64_t total, const std::vector<mats::quality::FrameMetrics>& perComparison)>;

// Runs the whole comparison (blocking; call from a worker thread). cancel is polled per frame.
mats::Status runComparison(const RunConfig& config, const std::atomic<bool>* cancel, const FrameCallback& onFrame, RunResult* out);

// Converts / scales `in` to w x h in `format` (no-op copy when already matching).
mats::Status adaptFrame(const mats::VideoFrame& in, int w, int h, mats::PixelFormat format, mats::VideoFrame* out);

}  // namespace mats::gui::vq
