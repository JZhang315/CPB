#include "mats/media/FfmpegLog.h"

#include <atomic>
#include <cstdio>
#include <mutex>

#include "FfmpegCommon.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace media {

namespace {

std::atomic<int> gMinAvLevel{AV_LOG_WARNING};
std::once_flag gInitOnce;
std::once_flag gLogOnce;

LogLevel levelFromAv(int level) {
  if (level <= AV_LOG_FATAL) return LogLevel::Error;
  if (level <= AV_LOG_ERROR) return LogLevel::Error;
  if (level <= AV_LOG_WARNING) return LogLevel::Warning;
  if (level <= AV_LOG_INFO) return LogLevel::Info;
  if (level <= AV_LOG_VERBOSE) return LogLevel::Debug;
  return LogLevel::Trace;
}

int avLevelFrom(LogLevel l) {
  switch (l) {
    case LogLevel::Trace: return AV_LOG_TRACE;
    case LogLevel::Debug: return AV_LOG_VERBOSE;
    case LogLevel::Info: return AV_LOG_INFO;
    case LogLevel::Warning: return AV_LOG_WARNING;
    case LogLevel::Error: return AV_LOG_ERROR;
    case LogLevel::Off: return AV_LOG_QUIET;
  }
  return AV_LOG_WARNING;
}

void avLogCallback(void* ptr, int level, const char* fmt, va_list vl) {
  if (level > gMinAvLevel.load()) return;
  static thread_local std::string pending;
  static thread_local int printPrefix = 1;
  char line[2048];
  av_log_format_line2(ptr, level, fmt, vl, line, int(sizeof(line)), &printPrefix);
  pending += line;
  if (pending.empty() || pending.back() != '\n') {
    if (pending.size() > 4096) {
      logMessage(levelFromAv(level), "ffmpeg", trim(pending));
      pending.clear();
    }
    return;
  }
  std::string msg = trim(pending);
  pending.clear();
  if (!msg.empty()) logMessage(levelFromAv(level), "ffmpeg", msg);
}

}  // namespace

void ensureFfmpegInitialized() {
  std::call_once(gInitOnce, [] { avformat_network_init(); });
}

void installFfmpegLogRouting(LogLevel minLevel) {
  gMinAvLevel.store(avLevelFrom(minLevel));
  std::call_once(gLogOnce, [] {
    av_log_set_callback(&avLogCallback);
  });
  av_log_set_level(gMinAvLevel.load());
}

void setFfmpegLogLevel(LogLevel minLevel) {
  gMinAvLevel.store(avLevelFrom(minLevel));
  av_log_set_level(gMinAvLevel.load());
}

namespace {
std::string ver(const char* name, unsigned v) { return strf("%s %u.%u.%u", name, AV_VERSION_MAJOR(v), AV_VERSION_MINOR(v), AV_VERSION_MICRO(v)); }
}  // namespace

std::string ffmpegVersionString() {
  std::vector<std::string> parts;
  const char* info = av_version_info();
  if (info) parts.push_back(std::string("FFmpeg ") + info);
  parts.push_back(ver("libavutil", avutil_version()));
  parts.push_back(ver("libavcodec", avcodec_version()));
  parts.push_back(ver("libavformat", avformat_version()));
  parts.push_back(ver("libswscale", swscale_version()));
  parts.push_back(ver("libswresample", swresample_version()));
  return join(parts, " / ");
}

std::string ffmpegBuildInfo() {
  std::string s = ffmpegVersionString() + "\n";
  const char* cfg = avcodec_configuration();
  if (cfg) s += std::string("configuration: ") + cfg + "\n";
  s += "license: " + ffmpegLicense();
  return s;
}

std::string ffmpegLicense() {
  const char* l = avcodec_license();
  return l ? l : "";
}

bool supportsDecoder(const std::string& name) { return ff::findDecoderByName(name) != nullptr; }

std::vector<std::string> listDecoders(bool videoOnly) {
  std::vector<std::string> out;
  void* it = nullptr;
  const AVCodec* c;
  while ((c = av_codec_iterate(&it)) != nullptr) {
    if (!av_codec_is_decoder(c)) continue;
    if (videoOnly && c->type != AVMEDIA_TYPE_VIDEO) continue;
    out.push_back(c->name);
  }
  return out;
}

std::vector<std::string> listDemuxers() {
  std::vector<std::string> out;
  void* it = nullptr;
  const AVInputFormat* f;
  while ((f = av_demuxer_iterate(&it)) != nullptr)
    if (f->name) out.push_back(f->name);
  return out;
}

}  // namespace media
}  // namespace mats
