#include "mats/ts/StreamTypes.h"

#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace ts {

const char* pidKindName(PidKind k) {
  switch (k) {
    case PidKind::Unknown: return "unknown";
    case PidKind::PAT: return "PAT";
    case PidKind::CAT: return "CAT";
    case PidKind::TSDT: return "TSDT";
    case PidKind::NIT: return "NIT";
    case PidKind::SDT_BAT: return "SDT/BAT";
    case PidKind::EIT: return "EIT";
    case PidKind::TDT_TOT: return "TDT/TOT";
    case PidKind::RST: return "RST";
    case PidKind::ST: return "ST";
    case PidKind::Network: return "network";
    case PidKind::PMT: return "PMT";
    case PidKind::PCR: return "PCR";
    case PidKind::Video: return "video";
    case PidKind::Audio: return "audio";
    case PidKind::Subtitle: return "subtitle";
    case PidKind::Teletext: return "teletext";
    case PidKind::Data: return "data";
    case PidKind::SCTE35: return "SCTE-35";
    case PidKind::T2MI: return "T2-MI";
    case PidKind::ECM: return "ECM";
    case PidKind::EMM: return "EMM";
    case PidKind::AIT: return "AIT";
    case PidKind::PSIP: return "PSIP";
    case PidKind::Private: return "private";
    case PidKind::Null: return "null";
  }
  return "?";
}

bool pidKindIsSection(PidKind k) {
  switch (k) {
    case PidKind::PAT:
    case PidKind::CAT:
    case PidKind::TSDT:
    case PidKind::NIT:
    case PidKind::SDT_BAT:
    case PidKind::EIT:
    case PidKind::TDT_TOT:
    case PidKind::RST:
    case PidKind::ST:
    case PidKind::Network:
    case PidKind::PMT:
    case PidKind::SCTE35:
    case PidKind::ECM:
    case PidKind::EMM:
    case PidKind::AIT:
    case PidKind::PSIP:
      return true;
    default:
      return false;
  }
}

std::string streamTypeName(uint8_t t) {
  switch (t) {
    case 0x00: return "reserved";
    case 0x01: return "MPEG-1 video";
    case 0x02: return "MPEG-2 video";
    case 0x03: return "MPEG-1 audio";
    case 0x04: return "MPEG-2 audio";
    case 0x05: return "private sections";
    case 0x06: return "PES private data";
    case 0x07: return "MHEG";
    case 0x08: return "DSM-CC";
    case 0x09: return "ITU-T H.222.1";
    case 0x0A: return "DSM-CC type A (multiprotocol encapsulation)";
    case 0x0B: return "DSM-CC type B (U-N messages)";
    case 0x0C: return "DSM-CC type C (stream descriptors)";
    case 0x0D: return "DSM-CC type D (sections)";
    case 0x0E: return "auxiliary";
    case 0x0F: return "AAC audio (ADTS)";
    case 0x10: return "MPEG-4 visual";
    case 0x11: return "MPEG-4 audio (LATM)";
    case 0x12: return "SL/FlexMux in PES";
    case 0x13: return "SL/FlexMux in sections";
    case 0x14: return "synchronized download protocol";
    case 0x15: return "metadata in PES";
    case 0x16: return "metadata in sections";
    case 0x17: return "metadata in data carousel";
    case 0x18: return "metadata in object carousel";
    case 0x19: return "metadata in synchronized download";
    case 0x1A: return "IPMP stream";
    case 0x1B: return "H.264/AVC video";
    case 0x1C: return "MPEG-4 audio (raw)";
    case 0x1D: return "MPEG-4 text";
    case 0x1E: return "auxiliary video (ISO 23002-3)";
    case 0x1F: return "H.264 SVC sub-bitstream";
    case 0x20: return "H.264 MVC sub-bitstream";
    case 0x21: return "JPEG 2000 video";
    case 0x22: return "MPEG-2 video additional view";
    case 0x23: return "H.264 additional view";
    case 0x24: return "HEVC video";
    case 0x25: return "HEVC temporal video subset";
    case 0x26: return "H.264 MVCD";
    case 0x27: return "timeline and external media information";
    case 0x28: return "HEVC enhancement sub-partition (Annex G)";
    case 0x29: return "HEVC temporal enhancement sub-partition (Annex G)";
    case 0x2A: return "HEVC enhancement sub-partition (Annex H)";
    case 0x2B: return "HEVC temporal enhancement sub-partition (Annex H)";
    case 0x2C: return "Green access units";
    case 0x2D: return "MPEG-H 3D audio (main)";
    case 0x2E: return "MPEG-H 3D audio (auxiliary)";
    case 0x2F: return "Quality access units";
    case 0x30: return "Media Orchestration access units";
    case 0x31: return "HEVC substream (Annex I)";
    case 0x32: return "JPEG XS video";
    case 0x33: return "VVC video";
    case 0x34: return "VVC temporal video subset";
    case 0x35: return "EVC video";
    case 0x36: return "LCEVC video";
    case 0x37: return "LCEVC (reserved)";
    case 0x7F: return "IPMP stream";
    case 0x80: return "DigiCipher II video / HDMV LPCM audio";
    case 0x81: return "AC-3 audio (ATSC)";
    case 0x82: return "SCTE subtitle / HDMV DTS audio";
    case 0x83: return "HDMV TrueHD audio";
    case 0x84: return "HDMV E-AC-3 audio";
    case 0x85: return "HDMV DTS-HD HRA audio";
    case 0x86: return "SCTE-35 splice information";
    case 0x87: return "E-AC-3 audio (ATSC)";
    case 0x88: return "HDMV DTS-HD XLL / DVB private";
    case 0x90: return "HDMV presentation graphics (PGS)";
    case 0x91: return "HDMV interactive graphics";
    case 0x92: return "HDMV text subtitles";
    case 0x95: return "ATSC data service table (DST)";
    case 0xA0: return "HDMV secondary video";
    case 0xA1: return "HDMV secondary AC-3";
    case 0xA2: return "HDMV secondary DTS";
    case 0xC0: return "DigiCipher II text";
    case 0xC1: return "DigiCipher II AC-3";
    case 0xC2: return "ATSC synchronous data / DigiCipher II isochronous data";
    case 0xD1: return "BBC Dirac video";
    case 0xEA: return "VC-1 video";
    default: break;
  }
  if (t >= 0x38 && t <= 0x7E) return "MPEG reserved";
  return "user private";
}

std::string codecDisplayName(const std::string& c) {
  if (c == "h264") return "H.264/AVC";
  if (c == "hevc") return "H.265/HEVC";
  if (c == "vvc") return "H.266/VVC";
  if (c == "evc") return "EVC";
  if (c == "lcevc") return "LCEVC";
  if (c == "av1") return "AV1";
  if (c == "mpeg2video") return "MPEG-2 video";
  if (c == "mpeg1video") return "MPEG-1 video";
  if (c == "mpeg4video") return "MPEG-4 part 2 video";
  if (c == "vc1") return "VC-1";
  if (c == "jpeg2000") return "JPEG 2000";
  if (c == "jpegxs") return "JPEG XS";
  if (c == "aac") return "AAC";
  if (c == "aac_latm") return "AAC (LATM)";
  if (c == "ac3") return "AC-3";
  if (c == "eac3") return "E-AC-3";
  if (c == "ac4") return "AC-4";
  if (c == "truehd") return "Dolby TrueHD";
  if (c == "mp1") return "MPEG audio layer I";
  if (c == "mp2") return "MPEG audio layer II";
  if (c == "mp3") return "MPEG audio layer III";
  if (c == "mpeg_audio") return "MPEG audio";
  if (c == "opus") return "Opus";
  if (c == "dts") return "DTS";
  if (c == "dts_hd") return "DTS-HD";
  if (c == "dts_uhd") return "DTS-UHD";
  if (c == "mpegh") return "MPEG-H 3D audio";
  if (c == "lpcm") return "LPCM";
  if (c == "smpte302m") return "SMPTE 302M audio";
  if (c == "dvb_subtitle") return "DVB subtitles";
  if (c == "teletext") return "EBU Teletext";
  if (c == "ttml") return "TTML subtitles";
  if (c == "pgs") return "HDMV PGS subtitles";
  if (c == "scte35") return "SCTE-35";
  if (c == "t2mi") return "T2-MI";
  if (c == "smpte2038") return "SMPTE 2038 ancillary data";
  if (c == "klv") return "KLV metadata";
  if (c == "id3") return "ID3 timed metadata";
  if (c == "dsmcc") return "DSM-CC";
  if (c == "mpe") return "DVB MPE (IP)";
  if (c == "ait") return "HbbTV/MHP AIT";
  if (c == "vbi") return "VBI data";
  if (c.empty()) return "unknown";
  return c;
}

static void setCodec(EsClassification* c, PidKind kind, const char* codec, const std::string& desc) {
  c->kind = kind;
  c->codec = codec;
  c->description = desc;
}

EsClassification classifyEs(uint8_t st, const std::vector<Descriptor>& descs, uint32_t programRegistration) {
  EsClassification c;
  c.kind = PidKind::Data;
  c.description = streamTypeName(st);
  uint32_t reg = 0;
  bool hasAc3 = false, hasEac3 = false, hasAac = false, hasDts = false, hasSub = false, hasTtx = false, hasVbi = false,
       hasCue = false, hasT2mi = false, hasAc4 = false, hasDtsHd = false, hasDtsUhd = false, hasTtml = false, hasAit = false,
       hasDataBroadcastId = false, hasAvc = false, hasHevc = false, hasVvc = false, hasMpeg4Audio = false, hasMetadata = false,
       hasMpegAudio = false, hasMpegVideo = false;
  uint32_t metadataFormat = 0;
  for (const auto& d : descs) {
    ByteView p = d.payload();
    switch (d.tag) {
      case 0x02: hasMpegVideo = true; break;
      case 0x03: hasMpegAudio = true; break;
      case 0x05:
        if (p.size >= 4) reg = rd32(p.data);
        break;
      case 0x0A:
        if (p.size >= 3) c.language = std::string(reinterpret_cast<const char*>(p.data), 3);
        break;
      case 0x1C: hasMpeg4Audio = true; break;
      case 0x26:
        hasMetadata = true;
        if (p.size >= 7 && rd16(p.data) == 0xFFFF && p.data[6] == 0xFF && p.size >= 11) metadataFormat = rd32(p.data + 7);
        else if (p.size >= 3 && p.data[2] == 0xFF && p.size >= 7) metadataFormat = rd32(p.data + 3);
        break;
      case 0x28: hasAvc = true; break;
      case 0x38: hasHevc = true; break;
      case 0x39: hasVvc = true; break;
      case 0x45: hasVbi = true; break;
      case 0x46:
      case 0x56:
        hasTtx = true;
        if (p.size >= 3 && c.language.empty()) c.language = std::string(reinterpret_cast<const char*>(p.data), 3);
        break;
      case 0x59:
        hasSub = true;
        if (p.size >= 3 && c.language.empty()) c.language = std::string(reinterpret_cast<const char*>(p.data), 3);
        break;
      case 0x66: hasDataBroadcastId = true; break;
      case 0x6A: hasAc3 = true; break;
      case 0x6F: hasAit = true; break;
      case 0x7A: hasEac3 = true; break;
      case 0x7B: hasDts = true; break;
      case 0x7C: hasAac = true; break;
      case 0x7F:
        if (d.extTag == 0x11) hasT2mi = true;
        else if (d.extTag == 0x15) hasAc4 = true;
        else if (d.extTag == 0x0E) hasDtsHd = true;
        else if (d.extTag == 0x21) hasDtsUhd = true;
        else if (d.extTag == 0x20) {
          hasTtml = true;
          if (p.size >= 4 && c.language.empty()) c.language = std::string(reinterpret_cast<const char*>(p.data + 1), 3);
        }
        break;
      case 0x8A: hasCue = true; break;
      default: break;
    }
  }
  const bool hdmv = programRegistration == 0x48444D56;  // "HDMV"
  (void)hasMpegVideo;
  (void)hasMpegAudio;
  switch (st) {
    case 0x01: setCodec(&c, PidKind::Video, "mpeg1video", "MPEG-1 video"); return c;
    case 0x02: setCodec(&c, PidKind::Video, "mpeg2video", "MPEG-2 video"); return c;
    case 0x03: setCodec(&c, PidKind::Audio, "mp2", "MPEG-1 audio"); return c;
    case 0x04: setCodec(&c, PidKind::Audio, "mp2", "MPEG-2 audio"); return c;
    case 0x0F: setCodec(&c, PidKind::Audio, "aac", "AAC audio (ADTS)"); return c;
    case 0x10: setCodec(&c, PidKind::Video, "mpeg4video", "MPEG-4 part 2 video"); return c;
    case 0x11: setCodec(&c, PidKind::Audio, "aac_latm", "MPEG-4 AAC audio (LATM)"); return c;
    case 0x1C: setCodec(&c, PidKind::Audio, "aac", "MPEG-4 audio (raw)"); return c;
    case 0x1B: setCodec(&c, PidKind::Video, "h264", "H.264/AVC video"); return c;
    case 0x1F: setCodec(&c, PidKind::Video, "h264", "H.264 SVC sub-bitstream"); return c;
    case 0x20: setCodec(&c, PidKind::Video, "h264", "H.264 MVC sub-bitstream"); return c;
    case 0x21: setCodec(&c, PidKind::Video, "jpeg2000", "JPEG 2000 video"); return c;
    case 0x22: setCodec(&c, PidKind::Video, "mpeg2video", "MPEG-2 video (additional view)"); return c;
    case 0x23: setCodec(&c, PidKind::Video, "h264", "H.264 video (additional view)"); return c;
    case 0x24: setCodec(&c, PidKind::Video, "hevc", "HEVC video"); return c;
    case 0x25: setCodec(&c, PidKind::Video, "hevc", "HEVC temporal video subset"); return c;
    case 0x26: setCodec(&c, PidKind::Video, "h264", "H.264 MVCD"); return c;
    case 0x28:
    case 0x29:
    case 0x2A:
    case 0x2B:
    case 0x31: setCodec(&c, PidKind::Video, "hevc", streamTypeName(st)); return c;
    case 0x2D:
    case 0x2E: setCodec(&c, PidKind::Audio, "mpegh", streamTypeName(st)); return c;
    case 0x32: setCodec(&c, PidKind::Video, "jpegxs", "JPEG XS video"); return c;
    case 0x33:
    case 0x34: setCodec(&c, PidKind::Video, "vvc", streamTypeName(st)); return c;
    case 0x35: setCodec(&c, PidKind::Video, "evc", "EVC video"); return c;
    case 0x36: setCodec(&c, PidKind::Video, "lcevc", "LCEVC video"); return c;
    case 0xEA: setCodec(&c, PidKind::Video, "vc1", "VC-1 video"); return c;
    case 0xD1: setCodec(&c, PidKind::Video, "dirac", "Dirac video"); return c;
    case 0x81: setCodec(&c, PidKind::Audio, "ac3", "AC-3 audio"); return c;
    case 0x87: setCodec(&c, PidKind::Audio, "eac3", "E-AC-3 audio"); return c;
    case 0x86:
      setCodec(&c, PidKind::SCTE35, "scte35", "SCTE-35 splice information");
      return c;
    case 0x0A: setCodec(&c, PidKind::Data, "mpe", "DSM-CC multiprotocol encapsulation"); return c;
    case 0x0B:
    case 0x0C:
    case 0x0D:
      setCodec(&c, PidKind::Data, "dsmcc", streamTypeName(st));
      if (hasDataBroadcastId) c.description += " (data broadcast)";
      return c;
    case 0x15:
      if (reg == 0x4B4C5641 || metadataFormat == 0x4B4C5641) setCodec(&c, PidKind::Data, "klv", "KLV metadata (SMPTE 336M) in PES");
      else if (reg == 0x49443320 || metadataFormat == 0x49443320) setCodec(&c, PidKind::Data, "id3", "ID3 timed metadata in PES");
      else setCodec(&c, PidKind::Data, "metadata", "metadata in PES");
      return c;
    case 0x16:
    case 0x17:
    case 0x18:
    case 0x19:
      setCodec(&c, PidKind::Data, "metadata", streamTypeName(st));
      return c;
    case 0x80:
      if (hdmv) setCodec(&c, PidKind::Audio, "lpcm", "HDMV LPCM audio");
      else setCodec(&c, PidKind::Video, "mpeg2video", "DigiCipher II video (MPEG-2)");
      return c;
    case 0x82:
      if (hdmv) setCodec(&c, PidKind::Audio, "dts", "HDMV DTS audio");
      else setCodec(&c, PidKind::Subtitle, "scte27", "SCTE-27 subtitles");
      return c;
    case 0x83:
      if (hdmv) setCodec(&c, PidKind::Audio, "truehd", "HDMV TrueHD audio");
      return c;
    case 0x84:
      if (hdmv) setCodec(&c, PidKind::Audio, "eac3", "HDMV E-AC-3 audio");
      return c;
    case 0x85:
      if (hdmv) setCodec(&c, PidKind::Audio, "dts_hd", "HDMV DTS-HD HRA audio");
      return c;
    case 0x90:
      if (hdmv) setCodec(&c, PidKind::Subtitle, "pgs", "HDMV presentation graphics");
      return c;
    case 0x92:
      if (hdmv) setCodec(&c, PidKind::Subtitle, "hdmv_text", "HDMV text subtitles");
      return c;
    case 0x05:
      if (hasAit) setCodec(&c, PidKind::AIT, "ait", "AIT (application information table)");
      else if (hasDataBroadcastId) setCodec(&c, PidKind::Data, "dsmcc", "private sections (data broadcast)");
      else setCodec(&c, PidKind::Data, "", "private sections");
      return c;
    default: break;
  }
  // stream_type 0x06 (PES private) and unknown types: descriptors decide
  if (hasT2mi) {
    setCodec(&c, PidKind::T2MI, "t2mi", "T2-MI (DVB-T2 modulator interface)");
    return c;
  }
  if (hasCue) {
    setCodec(&c, PidKind::SCTE35, "scte35", "SCTE-35 (cue identifier)");
    return c;
  }
  if (hasSub) {
    setCodec(&c, PidKind::Subtitle, "dvb_subtitle", "DVB subtitles");
    return c;
  }
  if (hasTtx) {
    setCodec(&c, PidKind::Teletext, "teletext", "EBU Teletext");
    return c;
  }
  if (hasTtml) {
    setCodec(&c, PidKind::Subtitle, "ttml", "TTML subtitles");
    return c;
  }
  if (hasVbi) {
    setCodec(&c, PidKind::Data, "vbi", "VBI data");
    return c;
  }
  if (hasEac3 || reg == 0x45414333) {
    setCodec(&c, PidKind::Audio, "eac3", "E-AC-3 audio");
    return c;
  }
  if (hasAc3 || reg == 0x41432D33) {
    setCodec(&c, PidKind::Audio, "ac3", "AC-3 audio");
    return c;
  }
  if (hasAc4) {
    setCodec(&c, PidKind::Audio, "ac4", "AC-4 audio");
    return c;
  }
  if (hasDtsUhd) {
    setCodec(&c, PidKind::Audio, "dts_uhd", "DTS-UHD audio");
    return c;
  }
  if (hasDtsHd) {
    setCodec(&c, PidKind::Audio, "dts_hd", "DTS-HD audio");
    return c;
  }
  if (hasDts || reg == 0x44545331 || reg == 0x44545332 || reg == 0x44545333) {
    setCodec(&c, PidKind::Audio, "dts", "DTS audio");
    return c;
  }
  if (hasAac || hasMpeg4Audio) {
    setCodec(&c, PidKind::Audio, "aac", "AAC audio");
    return c;
  }
  if (reg == 0x41563031) {  // AV01
    setCodec(&c, PidKind::Video, "av1", "AV1 video");
    return c;
  }
  if (reg == 0x4F707573) {  // Opus
    setCodec(&c, PidKind::Audio, "opus", "Opus audio");
    return c;
  }
  if (reg == 0x48455643 || hasHevc) {  // HEVC
    setCodec(&c, PidKind::Video, "hevc", "HEVC video");
    return c;
  }
  if (hasAvc) {
    setCodec(&c, PidKind::Video, "h264", "H.264/AVC video");
    return c;
  }
  if (hasVvc) {
    setCodec(&c, PidKind::Video, "vvc", "VVC video");
    return c;
  }
  if (reg == 0x56432D31) {  // VC-1
    setCodec(&c, PidKind::Video, "vc1", "VC-1 video");
    return c;
  }
  if (reg == 0x42535344) {  // BSSD
    setCodec(&c, PidKind::Audio, "smpte302m", "SMPTE 302M LPCM audio");
    return c;
  }
  if (reg == 0x56414E43) {  // VANC
    setCodec(&c, PidKind::Data, "smpte2038", "SMPTE 2038 ancillary data");
    return c;
  }
  if (reg == 0x4B4C5641) {
    setCodec(&c, PidKind::Data, "klv", "KLV metadata");
    return c;
  }
  if (reg == 0x49443320) {
    setCodec(&c, PidKind::Data, "id3", "ID3 timed metadata");
    return c;
  }
  if (hasMetadata) {
    setCodec(&c, PidKind::Data, "metadata", "metadata in PES");
    return c;
  }
  if (st == 0x06) {
    setCodec(&c, PidKind::Private, "", "PES private data");
    if (reg) c.description += " (" + fourcc(reg) + ")";
    return c;
  }
  c.kind = PidKind::Private;
  c.codec = "";
  c.description = streamTypeName(st);
  return c;
}

bool sniffEsPayload(const uint8_t* d, size_t n, EsClassification* c) {
  if (!d || n < 4) return false;
  // AV1 in TS: temporal delimiter OBU (type 2, has_size) with size 0 first
  if (d[0] == 0x12 && d[1] == 0x00 && (d[2] & 0x80) == 0 && ((d[2] >> 3) & 0x0F) == 1) {
    setCodec(c, PidKind::Video, "av1", "AV1 video (detected from OBU stream)");
    return true;
  }
  // AC-3 / E-AC-3 sync word
  if (d[0] == 0x0B && d[1] == 0x77 && n >= 6) {
    int bsid = d[5] >> 3;
    if (bsid <= 8) setCodec(c, PidKind::Audio, "ac3", "AC-3 audio (detected from sync word)");
    else if (bsid >= 11 && bsid <= 16) setCodec(c, PidKind::Audio, "eac3", "E-AC-3 audio (detected from sync word)");
    else return false;
    return true;
  }
  // DTS core sync
  if (d[0] == 0x7F && d[1] == 0xFE && d[2] == 0x80 && d[3] == 0x01) {
    setCodec(c, PidKind::Audio, "dts", "DTS audio (detected from sync word)");
    return true;
  }
  // Opus in TS control header: 11-bit prefix 0x3FF
  if (d[0] == 0x7F && (d[1] & 0xE0) == 0xE0) {
    setCodec(c, PidKind::Audio, "opus", "Opus audio (detected from control header)");
    return true;
  }
  // ADTS AAC: 12-bit sync 0xFFF, layer 0
  if (d[0] == 0xFF && (d[1] & 0xF6) == 0xF0) {
    setCodec(c, PidKind::Audio, "aac", "AAC audio (ADTS, detected from sync word)");
    return true;
  }
  // MPEG audio: 11-bit sync, layer != 0, bitrate index != 15, sample rate != 3
  if (d[0] == 0xFF && (d[1] & 0xE0) == 0xE0 && ((d[1] >> 1) & 3) != 0 && (d[2] >> 4) != 15 && ((d[2] >> 2) & 3) != 3) {
    int layer = 4 - ((d[1] >> 1) & 3);
    const char* codec = layer == 1 ? "mp1" : (layer == 2 ? "mp2" : "mp3");
    setCodec(c, PidKind::Audio, codec, strf("MPEG audio layer %d (detected from sync word)", layer));
    return true;
  }
  // Annex B start codes
  size_t i = 0;
  int votesH264 = 0, votesHevc = 0, votesVvc = 0, votesMpeg2 = 0;
  int found = 0;
  while (i + 4 < n && found < 12) {
    if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) {
      uint8_t b0 = d[i + 3];
      uint8_t b1 = i + 4 < n ? d[i + 4] : 0;
      ++found;
      if (b0 == 0xB3 || b0 == 0xB8 || b0 == 0xB5 || (b0 == 0x00 && (b1 & 0x07) == 0)) ++votesMpeg2;
      if ((b0 & 0x80) == 0 && (b0 & 0x1F) >= 1 && (b0 & 0x1F) <= 12 && ((b0 >> 5) <= 3)) ++votesH264;
      if ((b0 & 0x81) == 0 && ((b0 >> 1) & 0x3F) <= 40 && (b1 & 0xF8) == 0 && (b1 & 7) >= 1) ++votesHevc;
      if (b0 == 0x00 && ((b1 >> 3) <= 31) && (b1 & 7) >= 1 && ((b1 >> 3) == 14 || (b1 >> 3) == 15 || (b1 >> 3) == 16 || (b1 >> 3) == 20 || (b1 >> 3) <= 12)) ++votesVvc;
      i += 3;
    } else {
      ++i;
    }
  }
  if (!found) return false;
  if (votesMpeg2 > 0 && votesMpeg2 >= votesH264 && votesMpeg2 >= votesHevc) {
    // strong MPEG-2 marker: sequence header
    for (size_t k = 0; k + 3 < n; ++k)
      if (d[k] == 0 && d[k + 1] == 0 && d[k + 2] == 1 && d[k + 3] == 0xB3) {
        setCodec(c, PidKind::Video, "mpeg2video", "MPEG-2 video (detected from start codes)");
        return true;
      }
  }
  if (votesHevc > votesH264 && votesHevc >= votesVvc) {
    setCodec(c, PidKind::Video, "hevc", "HEVC video (detected from NAL units)");
    return true;
  }
  if (votesVvc > votesH264 && votesVvc > votesHevc) {
    setCodec(c, PidKind::Video, "vvc", "VVC video (detected from NAL units)");
    return true;
  }
  if (votesH264 > 0) {
    setCodec(c, PidKind::Video, "h264", "H.264/AVC video (detected from NAL units)");
    return true;
  }
  if (votesMpeg2 > 0) {
    setCodec(c, PidKind::Video, "mpeg2video", "MPEG-2 video (detected from start codes)");
    return true;
  }
  return false;
}

}  // namespace ts
}  // namespace mats
