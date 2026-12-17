#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "mats/core/FrameSource.h"
#include "mats/core/Json.h"
#include "mats/core/Status.h"

namespace mats {
namespace media {

struct ProbeOptions {
  int64_t analyzeDurationUs = 0;  // 0 = libavformat default
  int64_t probeSize = 0;          // bytes, 0 = default
  // Counts packets per stream by reading the whole input (frameCount for streams without nb_frames; one
  // packet = one frame for video). Slow for big files.
  bool countFrames = false;
  int selectProgram = -1;         // MPEG-TS program number to describe (others are still listed)
  std::string formatHint;         // force a demuxer ("mpegts", "h264", "rawvideo"...)
  std::vector<std::pair<std::string, std::string>> formatOptions;  // extra AVDictionary options
  bool openDecodersForDetails = true;  // open codec contexts to get coded size / profile from extradata
};

// Fills a MediaDescriptor from libavformat (container, duration, bitrate, size, streams, programs in
// metadata["programs"], tags in metadata["tags"]).
Status probe(const std::string& url, MediaDescriptor* out, const ProbeOptions& options = ProbeOptions());
// descriptor().toJson() or {"error": "..."}.
Json probeJson(const std::string& url, const ProbeOptions& options = ProbeOptions());
// Maps FFmpeg codec names to the canonical names used across MATS ("h264", "hevc", "av1", "vvc",
// "mpeg2video", "aac", "ac3", "eac3", "mp2", "opus", ...).
std::string canonicalCodecName(const std::string& ffmpegCodecName);

}  // namespace media
}  // namespace mats
