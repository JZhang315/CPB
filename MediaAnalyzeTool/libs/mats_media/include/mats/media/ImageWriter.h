#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Frame.h"
#include "mats/core/Status.h"

namespace mats {
namespace media {

// Encodes with libavcodec's png encoder (RGB24; 16-bit input is written as RGB48).
Status savePng(const VideoFrame& frame, const std::string& path);
Status encodePng(const VideoFrame& frame, std::vector<uint8_t>* out);
// mjpeg encoder, quality 1..100 (default 90). Full range 4:2:0 JPEG.
Status saveJpeg(const VideoFrame& frame, const std::string& path, int quality = 90);
Status encodeJpeg(const VideoFrame& frame, std::vector<uint8_t>* out, int quality = 90);
// Convenience for GUI buffers (BGRA 8-bit, stride in bytes).
Status saveBgra8Png(const uint8_t* bgra, int width, int height, int stride, const std::string& path);

}  // namespace media
}  // namespace mats
