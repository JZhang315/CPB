#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "mats/core/Frame.h"
#include "mats/core/Status.h"

namespace mats {
namespace quality {

struct VmafOptions {
  // Built-in model name ("vmaf_v0.6.1", "vmaf_v0.6.1neg", "vmaf_4k_v0.6.1", "vmaf_b_v0.6.3") or a path to a
  // .json model file.
  std::string model = "vmaf_v0.6.1";
  int threads = 0;            // 0 = auto
  int subsample = 1;          // compute every n-th frame (libvmaf n_subsample)
  enum class Pooling { Mean, HarmonicMean, Min } pooling = Pooling::Mean;
  // Fallback: explicit path of an ffmpeg executable with the libvmaf filter (searched in PATH and next to the
  // executable otherwise).
  std::string ffmpegPath;
  // Fallback: directory for the temporary raw files (default: mats::tempDirectory()).
  std::string tempDirectory;
  int ffmpegTimeoutSec = 3600;
};

// VMAF scorer. Backend 1 (compile time MATS_WITH_VMAF): libvmaf 2.x C API in-process. Backend 2 (runtime):
// an external ffmpeg executable with the libvmaf filter; frames are spooled to temporary raw files and the
// JSON log is parsed. isAvailable() tells whether any backend can be used.
class VmafScorer {
 public:
  VmafScorer();
  ~VmafScorer();
  VmafScorer(const VmafScorer&) = delete;
  VmafScorer& operator=(const VmafScorer&) = delete;

  static bool isAvailable();
  // "libvmaf 2.3.1 (built in)" / "ffmpeg libvmaf filter via /usr/bin/ffmpeg" / "unavailable: ..."
  static std::string availabilityInfo();
  static bool builtInLibvmaf();
  // Locates an ffmpeg executable that has the libvmaf filter (cached). Empty if none.
  static std::string findFfmpegWithLibvmaf(const std::string& explicitPath = std::string());

  Status open(const VmafOptions& options);
  // Pushes a frame pair. Frames must be 8/10/12/16-bit planar YUV of identical size; other formats are
  // converted to yuv420p/yuv420p10 first. Index is the frame index used by scoreAt().
  Status pushPair(const VideoFrame& ref, const VideoFrame& dist, int64_t index);
  // Flushes and computes the scores. Required before scoreAt()/pooled*().
  Status finish();
  void close();

  bool isOpen() const;
  int64_t framesPushed() const;
  // Score for a pushed frame index (NaN if unknown / not finished).
  double scoreAt(int64_t index) const;
  double pooledMean() const;
  double pooledHarmonicMean() const;
  double pooledMin() const;
  // Scores in push order.
  std::vector<double> allScores() const;
  // Backend description used by this instance after open().
  std::string backendInfo() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace quality
}  // namespace mats
