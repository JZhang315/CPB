#pragma once
#include <cstdint>
#include <cstdio>
#include <string>

#include "mats/core/Frame.h"
#include "mats/core/Status.h"
#include "mats/yuv/YuvFormat.h"

namespace mats {
namespace yuv {

// Appends raw frames to a file; optionally with YUV4MPEG2 headers (format.y4m or y4m parameter).
class YuvWriter {
 public:
  YuvWriter() = default;
  ~YuvWriter();
  YuvWriter(const YuvWriter&) = delete;
  YuvWriter& operator=(const YuvWriter&) = delete;

  // Creates/truncates the file. For Y4M the stream header is written immediately.
  Status open(const std::string& path, const YuvFormat& format, bool y4m = false);
  // Writes one frame (must match width/height/format; strides may be padded, output is tightly packed).
  Status write(const VideoFrame& frame);
  Status flush();
  void close();
  bool isOpen() const { return file_ != nullptr; }
  int64_t framesWritten() const { return frames_; }
  const YuvFormat& format() const { return format_; }

 private:
  std::FILE* file_ = nullptr;
  YuvFormat format_;
  bool y4m_ = false;
  int64_t frames_ = 0;
};

}  // namespace yuv
}  // namespace mats
