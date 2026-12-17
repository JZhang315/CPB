#pragma once
#include <cstdint>
#include <memory>
#include <string>

#include "mats/core/Frame.h"
#include "mats/core/FrameSource.h"
#include "mats/core/Status.h"
#include "mats/media/Demuxer.h"
#include "mats/media/VideoDecoder.h"

namespace mats {
namespace media {

struct AudioDecoderOptions {
  bool downmixStereo = false;  // downmix >2 channels to stereo
  int outSampleRate = 0;       // 0 = keep the native rate
};

// libavcodec audio decoder producing interleaved float AudioFrames (swresample).
class AudioDecoder {
 public:
  AudioDecoder();
  ~AudioDecoder();
  AudioDecoder(const AudioDecoder&) = delete;
  AudioDecoder& operator=(const AudioDecoder&) = delete;

  Status open(const Demuxer& demuxer, int streamIndex, const AudioDecoderOptions& options = AudioDecoderOptions());
  // Raw ES ("aac" ADTS, "ac3", "eac3", "mp2", "mp3"), parsed by libavcodec.
  Status openRaw(const std::string& codecName, const AudioDecoderOptions& options = AudioDecoderOptions(), int timeBaseNum = 1, int timeBaseDen = 90000);
  void close();
  bool isOpen() const;

  Status send(const MediaPacket& packet);
  Status sendRaw(const uint8_t* data, size_t size, int64_t pts = INT64_MIN);
  DecodeResult receive(AudioFrame* frame);
  Status flush();
  void reset();

  int64_t decodeErrors() const;
  int64_t framesDecoded() const;
  std::string codecName() const;
  const StreamDescriptor& stream() const;
  int streamIndex() const;
  Status lastError() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace media
}  // namespace mats
