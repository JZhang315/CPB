#include "mats/media/VideoDecoder.h"

#include <algorithm>
#include <cstring>
#include <deque>

#include "FfmpegCommon.h"
#include "mats/core/Log.h"
#include "mats/core/StringUtil.h"
#include "mats/media/FfmpegLog.h"
#include "mats/media/MediaProbe.h"

namespace mats {
namespace media {

namespace {
struct PacketMeta {
  int64_t index = -1;
  int size = 0;
  int64_t pos = -1;
  int64_t dts = INT64_MIN;
};
}  // namespace

struct VideoDecoder::Impl {
  AVCodecContext* ctx = nullptr;
  const AVCodec* codec = nullptr;
  AVCodecParserContext* parser = nullptr;
  AVPacket* pkt = nullptr;
  AVFrame* frame = nullptr;
  SwsContext* sws = nullptr;
  std::deque<VideoFrame> pending;
  VideoDecoderOptions options;
  StreamDescriptor stream;
  int streamIndex = -1;
  AVRational timeBase{1, 90000};
  int64_t errors = 0, frames = 0, packets = 0;
  bool flushed = false;
  bool raw = false;
  Status lastError;
  int blockGrid = 16;
  // fallback meta when opaque propagation is unavailable
  std::deque<PacketMeta> metaQueue;

  void applyOptions() {
    ctx->thread_count = options.threads > 0 ? options.threads : 0;
    ctx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    if (options.exportMotionVectors) {
      ctx->flags2 |= AV_CODEC_FLAG2_EXPORT_MVS;
      ctx->export_side_data |= AV_CODEC_EXPORT_DATA_MVS;
    }
    if (options.exportQp) ctx->export_side_data |= AV_CODEC_EXPORT_DATA_VIDEO_ENC_PARAMS;
    switch (options.skipFrame) {
      case SkipFrameMode::NonRef: ctx->skip_frame = AVDISCARD_NONREF; break;
      case SkipFrameMode::Bidir: ctx->skip_frame = AVDISCARD_BIDIR; break;
      case SkipFrameMode::NonIntra: ctx->skip_frame = AVDISCARD_NONINTRA; break;
      case SkipFrameMode::NonKey: ctx->skip_frame = AVDISCARD_NONKEY; break;
      default: break;
    }
    if (options.skipLoopFilter) ctx->skip_loop_filter = AVDISCARD_ALL;
    if (options.lowres > 0) {
      int maxLow = int(codec->max_lowres);
      ctx->lowres = std::min(options.lowres, maxLow);
    }
#if MATS_FF_HAVE_COPY_OPAQUE
    ctx->flags |= AV_CODEC_FLAG_COPY_OPAQUE;
#endif
    ctx->pkt_timebase = timeBase;
  }

  Status allocCommon() {
    pkt = av_packet_alloc();
    frame = av_frame_alloc();
    if (!pkt || !frame) return Status::Error("VideoDecoder: out of memory");
    blockGrid = ff::defaultBlockGrid(ctx->codec_id);
    return Status::Ok();
  }

  void closeAll() {
    if (parser) av_parser_close(parser);
    parser = nullptr;
    if (ctx) avcodec_free_context(&ctx);
    if (pkt) av_packet_free(&pkt);
    if (frame) av_frame_free(&frame);
    if (sws) sws_freeContext(sws);
    sws = nullptr;
    pending.clear();
    metaQueue.clear();
    codec = nullptr;
    flushed = false;
    errors = frames = packets = 0;
    streamIndex = -1;
  }

  // Drains all available frames into `pending`.
  void drain() {
    while (true) {
      int ret = avcodec_receive_frame(ctx, frame);
      if (ret < 0) break;
      VideoFrame vf;
      if (convert(&vf)) pending.push_back(std::move(vf));
      av_frame_unref(frame);
    }
  }

  Status sendAvPacket(AVPacket* p) {
    ++packets;
    int ret = avcodec_send_packet(ctx, p);
    if (ret == AVERROR(EAGAIN)) {
      drain();
      ret = avcodec_send_packet(ctx, p);
    }
    if (ret < 0 && ret != AVERROR_EOF) {
      ++errors;
      lastError = Status::Error("VideoDecoder: send failed: " + ff::errorString(ret));
      return lastError;
    }
    return Status::Ok();
  }

  bool convert(VideoFrame* out) {
    Status s = ff::avFrameToVideoFrame(frame, out, &sws, options.convertUnsupportedFormats);
    if (!s.ok()) {
      ++errors;
      lastError = s;
      return false;
    }
    int64_t pts = frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp : frame->pts;
    out->pts = pts == AV_NOPTS_VALUE ? INT64_MIN : pts;
    out->dts = frame->pkt_dts == AV_NOPTS_VALUE ? INT64_MIN : frame->pkt_dts;
    out->timeSec = out->pts != INT64_MIN ? double(out->pts) * av_q2d(timeBase) : -1.0;
    PacketMeta meta;
    bool haveMeta = false;
#if MATS_FF_HAVE_COPY_OPAQUE
    if (frame->opaque_ref && frame->opaque_ref->size >= sizeof(PacketMeta)) {
      std::memcpy(&meta, frame->opaque_ref->data, sizeof(PacketMeta));
      haveMeta = true;
    }
#else
    meta.size = frame->pkt_size;
    meta.pos = frame->pkt_pos;
    meta.index = frames;
    haveMeta = true;
#endif
    out->displayIndex = frames;
    out->frameIndex = haveMeta && meta.index >= 0 ? meta.index : frames;
    out->codedPictureNumber = int(out->frameIndex);
    out->pktSize = haveMeta ? meta.size : 0;
    out->pktPos = haveMeta ? meta.pos : -1;
    // analysis side data
    auto analysis = std::make_shared<FrameAnalysis>();
    analysis->blockGridW = analysis->blockGridH = blockGrid;
    bool haveAnalysis = false;
    if (const AVFrameSideData* sd = av_frame_get_side_data(frame, AV_FRAME_DATA_MOTION_VECTORS)) {
      const AVMotionVector* mvs = reinterpret_cast<const AVMotionVector*>(sd->data);
      size_t n = sd->size / sizeof(AVMotionVector);
      analysis->motionVectors.reserve(n);
      for (size_t i = 0; i < n; ++i) {
        const AVMotionVector& m = mvs[i];
        MotionVector v;
        v.source = m.source;
        v.w = m.w;
        v.h = m.h;
        v.srcX = m.src_x;
        v.srcY = m.src_y;
        v.dstX = m.dst_x;
        v.dstY = m.dst_y;
        v.motionX = m.motion_x;
        v.motionY = m.motion_y;
        v.motionScale = m.motion_scale;
        v.flags = m.flags;
        analysis->motionVectors.push_back(v);
      }
      haveAnalysis = true;
    }
    if (const AVFrameSideData* sd = av_frame_get_side_data(frame, AV_FRAME_DATA_VIDEO_ENC_PARAMS)) {
      AVVideoEncParams* par = reinterpret_cast<AVVideoEncParams*>(sd->data);
      if (par->nb_blocks > 0) {
        analysis->blocks.reserve(par->nb_blocks);
        int qmin = 1 << 30, qmax = -1;
        double qsum = 0;
        for (unsigned i = 0; i < par->nb_blocks; ++i) {
          const AVVideoBlockParams* b = av_video_enc_params_block(par, i);
          BlockParams bp;
          bp.x = b->src_x;
          bp.y = b->src_y;
          bp.w = b->w;
          bp.h = b->h;
          bp.qp = int(par->qp + b->delta_qp);
          analysis->blocks.push_back(bp);
          qmin = std::min(qmin, bp.qp);
          qmax = std::max(qmax, bp.qp);
          qsum += bp.qp;
        }
        analysis->qpMin = qmin;
        analysis->qpMax = qmax;
        analysis->qpAvg = qsum / double(par->nb_blocks);
        if (!analysis->blocks.empty()) {
          analysis->blockGridW = analysis->blocks.front().w > 0 ? analysis->blocks.front().w : blockGrid;
          analysis->blockGridH = analysis->blocks.front().h > 0 ? analysis->blocks.front().h : blockGrid;
        }
      } else {
        analysis->qpMin = analysis->qpMax = int(par->qp);
        analysis->qpAvg = double(par->qp);
      }
      haveAnalysis = true;
    }
    if (haveAnalysis || options.exportMotionVectors || options.exportQp) out->analysis = analysis;
    else out->analysis = std::make_shared<FrameAnalysis>(*analysis);  // grid only
    bool corrupt = false;
#if MATS_FF_HAVE_FRAME_FLAGS
    corrupt = (frame->flags & AV_FRAME_FLAG_CORRUPT) != 0;
#endif
    if (frame->decode_error_flags != 0) corrupt = true;
    if (corrupt) ++errors;
    ++frames;
    // keep the stream descriptor up to date (raw streams learn their size from the first frame)
    if (stream.width != out->width || stream.height != out->height || stream.pixelFormat != out->format) {
      stream.width = out->width;
      stream.height = out->height;
      stream.pixelFormat = out->format;
      stream.bitDepth = out->bitDepth();
      stream.codedWidth = ctx->coded_width;
      stream.codedHeight = ctx->coded_height;
      stream.chromaFormat = ff::chromaFormatOf(ctx->pix_fmt);
      if (stream.profile.empty()) {
        const char* p = avcodec_profile_name(ctx->codec_id, ctx->profile);
        if (p) stream.profile = p;
      }
      if (stream.level < 0 && ctx->level != AV_LEVEL_UNKNOWN) stream.level = ctx->level;
      if (ctx->framerate.num > 0 && ctx->framerate.den > 0 && stream.frameRate <= 0) stream.frameRate = av_q2d(ctx->framerate);
      stream.hasBFrames = ctx->has_b_frames > 0;
      stream.colorPrimaries = out->colorPrimaries;
      stream.colorTrc = out->colorTrc;
      stream.colorSpace = out->colorSpace;
      stream.colorRange = out->colorRange;
      stream.sarNum = out->sarNum;
      stream.sarDen = out->sarDen;
    }
    return true;
  }

  void attachMeta(AVPacket* p, const PacketMeta& meta) {
#if MATS_FF_HAVE_COPY_OPAQUE
    p->opaque_ref = av_buffer_alloc(sizeof(PacketMeta));
    if (p->opaque_ref) std::memcpy(p->opaque_ref->data, &meta, sizeof(PacketMeta));
#else
    (void)p;
    (void)meta;
#endif
  }
};

VideoDecoder::VideoDecoder() : impl_(new Impl) {}
VideoDecoder::~VideoDecoder() { close(); }

Status VideoDecoder::open(const Demuxer& demuxer, int streamIndex, const VideoDecoderOptions& options) {
  close();
  ensureFfmpegInitialized();
  AVStream* st = DemuxerAccess::stream(demuxer, streamIndex);
  if (!st) return Status::Error(strf("VideoDecoder: invalid stream index %d", streamIndex));
  if (st->codecpar->codec_type != AVMEDIA_TYPE_VIDEO) return Status::Error(strf("VideoDecoder: stream %d is not video", streamIndex));
  impl_->codec = avcodec_find_decoder(st->codecpar->codec_id);
  if (!impl_->codec) return Status::Error(std::string("VideoDecoder: no decoder for ") + avcodec_get_name(st->codecpar->codec_id));
  impl_->ctx = avcodec_alloc_context3(impl_->codec);
  if (!impl_->ctx) return Status::Error("VideoDecoder: out of memory");
  int ret = avcodec_parameters_to_context(impl_->ctx, st->codecpar);
  if (ret < 0) {
    close();
    return Status::Error("VideoDecoder: parameters_to_context: " + ff::errorString(ret));
  }
  impl_->options = options;
  impl_->timeBase = st->time_base;
  impl_->streamIndex = streamIndex;
  impl_->applyOptions();
  ret = avcodec_open2(impl_->ctx, impl_->codec, nullptr);
  if (ret < 0) {
    close();
    return Status::Error("VideoDecoder: cannot open decoder: " + ff::errorString(ret));
  }
  Status s = impl_->allocCommon();
  if (!s.ok()) {
    close();
    return s;
  }
  const MediaDescriptor& d = demuxer.descriptor();
  for (const StreamDescriptor& sd : d.streams)
    if (sd.index == streamIndex) impl_->stream = sd;
  impl_->stream.extra["decoder"] = impl_->codec->name;
  impl_->raw = false;
  return Status::Ok();
}

Status VideoDecoder::openRaw(const std::string& codecName, const VideoDecoderOptions& options, int timeBaseNum, int timeBaseDen) {
  close();
  ensureFfmpegInitialized();
  impl_->codec = ff::findDecoderByName(codecName);
  if (!impl_->codec) return Status::Error("VideoDecoder: unknown codec '" + codecName + "'");
  if (impl_->codec->type != AVMEDIA_TYPE_VIDEO) return Status::Error("VideoDecoder: '" + codecName + "' is not a video codec");
  impl_->ctx = avcodec_alloc_context3(impl_->codec);
  if (!impl_->ctx) return Status::Error("VideoDecoder: out of memory");
  impl_->options = options;
  impl_->timeBase.num = timeBaseNum > 0 ? timeBaseNum : 1;
  impl_->timeBase.den = timeBaseDen > 0 ? timeBaseDen : 90000;
  impl_->applyOptions();
  int ret = avcodec_open2(impl_->ctx, impl_->codec, nullptr);
  if (ret < 0) {
    close();
    return Status::Error("VideoDecoder: cannot open decoder: " + ff::errorString(ret));
  }
  impl_->parser = av_parser_init(impl_->codec->id);
  if (!impl_->parser) {
    close();
    return Status::Error("VideoDecoder: no parser for '" + codecName + "'");
  }
  Status s = impl_->allocCommon();
  if (!s.ok()) {
    close();
    return s;
  }
  impl_->stream = StreamDescriptor();
  impl_->stream.index = 0;
  impl_->stream.kind = StreamDescriptor::Kind::Video;
  impl_->stream.codec = canonicalCodecName(avcodec_get_name(impl_->codec->id));
  const AVCodecDescriptor* cd = avcodec_descriptor_get(impl_->codec->id);
  if (cd && cd->long_name) impl_->stream.codecLong = cd->long_name;
  impl_->stream.extra = Json::object();
  impl_->stream.extra["decoder"] = impl_->codec->name;
  impl_->stream.extra["timeBase"] = strf("%d/%d", impl_->timeBase.num, impl_->timeBase.den);
  impl_->streamIndex = 0;
  impl_->raw = true;
  return Status::Ok();
}

void VideoDecoder::close() { impl_->closeAll(); }
bool VideoDecoder::isOpen() const { return impl_->ctx != nullptr; }

Status VideoDecoder::send(const MediaPacket& packet) {
  if (!impl_->ctx) return Status::Error("VideoDecoder: not open");
  AVPacket* p = impl_->pkt;
  av_packet_unref(p);
  int ret = av_new_packet(p, packet.size);
  if (ret < 0) return Status::Error("VideoDecoder: out of memory");
  if (packet.size > 0) std::memcpy(p->data, packet.data.data(), size_t(packet.size));
  p->pts = packet.pts == INT64_MIN ? AV_NOPTS_VALUE : packet.pts;
  p->dts = packet.dts == INT64_MIN ? AV_NOPTS_VALUE : packet.dts;
  p->duration = packet.duration;
  p->pos = packet.pos;
  p->flags = packet.flags;
  p->stream_index = packet.streamIndex;
  PacketMeta meta;
  meta.index = impl_->packets;
  meta.size = packet.size;
  meta.pos = packet.pos;
  meta.dts = packet.dts;
  impl_->attachMeta(p, meta);
  Status s = impl_->sendAvPacket(p);
  av_packet_unref(p);
  return s;
}

Status VideoDecoder::sendRaw(const uint8_t* data, size_t size, int64_t pts, int64_t pos) {
  if (!impl_->ctx) return Status::Error("VideoDecoder: not open");
  if (!impl_->parser) return Status::Error("VideoDecoder: sendRaw requires openRaw()");
  const uint8_t* in = data;
  size_t remaining = size;
  Status result = Status::Ok();
  do {
    uint8_t* outData = nullptr;
    int outSize = 0;
    int used = av_parser_parse2(impl_->parser, impl_->ctx, &outData, &outSize, in, int(remaining), pts == INT64_MIN ? AV_NOPTS_VALUE : pts,
                                AV_NOPTS_VALUE, pos);
    if (used < 0) {
      ++impl_->errors;
      return Status::Error("VideoDecoder: parser error");
    }
    in += used;
    remaining -= size_t(used);
    if (outSize > 0) {
      AVPacket* p = impl_->pkt;
      av_packet_unref(p);
      if (av_new_packet(p, outSize) < 0) return Status::Error("VideoDecoder: out of memory");
      std::memcpy(p->data, outData, size_t(outSize));
      p->pts = impl_->parser->pts;
      p->dts = impl_->parser->dts;
      p->pos = impl_->parser->pos;
      if (impl_->parser->key_frame == 1) p->flags |= AV_PKT_FLAG_KEY;
      PacketMeta meta;
      meta.index = impl_->packets;
      meta.size = outSize;
      meta.pos = impl_->parser->pos;
      meta.dts = p->dts;
      impl_->attachMeta(p, meta);
      Status s = impl_->sendAvPacket(p);
      av_packet_unref(p);
      if (!s.ok()) result = s;
    }
  } while (remaining > 0);
  return result;
}

DecodeResult VideoDecoder::receive(VideoFrame* out) {
  if (!impl_->ctx || !out) return DecodeResult::Error;
  if (!impl_->pending.empty()) {
    *out = std::move(impl_->pending.front());
    impl_->pending.pop_front();
    return DecodeResult::Frame;
  }
  while (true) {
    int ret = avcodec_receive_frame(impl_->ctx, impl_->frame);
    if (ret == AVERROR(EAGAIN)) return DecodeResult::NeedInput;
    if (ret == AVERROR_EOF) return DecodeResult::Eof;
    if (ret < 0) {
      ++impl_->errors;
      impl_->lastError = Status::Error("VideoDecoder: receive failed: " + ff::errorString(ret));
      return DecodeResult::Error;
    }
    bool ok = impl_->convert(out);
    av_frame_unref(impl_->frame);
    if (ok) return DecodeResult::Frame;
    // conversion failed: skip this frame and try the next one
  }
}

Status VideoDecoder::flush() {
  if (!impl_->ctx) return Status::Error("VideoDecoder: not open");
  if (impl_->parser) {
    // flush the parser (size 0) so the last access unit is emitted
    sendRaw(nullptr, 0);
  }
  if (!impl_->flushed) {
    int ret = avcodec_send_packet(impl_->ctx, nullptr);
    if (ret == AVERROR(EAGAIN)) {
      impl_->drain();
      ret = avcodec_send_packet(impl_->ctx, nullptr);
    }
    impl_->flushed = true;
    if (ret < 0 && ret != AVERROR_EOF) return Status::Error("VideoDecoder: flush failed: " + ff::errorString(ret));
  }
  return Status::Ok();
}

void VideoDecoder::reset() {
  if (!impl_->ctx) return;
  avcodec_flush_buffers(impl_->ctx);
  impl_->pending.clear();
  impl_->flushed = false;
  if (impl_->parser) {
    av_parser_close(impl_->parser);
    impl_->parser = av_parser_init(impl_->codec->id);
  }
}

int64_t VideoDecoder::decodeErrors() const { return impl_->errors; }
int64_t VideoDecoder::framesDecoded() const { return impl_->frames; }
int64_t VideoDecoder::packetsSent() const { return impl_->packets; }
std::string VideoDecoder::codecName() const { return impl_->codec ? impl_->codec->name : ""; }
const StreamDescriptor& VideoDecoder::stream() const { return impl_->stream; }
int VideoDecoder::streamIndex() const { return impl_->streamIndex; }
Status VideoDecoder::lastError() const { return impl_->lastError; }

}  // namespace media
}  // namespace mats
