#include "mats/media/Scaler.h"

#include <cstring>

#include "FfmpegCommon.h"
#include "mats/core/StringUtil.h"
#include "mats/yuv/YuvConvert.h"

namespace mats {
namespace media {

struct Scaler::Impl {
  SwsContext* ctx = nullptr;
  ~Impl() {
    if (ctx) sws_freeContext(ctx);
  }
};

Scaler::Scaler() : impl_(new Impl) {}
Scaler::~Scaler() = default;

Status Scaler::convert(const VideoFrame& in, PixelFormat outFmt, int outW, int outH, VideoFrame* out, ScaleAlgo algo) {
  if (!out) return Status::Error("Scaler: null output");
  if (!in.valid()) return Status::Error("Scaler: invalid input");
  int avOut = ff::toAvPixFmt(outFmt);
  if (avOut == AV_PIX_FMT_NONE) return Status::Error(std::string("Scaler: unsupported output format ") + pixelFormatInfo(outFmt).name);
  if (outW <= 0) outW = in.width;
  if (outH <= 0) outH = in.height;
  AVFrame* av = nullptr;
  Status s = ff::convertToAvFrame(in, avOut, outW, outH, ff::swsFlags(algo), &impl_->ctx, &av);
  if (!s.ok()) return s;
  VideoFrame result;
  result.allocate(outW, outH, outFmt);
  const PixelFormatInfo& info = pixelFormatInfo(outFmt);
  int memPlanes = info.packed ? 1 : info.planes;
  for (int p = 0; p < memPlanes; ++p) {
    int rows = result.planeHeight(p);
    for (int y = 0; y < rows; ++y) std::memcpy(result.row(p, y), av->data[p] + ptrdiff_t(y) * av->linesize[p], size_t(result.stride[size_t(p)]));
  }
  av_frame_free(&av);
  yuv::copyFrameMetadata(in, &result);
  if (info.isRgb) result.colorRange = 2;
  *out = std::move(result);
  return Status::Ok();
}

Status Scaler::toBgra8(const VideoFrame& in, int w, int h, std::vector<uint8_t>* bgra, int* stride, ScaleAlgo algo) {
  if (!bgra) return Status::Error("Scaler: null output");
  if (!in.valid()) return Status::Error("Scaler: invalid input");
  if (w <= 0) w = in.width;
  if (h <= 0) h = in.height;
  AVFrame* av = nullptr;
  Status s = ff::convertToAvFrame(in, AV_PIX_FMT_BGRA, w, h, ff::swsFlags(algo), &impl_->ctx, &av);
  if (!s.ok()) return s;
  bgra->resize(size_t(w) * 4 * size_t(h));
  for (int y = 0; y < h; ++y) std::memcpy(bgra->data() + size_t(y) * size_t(w) * 4, av->data[0] + ptrdiff_t(y) * av->linesize[0], size_t(w) * 4);
  if (stride) *stride = w * 4;
  av_frame_free(&av);
  return Status::Ok();
}

Status scaleFrame(const VideoFrame& in, PixelFormat outFmt, int outW, int outH, VideoFrame* out, ScaleAlgo algo) {
  Scaler s;
  return s.convert(in, outFmt, outW, outH, out, algo);
}

Status frameToBgra8(const VideoFrame& in, int w, int h, std::vector<uint8_t>* bgra, int* stride) {
  Scaler s;
  return s.toBgra8(in, w, h, bgra, stride, ScaleAlgo::Bilinear);
}

}  // namespace media
}  // namespace mats
