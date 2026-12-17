#include "mats/media/MediaProbe.h"

#include <map>

#include "FfmpegCommon.h"
#include "mats/core/StringUtil.h"
#include "mats/media/FfmpegLog.h"

namespace mats {
namespace media {

std::string canonicalCodecName(const std::string& ffmpegName) {
  std::string n = toLower(trim(ffmpegName));
  static const std::map<std::string, std::string> kRemap = {
      {"h265", "hevc"},        {"h.265", "hevc"},      {"h.264", "h264"},     {"avc", "h264"},       {"avc1", "h264"},
      {"hvc1", "hevc"},        {"hev1", "hevc"},       {"h266", "vvc"},       {"h.266", "vvc"},      {"mpeg2", "mpeg2video"},
      {"mpeg-2", "mpeg2video"}, {"mpeg1", "mpeg1video"}, {"mp4v", "mpeg4"},    {"libdav1d", "av1"},   {"libaom-av1", "av1"},
      {"libx264", "h264"},     {"libx265", "hevc"},    {"libvpx", "vp8"},     {"libvpx-vp9", "vp9"}, {"libopus", "opus"},
      {"libmp3lame", "mp3"},   {"mp3float", "mp3"},    {"ac-3", "ac3"},       {"e-ac-3", "eac3"},    {"dolby digital", "ac3"},
      {"mpegaudio", "mp2"},    {"libfdk_aac", "aac"},  {"aac_fixed", "aac"},  {"ac3_fixed", "ac3"},  {"eac3_fixed", "eac3"},
      {"mp2fixed", "mp2"},     {"mp2float", "mp2"},    {"vvc1", "vvc"},
  };
  auto it = kRemap.find(n);
  if (it != kRemap.end()) return it->second;
  return n;
}

Status probe(const std::string& url, MediaDescriptor* out, const ProbeOptions& options) {
  if (!out) return Status::Error("probe: null output");
  ensureFfmpegInitialized();
  AVFormatContext* fmt = avformat_alloc_context();
  if (!fmt) return Status::Error("probe: out of memory");
  if (options.probeSize > 0) fmt->probesize = options.probeSize;
  if (options.analyzeDurationUs > 0) fmt->max_analyze_duration = options.analyzeDurationUs;
  AVDictionary* dict = ff::makeDict(options.formatOptions);
  const AVInputFormat* ifmt = options.formatHint.empty() ? nullptr : av_find_input_format(options.formatHint.c_str());
  if (!options.formatHint.empty() && !ifmt) {
    av_dict_free(&dict);
    avformat_free_context(fmt);
    return Status::Error("probe: unknown format '" + options.formatHint + "'");
  }
  int ret = avformat_open_input(&fmt, url.c_str(), ifmt, &dict);
  av_dict_free(&dict);
  if (ret < 0) return Status::Error("probe: cannot open " + url + ": " + ff::errorString(ret));
  ret = avformat_find_stream_info(fmt, nullptr);
  if (ret < 0) {
    avformat_close_input(&fmt);
    return Status::Error("probe: cannot read stream info of " + url + ": " + ff::errorString(ret));
  }
  ff::describeFormat(fmt, url, out, options.openDecodersForDetails);
  if (options.selectProgram >= 0) out->metadata["selectedProgram"] = options.selectProgram;
  if (options.countFrames) {
    std::vector<int64_t> packets(fmt->nb_streams, 0);
    std::vector<int64_t> bytes(fmt->nb_streams, 0);
    AVPacket* pkt = av_packet_alloc();
    while (pkt && av_read_frame(fmt, pkt) >= 0) {
      if (pkt->stream_index >= 0 && unsigned(pkt->stream_index) < fmt->nb_streams) {
        ++packets[size_t(pkt->stream_index)];
        bytes[size_t(pkt->stream_index)] += pkt->size;
      }
      av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    for (size_t i = 0; i < out->streams.size() && i < packets.size(); ++i) {
      StreamDescriptor& s = out->streams[i];
      s.extra["packetCount"] = static_cast<long long>(packets[i]);
      s.extra["payloadBytes"] = static_cast<long long>(bytes[i]);
      if (s.kind == StreamDescriptor::Kind::Video && packets[i] > 0) s.frameCount = packets[i];
      if (s.bitrate == 0 && s.durationSec > 0) s.bitrate = int64_t(double(bytes[i]) * 8.0 / s.durationSec);
    }
  }
  avformat_close_input(&fmt);
  return Status::Ok();
}

Json probeJson(const std::string& url, const ProbeOptions& options) {
  MediaDescriptor d;
  Status s = probe(url, &d, options);
  if (!s.ok()) {
    Json j = Json::object();
    j["error"] = s.message();
    j["path"] = url;
    return j;
  }
  return d.toJson();
}

}  // namespace media
}  // namespace mats
