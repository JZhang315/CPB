#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace mats {
namespace codec {

// Elementary stream codec identifiers. Names match FFmpeg/StreamDescriptor::codec strings.
enum class CodecId {
  Unknown = 0,
  H264,        // "h264"
  HEVC,        // "hevc"
  VVC,         // "vvc"
  MPEG2Video,  // "mpeg2video"
  MPEG1Video,  // "mpeg1video"
  AV1,         // "av1"
  AAC,         // "aac"  (ADTS)
  AAC_LATM,    // "aac_latm" (LOAS/LATM)
  AC3,         // "ac3"
  EAC3,        // "eac3"
  MP2,         // "mp2" (MPEG-1/2 audio layer I/II)
  MP3,         // "mp3" (layer III)
  VP9,         // "vp9"
  AVS3,        // "avs3" (GB/T 33475.2-2020 / IEEE 1857.10)
};

// Byte stream framing detected together with the codec.
enum class StreamFormat {
  Unknown = 0,
  AnnexB,          // H.264/HEVC/VVC start-code delimited
  MpegVideoEs,     // MPEG-1/2 video elementary stream (start codes 0x000001B3...)
  Av1LowOverhead,  // AV1 "Section 5" low overhead OBU stream (obu_has_size_field = 1)
  Av1AnnexB,       // AV1 Annex B length-delimited temporal units
  Ivf,             // IVF container (DKIF) carrying AV1 ("AV01") or VP9 ("VP90")
  Adts,            // AAC ADTS
  Loas,            // AAC LOAS/LATM (0x56E sync)
  Ac3Sync,         // AC-3 / E-AC-3 sync frames (0x0B77)
  MpegAudioSync,   // MPEG audio frames (0xFFE/0xFFF sync)
  Vp9Raw,          // VP9 frames / superframes, one container packet per chunk (WebM/MKV/MP4 sample data)
  Avs3Es,          // AVS3 video elementary stream (start codes 0x000001B0 / B3 / B6 ...)
};

const char* codecIdName(CodecId id);               // "h264", "hevc", ... "unknown"
const char* codecIdLongName(CodecId id);           // "H.264 / MPEG-4 AVC", ...
CodecId codecIdFromName(const std::string& name);  // accepts "h264"/"avc"/"h.264", "hevc"/"h265", ...
const char* streamFormatName(StreamFormat f);
bool isVideoCodec(CodecId id);
bool isAudioCodec(CodecId id);

// Heuristic detection of a video elementary stream from its first bytes (a few KiB are enough).
// Distinguishes H264 / HEVC / VVC (Annex B), MPEG2Video / MPEG1Video, AV1 (low overhead OBU, Annex B or IVF),
// VP9 (IVF "VP90" or a raw key frame / superframe chunk) and AVS3 (sequence header 0xB0 / picture header 0xB6).
CodecId detectVideoCodec(const uint8_t* data, size_t size, StreamFormat* format = nullptr);
// Heuristic detection of an audio elementary stream (ADTS / LOAS / AC-3 / E-AC-3 / MPEG audio layer I-III).
CodecId detectAudioCodec(const uint8_t* data, size_t size, StreamFormat* format = nullptr);

}  // namespace codec
}  // namespace mats
