#pragma once
#include <atomic>
#include <memory>
#include <string>

#include "mats/core/FrameSource.h"
#include "mats/core/Status.h"
#include "mats/media/MediaReader.h"
#include "mats/media/Scaler.h"
#include "mats/quality/QualityComparer.h"
#include "mats/yuv/YuvFormat.h"

namespace mats {
namespace media {

struct QualityRunnerOptions {
  quality::ComparerOptions comparer;
  // Raw YUV inputs: explicit formats (used when valid()); otherwise Y4M headers / file name guessing.
  yuv::YuvFormat referenceYuv;
  yuv::YuvFormat distortedYuv;
  // Scale (and convert) the distorted stream to the reference geometry when they differ.
  bool scaleToReference = true;
  ScaleAlgo scaleAlgo = ScaleAlgo::Bicubic;
  ReaderOptions reader;  // for compressed inputs (audio decoding is disabled automatically)
};

// FrameSource adapter that rescales/converts every frame of another source.
class ScalingFrameSource : public FrameSource {
 public:
  ScalingFrameSource(std::unique_ptr<FrameSource> inner, int width, int height, PixelFormat format, ScaleAlgo algo = ScaleAlgo::Bicubic);
  ~ScalingFrameSource() override;
  const MediaDescriptor& descriptor() const override { return descriptor_; }
  bool nextVideo(VideoFrame* frame) override;
  bool nextAudio(AudioFrame* frame) override { return inner_->nextAudio(frame); }
  StreamDescriptor::Kind next(VideoFrame* video, AudioFrame* audio) override;
  bool seek(double seconds) override { return inner_->seek(seconds); }
  int64_t decodeErrors() const override { return inner_->decodeErrors(); }
  Status lastError() const override { return lastError_.ok() ? inner_->lastError() : lastError_; }
  double progress() const override { return inner_->progress(); }
  FrameSource& inner() { return *inner_; }

 private:
  std::unique_ptr<FrameSource> inner_;
  MediaDescriptor descriptor_;
  int width_, height_;
  PixelFormat format_;
  ScaleAlgo algo_;
  Scaler scaler_;
  Status lastError_;
};

// Opens any file for metric computation: .yuv/.raw/.y4m through mats_yuv (format from `yuvFormat` when
// valid, else Y4M header / file name), everything else through MediaReader (video only).
Status openQualitySource(const std::string& path, const yuv::YuvFormat* yuvFormat, const ReaderOptions& readerOptions, std::unique_ptr<FrameSource>* out);

// Opens two inputs, adapts the distorted one to the reference geometry and runs QualityComparer.
class QualityRunner {
 public:
  Status run(const std::string& referencePath, const std::string& distortedPath, const QualityRunnerOptions& options,
             const quality::ProgressFn& progress = quality::ProgressFn(), std::atomic<bool>* cancel = nullptr);

  const std::vector<quality::FrameMetrics>& results() const { return comparer_.results(); }
  const quality::SequenceMetrics& sequence() const { return comparer_.sequence(); }
  int appliedOffset() const { return comparer_.appliedOffset(); }
  const Status& vmafStatus() const { return comparer_.vmafStatus(); }
  bool cancelled() const { return comparer_.cancelled(); }
  const MediaDescriptor& referenceDescriptor() const { return refDesc_; }
  const MediaDescriptor& distortedDescriptor() const { return distDesc_; }
  bool distortedWasScaled() const { return scaled_; }

 private:
  quality::QualityComparer comparer_;
  MediaDescriptor refDesc_, distDesc_;
  bool scaled_ = false;
};

}  // namespace media
}  // namespace mats
