#pragma once
// Stream type names, PID classification and codec identification helpers.
#include <cstdint>
#include <string>
#include <vector>

#include "mats/ts/Descriptor.h"

namespace mats {
namespace ts {

enum class PidKind {
  Unknown = 0,
  PAT,
  CAT,
  TSDT,
  NIT,
  SDT_BAT,
  EIT,
  TDT_TOT,
  RST,
  ST,
  Network,   // DVB network PID referenced in PAT program 0 (when not 0x10)
  PMT,
  PCR,       // PCR-only PID (not an ES)
  Video,
  Audio,
  Subtitle,
  Teletext,
  Data,
  SCTE35,
  T2MI,
  ECM,
  EMM,
  AIT,
  PSIP,      // ATSC base PID 0x1FFB
  Private,
  Null
};
const char* pidKindName(PidKind k);
bool pidKindIsSection(PidKind k);  // true when the PID carries PSI/SI sections

// ISO/IEC 13818-1 table 2-34 stream types (+ ATSC/SCTE/HDMV registered values).
std::string streamTypeName(uint8_t streamType);

struct EsClassification {
  PidKind kind = PidKind::Data;
  std::string codec;        // "h264","hevc","av1","vvc","mpeg2video","mpeg1video","mpeg4video","jpeg2000","aac","latm","ac3","eac3","ac4","mp2","mp1","mp3","opus","dts","dvb_subtitle","teletext","scte35","t2mi","smpte2038","klv","dsmcc","ait","" (unknown)
  std::string description;  // human readable
  std::string language;     // from ISO 639 / subtitling / teletext descriptor
  bool isVideo() const { return kind == PidKind::Video; }
  bool isAudio() const { return kind == PidKind::Audio; }
};

// Classifies a PMT elementary stream using stream_type and its descriptor loop (registration, AC-3, subtitling,
// teletext, cue identifier, T2MI, AVC/HEVC descriptors, ...). `programRegistration` is the registration seen in
// the program-level loop (e.g. "HDMV", "CUEI").
EsClassification classifyEs(uint8_t streamType, const std::vector<Descriptor>& esDescriptors, uint32_t programRegistration = 0);
// Refines a classification from the first bytes of a PES payload (used for stream_type 0x06 without descriptors:
// AV1 temporal delimiter, AC-3 / MPEG audio / ADTS sync words, Annex B NAL units). Returns true when it changed.
bool sniffEsPayload(const uint8_t* data, size_t size, EsClassification* inout);

// Codec string -> readable name ("h264" -> "H.264/AVC").
std::string codecDisplayName(const std::string& codec);

}  // namespace ts
}  // namespace mats
