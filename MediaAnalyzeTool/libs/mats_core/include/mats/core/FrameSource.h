#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Frame.h"
#include "mats/core/Json.h"
#include "mats/core/Status.h"

namespace mats {

// Codec-agnostic description of a stream inside a media file/URL (filled by mats_media from FFmpeg,
// or by mats_ts / mats_container from their own parsers). Consumed by QC, GUI and reports.
struct StreamDescriptor {
  enum class Kind { Unknown, Video, Audio, Subtitle, Data };
  int index = -1;                 // stream index inside the container
  int id = -1;                    // PID / track id when applicable
  Kind kind = Kind::Unknown;
  std::string codec;              // "h264", "hevc", "av1", "vvc", "mpeg2video", "aac", "ac3", "eac3", "mp2", "opus"...
  std::string codecLong;          // human readable
  std::string profile;            // "High", "Main 10", ...
  int level = -1;
  // video
  int width = 0, height = 0;
  int codedWidth = 0, codedHeight = 0;
  double frameRate = 0.0;         // frames per second (0 if unknown)
  PixelFormat pixelFormat = PixelFormat::Unknown;
  int bitDepth = 0;
  bool interlaced = false;
  bool topFieldFirst = false;
  int sarNum = 0, sarDen = 0;
  int colorPrimaries = 2, colorTrc = 2, colorSpace = 2, colorRange = 0;
  std::string chromaFormat;       // "4:2:0"
  bool hasBFrames = false;
  int gopSize = 0;                // if known
  // audio
  int sampleRate = 0;
  int channels = 0;
  std::string channelLayout;      // "stereo", "5.1"
  int audioBitDepth = 0;
  // common
  int64_t bitrate = 0;            // bits per second (0 unknown)
  std::string language;
  std::string title;
  double durationSec = 0.0;
  int64_t frameCount = 0;         // 0 unknown
  int64_t startTimeSec1000 = 0;   // start time in ms
  bool isDefault = false;
  Json extra;                     // codec specific additional info

  bool isVideo() const { return kind == Kind::Video; }
  bool isAudio() const { return kind == Kind::Audio; }
  Json toJson() const;
};

struct MediaDescriptor {
  std::string path;               // file path or URL
  std::string container;          // "mpegts", "mov,mp4,m4a,3gp,3g2,mj2", "matroska,webm", "avi", "mpeg", "hevc" (raw ES)...
  std::string containerLong;
  double durationSec = 0.0;
  int64_t bitrate = 0;
  int64_t sizeBytes = 0;
  double startTimeSec = 0.0;
  std::vector<StreamDescriptor> streams;
  Json metadata;                  // container level tags

  const StreamDescriptor* firstVideo() const;
  const StreamDescriptor* firstAudio() const;
  int videoCount() const;
  int audioCount() const;
  Json toJson() const;
};

// Pull interface for decoded media. Implemented by mats_media (FFmpeg) and mats_yuv (raw files);
// consumed by mats_qc, mats_quality drivers and the GUI.
class FrameSource {
 public:
  virtual ~FrameSource() = default;
  virtual const MediaDescriptor& descriptor() const = 0;
  // Returns the next decoded frame of the selected video stream; false at end of stream / error.
  virtual bool nextVideo(VideoFrame* frame) = 0;
  // Returns the next decoded audio frame of the selected audio stream; false at end / error / no audio.
  virtual bool nextAudio(AudioFrame* frame) = 0;
  // Interleaved read: returns kind of frame delivered (Video/Audio) in presentation order; Unknown at end.
  virtual StreamDescriptor::Kind next(VideoFrame* video, AudioFrame* audio) = 0;
  virtual bool seek(double seconds) { (void)seconds; return false; }
  virtual bool selectVideoStream(int index) { (void)index; return false; }
  virtual bool selectAudioStream(int index) { (void)index; return false; }
  virtual int selectedVideoStream() const { return -1; }
  virtual int selectedAudioStream() const { return -1; }
  // Number of decode errors encountered so far (corrupt frames, missing references...).
  virtual int64_t decodeErrors() const { return 0; }
  virtual Status lastError() const { return Status::Ok(); }
  // Progress 0..1 if known, else -1.
  virtual double progress() const { return -1.0; }
};

const char* streamKindName(StreamDescriptor::Kind k);

}  // namespace mats
