#pragma once
// Container / elementary stream format sniffing used by all apps to route inputs.
#include <cstddef>
#include <cstdint>
#include <string>

namespace mats {
namespace ts {

enum class StreamFormat {
  Unknown = 0,
  TS188,
  TS192,
  TS204,
  PS,
  ES_H264,
  ES_HEVC,
  ES_VVC,
  ES_MPEG2V,
  ES_AV1_OBU,
  IVF,
  ES_AAC_ADTS,
  ES_AC3,
  ES_MPEG_AUDIO,
  ISOBMFF,
  EBML,
  RIFF
};

const char* streamFormatName(StreamFormat f);
// Detects the format from the first bytes of a stream (give at least a few KB; 1-2 MB gives the best result for TS).
StreamFormat detectStreamFormat(const uint8_t* data, size_t size);
// Convenience: reads the head of a file.
StreamFormat detectStreamFormatFile(const std::string& path, size_t maxBytes = 2u * 1024u * 1024u);
inline bool streamFormatIsTs(StreamFormat f) { return f == StreamFormat::TS188 || f == StreamFormat::TS192 || f == StreamFormat::TS204; }
inline int tsPacketSizeFor(StreamFormat f) { return f == StreamFormat::TS188 ? 188 : (f == StreamFormat::TS192 ? 192 : (f == StreamFormat::TS204 ? 204 : 0)); }
inline bool streamFormatIsElementaryVideo(StreamFormat f) {
  return f == StreamFormat::ES_H264 || f == StreamFormat::ES_HEVC || f == StreamFormat::ES_VVC || f == StreamFormat::ES_MPEG2V || f == StreamFormat::ES_AV1_OBU || f == StreamFormat::IVF;
}
inline bool streamFormatIsElementaryAudio(StreamFormat f) {
  return f == StreamFormat::ES_AAC_ADTS || f == StreamFormat::ES_AC3 || f == StreamFormat::ES_MPEG_AUDIO;
}

}  // namespace ts
}  // namespace mats
