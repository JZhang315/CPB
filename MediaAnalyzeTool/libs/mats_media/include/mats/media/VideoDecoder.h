#pragma once
#include <cstdint>
#include <memory>
#include <string>

#include "mats/core/Frame.h"
#include "mats/core/FrameSource.h"
#include "mats/core/Status.h"
#include "mats/media/Demuxer.h"

namespace mats {
namespace media {

enum class SkipFrameMode { None = 0, NonRef, Bidir, NonIntra, NonKey };

struct VideoDecoderOptions {
  int threads = 0;                   // 0 = auto
  bool exportMotionVectors = false;  // AV_CODEC_FLAG2_EXPORT_MVS -> FrameAnalysis::motionVectors
  bool exportQp = false;             // AV_CODEC_EXPORT_DATA_VIDEO_ENC_PARAMS -> FrameAnalysis::blocks (H.264, MPEG-2)
  SkipFrameMode skipFrame = SkipFrameMode::None;
  bool skipLoopFilter = false;
  int lowres = 0;                    // 1 = half size, 2 = quarter (MPEG family only)
  // Convert decoded frames whose pixel format has no mats::PixelFormat equivalent to yuv420p / yuv420p10.
  bool convertUnsupportedFormats = true;
};

enum class DecodeResult { Frame = 0, NeedInput, Eof, Error };

// libavcodec video decoder producing mats::VideoFrame. Usage: open() then alternate send()/receive() until
// receive() returns NeedInput, call flush() at end of stream and receive() until Eof.
class VideoDecoder {
 public:
  VideoDecoder();
  ~VideoDecoder();
  VideoDecoder(const VideoDecoder&) = delete;
  VideoDecoder& operator=(const VideoDecoder&) = delete;

  // From a demuxed stream (codec parameters + time base taken from the demuxer).
  Status open(const Demuxer& demuxer, int streamIndex, const VideoDecoderOptions& options = VideoDecoderOptions());
  // Raw elementary stream without container ("h264", "hevc", "mpeg2video", "av1", "vvc", "mpeg4"): bytes are
  // fed with sendRaw() and split into access units by the libavcodec parser.
  Status openRaw(const std::string& codecName, const VideoDecoderOptions& options = VideoDecoderOptions(), int timeBaseNum = 1, int timeBaseDen = 90000);
  void close();
  bool isOpen() const;

  Status send(const MediaPacket& packet);
  // Raw ES bytes (any chunking). size 0 flushes the parser.
  Status sendRaw(const uint8_t* data, size_t size, int64_t pts = INT64_MIN, int64_t pos = -1);
  DecodeResult receive(VideoFrame* frame);
  // Signals end of stream; receive() then drains the remaining frames and returns Eof.
  Status flush();
  // Discards buffered frames (after a seek).
  void reset();

  // Failed sends/receives + corrupt frames (AV_FRAME_FLAG_CORRUPT / decode_error_flags).
  int64_t decodeErrors() const;
  int64_t framesDecoded() const;
  int64_t packetsSent() const;
  std::string codecName() const;      // decoder name ("h264", "libdav1d")
  const StreamDescriptor& stream() const;
  int streamIndex() const;
  Status lastError() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace media
}  // namespace mats
