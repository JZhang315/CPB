#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "mats/core/Frame.h"
#include "mats/core/Status.h"
#include "mats/yuv/YuvFormat.h"

namespace mats {
namespace yuv {

// Parses a "YUV4MPEG2 W.. H.. F.. I.. A.. C.." header line (without trailing newline). Returns false on error.
bool parseY4mHeaderLine(const std::string& line, YuvFormat* out, std::string* error = nullptr);

// Random access reader for raw YUV/RGB files and YUV4MPEG2 (.y4m) files.
class YuvReader {
 public:
  YuvReader() = default;
  ~YuvReader();
  YuvReader(const YuvReader&) = delete;
  YuvReader& operator=(const YuvReader&) = delete;

  // Raw file with an explicit format (format.y4m is ignored; use openY4m for Y4M files).
  Status open(const std::string& path, const YuvFormat& format);
  // YUV4MPEG2 file: parses the stream header and indexes FRAME headers lazily.
  Status openY4m(const std::string& path);
  // Picks openY4m for ".y4m" files / files starting with "YUV4MPEG2", otherwise open() with the given format
  // (or a format guessed from the file name when *format is not valid).
  Status openAuto(const std::string& path, const YuvFormat* format = nullptr);
  void close();
  bool isOpen() const { return file_ != nullptr; }

  const std::string& path() const { return path_; }
  const YuvFormat& format() const { return format_; }
  // Number of complete frames in the file (from file size for raw files, from FRAME headers for Y4M).
  int64_t frameCount() const { return frameCount_; }
  size_t frameBytes() const { return frameBytes_; }

  // Reads frame #index into *frame (planes, strides, width, height, format, frameIndex, displayIndex, timeSec,
  // interlaced flags, sar). Does not move the sequential position.
  Status readFrame(int64_t index, VideoFrame* frame);
  // Sequential access: reads the frame at the current position and advances. Returns false at end of file.
  bool next(VideoFrame* frame);
  void seek(int64_t index) { position_ = index < 0 ? 0 : index; }
  int64_t position() const { return position_; }

 private:
  Status indexY4m();
  bool readAt(int64_t byteOffset, uint8_t* dst, size_t size);
  Status fillFrame(int64_t index, VideoFrame* frame);

  std::FILE* file_ = nullptr;
  std::string path_;
  YuvFormat format_;
  uint64_t fileSize_ = 0;
  size_t frameBytes_ = 0;
  int64_t frameCount_ = 0;
  int64_t position_ = 0;
  // Y4M: byte offset of each frame's payload (after "FRAME...\n").
  std::vector<int64_t> y4mOffsets_;
  int64_t y4mHeaderEnd_ = 0;
};

}  // namespace yuv
}  // namespace mats
