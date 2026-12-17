#pragma once
#include <string>
#include <vector>

#include "mats/core/Log.h"

namespace mats {
namespace media {

// Routes av_log() output to mats logging (component "ffmpeg"). Idempotent and thread safe. Messages below
// minLevel are dropped before formatting.
void installFfmpegLogRouting(LogLevel minLevel = LogLevel::Warning);
void setFfmpegLogLevel(LogLevel minLevel);
// Registers network protocols etc. Called implicitly by the other classes.
void ensureFfmpegInitialized();

// "libavutil 58.29.100 / libavcodec 60.31.102 / ..." (one entry per linked library) for the About dialog.
std::string ffmpegVersionString();
// Multi-line variant with the FFmpeg configure line and licence.
std::string ffmpegBuildInfo();
std::string ffmpegLicense();
bool supportsDecoder(const std::string& codecOrDecoderName);  // "h264", "hevc", "libdav1d", "av1"...
// Names of all decoders ("h264", "hevc", "libdav1d", ...). videoOnly restricts to video decoders.
std::vector<std::string> listDecoders(bool videoOnly = false);
// Names of all demuxers ("mpegts", "mov", ...).
std::vector<std::string> listDemuxers();

}  // namespace media
}  // namespace mats
