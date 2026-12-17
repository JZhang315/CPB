#include "mats/media/Demuxer.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

#include "FfmpegCommon.h"
#include "mats/core/Log.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/media/FfmpegLog.h"

namespace mats {
namespace media {

// ------------------------------------------------------------------------------------------------- PushSource

PushSource::PushSource(size_t maxBytes) : maxBytes_(maxBytes ? maxBytes : (size_t(32) << 20)) {}

size_t PushSource::write(const uint8_t* data, size_t size) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (closed_ || !data || size == 0) return 0;
  size_t room = buffer_.size() >= maxBytes_ ? 0 : maxBytes_ - buffer_.size();
  size_t accept = std::min(room, size);
  if (accept < size) {
    dropped_ += size - accept;
    ++dropEvents_;
  }
  buffer_.insert(buffer_.end(), data, data + accept);
  written_ += accept;
  if (accept) cv_.notify_all();
  return accept;
}

void PushSource::close() {
  std::lock_guard<std::mutex> lock(mutex_);
  closed_ = true;
  cv_.notify_all();
}

bool PushSource::closed() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return closed_;
}

int PushSource::read(uint8_t* dst, int maxBytes, int timeoutMs) {
  if (!dst || maxBytes <= 0) return 0;
  std::unique_lock<std::mutex> lock(mutex_);
  if (buffer_.empty() && !closed_) {
    if (timeoutMs < 0) cv_.wait(lock, [&] { return !buffer_.empty() || closed_; });
    else if (!cv_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] { return !buffer_.empty() || closed_; })) return -1;
  }
  if (buffer_.empty()) return 0;  // closed and drained
  size_t n = std::min(size_t(maxBytes), buffer_.size());
  std::copy(buffer_.begin(), buffer_.begin() + ptrdiff_t(n), dst);
  buffer_.erase(buffer_.begin(), buffer_.begin() + ptrdiff_t(n));
  return int(n);
}

size_t PushSource::available() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return buffer_.size();
}
uint64_t PushSource::totalBytesWritten() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return written_;
}
uint64_t PushSource::droppedBytes() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return dropped_;
}
uint64_t PushSource::dropEvents() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return dropEvents_;
}
void PushSource::reset() {
  std::lock_guard<std::mutex> lock(mutex_);
  buffer_.clear();
  closed_ = false;
}

// ------------------------------------------------------------------------------------------------- Demuxer

struct Demuxer::Impl {
  AVFormatContext* fmt = nullptr;
  AVIOContext* avio = nullptr;
  std::shared_ptr<PushSource> push;
  AVPacket* pkt = nullptr;
  DemuxerOptions options;
  MediaDescriptor descriptor;
  Status lastError;
  bool eof = false;
  std::atomic<bool> interrupt{false};
  int selectedProgram = -1;
  std::vector<bool> enabled;
  int64_t lastDts = AV_NOPTS_VALUE;
  int lastDtsStream = -1;
  std::string url;

  static int interruptCb(void* opaque) { return static_cast<Impl*>(opaque)->interrupt.load() ? 1 : 0; }

  static int readCb(void* opaque, uint8_t* buf, int size) {
    Impl* self = static_cast<Impl*>(opaque);
    int64_t deadline = self->options.readTimeoutMs > 0 ? nowMonotonicNs() + int64_t(self->options.readTimeoutMs) * 1000000LL : 0;
    while (true) {
      if (self->interrupt.load()) return AVERROR_EXIT;
      int n = self->push->read(buf, size, 100);
      if (n > 0) return n;
      if (n == 0) return AVERROR_EOF;
      if (deadline && nowMonotonicNs() > deadline) return AVERROR(ETIMEDOUT);
    }
  }

  void applyProgramSelection() {
    selectedProgram = -1;
    if (options.program < 0 || !fmt) return;
    for (unsigned p = 0; p < fmt->nb_programs; ++p) {
      AVProgram* pr = fmt->programs[p];
      if (pr->program_num != options.program && pr->id != options.program) continue;
      selectedProgram = pr->program_num;
      for (unsigned i = 0; i < fmt->nb_streams; ++i) {
        bool inProgram = false;
        for (unsigned k = 0; k < pr->nb_stream_indexes; ++k)
          if (pr->stream_index[k] == i) inProgram = true;
        if (!inProgram) {
          fmt->streams[i]->discard = AVDISCARD_ALL;
          enabled[i] = false;
        }
      }
      break;
    }
    if (selectedProgram < 0) MATS_LOG_WARN("media", "program %d not found in %s", options.program, url.c_str());
  }

  Status finishOpen() {
    int ret = avformat_find_stream_info(fmt, nullptr);
    if (ret < 0 && ret != AVERROR_EXIT) MATS_LOG_WARN("media", "find_stream_info: %s", ff::errorString(ret).c_str());
    if (ret == AVERROR_EXIT) return Status::Error("open interrupted");
    enabled.assign(fmt->nb_streams, true);
    applyProgramSelection();
    ff::describeFormat(fmt, url, &descriptor, true);
    if (selectedProgram >= 0) descriptor.metadata["selectedProgram"] = selectedProgram;
    pkt = av_packet_alloc();
    eof = false;
    return Status::Ok();
  }

  void closeAll() {
    if (pkt) av_packet_free(&pkt);
    if (fmt) avformat_close_input(&fmt);
    if (avio) {
      av_freep(&avio->buffer);
      avio_context_free(&avio);
    }
    push.reset();
    descriptor = MediaDescriptor();
    enabled.clear();
    eof = false;
    selectedProgram = -1;
    lastDts = AV_NOPTS_VALUE;
  }
};

AVFormatContext* DemuxerAccess::context(const Demuxer& d) { return d.impl_->fmt; }
AVStream* DemuxerAccess::stream(const Demuxer& d, int index) {
  AVFormatContext* f = d.impl_->fmt;
  if (!f || index < 0 || unsigned(index) >= f->nb_streams) return nullptr;
  return f->streams[index];
}

Demuxer::Demuxer() : impl_(new Impl) {}
Demuxer::~Demuxer() { close(); }

Status Demuxer::open(const std::string& url, const DemuxerOptions& options) {
  close();
  ensureFfmpegInitialized();
  impl_->options = options;
  impl_->url = url;
  impl_->interrupt.store(false);
  AVFormatContext* fmt = avformat_alloc_context();
  if (!fmt) return Status::Error("Demuxer: out of memory");
  fmt->interrupt_callback.callback = &Impl::interruptCb;
  fmt->interrupt_callback.opaque = impl_.get();
  if (options.probeSize > 0) fmt->probesize = options.probeSize;
  if (options.analyzeDurationUs > 0) fmt->max_analyze_duration = options.analyzeDurationUs;
  AVDictionary* dict = ff::makeDict(options.formatOptions);
  const AVInputFormat* ifmt = options.formatHint.empty() ? nullptr : av_find_input_format(options.formatHint.c_str());
  if (!options.formatHint.empty() && !ifmt) {
    av_dict_free(&dict);
    avformat_free_context(fmt);
    return Status::Error("Demuxer: unknown format '" + options.formatHint + "'");
  }
  int ret = avformat_open_input(&fmt, url.c_str(), ifmt, &dict);
  av_dict_free(&dict);
  if (ret < 0) return Status::Error("Demuxer: cannot open " + url + ": " + ff::errorString(ret));
  impl_->fmt = fmt;
  Status s = impl_->finishOpen();
  if (!s.ok()) close();
  return s;
}

Status Demuxer::openPush(std::shared_ptr<PushSource> source, const std::string& formatHint, const DemuxerOptions& options) {
  close();
  if (!source) return Status::Error("Demuxer: null push source");
  ensureFfmpegInitialized();
  impl_->options = options;
  impl_->push = source;
  impl_->url = "push://" + (formatHint.empty() ? std::string("auto") : formatHint);
  impl_->interrupt.store(false);
  const int bufSize = 1 << 16;
  uint8_t* buf = static_cast<uint8_t*>(av_malloc(bufSize));
  if (!buf) return Status::Error("Demuxer: out of memory");
  impl_->avio = avio_alloc_context(buf, bufSize, 0, impl_.get(), &Impl::readCb, nullptr, nullptr);
  if (!impl_->avio) {
    av_free(buf);
    return Status::Error("Demuxer: avio_alloc_context failed");
  }
  AVFormatContext* fmt = avformat_alloc_context();
  if (!fmt) return Status::Error("Demuxer: out of memory");
  fmt->pb = impl_->avio;
  fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
  fmt->interrupt_callback.callback = &Impl::interruptCb;
  fmt->interrupt_callback.opaque = impl_.get();
  if (options.probeSize > 0) fmt->probesize = options.probeSize;
  if (options.analyzeDurationUs > 0) fmt->max_analyze_duration = options.analyzeDurationUs;
  const AVInputFormat* ifmt = formatHint.empty() ? nullptr : av_find_input_format(formatHint.c_str());
  if (!formatHint.empty() && !ifmt) {
    avformat_free_context(fmt);
    return Status::Error("Demuxer: unknown format '" + formatHint + "'");
  }
  AVDictionary* dict = ff::makeDict(options.formatOptions);
  int ret = avformat_open_input(&fmt, impl_->url.c_str(), ifmt, &dict);
  av_dict_free(&dict);
  if (ret < 0) {
    // avformat_open_input frees fmt on failure but not our custom avio
    av_freep(&impl_->avio->buffer);
    avio_context_free(&impl_->avio);
    impl_->push.reset();
    return Status::Error("Demuxer: cannot open push stream: " + ff::errorString(ret));
  }
  impl_->fmt = fmt;
  Status s = impl_->finishOpen();
  if (!s.ok()) close();
  return s;
}

void Demuxer::close() { impl_->closeAll(); }
bool Demuxer::isOpen() const { return impl_->fmt != nullptr; }
const MediaDescriptor& Demuxer::descriptor() const { return impl_->descriptor; }
int Demuxer::streamCount() const { return impl_->fmt ? int(impl_->fmt->nb_streams) : 0; }
int Demuxer::selectedProgram() const { return impl_->selectedProgram; }

void Demuxer::setStreamEnabled(int streamIndex, bool enabledFlag) {
  if (!impl_->fmt || streamIndex < 0 || unsigned(streamIndex) >= impl_->fmt->nb_streams) return;
  impl_->fmt->streams[streamIndex]->discard = enabledFlag ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
  impl_->enabled[size_t(streamIndex)] = enabledFlag;
}

bool Demuxer::streamEnabled(int streamIndex) const {
  if (streamIndex < 0 || size_t(streamIndex) >= impl_->enabled.size()) return false;
  return impl_->enabled[size_t(streamIndex)];
}

std::vector<int> Demuxer::programStreams(int programNumber) const {
  std::vector<int> out;
  if (!impl_->fmt) return out;
  for (unsigned p = 0; p < impl_->fmt->nb_programs; ++p) {
    AVProgram* pr = impl_->fmt->programs[p];
    if (pr->program_num != programNumber) continue;
    for (unsigned k = 0; k < pr->nb_stream_indexes; ++k) out.push_back(int(pr->stream_index[k]));
  }
  return out;
}

bool Demuxer::readPacket(MediaPacket* packet) {
  if (!impl_->fmt || !packet || !impl_->pkt) return false;
  if (impl_->eof) return false;
  while (true) {
    if (impl_->interrupt.load()) {
      impl_->lastError = Status::Error("read interrupted");
      return false;
    }
    int ret = av_read_frame(impl_->fmt, impl_->pkt);
    if (ret == AVERROR(EAGAIN)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      continue;
    }
    if (ret == AVERROR_EOF) {
      impl_->eof = true;
      return false;
    }
    if (ret < 0) {
      impl_->lastError = Status::Error("Demuxer: read error: " + ff::errorString(ret));
      impl_->eof = true;
      return false;
    }
    AVPacket* p = impl_->pkt;
    int si = p->stream_index;
    if (si < 0 || unsigned(si) >= impl_->fmt->nb_streams || !impl_->enabled[size_t(si)]) {
      av_packet_unref(p);
      continue;
    }
    AVStream* st = impl_->fmt->streams[si];
    packet->streamIndex = si;
    packet->pts = p->pts == AV_NOPTS_VALUE ? INT64_MIN : p->pts;
    packet->dts = p->dts == AV_NOPTS_VALUE ? INT64_MIN : p->dts;
    packet->duration = p->duration;
    packet->pos = p->pos;
    packet->size = p->size;
    packet->flags = p->flags;
    packet->keyFrame = (p->flags & AV_PKT_FLAG_KEY) != 0;
    packet->data.assign(p->data, p->data + p->size);
    packet->timeBaseNum = st->time_base.num;
    packet->timeBaseDen = st->time_base.den;
    double tb = av_q2d(st->time_base);
    packet->ptsSec = packet->hasPts() ? double(packet->pts) * tb : -1.0;
    packet->dtsSec = packet->dts != INT64_MIN ? double(packet->dts) * tb : -1.0;
    if (p->dts != AV_NOPTS_VALUE) {
      impl_->lastDts = p->dts;
      impl_->lastDtsStream = si;
    }
    av_packet_unref(p);
    return true;
  }
}

bool Demuxer::eof() const { return impl_->eof; }
Status Demuxer::lastError() const { return impl_->lastError; }

bool Demuxer::seek(double seconds, int streamIndex) {
  if (!impl_->fmt) return false;
  if (impl_->push) return false;  // not seekable
  int64_t ts;
  if (streamIndex >= 0 && unsigned(streamIndex) < impl_->fmt->nb_streams) {
    AVStream* st = impl_->fmt->streams[streamIndex];
    ts = int64_t(seconds / av_q2d(st->time_base));
  } else {
    streamIndex = -1;
    ts = int64_t(seconds * AV_TIME_BASE);
  }
  int ret = av_seek_frame(impl_->fmt, streamIndex, ts, AVSEEK_FLAG_BACKWARD);
  if (ret < 0) {
    ret = av_seek_frame(impl_->fmt, streamIndex, ts, AVSEEK_FLAG_BACKWARD | AVSEEK_FLAG_ANY);
    if (ret < 0) {
      impl_->lastError = Status::Error("Demuxer: seek failed: " + ff::errorString(ret));
      return false;
    }
  }
  impl_->eof = false;
  impl_->lastError = Status::Ok();
  return true;
}

bool Demuxer::streamTimeBase(int streamIndex, int* num, int* den) const {
  AVStream* st = DemuxerAccess::stream(*this, streamIndex);
  if (!st) return false;
  if (num) *num = st->time_base.num;
  if (den) *den = st->time_base.den;
  return true;
}

double Demuxer::ptsToSeconds(int streamIndex, int64_t pts) const {
  AVStream* st = DemuxerAccess::stream(*this, streamIndex);
  if (!st || pts == INT64_MIN) return -1.0;
  return double(pts) * av_q2d(st->time_base);
}

int64_t Demuxer::rescalePtsTo90k(int streamIndex, int64_t pts) const {
  AVStream* st = DemuxerAccess::stream(*this, streamIndex);
  if (!st || pts == INT64_MIN) return INT64_MIN;
  AVRational r90k;
  r90k.num = 1;
  r90k.den = 90000;
  return av_rescale_q(pts, st->time_base, r90k);
}

int64_t Demuxer::bytePosition() const {
  if (!impl_->fmt || !impl_->fmt->pb) return -1;
  return avio_tell(impl_->fmt->pb);
}

int64_t Demuxer::byteSize() const {
  if (!impl_->fmt || !impl_->fmt->pb) return -1;
  int64_t s = avio_size(impl_->fmt->pb);
  return s > 0 ? s : -1;
}

double Demuxer::progress() const {
  if (!impl_->fmt) return -1.0;
  int64_t size = byteSize();
  int64_t pos = bytePosition();
  if (size > 0 && pos >= 0) return std::min(1.0, double(pos) / double(size));
  if (impl_->fmt->duration > 0 && impl_->lastDts != AV_NOPTS_VALUE && impl_->lastDtsStream >= 0) {
    double t = ptsToSeconds(impl_->lastDtsStream, impl_->lastDts) - (impl_->fmt->start_time != AV_NOPTS_VALUE ? double(impl_->fmt->start_time) / AV_TIME_BASE : 0.0);
    return std::max(0.0, std::min(1.0, t / (double(impl_->fmt->duration) / AV_TIME_BASE)));
  }
  return -1.0;
}

void Demuxer::requestInterrupt() { impl_->interrupt.store(true); }

}  // namespace media
}  // namespace mats
