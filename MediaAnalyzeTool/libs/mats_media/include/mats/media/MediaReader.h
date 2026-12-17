#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "mats/core/FrameSource.h"
#include "mats/core/Status.h"
#include "mats/media/AudioDecoder.h"
#include "mats/media/Demuxer.h"
#include "mats/media/VideoDecoder.h"

namespace mats {
namespace media {

struct ReaderOptions {
  int videoStream = -1;        // -1 = first video stream (of the selected program)
  int audioStream = -1;        // -1 = first audio stream
  bool decodeVideo = true;
  bool decodeAudio = true;
  int program = -1;            // MPEG-TS program number
  VideoDecoderOptions video;
  AudioDecoderOptions audio;
  DemuxerOptions demuxer;
  bool preciseSeek = true;     // after seek(): drop frames before the requested time
  size_t maxQueuedFrames = 64; // per kind, when only one kind is consumed
};

// mats::FrameSource over Demuxer + VideoDecoder + AudioDecoder.
class MediaReader : public FrameSource {
 public:
  MediaReader();
  ~MediaReader() override;
  MediaReader(const MediaReader&) = delete;
  MediaReader& operator=(const MediaReader&) = delete;

  Status open(const std::string& urlOrPath, const ReaderOptions& options = ReaderOptions());
  Status openPush(std::shared_ptr<PushSource> source, const std::string& formatHint = "mpegts", const ReaderOptions& options = ReaderOptions());
  void close();
  bool isOpen() const;

  const MediaDescriptor& descriptor() const override;
  bool nextVideo(VideoFrame* frame) override;
  bool nextAudio(AudioFrame* frame) override;
  StreamDescriptor::Kind next(VideoFrame* video, AudioFrame* audio) override;
  bool seek(double seconds) override;
  bool selectVideoStream(int index) override;
  bool selectAudioStream(int index) override;
  int selectedVideoStream() const override;
  int selectedAudioStream() const override;
  int64_t decodeErrors() const override;
  Status lastError() const override;
  double progress() const override;

  Demuxer& demuxer();
  VideoDecoder* videoDecoder();
  AudioDecoder* audioDecoder();
  int64_t videoFramesDelivered() const;
  int64_t audioFramesDelivered() const;
  // True when the input is exhausted and both decoders are drained (frames of the kind not consumed may still
  // be queued and are returned by the next* calls).
  bool endOfStream() const;
  // Aborts a blocking read (push/network) from another thread.
  void requestInterrupt();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Convenience single-frame access.
class FrameGrabber {
 public:
  // Decodes the frame displayed at `seconds` (precise seek).
  static Status grabFrame(const std::string& urlOrPath, double seconds, VideoFrame* frame, const ReaderOptions& options = ReaderOptions());
  // grabFrame + scale to w x h BGRA (w or h 0 keeps the aspect ratio from the other).
  static Status thumbnail(const std::string& urlOrPath, double seconds, int w, int h, std::vector<uint8_t>* bgra, int* stride, int* outW = nullptr, int* outH = nullptr);
};

}  // namespace media
}  // namespace mats
