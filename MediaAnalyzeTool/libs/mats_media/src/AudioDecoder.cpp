#include "mats/media/AudioDecoder.h"

#include <cstring>
#include <deque>

#include "FfmpegCommon.h"
#include "mats/core/StringUtil.h"
#include "mats/media/FfmpegLog.h"
#include "mats/media/MediaProbe.h"

namespace mats {
namespace media {

namespace {
struct PacketMeta {
  int size = 0;
  int64_t pos = -1;
};
}  // namespace

struct AudioDecoder::Impl {
  AVCodecContext* ctx = nullptr;
  const AVCodec* codec = nullptr;
  AVCodecParserContext* parser = nullptr;
  AVPacket* pkt = nullptr;
  AVFrame* frame = nullptr;
  SwrContext* swr = nullptr;
  AVChannelLayout swrInLayout{};
  AVChannelLayout outLayout{};
  int swrInRate = 0;
  int swrInFmt = -1;
  std::deque<AudioFrame> pending;
  AudioDecoderOptions options;
  StreamDescriptor stream;
  int streamIndex = -1;
  AVRational timeBase{1, 90000};
  int64_t errors = 0, frames = 0, packets = 0;
  bool flushed = false;
  Status lastError;

  void closeAll() {
    if (parser) av_parser_close(parser);
    parser = nullptr;
    if (ctx) avcodec_free_context(&ctx);
    if (pkt) av_packet_free(&pkt);
    if (frame) av_frame_free(&frame);
    if (swr) swr_free(&swr);
    av_channel_layout_uninit(&swrInLayout);
    av_channel_layout_uninit(&outLayout);
    pending.clear();
    codec = nullptr;
    flushed = false;
    errors = frames = packets = 0;
    streamIndex = -1;
    swrInRate = 0;
    swrInFmt = -1;
  }

  Status allocCommon() {
    pkt = av_packet_alloc();
    frame = av_frame_alloc();
    if (!pkt || !frame) return Status::Error("AudioDecoder: out of memory");
#if MATS_FF_HAVE_COPY_OPAQUE
    ctx->flags |= AV_CODEC_FLAG_COPY_OPAQUE;
#endif
    ctx->pkt_timebase = timeBase;
    return Status::Ok();
  }

  bool ensureSwr() {
    bool same = swr && av_channel_layout_compare(&swrInLayout, &frame->ch_layout) == 0 && swrInRate == frame->sample_rate && swrInFmt == frame->format;
    if (same) return true;
    if (swr) swr_free(&swr);
    av_channel_layout_uninit(&swrInLayout);
    av_channel_layout_uninit(&outLayout);
    av_channel_layout_copy(&swrInLayout, &frame->ch_layout);
    if (options.downmixStereo && frame->ch_layout.nb_channels > 2) {
      av_channel_layout_default(&outLayout, 2);
    } else {
      av_channel_layout_copy(&outLayout, &frame->ch_layout);
      if (outLayout.order == AV_CHANNEL_ORDER_UNSPEC) {
        int n = outLayout.nb_channels;
        av_channel_layout_uninit(&outLayout);
        av_channel_layout_default(&outLayout, n);
      }
    }
    swrInRate = frame->sample_rate;
    swrInFmt = frame->format;
    int outRate = options.outSampleRate > 0 ? options.outSampleRate : frame->sample_rate;
    int ret = swr_alloc_set_opts2(&swr, &outLayout, AV_SAMPLE_FMT_FLT, outRate, &frame->ch_layout, AVSampleFormat(frame->format), frame->sample_rate, 0, nullptr);
    if (ret < 0 || !swr) return false;
    if (swr_init(swr) < 0) {
      swr_free(&swr);
      return false;
    }
    return true;
  }

  bool convert(AudioFrame* out) {
    if (!ensureSwr()) {
      ++errors;
      lastError = Status::Error("AudioDecoder: cannot initialise resampler");
      return false;
    }
    int outRate = options.outSampleRate > 0 ? options.outSampleRate : frame->sample_rate;
    int outCh = outLayout.nb_channels;
    int maxOut = swr_get_out_samples(swr, frame->nb_samples);
    if (maxOut <= 0) maxOut = frame->nb_samples + 256;
    out->samples.resize(size_t(maxOut) * size_t(outCh));
    uint8_t* outPtr = reinterpret_cast<uint8_t*>(out->samples.data());
    int n = swr_convert(swr, &outPtr, maxOut, const_cast<const uint8_t**>(frame->extended_data), frame->nb_samples);
    if (n < 0) {
      ++errors;
      lastError = Status::Error("AudioDecoder: resampling failed");
      return false;
    }
    out->samples.resize(size_t(n) * size_t(outCh));
    out->sampleRate = outRate;
    out->channels = outCh;
    out->nbSamples = n;
    int64_t pts = frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp : frame->pts;
    out->pts = pts == AV_NOPTS_VALUE ? INT64_MIN : pts;
    out->timeSec = out->pts != INT64_MIN ? double(out->pts) * av_q2d(timeBase) : -1.0;
    out->streamIndex = streamIndex;
    out->channelLayout = outLayout.order == AV_CHANNEL_ORDER_NATIVE ? outLayout.u.mask : 0;
    out->pktSize = 0;
#if MATS_FF_HAVE_COPY_OPAQUE
    if (frame->opaque_ref && frame->opaque_ref->size >= sizeof(PacketMeta)) {
      PacketMeta meta;
      std::memcpy(&meta, frame->opaque_ref->data, sizeof(PacketMeta));
      out->pktSize = meta.size;
    }
#else
    out->pktSize = frame->pkt_size;
#endif
    ++frames;
    if (stream.sampleRate != frame->sample_rate || stream.channels != frame->ch_layout.nb_channels) {
      stream.sampleRate = frame->sample_rate;
      stream.channels = frame->ch_layout.nb_channels;
      char buf[128] = {0};
      if (av_channel_layout_describe(&frame->ch_layout, buf, sizeof(buf)) > 0) stream.channelLayout = buf;
      if (stream.audioBitDepth == 0) stream.audioBitDepth = ctx->bits_per_raw_sample > 0 ? ctx->bits_per_raw_sample : av_get_bytes_per_sample(AVSampleFormat(frame->format)) * 8;
    }
    return true;
  }

  void drain() {
    while (avcodec_receive_frame(ctx, frame) >= 0) {
      AudioFrame af;
      if (convert(&af)) pending.push_back(std::move(af));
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
      lastError = Status::Error("AudioDecoder: send failed: " + ff::errorString(ret));
      return lastError;
    }
    return Status::Ok();
  }

  void attachMeta(AVPacket* p, int size, int64_t pos) {
#if MATS_FF_HAVE_COPY_OPAQUE
    PacketMeta meta;
    meta.size = size;
    meta.pos = pos;
    p->opaque_ref = av_buffer_alloc(sizeof(PacketMeta));
    if (p->opaque_ref) std::memcpy(p->opaque_ref->data, &meta, sizeof(PacketMeta));
#else
    (void)p;
    (void)size;
    (void)pos;
#endif
  }
};

AudioDecoder::AudioDecoder() : impl_(new Impl) {}
AudioDecoder::~AudioDecoder() { close(); }

Status AudioDecoder::open(const Demuxer& demuxer, int streamIndex, const AudioDecoderOptions& options) {
  close();
  ensureFfmpegInitialized();
  AVStream* st = DemuxerAccess::stream(demuxer, streamIndex);
  if (!st) return Status::Error(strf("AudioDecoder: invalid stream index %d", streamIndex));
  if (st->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) return Status::Error(strf("AudioDecoder: stream %d is not audio", streamIndex));
  impl_->codec = avcodec_find_decoder(st->codecpar->codec_id);
  if (!impl_->codec) return Status::Error(std::string("AudioDecoder: no decoder for ") + avcodec_get_name(st->codecpar->codec_id));
  impl_->ctx = avcodec_alloc_context3(impl_->codec);
  if (!impl_->ctx) return Status::Error("AudioDecoder: out of memory");
  int ret = avcodec_parameters_to_context(impl_->ctx, st->codecpar);
  if (ret < 0) {
    close();
    return Status::Error("AudioDecoder: parameters_to_context: " + ff::errorString(ret));
  }
  impl_->options = options;
  impl_->timeBase = st->time_base;
  impl_->streamIndex = streamIndex;
  Status s = impl_->allocCommon();
  if (!s.ok()) {
    close();
    return s;
  }
  ret = avcodec_open2(impl_->ctx, impl_->codec, nullptr);
  if (ret < 0) {
    close();
    return Status::Error("AudioDecoder: cannot open decoder: " + ff::errorString(ret));
  }
  for (const StreamDescriptor& sd : demuxer.descriptor().streams)
    if (sd.index == streamIndex) impl_->stream = sd;
  impl_->stream.extra["decoder"] = impl_->codec->name;
  return Status::Ok();
}

Status AudioDecoder::openRaw(const std::string& codecName, const AudioDecoderOptions& options, int timeBaseNum, int timeBaseDen) {
  close();
  ensureFfmpegInitialized();
  impl_->codec = ff::findDecoderByName(codecName);
  if (!impl_->codec) return Status::Error("AudioDecoder: unknown codec '" + codecName + "'");
  if (impl_->codec->type != AVMEDIA_TYPE_AUDIO) return Status::Error("AudioDecoder: '" + codecName + "' is not an audio codec");
  impl_->ctx = avcodec_alloc_context3(impl_->codec);
  if (!impl_->ctx) return Status::Error("AudioDecoder: out of memory");
  impl_->options = options;
  impl_->timeBase.num = timeBaseNum > 0 ? timeBaseNum : 1;
  impl_->timeBase.den = timeBaseDen > 0 ? timeBaseDen : 90000;
  Status s = impl_->allocCommon();
  if (!s.ok()) {
    close();
    return s;
  }
  int ret = avcodec_open2(impl_->ctx, impl_->codec, nullptr);
  if (ret < 0) {
    close();
    return Status::Error("AudioDecoder: cannot open decoder: " + ff::errorString(ret));
  }
  impl_->parser = av_parser_init(impl_->codec->id);
  if (!impl_->parser) {
    close();
    return Status::Error("AudioDecoder: no parser for '" + codecName + "'");
  }
  impl_->stream = StreamDescriptor();
  impl_->stream.index = 0;
  impl_->stream.kind = StreamDescriptor::Kind::Audio;
  impl_->stream.codec = canonicalCodecName(avcodec_get_name(impl_->codec->id));
  impl_->stream.extra = Json::object();
  impl_->stream.extra["decoder"] = impl_->codec->name;
  impl_->streamIndex = 0;
  return Status::Ok();
}

void AudioDecoder::close() { impl_->closeAll(); }
bool AudioDecoder::isOpen() const { return impl_->ctx != nullptr; }

Status AudioDecoder::send(const MediaPacket& packet) {
  if (!impl_->ctx) return Status::Error("AudioDecoder: not open");
  AVPacket* p = impl_->pkt;
  av_packet_unref(p);
  if (av_new_packet(p, packet.size) < 0) return Status::Error("AudioDecoder: out of memory");
  if (packet.size > 0) std::memcpy(p->data, packet.data.data(), size_t(packet.size));
  p->pts = packet.pts == INT64_MIN ? AV_NOPTS_VALUE : packet.pts;
  p->dts = packet.dts == INT64_MIN ? AV_NOPTS_VALUE : packet.dts;
  p->duration = packet.duration;
  p->pos = packet.pos;
  p->flags = packet.flags;
  impl_->attachMeta(p, packet.size, packet.pos);
  Status s = impl_->sendAvPacket(p);
  av_packet_unref(p);
  return s;
}

Status AudioDecoder::sendRaw(const uint8_t* data, size_t size, int64_t pts) {
  if (!impl_->ctx) return Status::Error("AudioDecoder: not open");
  if (!impl_->parser) return Status::Error("AudioDecoder: sendRaw requires openRaw()");
  const uint8_t* in = data;
  size_t remaining = size;
  Status result = Status::Ok();
  do {
    uint8_t* outData = nullptr;
    int outSize = 0;
    int used = av_parser_parse2(impl_->parser, impl_->ctx, &outData, &outSize, in, int(remaining), pts == INT64_MIN ? AV_NOPTS_VALUE : pts, AV_NOPTS_VALUE, -1);
    if (used < 0) {
      ++impl_->errors;
      return Status::Error("AudioDecoder: parser error");
    }
    in += used;
    remaining -= size_t(used);
    if (outSize > 0) {
      AVPacket* p = impl_->pkt;
      av_packet_unref(p);
      if (av_new_packet(p, outSize) < 0) return Status::Error("AudioDecoder: out of memory");
      std::memcpy(p->data, outData, size_t(outSize));
      p->pts = impl_->parser->pts;
      p->dts = impl_->parser->dts;
      impl_->attachMeta(p, outSize, impl_->parser->pos);
      Status s = impl_->sendAvPacket(p);
      av_packet_unref(p);
      if (!s.ok()) result = s;
    }
  } while (remaining > 0);
  return result;
}

DecodeResult AudioDecoder::receive(AudioFrame* out) {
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
      impl_->lastError = Status::Error("AudioDecoder: receive failed: " + ff::errorString(ret));
      return DecodeResult::Error;
    }
    bool ok = impl_->convert(out);
    av_frame_unref(impl_->frame);
    if (ok) return DecodeResult::Frame;
  }
}

Status AudioDecoder::flush() {
  if (!impl_->ctx) return Status::Error("AudioDecoder: not open");
  if (impl_->parser) sendRaw(nullptr, 0);
  if (!impl_->flushed) {
    int ret = avcodec_send_packet(impl_->ctx, nullptr);
    if (ret == AVERROR(EAGAIN)) {
      impl_->drain();
      ret = avcodec_send_packet(impl_->ctx, nullptr);
    }
    impl_->flushed = true;
    if (ret < 0 && ret != AVERROR_EOF) return Status::Error("AudioDecoder: flush failed: " + ff::errorString(ret));
  }
  return Status::Ok();
}

void AudioDecoder::reset() {
  if (!impl_->ctx) return;
  avcodec_flush_buffers(impl_->ctx);
  impl_->pending.clear();
  impl_->flushed = false;
  if (impl_->parser) {
    av_parser_close(impl_->parser);
    impl_->parser = av_parser_init(impl_->codec->id);
  }
}

int64_t AudioDecoder::decodeErrors() const { return impl_->errors; }
int64_t AudioDecoder::framesDecoded() const { return impl_->frames; }
std::string AudioDecoder::codecName() const { return impl_->codec ? impl_->codec->name : ""; }
const StreamDescriptor& AudioDecoder::stream() const { return impl_->stream; }
int AudioDecoder::streamIndex() const { return impl_->streamIndex; }
Status AudioDecoder::lastError() const { return impl_->lastError; }

}  // namespace media
}  // namespace mats
