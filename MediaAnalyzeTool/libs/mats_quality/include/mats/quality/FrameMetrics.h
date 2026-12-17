#pragma once
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "mats/core/Frame.h"
#include "mats/core/Json.h"
#include "mats/core/Stats.h"
#include "mats/core/Status.h"
#include "mats/quality/Metrics.h"

namespace mats {
namespace quality {

// Bit flags selecting which metrics to compute.
enum class MetricSet : unsigned {
  None = 0,
  Psnr = 1u << 0,
  Ssim = 1u << 1,
  MsSsim = 1u << 2,
  Mse = 1u << 3,
  Msad = 1u << 4,
  Nqi = 1u << 5,
  Vqm = 1u << 6,
  Vmaf = 1u << 7,
  Delta = 1u << 8,
  Default = Psnr | Ssim | Mse,
  AllLocal = Psnr | Ssim | MsSsim | Mse | Msad | Nqi | Vqm | Delta,
  All = AllLocal | Vmaf,
};
inline MetricSet operator|(MetricSet a, MetricSet b) { return MetricSet(unsigned(a) | unsigned(b)); }
inline MetricSet operator&(MetricSet a, MetricSet b) { return MetricSet(unsigned(a) & unsigned(b)); }
inline MetricSet operator~(MetricSet a) { return MetricSet(~unsigned(a)); }
inline bool has(MetricSet set, MetricSet flag) { return (unsigned(set) & unsigned(flag)) != 0; }
const char* metricName(MetricSet singleFlag);  // "psnr", "ssim", ...
MetricSet metricSetFromNames(const std::vector<std::string>& names);  // {"psnr","ssim"} -> flags

constexpr double kNoValue = std::numeric_limits<double>::quiet_NaN();
inline bool hasValue(double v) { return !std::isnan(v); }

// Results for one frame pair. Metrics that were not computed are NaN (kNoValue).
struct FrameMetrics {
  int64_t index = -1;         // frame index (reference numbering)
  double timeSec = -1.0;
  double psnr[3] = {kNoValue, kNoValue, kNoValue};  // Y, U, V (+inf when identical)
  double psnrAvg = kNoValue;  // PSNR of the plane-size weighted MSE (like FFmpeg psnr_avg)
  double ssim[3] = {kNoValue, kNoValue, kNoValue};
  double ssimAvg = kNoValue;  // plane-size weighted mean of ssim[]
  double msSsim = kNoValue;   // luma
  double mse[3] = {kNoValue, kNoValue, kNoValue};
  double mseAvg = kNoValue;
  double msad[3] = {kNoValue, kNoValue, kNoValue};
  double nqi = kNoValue;      // luma
  double vqm = kNoValue;      // luma
  double vmaf = kNoValue;
  double delta = kNoValue;    // mean signed luma difference
  bool identical = false;
  int planes = 3;
  int bitDepth = 8;

  Json toJson(MetricSet set = MetricSet::All) const;
};

// Computes the selected metrics (except VMAF) for one frame pair.
Status computeFrameMetrics(const VideoFrame& ref, const VideoFrame& dist, MetricSet set, FrameMetrics* out,
                           const MetricsOptions& opt = MetricsOptions(), const SsimOptions& ssimOpt = SsimOptions());

// Aggregates FrameMetrics. PSNR statistics use the capped value (100 dB) for identical frames.
struct SequenceMetrics {
  int64_t count = 0;
  int worstN = 10;
  RunningStats psnr[3], psnrAvg, ssim[3], ssimAvg, msSsim, mse[3], mseAvg, msad[3], nqi, vqm, vmaf, delta;
  // Sequence PSNR (APSNR) = PSNR of the mean MSE over all frames, like FFmpeg's final "PSNR average".
  double sequencePsnr[3] = {kNoValue, kNoValue, kNoValue};
  double sequencePsnrAvg = kNoValue;
  double vmafPooledMean = kNoValue;
  double vmafHarmonicMean = kNoValue;
  int64_t identicalFrames = 0;
  std::vector<FrameMetrics> worstFrames;  // lowest psnrAvg (or lowest ssim when PSNR missing), ascending quality

  void add(const FrameMetrics& fm);
  void finish();  // computes sequence PSNR / VMAF pooling (safe to call repeatedly)
  void reset() { *this = SequenceMetrics(); }
  Json toJson(MetricSet set = MetricSet::All) const;

 private:
  double mseSum_[3] = {0, 0, 0};
  double mseAvgSum_ = 0;
  int64_t mseCount_ = 0;
  int bitDepth_ = 8;
  double vmafInvSum_ = 0;
  int64_t vmafCount_ = 0;
};

// CSV with header: index,time,psnr_y,psnr_u,psnr_v,psnr_avg,ssim_y,... depending on the set.
Status exportCsv(const std::vector<FrameMetrics>& frames, const std::string& path, MetricSet set = MetricSet::All);
std::string toCsvString(const std::vector<FrameMetrics>& frames, MetricSet set = MetricSet::All);
Json toJson(const std::vector<FrameMetrics>& frames, MetricSet set = MetricSet::All);

}  // namespace quality
}  // namespace mats
