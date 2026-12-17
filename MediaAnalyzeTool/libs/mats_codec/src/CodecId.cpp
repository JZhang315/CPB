#include "mats/codec/CodecId.h"

#include <cstring>

#include "mats/codec/Avs3Parser.h"
#include "mats/codec/Vp9Parser.h"
#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

const char* codecIdName(CodecId id) {
  switch (id) {
    case CodecId::H264: return "h264";
    case CodecId::HEVC: return "hevc";
    case CodecId::VVC: return "vvc";
    case CodecId::MPEG2Video: return "mpeg2video";
    case CodecId::MPEG1Video: return "mpeg1video";
    case CodecId::AV1: return "av1";
    case CodecId::AAC: return "aac";
    case CodecId::AAC_LATM: return "aac_latm";
    case CodecId::AC3: return "ac3";
    case CodecId::EAC3: return "eac3";
    case CodecId::MP2: return "mp2";
    case CodecId::MP3: return "mp3";
    case CodecId::VP9: return "vp9";
    case CodecId::AVS3: return "avs3";
    default: return "unknown";
  }
}

const char* codecIdLongName(CodecId id) {
  switch (id) {
    case CodecId::H264: return "H.264 / MPEG-4 AVC";
    case CodecId::HEVC: return "H.265 / HEVC";
    case CodecId::VVC: return "H.266 / VVC";
    case CodecId::MPEG2Video: return "MPEG-2 Video";
    case CodecId::MPEG1Video: return "MPEG-1 Video";
    case CodecId::AV1: return "AOMedia AV1";
    case CodecId::AAC: return "AAC (ADTS)";
    case CodecId::AAC_LATM: return "AAC (LATM/LOAS)";
    case CodecId::AC3: return "Dolby Digital AC-3";
    case CodecId::EAC3: return "Dolby Digital Plus E-AC-3";
    case CodecId::MP2: return "MPEG Audio Layer I/II";
    case CodecId::MP3: return "MPEG Audio Layer III";
    case CodecId::VP9: return "Google VP9";
    case CodecId::AVS3: return "AVS3 (GB/T 33475.2 / IEEE 1857.10)";
    default: return "Unknown";
  }
}

CodecId codecIdFromName(const std::string& nameIn) {
  std::string n = toLower(trim(nameIn));
  if (n == "h264" || n == "h.264" || n == "avc" || n == "avc1" || n == "x264") return CodecId::H264;
  if (n == "hevc" || n == "h265" || n == "h.265" || n == "hvc1" || n == "hev1" || n == "x265") return CodecId::HEVC;
  if (n == "vvc" || n == "h266" || n == "h.266" || n == "vvc1" || n == "vvi1") return CodecId::VVC;
  if (n == "mpeg2video" || n == "mpeg2" || n == "mpeg-2" || n == "m2v") return CodecId::MPEG2Video;
  if (n == "mpeg1video" || n == "mpeg1" || n == "mpeg-1" || n == "m1v") return CodecId::MPEG1Video;
  if (n == "av1" || n == "av01") return CodecId::AV1;
  if (n == "aac" || n == "adts" || n == "mp4a") return CodecId::AAC;
  if (n == "aac_latm" || n == "latm" || n == "loas") return CodecId::AAC_LATM;
  if (n == "ac3" || n == "ac-3" || n == "a52") return CodecId::AC3;
  if (n == "eac3" || n == "e-ac-3" || n == "ec-3" || n == "ddp") return CodecId::EAC3;
  if (n == "mp2" || n == "mp1" || n == "mpa" || n == "mpegaudio") return CodecId::MP2;
  if (n == "mp3") return CodecId::MP3;
  if (n == "vp9" || n == "vp09" || n == "vp90" || n == "v_vp9" || n == "libvpx-vp9") return CodecId::VP9;
  if (n == "avs3" || n == "avs3video" || n == "avs3-p2") return CodecId::AVS3;
  return CodecId::Unknown;
}

const char* streamFormatName(StreamFormat f) {
  switch (f) {
    case StreamFormat::AnnexB: return "annexb";
    case StreamFormat::MpegVideoEs: return "mpegvideo";
    case StreamFormat::Av1LowOverhead: return "obu";
    case StreamFormat::Av1AnnexB: return "av1_annexb";
    case StreamFormat::Ivf: return "ivf";
    case StreamFormat::Adts: return "adts";
    case StreamFormat::Loas: return "loas";
    case StreamFormat::Ac3Sync: return "ac3";
    case StreamFormat::MpegAudioSync: return "mpegaudio";
    case StreamFormat::Vp9Raw: return "vp9_raw";
    case StreamFormat::Avs3Es: return "avs3";
    default: return "unknown";
  }
}

bool isVideoCodec(CodecId id) {
  switch (id) {
    case CodecId::H264: case CodecId::HEVC: case CodecId::VVC: case CodecId::MPEG2Video:
    case CodecId::MPEG1Video: case CodecId::AV1: case CodecId::VP9: case CodecId::AVS3: return true;
    default: return false;
  }
}

bool isAudioCodec(CodecId id) {
  switch (id) {
    case CodecId::AAC: case CodecId::AAC_LATM: case CodecId::AC3: case CodecId::EAC3:
    case CodecId::MP2: case CodecId::MP3: return true;
    default: return false;
  }
}

namespace {

// Reads a leb128 value; returns false when malformed / truncated.
bool readLeb128(const uint8_t* d, size_t size, size_t* pos, uint64_t* value) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) {
    if (*pos >= size) return false;
    uint8_t b = d[(*pos)++];
    v |= uint64_t(b & 0x7f) << (7 * i);
    if (!(b & 0x80)) {
      *value = v;
      return true;
    }
  }
  return false;
}

// Scores an AV1 low-overhead OBU sequence starting at d[0]: counts valid consecutive OBU headers with size fields.
int scoreAv1LowOverhead(const uint8_t* d, size_t size) {
  size_t pos = 0;
  int count = 0;
  bool sawTd = false, sawSeq = false;
  while (pos < size && count < 16) {
    uint8_t h = d[pos];
    if (h & 0x80) return -1;              // forbidden bit
    int type = (h >> 3) & 0xf;
    bool ext = (h & 0x04) != 0;
    bool hasSize = (h & 0x02) != 0;
    if (!hasSize) return count > 0 ? count : -1;
    if (type == 0 || (type >= 9 && type <= 14)) return -1;  // reserved types
    size_t p = pos + 1 + (ext ? 1 : 0);
    uint64_t len = 0;
    if (!readLeb128(d, size, &p, &len)) return count;  // truncated: accept what we have
    if (type == 2) { if (len != 0) return -1; sawTd = true; }
    if (type == 1) { if (len < 4) return -1; sawSeq = true; }
    ++count;
    if (p + len > size) break;
    pos = p + size_t(len);
  }
  if (count == 0) return -1;
  return count + (sawTd ? 4 : 0) + (sawSeq ? 4 : 0);
}

// Scores an AV1 Annex B stream: temporal_unit_size, frame_unit_size, obu_length, obu_header (no size field usually).
int scoreAv1AnnexB(const uint8_t* d, size_t size) {
  size_t pos = 0;
  uint64_t tuSize = 0, fuSize = 0, obuLen = 0;
  if (!readLeb128(d, size, &pos, &tuSize) || tuSize == 0) return -1;
  size_t tuEnd = pos + size_t(tuSize);
  if (!readLeb128(d, size, &pos, &fuSize) || fuSize == 0 || pos + fuSize > tuEnd) return -1;
  if (!readLeb128(d, size, &pos, &obuLen) || obuLen == 0 || pos + obuLen > tuEnd) return -1;
  if (pos >= size) return -1;
  uint8_t h = d[pos];
  if (h & 0x80) return -1;
  int type = (h >> 3) & 0xf;
  if (type != 2 && type != 1) return -1;  // temporal units start with a temporal delimiter (or sequence header)
  int score = 3;
  if (type == 2 && obuLen == 1 && !(h & 0x02)) score += 6;  // TD without size field: typical Annex B
  return score;
}

}  // namespace

CodecId detectVideoCodec(const uint8_t* data, size_t size, StreamFormat* format) {
  if (format) *format = StreamFormat::Unknown;
  if (!data || size < 4) return CodecId::Unknown;

  // IVF container
  if (size >= 32 && std::memcmp(data, "DKIF", 4) == 0) {
    if (format) *format = StreamFormat::Ivf;
    if (std::memcmp(data + 8, "AV01", 4) == 0) return CodecId::AV1;
    if (std::memcmp(data + 8, "VP90", 4) == 0) return CodecId::VP9;
    return CodecId::Unknown;
  }

  // AV1 low overhead stream starting at offset 0 (temporal delimiter 0x12 0x00 followed by a sequence header
  // or frame OBU with size fields) is unambiguous: check before scanning for start codes (random 0x000001
  // sequences occur inside OBU payloads).
  // Raw VP9 chunk (container packet): key / intra-only frame sync code or a consistent superframe index.
  // VP9 frames start with frame_marker '10' which no start-code or OBU stream uses as first byte.
  if (vp9ProbeFrame(data, size) > 0) {
    if (format) *format = StreamFormat::Vp9Raw;
    return CodecId::VP9;
  }

  int lo = scoreAv1LowOverhead(data, size);
  if (lo >= 8) {
    if (format) *format = StreamFormat::Av1LowOverhead;
    return CodecId::AV1;
  }

  // AVS3: sequence header 0xB0 with a valid AVS3 layout, or inter picture headers 0xB6 (both never used by
  // MPEG-1/2 video, which shares 0xB3/0xB5/0xB2 start code values).
  if (avs3ProbeStream(data, size) > 0) {
    if (format) *format = StreamFormat::Avs3Es;
    return CodecId::AVS3;
  }

  // Annex B start codes: classify by NAL header patterns. The first start code must appear within the first
  // 4 KiB (elementary streams start with a start code; PES payload boundaries are start code aligned).
  {
    int h264 = 0, hevc = 0, vvc = 0, mpeg = 0, mpegSeq = 0, mpeg2 = 0;
    size_t count = 0;
    size_t firstSc = size;
    for (size_t i = 0; i + 4 < size && count < 64; ++i) {
      if (data[i] != 0 || data[i + 1] != 0 || data[i + 2] != 1) continue;
      if (count == 0) {
        firstSc = i;
        if (i > 4096) break;
      }
      ++count;
      uint8_t b0 = data[i + 3];
      uint8_t b1 = (i + 4 < size) ? data[i + 4] : 0;
      // MPEG-1/2 video start codes (all have the top bit set which is forbidden for H.26x NAL headers)
      if (b0 == 0xB3) { ++mpegSeq; ++mpeg; }
      else if (b0 == 0xB5) { ++mpeg2; ++mpeg; }
      else if (b0 == 0xB8 || b0 == 0x00 || b0 == 0xB2 || b0 == 0xB7) { ++mpeg; }
      if ((b0 & 0x80) == 0) {
        // H.264: forbidden_zero_bit=0, type 1..12 with plausible nal_ref_idc
        int t264 = b0 & 0x1f;
        if (t264 >= 1 && t264 <= 12) {
          int ref = (b0 >> 5) & 3;
          bool ok = true;
          if ((t264 == 5 || t264 == 7 || t264 == 8) && ref == 0) ok = false;
          if ((t264 == 6 || t264 == 9 || t264 == 10 || t264 == 11 || t264 == 12) && ref != 0) ok = false;
          if (ok) h264 += (t264 == 7 || t264 == 8 || t264 == 9) ? 3 : 1;
        }
        // HEVC: 16 bit header, layer id 0 and tid_plus1 != 0
        int tHevc = (b0 >> 1) & 0x3f;
        if ((b0 & 1) == 0 && (b1 >> 3) == 0 && (b1 & 7) != 0) {
          if (tHevc <= 9 || (tHevc >= 16 && tHevc <= 21) || (tHevc >= 32 && tHevc <= 40)) {
            hevc += (tHevc >= 32 && tHevc <= 35) ? 3 : 1;
          }
        }
        // VVC: nuh_reserved_zero_bit 0, nuh_layer_id (6 bits) 0, type in b1 >> 3, tid in b1 & 7
        int layer = (b0 >> 1) & 0x3f;
        int tVvc = (b1 >> 3) & 0x1f;
        if ((b0 & 1) == 0 && layer == 0 && (b1 & 7) != 0) {
          if (tVvc <= 10 || (tVvc >= 12 && tVvc <= 25)) {
            vvc += (tVvc >= 12 && tVvc <= 20) ? 3 : 1;
          }
        }
      }
      i += 2;
    }
    if (firstSc <= 4096 && count > 0) {
      if (mpegSeq > 0 || (mpeg >= 2 && mpeg2 > 0)) {
        // MPEG-1 has no sequence_extension (0xB5 with extension_start_code_identifier 1 right after the header)
        bool hasExt = false;
        bool decided = false;  // the start code following the sequence header was seen (or none within 200 bytes)
        for (size_t i = 0; i + 4 < size; ++i) {
          if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1 && data[i + 3] == 0xB3) {
            int sc = 0;
            for (size_t j = i + 4; j + 4 < size; ++j) {
              if (data[j] == 0 && data[j + 1] == 0 && data[j + 2] == 1) {
                if (data[j + 3] == 0xB5 && (data[j + 4] >> 4) == 1) hasExt = true;
                decided = true;
                break;
              }
              if (++sc > 200) {
                decided = true;
                break;
              }
            }
            break;
          }
        }
        // partial buffer ending inside / right after the sequence header: MPEG-1 vs MPEG-2 not decidable yet
        if (!hasExt && mpeg2 == 0 && !decided) return CodecId::Unknown;
        if (format) *format = StreamFormat::MpegVideoEs;
        return (hasExt || mpeg2 > 0) ? CodecId::MPEG2Video : CodecId::MPEG1Video;
      }
      if (format) *format = StreamFormat::AnnexB;
      // Prefer parameter-set evidence: HEVC/VVC headers look like plausible H.264 headers too, so require margins.
      if (hevc > h264 && hevc >= vvc) return CodecId::HEVC;
      if (vvc > h264 && vvc > hevc) return CodecId::VVC;
      if (h264 > 0) return CodecId::H264;
      if (hevc > 0) return CodecId::HEVC;
      if (vvc > 0) return CodecId::VVC;
      if (format) *format = StreamFormat::Unknown;
      return CodecId::Unknown;
    }
  }

  // AV1 low overhead without a leading temporal delimiter / Annex B
  int ab = scoreAv1AnnexB(data, size);
  if (lo > 0 && lo >= ab) {
    if (format) *format = StreamFormat::Av1LowOverhead;
    return CodecId::AV1;
  }
  if (ab > 0) {
    if (format) *format = StreamFormat::Av1AnnexB;
    return CodecId::AV1;
  }
  return CodecId::Unknown;
}

namespace {

bool mpegAudioHeaderValid(const uint8_t* p, int* frameLen) {
  if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return false;
  int versionBits = (p[1] >> 3) & 3;  // 0=2.5, 1=reserved, 2=MPEG2, 3=MPEG1
  int layerBits = (p[1] >> 1) & 3;    // 0 reserved, 1=III, 2=II, 3=I
  int bitrateIdx = (p[2] >> 4) & 0xf;
  int srIdx = (p[2] >> 2) & 3;
  int padding = (p[2] >> 1) & 1;
  if (versionBits == 1 || layerBits == 0 || bitrateIdx == 0 || bitrateIdx == 15 || srIdx == 3) return false;
  static const int kBrV1[3][16] = {
      {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 0},
      {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0},
      {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0}};
  static const int kBrV2[3][16] = {
      {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0},
      {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0},
      {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0}};
  static const int kSr[4][3] = {{11025, 12000, 8000}, {0, 0, 0}, {22050, 24000, 16000}, {44100, 48000, 32000}};
  int layer = 4 - layerBits;  // 1..3
  bool v1 = versionBits == 3;
  int br = (v1 ? kBrV1 : kBrV2)[layer - 1][bitrateIdx] * 1000;
  int sr = kSr[versionBits][srIdx];
  if (br == 0 || sr == 0) return false;
  if (layer == 1) *frameLen = (12 * br / sr + padding) * 4;
  else if (layer == 2) *frameLen = 144 * br / sr + padding;
  else *frameLen = (v1 ? 144 : 72) * br / sr + padding;
  return *frameLen > 0;
}

bool ac3HeaderValid(const uint8_t* p, size_t avail, int* frameLen, bool* eac3) {
  if (avail < 6 || p[0] != 0x0B || p[1] != 0x77) return false;
  int bsid = (p[5] >> 3) & 0x1f;
  if (bsid <= 8) {
    int fscod = (p[4] >> 6) & 3;
    int frmsizecod = p[4] & 0x3f;
    if (fscod == 3 || frmsizecod >= 38) return false;
    static const uint16_t kWords[3][38] = {
        {64, 64, 80, 80, 96, 96, 112, 112, 128, 128, 160, 160, 192, 192, 224, 224, 256, 256, 320, 320, 384, 384, 448, 448, 512, 512, 640, 640, 768, 768, 896, 896, 1024, 1024, 1152, 1152, 1280, 1280},
        {69, 70, 87, 88, 104, 105, 121, 122, 139, 140, 174, 175, 208, 209, 243, 244, 278, 279, 348, 349, 417, 418, 487, 488, 557, 558, 696, 697, 835, 836, 975, 976, 1114, 1115, 1253, 1254, 1393, 1394},
        {96, 96, 120, 120, 144, 144, 168, 168, 192, 192, 240, 240, 288, 288, 336, 336, 384, 384, 480, 480, 576, 576, 672, 672, 768, 768, 960, 960, 1152, 1152, 1344, 1344, 1536, 1536, 1728, 1728, 1920, 1920}};
    *frameLen = kWords[fscod][frmsizecod] * 2;
    *eac3 = false;
    return true;
  }
  if (bsid >= 11 && bsid <= 16) {
    int frmsiz = ((p[2] & 0x07) << 8) | p[3];
    *frameLen = (frmsiz + 1) * 2;
    int fscod = (p[4] >> 6) & 3;
    if (fscod == 3 && ((p[4] >> 4) & 3) == 3) return false;
    *eac3 = true;
    return true;
  }
  return false;
}

}  // namespace

CodecId detectAudioCodec(const uint8_t* data, size_t size, StreamFormat* format) {
  if (format) *format = StreamFormat::Unknown;
  if (!data || size < 7) return CodecId::Unknown;
  int best = 0;
  CodecId bestId = CodecId::Unknown;
  StreamFormat bestFmt = StreamFormat::Unknown;
  size_t scan = size < 8192 ? size : 8192;
  for (size_t i = 0; i + 7 <= scan; ++i) {
    // ADTS: 0xFFF sync, layer 0
    if (data[i] == 0xFF && (data[i + 1] & 0xF6) == 0xF0) {
      int chain = 0;
      size_t pos = i;
      while (pos + 7 <= size && chain < 8) {
        if (!(data[pos] == 0xFF && (data[pos + 1] & 0xF6) == 0xF0)) break;
        int sfi = (data[pos + 2] >> 2) & 0xf;
        if (sfi >= 13) break;
        size_t len = ((data[pos + 3] & 3) << 11) | (data[pos + 4] << 3) | (data[pos + 5] >> 5);
        if (len < 7) break;
        ++chain;
        pos += len;
        if (pos == size) { chain += 2; break; }
      }
      if (chain >= 2 && chain * 3 > best) { best = chain * 3; bestId = CodecId::AAC; bestFmt = StreamFormat::Adts; }
    }
    // LOAS: 0x56E sync (11 bits)
    if (data[i] == 0x56 && (data[i + 1] & 0xE0) == 0xE0) {
      int chain = 0;
      size_t pos = i;
      while (pos + 3 <= size && chain < 8) {
        if (!(data[pos] == 0x56 && (data[pos + 1] & 0xE0) == 0xE0)) break;
        size_t len = ((data[pos + 1] & 0x1f) << 8) | data[pos + 2];
        if (len == 0) break;
        ++chain;
        pos += 3 + len;
        if (pos == size) { chain += 2; break; }
      }
      if (chain >= 2 && chain * 3 > best) { best = chain * 3; bestId = CodecId::AAC_LATM; bestFmt = StreamFormat::Loas; }
    }
    // AC-3 / E-AC-3
    if (data[i] == 0x0B && data[i + 1] == 0x77) {
      int chain = 0;
      bool eac3 = false, firstEac3 = false;
      size_t pos = i;
      while (pos + 6 <= size && chain < 8) {
        int len = 0;
        if (!ac3HeaderValid(data + pos, size - pos, &len, &eac3)) break;
        if (chain == 0) firstEac3 = eac3;
        ++chain;
        pos += size_t(len);
        if (pos == size) { chain += 2; break; }
      }
      if (chain >= 2 && chain * 3 + 1 > best) {
        best = chain * 3 + 1;
        bestId = firstEac3 ? CodecId::EAC3 : CodecId::AC3;
        bestFmt = StreamFormat::Ac3Sync;
      }
    }
    // MPEG audio
    if (data[i] == 0xFF && (data[i + 1] & 0xE0) == 0xE0 && (data[i + 1] & 0x06) != 0) {
      int chain = 0;
      size_t pos = i;
      int layerBits = (data[i + 1] >> 1) & 3;
      while (pos + 4 <= size && chain < 8) {
        int len = 0;
        if (!mpegAudioHeaderValid(data + pos, &len)) break;
        if (((data[pos + 1] >> 1) & 3) != layerBits) break;
        ++chain;
        pos += size_t(len);
        if (pos == size) { chain += 2; break; }
      }
      if (chain >= 2 && chain * 3 > best) {
        best = chain * 3;
        bestId = layerBits == 1 ? CodecId::MP3 : CodecId::MP2;
        bestFmt = StreamFormat::MpegAudioSync;
      }
    }
    if (best >= 24) break;
  }
  if (format) *format = bestFmt;
  return bestId;
}

}  // namespace codec
}  // namespace mats
