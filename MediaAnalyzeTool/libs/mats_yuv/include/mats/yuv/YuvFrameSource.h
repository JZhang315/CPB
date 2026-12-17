#pragma once
#include <string>

#include "mats/core/FrameSource.h"
#include "mats/yuv/YuvReader.h"

namespace mats {
namespace yuv {

// mats::FrameSource over a raw YUV / Y4M file (video only). Descriptor: container "rawvideo" or
// "yuv4mpegpipe", codec "rawvideo", frameCount from the file size.
class YuvFrameSource : public FrameSource {
 public:
  // Explicit format (raw) or Y4M when format.y4m is set / the file has a Y4M header.
  Status open(const std::string& path, const YuvFormat& format);
  // Auto: Y4M header or format guessed from the file name.
  Status open(const std::string& path);
  void close();
  bool isOpen() const { return reader_.isOpen(); }
  YuvReader& reader() { return reader_; }

  const MediaDescriptor& descriptor() const override { return descriptor_; }
  bool nextVideo(VideoFrame* frame) override;
  bool nextAudio(AudioFrame* frame) override;
  StreamDescriptor::Kind next(VideoFrame* video, AudioFrame* audio) override;
  bool seek(double seconds) override;
  bool seekFrame(int64_t index);
  int selectedVideoStream() const override { return 0; }
  Status lastError() const override { return lastError_; }
  double progress() const override;

 private:
  void buildDescriptor();
  YuvReader reader_;
  MediaDescriptor descriptor_;
  Status lastError_;
};

}  // namespace yuv
}  // namespace mats
