#include "mats/media/MediaReader.h"

#include <algorithm>
#include <cmath>
#include <deque>

#include "mats/core/Log.h"
#include "mats/core/StringUtil.h"
#include "mats/media/Scaler.h"

namespace mats {
namespace media {

struct MediaReader::Impl {
  Demuxer demuxer;
  std::unique_ptr<VideoDecoder> video;
  std::unique_ptr<AudioDecoder> audio;
  ReaderOptions options;
  int videoStream = -1, audioStream = -1;
  std::deque<VideoFrame> videoQ;
  std::deque<AudioFrame> audioQ;
  bool demuxEof = false;
  bool flushed = false;
  bool videoEof = false, audioEof = false;
  Status lastError;
  int64_t videoDelivered = 0, audioDelivered = 0;
  double seekTarget = -1.0;
  double videoFrameDuration = 0.04;

  int firstStreamOfKind(StreamDescriptor::Kind kind) const {
    const MediaDescriptor& d = demuxer.descriptor();
    int program = demuxer.selectedProgram();
    for (const StreamDescriptor& s : d.streams) {
      if (s.kind != kind) continue;
      if (program >= 0) {
        bool in = false;
        const Json* progs = s.extra.find("programs");
        if (progs) for (size_t i = 0; i < progs->size(); ++i) if ((*progs)[i].asInt() == program) in = true;
        if (!in) continue;
      }
      return s.index;
    }
    return -1;
  }

  Status setupDecoders() {
    const MediaDescriptor& d = demuxer.descriptor();
    videoStream = -1;
    audioStream = -1;
    if (options.decodeVideo) {
      videoStream = options.videoStream >= 0 ? options.videoStream : firstStreamOfKind(StreamDescriptor::Kind::Video);
      if (videoStream >= 0) {
        video.reset(new VideoDecoder);
        Status s = video->open(demuxer, videoStream, options.video);
        if (!s.ok()) {
          MATS_LOG_WARN("media", "%s", s.message().c_str());
          video.reset();
          videoStream = -1;
        }
      }
    }
    if (options.decodeAudio) {
      audioStream = options.audioStream >= 0 ? options.audioStream : firstStreamOfKind(StreamDescriptor::Kind::Audio);
      if (audioStream >= 0) {
        audio.reset(new AudioDecoder);
        Status s = audio->open(demuxer, audioStream, options.audio);
        if (!s.ok()) {
          MATS_LOG_WARN("media", "%s", s.message().c_str());
          audio.reset();
          audioStream = -1;
        }
      }
    }
    for (const StreamDescriptor& s : d.streams) demuxer.setStreamEnabled(s.index, s.index == videoStream || s.index == audioStream);
    if (videoStream < 0 && audioStream < 0) return Status::Error("MediaReader: no decodable video or audio stream");
    for (const StreamDescriptor& s : d.streams)
      if (s.index == videoStream && s.frameRate > 0) videoFrameDuration = 1.0 / s.frameRate;
    videoEof = videoStream < 0;
    audioEof = audioStream < 0;
    return Status::Ok();
  }

  // Drains both decoders. After flush() decode errors of trailing (truncated) packets are skipped so that the
  // decoders reach Eof.
  void pullDecoded() {
    if (video) {
      VideoFrame f;
      DecodeResult r = DecodeResult::NeedInput;
      for (int guard = 0; guard < 4096; ++guard) {
        r = video->receive(&f);
        if (r == DecodeResult::Frame) {
          if (seekTarget >= 0 && f.timeSec >= 0 && f.timeSec < seekTarget - videoFrameDuration * 0.5) continue;
          videoQ.push_back(std::move(f));
          f = VideoFrame();
          continue;
        }
        if (r == DecodeResult::Error && flushed) continue;
        break;
      }
      if (r == DecodeResult::Eof || (flushed && r == DecodeResult::Error)) videoEof = true;
    }
    if (audio) {
      AudioFrame a;
      DecodeResult r = DecodeResult::NeedInput;
      for (int guard = 0; guard < 4096; ++guard) {
        r = audio->receive(&a);
        if (r == DecodeResult::Frame) {
          if (seekTarget >= 0 && a.timeSec >= 0 && a.timeSec + a.durationSec() < seekTarget) continue;
          audioQ.push_back(std::move(a));
          a = AudioFrame();
          continue;
        }
        if (r == DecodeResult::Error && flushed) continue;
        break;
      }
      if (r == DecodeResult::Eof || (flushed && r == DecodeResult::Error)) audioEof = true;
    }
  }

  // Reads one packet and feeds the decoders. Returns false when nothing more can be produced.
  bool step() {
    if (demuxEof) {
      if (!flushed) {
        if (video) video->flush();
        if (audio) audio->flush();
        flushed = true;
      }
      pullDecoded();
      return !(videoEof && audioEof);
    }
    MediaPacket pkt;
    if (!demuxer.readPacket(&pkt)) {
      demuxEof = true;
      if (!demuxer.lastError().ok()) lastError = demuxer.lastError();
      return step();
    }
    if (pkt.streamIndex == videoStream && video) video->send(pkt);
    else if (pkt.streamIndex == audioStream && audio) audio->send(pkt);
    pullDecoded();
    return true;
  }

  void trimQueues(bool keepVideo, bool keepAudio) {
    size_t cap = options.maxQueuedFrames ? options.maxQueuedFrames : 64;
    if (!keepVideo) while (videoQ.size() > cap) videoQ.pop_front();
    if (!keepAudio) while (audioQ.size() > cap) audioQ.pop_front();
  }

  void clearState() {
    videoQ.clear();
    audioQ.clear();
    demuxEof = false;
    flushed = false;
    videoEof = videoStream < 0;
    audioEof = audioStream < 0;
  }
};

MediaReader::MediaReader() : impl_(new Impl) {}
MediaReader::~MediaReader() { close(); }

Status MediaReader::open(const std::string& url, const ReaderOptions& options) {
  close();
  impl_->options = options;
  DemuxerOptions d = options.demuxer;
  if (options.program >= 0) d.program = options.program;
  Status s = impl_->demuxer.open(url, d);
  if (!s.ok()) {
    impl_->lastError = s;
    return s;
  }
  s = impl_->setupDecoders();
  if (!s.ok()) {
    impl_->lastError = s;
    close();
  }
  return s;
}

Status MediaReader::openPush(std::shared_ptr<PushSource> source, const std::string& formatHint, const ReaderOptions& options) {
  close();
  impl_->options = options;
  DemuxerOptions d = options.demuxer;
  if (options.program >= 0) d.program = options.program;
  Status s = impl_->demuxer.openPush(source, formatHint, d);
  if (!s.ok()) {
    impl_->lastError = s;
    return s;
  }
  s = impl_->setupDecoders();
  if (!s.ok()) {
    impl_->lastError = s;
    close();
  }
  return s;
}

void MediaReader::close() {
  impl_->video.reset();
  impl_->audio.reset();
  impl_->demuxer.close();
  impl_->clearState();
  impl_->videoStream = impl_->audioStream = -1;
  impl_->videoDelivered = impl_->audioDelivered = 0;
  impl_->seekTarget = -1.0;
}

bool MediaReader::isOpen() const { return impl_->demuxer.isOpen(); }
const MediaDescriptor& MediaReader::descriptor() const { return impl_->demuxer.descriptor(); }

bool MediaReader::nextVideo(VideoFrame* frame) {
  if (!frame || !impl_->video) return false;
  while (impl_->videoQ.empty()) {
    if (impl_->videoEof) return false;
    if (!impl_->step()) break;
    impl_->trimQueues(true, false);
  }
  if (impl_->videoQ.empty()) return false;
  *frame = std::move(impl_->videoQ.front());
  impl_->videoQ.pop_front();
  ++impl_->videoDelivered;
  return true;
}

bool MediaReader::nextAudio(AudioFrame* frame) {
  if (!frame || !impl_->audio) return false;
  while (impl_->audioQ.empty()) {
    if (impl_->audioEof) return false;
    if (!impl_->step()) break;
    impl_->trimQueues(false, true);
  }
  if (impl_->audioQ.empty()) return false;
  *frame = std::move(impl_->audioQ.front());
  impl_->audioQ.pop_front();
  ++impl_->audioDelivered;
  return true;
}

StreamDescriptor::Kind MediaReader::next(VideoFrame* video, AudioFrame* audio) {
  // fill both queues (unless the respective stream is finished / absent)
  while ((impl_->videoQ.empty() && !impl_->videoEof && impl_->video) || (impl_->audioQ.empty() && !impl_->audioEof && impl_->audio)) {
    if (!impl_->step()) break;
    if (impl_->videoQ.size() > 256 || impl_->audioQ.size() > 1024) break;  // safety for streams with one kind far ahead
  }
  bool haveV = !impl_->videoQ.empty() && video;
  bool haveA = !impl_->audioQ.empty() && audio;
  if (!haveV && !haveA) {
    // deliver whatever is left when the caller passed only one pointer
    if (!impl_->videoQ.empty() && video) haveV = true;
    else if (!impl_->audioQ.empty() && audio) haveA = true;
    else return StreamDescriptor::Kind::Unknown;
  }
  bool pickVideo = haveV;
  if (haveV && haveA) {
    double tv = impl_->videoQ.front().timeSec, ta = impl_->audioQ.front().timeSec;
    pickVideo = (tv < 0 || ta < 0) ? true : tv <= ta;
  }
  if (pickVideo) {
    *video = std::move(impl_->videoQ.front());
    impl_->videoQ.pop_front();
    ++impl_->videoDelivered;
    return StreamDescriptor::Kind::Video;
  }
  *audio = std::move(impl_->audioQ.front());
  impl_->audioQ.pop_front();
  ++impl_->audioDelivered;
  return StreamDescriptor::Kind::Audio;
}

bool MediaReader::seek(double seconds) {
  if (!isOpen()) return false;
  int stream = impl_->videoStream >= 0 ? impl_->videoStream : impl_->audioStream;
  if (!impl_->demuxer.seek(seconds, stream)) return false;
  if (impl_->video) impl_->video->reset();
  if (impl_->audio) impl_->audio->reset();
  impl_->clearState();
  impl_->seekTarget = impl_->options.preciseSeek ? seconds : -1.0;
  return true;
}

bool MediaReader::selectVideoStream(int index) {
  if (!isOpen()) return false;
  const StreamDescriptor* found = nullptr;
  for (const StreamDescriptor& s : descriptor().streams)
    if (s.index == index && s.isVideo()) found = &s;
  if (!found) return false;
  std::unique_ptr<VideoDecoder> dec(new VideoDecoder);
  Status s = dec->open(impl_->demuxer, index, impl_->options.video);
  if (!s.ok()) {
    impl_->lastError = s;
    return false;
  }
  if (impl_->videoStream >= 0) impl_->demuxer.setStreamEnabled(impl_->videoStream, false);
  impl_->video = std::move(dec);
  impl_->videoStream = index;
  impl_->demuxer.setStreamEnabled(index, true);
  impl_->videoQ.clear();
  impl_->videoEof = false;
  if (found->frameRate > 0) impl_->videoFrameDuration = 1.0 / found->frameRate;
  return true;
}

bool MediaReader::selectAudioStream(int index) {
  if (!isOpen()) return false;
  bool found = false;
  for (const StreamDescriptor& s : descriptor().streams)
    if (s.index == index && s.isAudio()) found = true;
  if (!found) return false;
  std::unique_ptr<AudioDecoder> dec(new AudioDecoder);
  Status s = dec->open(impl_->demuxer, index, impl_->options.audio);
  if (!s.ok()) {
    impl_->lastError = s;
    return false;
  }
  if (impl_->audioStream >= 0) impl_->demuxer.setStreamEnabled(impl_->audioStream, false);
  impl_->audio = std::move(dec);
  impl_->audioStream = index;
  impl_->demuxer.setStreamEnabled(index, true);
  impl_->audioQ.clear();
  impl_->audioEof = false;
  return true;
}

int MediaReader::selectedVideoStream() const { return impl_->videoStream; }
int MediaReader::selectedAudioStream() const { return impl_->audioStream; }

int64_t MediaReader::decodeErrors() const {
  int64_t n = 0;
  if (impl_->video) n += impl_->video->decodeErrors();
  if (impl_->audio) n += impl_->audio->decodeErrors();
  return n;
}

Status MediaReader::lastError() const { return impl_->lastError; }
double MediaReader::progress() const { return impl_->demuxer.progress(); }
Demuxer& MediaReader::demuxer() { return impl_->demuxer; }
VideoDecoder* MediaReader::videoDecoder() { return impl_->video.get(); }
AudioDecoder* MediaReader::audioDecoder() { return impl_->audio.get(); }
int64_t MediaReader::videoFramesDelivered() const { return impl_->videoDelivered; }
int64_t MediaReader::audioFramesDelivered() const { return impl_->audioDelivered; }
bool MediaReader::endOfStream() const { return impl_->demuxEof && impl_->videoEof && impl_->audioEof; }
void MediaReader::requestInterrupt() { impl_->demuxer.requestInterrupt(); }

// ------------------------------------------------------------------------------------------------- FrameGrabber

Status FrameGrabber::grabFrame(const std::string& url, double seconds, VideoFrame* frame, const ReaderOptions& optionsIn) {
  if (!frame) return Status::Error("grabFrame: null output");
  ReaderOptions options = optionsIn;
  options.decodeAudio = false;
  options.preciseSeek = true;
  MediaReader reader;
  Status s = reader.open(url, options);
  if (!s.ok()) return s;
  if (seconds > 0) {
    double start = reader.descriptor().startTimeSec;
    double target = seconds + (start > 0 ? start : 0.0);
    if (!reader.seek(target)) {
      // not seekable: decode from the start until the target
      reader.close();
      s = reader.open(url, options);
      if (!s.ok()) return s;
      VideoFrame f;
      while (reader.nextVideo(&f)) {
        if (f.timeSec < 0 || f.timeSec >= target - 0.02) {
          *frame = std::move(f);
          return Status::Ok();
        }
      }
      return Status::Error("grabFrame: position beyond end of stream");
    }
  }
  if (!reader.nextVideo(frame)) {
    // seeking past the last key frame may yield nothing: fall back to the last frame
    reader.close();
    s = reader.open(url, options);
    if (!s.ok()) return s;
    VideoFrame last;
    bool any = false;
    VideoFrame f;
    while (reader.nextVideo(&f)) {
      last = std::move(f);
      any = true;
    }
    if (!any) return Status::Error("grabFrame: no video frame decoded");
    *frame = std::move(last);
  }
  return Status::Ok();
}

Status FrameGrabber::thumbnail(const std::string& url, double seconds, int w, int h, std::vector<uint8_t>* bgra, int* stride, int* outW, int* outH) {
  VideoFrame f;
  Status s = grabFrame(url, seconds, &f);
  if (!s.ok()) return s;
  if (w <= 0 && h <= 0) {
    w = f.width;
    h = f.height;
  } else if (w <= 0) {
    w = std::max(1, int(std::lround(double(h) * f.width / f.height)));
  } else if (h <= 0) {
    h = std::max(1, int(std::lround(double(w) * f.height / f.width)));
  }
  if (outW) *outW = w;
  if (outH) *outH = h;
  Scaler scaler;
  return scaler.toBgra8(f, w, h, bgra, stride, ScaleAlgo::Area);
}

}  // namespace media
}  // namespace mats
