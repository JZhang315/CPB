#include "FfmpegCommon.h"

#include <cstring>

#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"
#include "mats/media/FfmpegLog.h"
#include "mats/media/MediaProbe.h"

namespace mats {
namespace media {
namespace ff {

std::string errorString(int err) {
  char buf[AV_ERROR_MAX_STRING_SIZE] = {0};
  if (av_strerror(err, buf, sizeof(buf)) < 0) return strf("ffmpeg error %d", err);
  return std::string(buf);
}

namespace {
struct FmtMap {
  int av;
  PixelFormat mats;
  bool fullRange;
};
const FmtMap kFmtMap[] = {
    {AV_PIX_FMT_YUV420P, PixelFormat::YUV420P, false},     {AV_PIX_FMT_YUVJ420P, PixelFormat::YUV420P, true},
    {AV_PIX_FMT_YUV422P, PixelFormat::YUV422P, false},     {AV_PIX_FMT_YUVJ422P, PixelFormat::YUV422P, true},
    {AV_PIX_FMT_YUV444P, PixelFormat::YUV444P, false},     {AV_PIX_FMT_YUVJ444P, PixelFormat::YUV444P, true},
    {AV_PIX_FMT_YUV420P10LE, PixelFormat::YUV420P10, false}, {AV_PIX_FMT_YUV422P10LE, PixelFormat::YUV422P10, false},
    {AV_PIX_FMT_YUV444P10LE, PixelFormat::YUV444P10, false}, {AV_PIX_FMT_YUV420P12LE, PixelFormat::YUV420P12, false},
    {AV_PIX_FMT_YUV422P12LE, PixelFormat::YUV422P12, false}, {AV_PIX_FMT_YUV444P12LE, PixelFormat::YUV444P12, false},
    {AV_PIX_FMT_YUV420P16LE, PixelFormat::YUV420P16, false}, {AV_PIX_FMT_NV12, PixelFormat::NV12, false},
    {AV_PIX_FMT_NV21, PixelFormat::NV21, false},           {AV_PIX_FMT_P010LE, PixelFormat::P010, false},
    {AV_PIX_FMT_GRAY8, PixelFormat::GRAY8, false},         {AV_PIX_FMT_GRAY10LE, PixelFormat::GRAY10, false},
    {AV_PIX_FMT_GRAY16LE, PixelFormat::GRAY16, false},     {AV_PIX_FMT_YUYV422, PixelFormat::YUYV422, false},
    {AV_PIX_FMT_UYVY422, PixelFormat::UYVY422, false},     {AV_PIX_FMT_RGB24, PixelFormat::RGB24, false},
    {AV_PIX_FMT_BGR24, PixelFormat::BGR24, false},         {AV_PIX_FMT_RGBA, PixelFormat::RGBA, false},
    {AV_PIX_FMT_BGRA, PixelFormat::BGRA, false},
};
}  // namespace

PixelFormat fromAvPixFmt(int avFmt, bool* fullRange) {
  for (const FmtMap& m : kFmtMap)
    if (m.av == avFmt) {
      if (fullRange) *fullRange = m.fullRange;
      return m.mats;
    }
  if (fullRange) *fullRange = false;
  return PixelFormat::Unknown;
}

int toAvPixFmt(PixelFormat f) {
  for (const FmtMap& m : kFmtMap)
    if (m.mats == f && !m.fullRange) return m.av;
  return AV_PIX_FMT_NONE;
}

int bitDepthOf(int avFmt) {
  const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(AVPixelFormat(avFmt));
  if (!d || d->nb_components == 0) return 0;
  return d->comp[0].depth;
}

std::string chromaFormatOf(int avFmt) {
  const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(AVPixelFormat(avFmt));
  if (!d) return "";
  if (d->flags & AV_PIX_FMT_FLAG_RGB) return "RGB";
  if (d->nb_components < 3) return "4:0:0";
  if (d->log2_chroma_w == 1 && d->log2_chroma_h == 1) return "4:2:0";
  if (d->log2_chroma_w == 1 && d->log2_chroma_h == 0) return "4:2:2";
  if (d->log2_chroma_w == 0 && d->log2_chroma_h == 0) return "4:4:4";
  if (d->log2_chroma_w == 2 && d->log2_chroma_h == 0) return "4:1:1";
  return strf("%d:%d", 1 << d->log2_chroma_w, 1 << d->log2_chroma_h);
}

int swsFlags(ScaleAlgo algo) {
  switch (algo) {
    case ScaleAlgo::FastBilinear: return SWS_FAST_BILINEAR;
    case ScaleAlgo::Bilinear: return SWS_BILINEAR;
    case ScaleAlgo::Bicubic: return SWS_BICUBIC;
    case ScaleAlgo::Lanczos: return SWS_LANCZOS;
    case ScaleAlgo::Area: return SWS_AREA;
    case ScaleAlgo::Point: return SWS_POINT;
  }
  return SWS_BICUBIC;
}

int swsColorspaceFor(int isoMatrix, int height) {
  switch (isoMatrix) {
    case 1: return SWS_CS_ITU709;
    case 4: return SWS_CS_FCC;
    case 5:
    case 6: return SWS_CS_ITU601;
    case 7: return SWS_CS_SMPTE240M;
    case 9:
    case 10: return SWS_CS_BT2020;
    default: return height >= 720 ? SWS_CS_ITU709 : SWS_CS_ITU601;
  }
}

bool wrapVideoFrame(const VideoFrame& f, AVFrame* av) {
  int fmt = toAvPixFmt(f.format);
  if (fmt == AV_PIX_FMT_NONE || !f.valid()) return false;
  av->width = f.width;
  av->height = f.height;
  av->format = fmt;
  const PixelFormatInfo& info = pixelFormatInfo(f.format);
  int memPlanes = info.packed ? 1 : info.planes;
  for (int p = 0; p < AV_NUM_DATA_POINTERS; ++p) {
    av->data[p] = nullptr;
    av->linesize[p] = 0;
  }
  for (int p = 0; p < memPlanes; ++p) {
    av->data[p] = const_cast<uint8_t*>(f.planes[size_t(p)].data());
    av->linesize[p] = f.stride[size_t(p)];
  }
  av->color_range = f.colorRange == 2 ? AVCOL_RANGE_JPEG : (f.colorRange == 1 ? AVCOL_RANGE_MPEG : AVCOL_RANGE_UNSPECIFIED);
  av->colorspace = AVColorSpace(f.colorSpace);
  av->color_primaries = AVColorPrimaries(f.colorPrimaries);
  av->color_trc = AVColorTransferCharacteristic(f.colorTrc);
  return true;
}

namespace {
void copyPlanes(const AVFrame* src, VideoFrame* dst) {
  const PixelFormatInfo& info = pixelFormatInfo(dst->format);
  int memPlanes = info.packed ? 1 : info.planes;
  for (int p = 0; p < memPlanes; ++p) {
    int rows = dst->planeHeight(p);
    int rowBytes = dst->stride[size_t(p)];
    if (!src->data[p]) continue;
    for (int y = 0; y < rows; ++y)
      std::memcpy(dst->row(p, y), src->data[p] + ptrdiff_t(y) * src->linesize[p], size_t(rowBytes));
  }
}

void copyPictureInfo(const AVFrame* src, VideoFrame* dst, bool fullRange) {
  dst->pts = src->pts;
  dst->dts = src->pkt_dts;
  switch (src->pict_type) {
    case AV_PICTURE_TYPE_I: dst->pictType = PictureType::I; break;
    case AV_PICTURE_TYPE_P: dst->pictType = PictureType::P; break;
    case AV_PICTURE_TYPE_B: dst->pictType = PictureType::B; break;
    case AV_PICTURE_TYPE_S: dst->pictType = PictureType::S; break;
    case AV_PICTURE_TYPE_SI: dst->pictType = PictureType::SI; break;
    case AV_PICTURE_TYPE_SP: dst->pictType = PictureType::SP; break;
    case AV_PICTURE_TYPE_BI: dst->pictType = PictureType::BI; break;
    default: dst->pictType = PictureType::Unknown; break;
  }
#if MATS_FF_HAVE_FRAME_FLAGS
  dst->keyFrame = (src->flags & AV_FRAME_FLAG_KEY) != 0;
  dst->interlaced = (src->flags & AV_FRAME_FLAG_INTERLACED) != 0;
  dst->topFieldFirst = (src->flags & AV_FRAME_FLAG_TOP_FIELD_FIRST) != 0;
#else
  dst->keyFrame = src->key_frame != 0;
  dst->interlaced = src->interlaced_frame != 0;
  dst->topFieldFirst = src->top_field_first != 0;
#endif
  dst->repeatPict = src->repeat_pict > 0;
  dst->colorPrimaries = int(src->color_primaries);
  dst->colorTrc = int(src->color_trc);
  dst->colorSpace = int(src->colorspace);
  if (src->color_range == AVCOL_RANGE_JPEG || fullRange) dst->colorRange = 2;
  else if (src->color_range == AVCOL_RANGE_MPEG) dst->colorRange = 1;
  else dst->colorRange = 0;
  if (src->sample_aspect_ratio.num > 0 && src->sample_aspect_ratio.den > 0) {
    dst->sarNum = src->sample_aspect_ratio.num;
    dst->sarDen = src->sample_aspect_ratio.den;
  } else {
    dst->sarNum = dst->sarDen = 1;
  }
}
}  // namespace

Status avFrameToVideoFrame(const AVFrame* src, VideoFrame* dst, SwsContext** swsCache, bool convertUnsupported) {
  if (!src || !dst) return Status::Error("avFrameToVideoFrame: null");
  if (src->width <= 0 || src->height <= 0) return Status::Error("avFrameToVideoFrame: empty frame");
  bool fullRange = false;
  PixelFormat pf = fromAvPixFmt(src->format, &fullRange);
  if (pf != PixelFormat::Unknown) {
    dst->allocate(src->width, src->height, pf);
    copyPlanes(src, dst);
    copyPictureInfo(src, dst, fullRange);
    return Status::Ok();
  }
  if (!convertUnsupported) {
    const char* name = av_get_pix_fmt_name(AVPixelFormat(src->format));
    return Status::Error(std::string("unsupported pixel format ") + (name ? name : "?"));
  }
  const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(AVPixelFormat(src->format));
  if (!d) return Status::Error("unknown pixel format");
  int depth = d->comp[0].depth;
  bool gray = d->nb_components == 1 || (d->nb_components == 2 && (d->flags & AV_PIX_FMT_FLAG_ALPHA));
  AVPixelFormat target;
  if (gray) target = depth > 8 ? AV_PIX_FMT_GRAY16LE : AV_PIX_FMT_GRAY8;
  else if (d->flags & AV_PIX_FMT_FLAG_RGB) target = AV_PIX_FMT_BGRA;
  else target = depth > 8 ? AV_PIX_FMT_YUV420P10LE : AV_PIX_FMT_YUV420P;
  SwsContext* local = nullptr;
  SwsContext** cache = swsCache ? swsCache : &local;
  *cache = sws_getCachedContext(*cache, src->width, src->height, AVPixelFormat(src->format), src->width, src->height, target, SWS_BILINEAR, nullptr, nullptr, nullptr);
  if (!*cache) return Status::Error("swscale: cannot create conversion context");
  PixelFormat tpf = fromAvPixFmt(target, nullptr);
  dst->allocate(src->width, src->height, tpf);
  AVFrame tmp;
  std::memset(&tmp, 0, sizeof(tmp));
  wrapVideoFrame(*dst, &tmp);
  int rows = sws_scale(*cache, src->data, src->linesize, 0, src->height, tmp.data, tmp.linesize);
  if (local) sws_freeContext(local);
  if (rows <= 0) return Status::Error("swscale: conversion failed");
  copyPictureInfo(src, dst, src->color_range == AVCOL_RANGE_JPEG);
  if (tpf == PixelFormat::BGRA) dst->colorRange = 2;
  return Status::Ok();
}

Status convertToAvFrame(const VideoFrame& in, int avFmt, int outW, int outH, int flags, SwsContext** swsCache, AVFrame** out) {
  AVFrame src;
  std::memset(&src, 0, sizeof(src));
  if (!wrapVideoFrame(in, &src)) return Status::Error(std::string("convertToAvFrame: unsupported input format ") + pixelFormatInfo(in.format).name);
  if (outW <= 0) outW = in.width;
  if (outH <= 0) outH = in.height;
  AVFrame* dst = av_frame_alloc();
  if (!dst) return Status::Error("av_frame_alloc failed");
  dst->width = outW;
  dst->height = outH;
  dst->format = avFmt;
  int ret = av_frame_get_buffer(dst, 32);
  if (ret < 0) {
    av_frame_free(&dst);
    return Status::Error("av_frame_get_buffer: " + errorString(ret));
  }
  SwsContext* local = nullptr;
  SwsContext** cache = swsCache ? swsCache : &local;
  *cache = sws_getCachedContext(*cache, in.width, in.height, AVPixelFormat(src.format), outW, outH, AVPixelFormat(avFmt), flags, nullptr, nullptr, nullptr);
  if (!*cache) {
    av_frame_free(&dst);
    return Status::Error("swscale: cannot create context");
  }
  const AVPixFmtDescriptor* dd = av_pix_fmt_desc_get(AVPixelFormat(avFmt));
  const AVPixFmtDescriptor* sd = av_pix_fmt_desc_get(AVPixelFormat(src.format));
  bool srcRgb = sd && (sd->flags & AV_PIX_FMT_FLAG_RGB);
  bool dstRgb = dd && (dd->flags & AV_PIX_FMT_FLAG_RGB);
  if (!srcRgb) {
    int srcRange = in.colorRange == 2 ? 1 : 0;
    int dstRange = dstRgb ? 1 : srcRange;
    const int* srcCoef = sws_getCoefficients(swsColorspaceFor(in.colorSpace, in.height));
    const int* dstCoef = sws_getCoefficients(dstRgb ? SWS_CS_DEFAULT : swsColorspaceFor(in.colorSpace, in.height));
    sws_setColorspaceDetails(*cache, srcCoef, srcRange, dstCoef, dstRange, 0, 1 << 16, 1 << 16);
  }
  int rows = sws_scale(*cache, src.data, src.linesize, 0, in.height, dst->data, dst->linesize);
  if (local) sws_freeContext(local);
  if (rows <= 0) {
    av_frame_free(&dst);
    return Status::Error("swscale: conversion failed");
  }
  dst->color_range = dstRgb ? AVCOL_RANGE_JPEG : src.color_range;
  *out = dst;
  return Status::Ok();
}

AVDictionary* makeDict(const std::vector<std::pair<std::string, std::string>>& options) {
  AVDictionary* d = nullptr;
  for (const auto& kv : options) av_dict_set(&d, kv.first.c_str(), kv.second.c_str(), 0);
  return d;
}

int defaultBlockGrid(int codecId) {
  switch (codecId) {
    case AV_CODEC_ID_HEVC: return 64;
    case AV_CODEC_ID_AV1: return 64;
    case AV_CODEC_ID_VP9: return 64;
#ifdef AV_CODEC_ID_VVC
    case AV_CODEC_ID_VVC: return 128;
#endif
    default: return 16;
  }
}

const AVCodec* findDecoderByName(const std::string& name) {
  std::string n = toLower(trim(name));
  const AVCodec* c = avcodec_find_decoder_by_name(n.c_str());
  if (c) return c;
  const AVCodecDescriptor* desc = avcodec_descriptor_get_by_name(n.c_str());
  if (desc) return avcodec_find_decoder(desc->id);
  if (n == "h265" || n == "h.265") return avcodec_find_decoder(AV_CODEC_ID_HEVC);
  if (n == "avc" || n == "h.264") return avcodec_find_decoder(AV_CODEC_ID_H264);
  if (n == "mpeg2" || n == "mpeg-2") return avcodec_find_decoder(AV_CODEC_ID_MPEG2VIDEO);
  if (n == "h266" || n == "h.266") return avcodec_find_decoder_by_name("vvc");
  return nullptr;
}

namespace {
// FFmpeg codec tags are little-endian 4CCs ('a','v','c','1' -> 0x31637661).
std::string tagString(uint32_t v) {
  std::string s;
  for (int shift = 0; shift <= 24; shift += 8) {
    unsigned char c = static_cast<unsigned char>((v >> shift) & 0xFF);
    s.push_back((c >= 0x20 && c < 0x7F) ? char(c) : '.');
  }
  return s;
}

std::string tag(AVDictionary* m, const char* key) {
  AVDictionaryEntry* e = av_dict_get(m, key, nullptr, 0);
  return e && e->value ? std::string(e->value) : std::string();
}

Json dictToJson(AVDictionary* m) {
  Json j = Json::object();
  AVDictionaryEntry* e = nullptr;
  while ((e = av_dict_get(m, "", e, AV_DICT_IGNORE_SUFFIX)) != nullptr) j[e->key] = e->value ? e->value : "";
  return j;
}
}  // namespace

void describeStream(AVFormatContext* fmt, AVStream* st, StreamDescriptor* out, bool openDecoder) {
  StreamDescriptor s;
  const AVCodecParameters* par = st->codecpar;
  s.index = st->index;
  s.id = st->id;
  switch (par->codec_type) {
    case AVMEDIA_TYPE_VIDEO: s.kind = StreamDescriptor::Kind::Video; break;
    case AVMEDIA_TYPE_AUDIO: s.kind = StreamDescriptor::Kind::Audio; break;
    case AVMEDIA_TYPE_SUBTITLE: s.kind = StreamDescriptor::Kind::Subtitle; break;
    case AVMEDIA_TYPE_DATA:
    case AVMEDIA_TYPE_ATTACHMENT: s.kind = StreamDescriptor::Kind::Data; break;
    default: s.kind = StreamDescriptor::Kind::Unknown; break;
  }
  s.codec = canonicalCodecName(avcodec_get_name(par->codec_id));
  const AVCodecDescriptor* cd = avcodec_descriptor_get(par->codec_id);
  if (cd && cd->long_name) s.codecLong = cd->long_name;
  const char* prof = avcodec_profile_name(par->codec_id, par->profile);
  if (prof) s.profile = prof;
  s.level = par->level == AV_LEVEL_UNKNOWN ? -1 : par->level;
  s.bitrate = par->bit_rate;
  s.extra = Json::object();
  s.extra["codecTag"] = tagString(par->codec_tag);
  s.extra["codecTagInt"] = static_cast<long long>(par->codec_tag);
  s.extra["codecId"] = static_cast<long long>(par->codec_id);
  s.extra["timeBase"] = strf("%d/%d", st->time_base.num, st->time_base.den);
  s.extra["extradataSize"] = par->extradata_size;
  s.extra["disposition"] = static_cast<long long>(st->disposition);
  if (s.kind == StreamDescriptor::Kind::Video) {
    s.width = par->width;
    s.height = par->height;
    s.codedWidth = par->width;
    s.codedHeight = par->height;
    AVRational fr = st->avg_frame_rate;
    if (fr.num <= 0 || fr.den <= 0) fr = st->r_frame_rate;
    if (fr.num > 0 && fr.den > 0) s.frameRate = av_q2d(fr);
    if (st->r_frame_rate.num > 0 && st->r_frame_rate.den > 0) s.extra["rFrameRate"] = av_q2d(st->r_frame_rate);
    bool full = false;
    s.pixelFormat = fromAvPixFmt(par->format, &full);
    s.bitDepth = bitDepthOf(par->format);
    if (par->format != AV_PIX_FMT_NONE) {
      const char* pn = av_get_pix_fmt_name(AVPixelFormat(par->format));
      if (pn) s.extra["avPixelFormat"] = pn;
    }
    if (par->bits_per_raw_sample > 0 && s.bitDepth == 0) s.bitDepth = par->bits_per_raw_sample;
    s.interlaced = par->field_order == AV_FIELD_TT || par->field_order == AV_FIELD_BB || par->field_order == AV_FIELD_TB || par->field_order == AV_FIELD_BT;
    s.topFieldFirst = par->field_order == AV_FIELD_TT || par->field_order == AV_FIELD_TB;
    s.extra["fieldOrder"] = int(par->field_order);
    if (par->sample_aspect_ratio.num > 0 && par->sample_aspect_ratio.den > 0) {
      s.sarNum = par->sample_aspect_ratio.num;
      s.sarDen = par->sample_aspect_ratio.den;
    } else if (st->sample_aspect_ratio.num > 0 && st->sample_aspect_ratio.den > 0) {
      s.sarNum = st->sample_aspect_ratio.num;
      s.sarDen = st->sample_aspect_ratio.den;
    }
    s.colorPrimaries = int(par->color_primaries);
    s.colorTrc = int(par->color_trc);
    s.colorSpace = int(par->color_space);
    s.colorRange = par->color_range == AVCOL_RANGE_JPEG || full ? 2 : (par->color_range == AVCOL_RANGE_MPEG ? 1 : 0);
    s.chromaFormat = chromaFormatOf(par->format);
    s.hasBFrames = par->video_delay > 0;
    s.extra["videoDelay"] = par->video_delay;
    s.extra["chromaLocation"] = int(par->chroma_location);
    if (openDecoder && par->codec_id != AV_CODEC_ID_NONE) {
      const AVCodec* codec = avcodec_find_decoder(par->codec_id);
      if (codec) {
        AVCodecContext* ctx = avcodec_alloc_context3(codec);
        if (ctx && avcodec_parameters_to_context(ctx, par) >= 0) {
          ctx->thread_count = 1;
          if (avcodec_open2(ctx, codec, nullptr) >= 0) {
            if (ctx->coded_width > 0) s.codedWidth = ctx->coded_width;
            if (ctx->coded_height > 0) s.codedHeight = ctx->coded_height;
            if (ctx->has_b_frames > 0) s.hasBFrames = true;
            if (s.profile.empty()) {
              const char* p2 = avcodec_profile_name(par->codec_id, ctx->profile);
              if (p2) s.profile = p2;
            }
            if (s.level < 0 && ctx->level != AV_LEVEL_UNKNOWN) s.level = ctx->level;
            if (s.pixelFormat == PixelFormat::Unknown && ctx->pix_fmt != AV_PIX_FMT_NONE) {
              s.pixelFormat = fromAvPixFmt(ctx->pix_fmt, &full);
              s.bitDepth = bitDepthOf(ctx->pix_fmt);
              s.chromaFormat = chromaFormatOf(ctx->pix_fmt);
            }
            s.extra["decoder"] = codec->name;
          }
        }
        if (ctx) avcodec_free_context(&ctx);
      }
    }
  } else if (s.kind == StreamDescriptor::Kind::Audio) {
    s.sampleRate = par->sample_rate;
    s.channels = par->ch_layout.nb_channels;
    char buf[128] = {0};
    if (av_channel_layout_describe(&par->ch_layout, buf, sizeof(buf)) > 0) s.channelLayout = buf;
    if (par->ch_layout.order == AV_CHANNEL_ORDER_NATIVE) s.extra["channelMask"] = static_cast<unsigned long long>(par->ch_layout.u.mask);
    s.audioBitDepth = par->bits_per_raw_sample > 0 ? par->bits_per_raw_sample : par->bits_per_coded_sample;
    if (s.audioBitDepth <= 0 && par->format != AV_SAMPLE_FMT_NONE) s.audioBitDepth = av_get_bytes_per_sample(AVSampleFormat(par->format)) * 8;
    if (par->format != AV_SAMPLE_FMT_NONE) {
      const char* sn = av_get_sample_fmt_name(AVSampleFormat(par->format));
      if (sn) s.extra["sampleFormat"] = sn;
    }
    s.extra["frameSize"] = par->frame_size;
    s.extra["blockAlign"] = par->block_align;
  }
  s.language = tag(st->metadata, "language");
  s.title = tag(st->metadata, "title");
  if (s.title.empty()) s.title = tag(st->metadata, "handler_name");
  if (st->duration != AV_NOPTS_VALUE && st->duration > 0) s.durationSec = double(st->duration) * av_q2d(st->time_base);
  else if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0) s.durationSec = double(fmt->duration) / AV_TIME_BASE;
  s.frameCount = st->nb_frames;
  if (s.frameCount == 0 && s.kind == StreamDescriptor::Kind::Video && s.frameRate > 0 && st->duration != AV_NOPTS_VALUE && st->duration > 0)
    s.extra["estimatedFrameCount"] = static_cast<long long>(s.durationSec * s.frameRate + 0.5);
  if (st->start_time != AV_NOPTS_VALUE) s.startTimeSec1000 = int64_t(double(st->start_time) * av_q2d(st->time_base) * 1000.0 + 0.5);
  s.isDefault = (st->disposition & AV_DISPOSITION_DEFAULT) != 0;
  Json tags = dictToJson(st->metadata);
  if (!tags.empty()) s.extra["tags"] = tags;
  // programs containing this stream
  Json progs = Json::array();
  for (unsigned p = 0; p < fmt->nb_programs; ++p) {
    AVProgram* pr = fmt->programs[p];
    for (unsigned k = 0; k < pr->nb_stream_indexes; ++k)
      if (int(pr->stream_index[k]) == st->index) progs.push_back(pr->program_num);
  }
  if (!progs.empty()) s.extra["programs"] = progs;
  *out = s;
}

void describeFormat(AVFormatContext* fmt, const std::string& url, MediaDescriptor* out, bool openDecoders) {
  MediaDescriptor d;
  d.path = url;
  if (fmt->iformat) {
    d.container = fmt->iformat->name ? fmt->iformat->name : "";
    d.containerLong = fmt->iformat->long_name ? fmt->iformat->long_name : "";
  }
  if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0) d.durationSec = double(fmt->duration) / AV_TIME_BASE;
  d.bitrate = fmt->bit_rate;
  if (fmt->pb) {
    int64_t sz = avio_size(fmt->pb);
    if (sz > 0) d.sizeBytes = sz;
  }
  if (d.sizeBytes == 0 && !isUrl(url)) d.sizeBytes = int64_t(fileSize(url));
  if (d.bitrate == 0 && d.durationSec > 0 && d.sizeBytes > 0) d.bitrate = int64_t(double(d.sizeBytes) * 8.0 / d.durationSec);
  if (fmt->start_time != AV_NOPTS_VALUE) d.startTimeSec = double(fmt->start_time) / AV_TIME_BASE;
  d.metadata = Json::object();
  Json tags = dictToJson(fmt->metadata);
  if (!tags.empty()) d.metadata["tags"] = tags;
  d.metadata["nbStreams"] = static_cast<long long>(fmt->nb_streams);
  d.metadata["nbPrograms"] = static_cast<long long>(fmt->nb_programs);
  if (fmt->nb_programs > 0) {
    Json progs = Json::array();
    for (unsigned p = 0; p < fmt->nb_programs; ++p) {
      AVProgram* pr = fmt->programs[p];
      Json pj = Json::object();
      pj["id"] = pr->id;
      pj["number"] = pr->program_num;
      pj["pmtPid"] = pr->pmt_pid;
      pj["pcrPid"] = pr->pcr_pid;
      pj["name"] = tag(pr->metadata, "service_name");
      pj["provider"] = tag(pr->metadata, "service_provider");
      Json sidx = Json::array();
      Json pids = Json::array();
      for (unsigned k = 0; k < pr->nb_stream_indexes; ++k) {
        sidx.push_back(static_cast<long long>(pr->stream_index[k]));
        if (pr->stream_index[k] < fmt->nb_streams) pids.push_back(fmt->streams[pr->stream_index[k]]->id);
      }
      pj["streams"] = sidx;
      pj["pids"] = pids;
      Json ptags = dictToJson(pr->metadata);
      if (!ptags.empty()) pj["tags"] = ptags;
      progs.push_back(pj);
    }
    d.metadata["programs"] = progs;
  }
  for (unsigned i = 0; i < fmt->nb_streams; ++i) {
    StreamDescriptor s;
    describeStream(fmt, fmt->streams[i], &s, openDecoders);
    d.streams.push_back(s);
  }
  *out = d;
}

}  // namespace ff
}  // namespace media
}  // namespace mats
