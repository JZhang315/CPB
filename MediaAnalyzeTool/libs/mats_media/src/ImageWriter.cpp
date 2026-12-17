#include "mats/media/ImageWriter.h"

#include <algorithm>
#include <cstring>

#include "FfmpegCommon.h"
#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"
#include "mats/media/FfmpegLog.h"

namespace mats {
namespace media {

namespace {

Status encodeWith(const VideoFrame& frame, AVCodecID codecId, AVPixelFormat pixFmt, int quality, std::vector<uint8_t>* out) {
  if (!out) return Status::Error("encode: null output");
  if (!frame.valid()) return Status::Error("encode: invalid frame");
  ensureFfmpegInitialized();
  const AVCodec* codec = avcodec_find_encoder(codecId);
  if (!codec) return Status::Error(std::string("encode: encoder not available: ") + avcodec_get_name(codecId));
  AVFrame* av = nullptr;
  Status s = ff::convertToAvFrame(frame, pixFmt, frame.width, frame.height, SWS_BICUBIC, nullptr, &av);
  if (!s.ok()) return s;
  AVCodecContext* ctx = avcodec_alloc_context3(codec);
  if (!ctx) {
    av_frame_free(&av);
    return Status::Error("encode: out of memory");
  }
  ctx->width = frame.width;
  ctx->height = frame.height;
  ctx->pix_fmt = pixFmt;
  ctx->time_base.num = 1;
  ctx->time_base.den = 25;
  ctx->thread_count = 1;
  if (codecId == AV_CODEC_ID_MJPEG) {
    ctx->color_range = AVCOL_RANGE_JPEG;
    ctx->strict_std_compliance = FF_COMPLIANCE_UNOFFICIAL;
    ctx->flags |= AV_CODEC_FLAG_QSCALE;
    int q = std::max(1, std::min(100, quality));
    int qscale = 2 + (100 - q) * 29 / 100;  // 2 (best) .. 31
    ctx->global_quality = FF_QP2LAMBDA * qscale;
    av->quality = ctx->global_quality;
  }
  int ret = avcodec_open2(ctx, codec, nullptr);
  if (ret < 0) {
    avcodec_free_context(&ctx);
    av_frame_free(&av);
    return Status::Error("encode: cannot open encoder: " + ff::errorString(ret));
  }
  av->pts = 0;
  ret = avcodec_send_frame(ctx, av);
  if (ret >= 0) ret = avcodec_send_frame(ctx, nullptr);
  out->clear();
  AVPacket* pkt = av_packet_alloc();
  while (ret >= 0 && pkt) {
    ret = avcodec_receive_packet(ctx, pkt);
    if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
    if (ret < 0) break;
    out->insert(out->end(), pkt->data, pkt->data + pkt->size);
    av_packet_unref(pkt);
  }
  av_packet_free(&pkt);
  avcodec_free_context(&ctx);
  av_frame_free(&av);
  if (out->empty()) return Status::Error("encode: encoder produced no data" + (ret < 0 && ret != AVERROR_EOF ? ": " + ff::errorString(ret) : std::string()));
  return Status::Ok();
}

}  // namespace

Status encodePng(const VideoFrame& frame, std::vector<uint8_t>* out) {
  AVPixelFormat fmt = frame.bitDepth() > 8 ? AV_PIX_FMT_RGB48BE : AV_PIX_FMT_RGB24;
  const PixelFormatInfo& info = pixelFormatInfo(frame.format);
  if (!info.hasChroma && !info.isRgb) fmt = frame.bitDepth() > 8 ? AV_PIX_FMT_GRAY16BE : AV_PIX_FMT_GRAY8;
  return encodeWith(frame, AV_CODEC_ID_PNG, fmt, 100, out);
}

Status savePng(const VideoFrame& frame, const std::string& path) {
  std::vector<uint8_t> data;
  Status s = encodePng(frame, &data);
  if (!s.ok()) return s;
  return writeFile(path, data.data(), data.size());
}

Status encodeJpeg(const VideoFrame& frame, std::vector<uint8_t>* out, int quality) {
  return encodeWith(frame, AV_CODEC_ID_MJPEG, AV_PIX_FMT_YUVJ420P, quality, out);
}

Status saveJpeg(const VideoFrame& frame, const std::string& path, int quality) {
  std::vector<uint8_t> data;
  Status s = encodeJpeg(frame, &data, quality);
  if (!s.ok()) return s;
  return writeFile(path, data.data(), data.size());
}

Status saveBgra8Png(const uint8_t* bgra, int width, int height, int stride, const std::string& path) {
  if (!bgra || width <= 0 || height <= 0) return Status::Error("saveBgra8Png: invalid arguments");
  VideoFrame f;
  f.allocate(width, height, PixelFormat::BGRA);
  for (int y = 0; y < height; ++y) std::memcpy(f.row(0, y), bgra + ptrdiff_t(y) * stride, size_t(width) * 4);
  f.colorRange = 2;
  return savePng(f, path);
}

}  // namespace media
}  // namespace mats
