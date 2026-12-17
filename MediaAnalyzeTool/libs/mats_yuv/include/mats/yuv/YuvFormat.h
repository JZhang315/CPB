#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

#include "mats/core/Frame.h"

namespace mats {
namespace yuv {

// Description of a raw (headerless) YUV/RGB file or a YUV4MPEG2 stream.
struct YuvFormat {
  int width = 0;
  int height = 0;
  PixelFormat format = PixelFormat::YUV420P;
  double fps = 25.0;
  bool y4m = false;          // file carries YUV4MPEG2 headers (then width/height/format come from the header)
  bool interlaced = false;   // Y4M 'I' tag (It/Ib) or user supplied
  bool topFieldFirst = false;
  int sarNum = 0, sarDen = 0;  // Y4M 'A' tag (0 = unknown)

  bool valid() const { return width > 0 && height > 0 && format != PixelFormat::Unknown; }
  // Bytes of one raw frame (tight packing).
  size_t frameSize() const { return rawFrameSize(format, width, height); }
  // "320x240 yuv420p 25 fps"
  std::string describe() const;
};

// Guesses width/height/pixel format/frame rate from tokens in a file name such as
// "foreman_352x288_yuv420p_30fps.yuv", "clip-1920x1080p-420p10.yuv", "seq_nv12_25hz.yuv", "test.y4m".
// Returns true if at least a resolution (or .y4m) was recognised. Unrecognised fields keep their defaults
// (yuv420p, 25 fps) in *out.
bool guessFormatFromFileName(const std::string& path, YuvFormat* out);

// Maps a Y4M colour space tag ("420jpeg", "422p10", "mono", ...) to a pixel format; Unknown if unsupported.
PixelFormat pixelFormatFromY4mTag(const std::string& tag);
// Inverse mapping used by the writer ("420jpeg" for yuv420p, "420p10" for yuv420p10le...). Empty if not expressible.
std::string y4mTagFromPixelFormat(PixelFormat f);

}  // namespace yuv
}  // namespace mats
