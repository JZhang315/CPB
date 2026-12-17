#include "mats/ts/StreamFormat.h"

#include <cstring>
#include <fstream>
#include <vector>

#include "mats/core/Bytes.h"

namespace mats {
namespace ts {

const char* streamFormatName(StreamFormat f) {
  switch (f) {
    case StreamFormat::Unknown: return "unknown";
    case StreamFormat::TS188: return "MPEG-TS (188)";
    case StreamFormat::TS192: return "MPEG-TS (192, timestamped)";
    case StreamFormat::TS204: return "MPEG-TS (204, RS)";
    case StreamFormat::PS: return "MPEG-PS";
    case StreamFormat::ES_H264: return "H.264 Annex B elementary stream";
    case StreamFormat::ES_HEVC: return "HEVC Annex B elementary stream";
    case StreamFormat::ES_VVC: return "VVC Annex B elementary stream";
    case StreamFormat::ES_MPEG2V: return "MPEG-2 video elementary stream";
    case StreamFormat::ES_AV1_OBU: return "AV1 OBU elementary stream";
    case StreamFormat::IVF: return "IVF (AV1/VP9)";
    case StreamFormat::ES_AAC_ADTS: return "AAC ADTS";
    case StreamFormat::ES_AC3: return "AC-3 / E-AC-3";
    case StreamFormat::ES_MPEG_AUDIO: return "MPEG audio (MP1/MP2/MP3)";
    case StreamFormat::ISOBMFF: return "ISOBMFF (MP4/MOV)";
    case StreamFormat::EBML: return "EBML (MKV/WebM)";
    case StreamFormat::RIFF: return "RIFF (AVI/WAV)";
  }
  return "?";
}

namespace {

// Looks for `need` consecutive sync bytes with spacing `size` starting anywhere in the first `size` bytes.
bool tsChain(const uint8_t* d, size_t n, size_t size, int need, int* foundAtOffset) {
  for (size_t start = 0; start < size && start < n; ++start) {
    if (d[start] != 0x47) continue;
    int k = 1;
    while (k < need && start + size_t(k) * size < n && d[start + size_t(k) * size] == 0x47) ++k;
    if (k >= need || (start + size_t(k) * size >= n && k >= 2)) {
      *foundAtOffset = int(start);
      return true;
    }
  }
  return false;
}

int countFrames(const uint8_t* d, size_t n, int (*frameLen)(const uint8_t*, size_t)) {
  size_t pos = 0;
  int frames = 0;
  while (pos + 8 <= n && frames < 6) {
    int len = frameLen(d + pos, n - pos);
    if (len <= 0) break;
    pos += size_t(len);
    ++frames;
  }
  return frames;
}

int adtsFrameLen(const uint8_t* d, size_t n) {
  if (n < 7) return 0;
  if (d[0] != 0xFF || (d[1] & 0xF6) != 0xF0) return 0;
  int len = ((d[3] & 3) << 11) | (d[4] << 3) | (d[5] >> 5);
  return len >= 7 ? len : 0;
}

int ac3FrameLen(const uint8_t* d, size_t n) {
  if (n < 6) return 0;
  if (d[0] != 0x0B || d[1] != 0x77) return 0;
  int bsid = d[5] >> 3;
  if (bsid <= 8) {
    static const int frameSizes[38][3] = {
        {64, 69, 96},       {64, 70, 96},       {80, 87, 120},      {80, 88, 120},      {96, 104, 144},     {96, 105, 144},
        {112, 121, 168},    {112, 122, 168},    {128, 139, 192},    {128, 140, 192},    {160, 174, 240},    {160, 175, 240},
        {192, 208, 288},    {192, 209, 288},    {224, 243, 336},    {224, 244, 336},    {256, 278, 384},    {256, 279, 384},
        {320, 348, 480},    {320, 349, 480},    {384, 417, 576},    {384, 418, 576},    {448, 487, 672},    {448, 488, 672},
        {512, 557, 768},    {512, 558, 768},    {640, 696, 960},    {640, 697, 960},    {768, 835, 1152},   {768, 836, 1152},
        {896, 975, 1344},   {896, 976, 1344},   {1024, 1114, 1536}, {1024, 1115, 1536}, {1152, 1253, 1728}, {1152, 1254, 1728},
        {1280, 1393, 1920}, {1280, 1394, 1920}};
    int fscod = d[4] >> 6;
    int frmsizecod = d[4] & 0x3F;
    if (fscod == 3 || frmsizecod >= 38) return 0;
    return frameSizes[frmsizecod][fscod] * 2;
  }
  if (bsid >= 11 && bsid <= 16) {
    int frmsiz = ((d[2] & 7) << 8) | d[3];
    return (frmsiz + 1) * 2;
  }
  return 0;
}

int mpegAudioFrameLen(const uint8_t* d, size_t n) {
  if (n < 4) return 0;
  if (d[0] != 0xFF || (d[1] & 0xE0) != 0xE0) return 0;
  int versionBits = (d[1] >> 3) & 3;  // 0 = MPEG2.5, 1 = reserved, 2 = MPEG2, 3 = MPEG1
  int layerBits = (d[1] >> 1) & 3;    // 3 = layer I, 2 = layer II, 1 = layer III
  int brIdx = d[2] >> 4;
  int srIdx = (d[2] >> 2) & 3;
  int padding = (d[2] >> 1) & 1;
  if (versionBits == 1 || layerBits == 0 || brIdx == 0 || brIdx == 15 || srIdx == 3) return 0;
  static const int br1[3][16] = {{0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 0},
                                 {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0},
                                 {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0}};
  static const int br2[3][16] = {{0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0},
                                 {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0},
                                 {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0}};
  static const int sr[4][3] = {{11025, 12000, 8000}, {0, 0, 0}, {22050, 24000, 16000}, {44100, 48000, 32000}};
  int layer = 4 - layerBits;  // 1,2,3
  int bitrate = (versionBits == 3 ? br1 : br2)[layer - 1][brIdx] * 1000;
  int samplerate = sr[versionBits][srIdx];
  if (!bitrate || !samplerate) return 0;
  if (layer == 1) return (12 * bitrate / samplerate + padding) * 4;
  if (layer == 2 || versionBits == 3) return 144 * bitrate / samplerate + padding;
  return 72 * bitrate / samplerate + padding;  // MPEG-2/2.5 layer III
}

StreamFormat annexB(const uint8_t* d, size_t n) {
  int h264 = 0, hevc = 0, vvc = 0, mpeg2 = 0, seqHdr = 0, found = 0;
  size_t i = 0;
  while (i + 5 < n && found < 24) {
    if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) {
      uint8_t b0 = d[i + 3], b1 = d[i + 4];
      ++found;
      if (b0 == 0xB3) ++seqHdr;
      if (b0 == 0xB3 || b0 == 0xB8 || b0 == 0xB5 || b0 == 0xB2 || (b0 == 0x00 && (b1 & 0x07) == 0) || (b0 >= 0x01 && b0 <= 0xAF)) ++mpeg2;
      if ((b0 & 0x80) == 0 && (b0 & 0x1F) >= 1 && (b0 & 0x1F) <= 12) {
        int t = b0 & 0x1F;
        int ref = b0 >> 5;
        // SPS/PPS/IDR must have nal_ref_idc != 0, SEI/AUD must be 0
        if (!((t == 7 || t == 8 || t == 5) && ref == 0) && !((t == 6 || t == 9) && ref != 0)) ++h264;
      }
      if ((b0 & 0x81) == 0 && ((b0 >> 1) & 0x3F) <= 40 && (b1 & 0xF8) == 0 && (b1 & 7) >= 1) ++hevc;
      if (b0 == 0x00 && (b1 & 7) >= 1) {
        int t = b1 >> 3;
        if (t <= 12 || (t >= 14 && t <= 20) || t == 23) ++vvc;
      }
      i += 3;
    } else {
      ++i;
    }
  }
  if (!found) return StreamFormat::Unknown;
  if (seqHdr > 0 && mpeg2 >= h264 && mpeg2 >= hevc) return StreamFormat::ES_MPEG2V;
  // HEVC and VVC both have 2-byte headers; VVC requires b0 == 0 which HEVC NAL type 0 (TRAIL_N) also produces.
  if (hevc > 0 && hevc >= h264 && hevc >= vvc) {
    // disambiguate hevc vs vvc: look for parameter sets
    int hevcPs = 0, vvcPs = 0;
    for (size_t k = 0; k + 4 < n; ++k)
      if (d[k] == 0 && d[k + 1] == 0 && d[k + 2] == 1) {
        uint8_t b0 = d[k + 3], b1 = d[k + 4];
        if ((b0 == 0x40 || b0 == 0x42 || b0 == 0x44) && b1 == 0x01) ++hevcPs;
        if (b0 == 0x00 && (b1 == 0x71 || b1 == 0x79 || b1 == 0x81 || b1 == 0xA1)) ++vvcPs;
      }
    if (vvcPs > hevcPs) return StreamFormat::ES_VVC;
    if (hevcPs > 0) return StreamFormat::ES_HEVC;
    if (vvc > hevc) return StreamFormat::ES_VVC;
    return StreamFormat::ES_HEVC;
  }
  if (vvc > 0 && vvc >= h264) return StreamFormat::ES_VVC;
  if (h264 > 0) return StreamFormat::ES_H264;
  if (mpeg2 > 0) return StreamFormat::ES_MPEG2V;
  return StreamFormat::Unknown;
}

bool looksLikeAv1Obu(const uint8_t* d, size_t n) {
  if (n < 2) return false;
  // temporal delimiter (type 2) with has_size_field and size 0, then sequence header (type 1)
  if (d[0] == 0x12 && d[1] == 0x00) {
    if (n < 3) return true;
    uint8_t t = uint8_t((d[2] >> 3) & 0x0F);
    return (d[2] & 0x80) == 0 && (t == 1 || t == 2 || t == 3 || t == 6);
  }
  // sequence header first
  if (d[0] == 0x0A && n >= 4) {
    uint8_t sz = d[1];
    if (sz >= 4 && sz < 64 && (d[2] >> 5) <= 2) return true;
  }
  return false;
}

}  // namespace

StreamFormat detectStreamFormat(const uint8_t* d, size_t n) {
  if (!d || n < 8) return StreamFormat::Unknown;
  // containers with magic
  if (n >= 12 && std::memcmp(d + 4, "ftyp", 4) == 0) return StreamFormat::ISOBMFF;
  if (n >= 8) {
    const char* box = reinterpret_cast<const char*>(d + 4);
    if (std::memcmp(box, "moov", 4) == 0 || std::memcmp(box, "moof", 4) == 0 || std::memcmp(box, "styp", 4) == 0 ||
        std::memcmp(box, "mdat", 4) == 0 || std::memcmp(box, "free", 4) == 0 || std::memcmp(box, "wide", 4) == 0 || std::memcmp(box, "skip", 4) == 0)
      return StreamFormat::ISOBMFF;
  }
  if (d[0] == 0x1A && d[1] == 0x45 && d[2] == 0xDF && d[3] == 0xA3) return StreamFormat::EBML;
  if (std::memcmp(d, "RIFF", 4) == 0) return StreamFormat::RIFF;
  if (std::memcmp(d, "DKIF", 4) == 0) return StreamFormat::IVF;
  // transport stream chains (require >= 3 packets or whatever fits)
  int off = 0;
  const int need = n >= 188 * 5 ? 5 : 3;
  if (tsChain(d, n, 188, need, &off)) return StreamFormat::TS188;
  if (tsChain(d, n, 204, need, &off)) return StreamFormat::TS204;
  if (tsChain(d, n, 192, need, &off)) return StreamFormat::TS192;
  // program stream: pack header start code (allow a few leading zero bytes)
  for (size_t i = 0; i + 4 <= n && i < 64; ++i) {
    if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1 && d[i + 3] == 0xBA) return StreamFormat::PS;
    if (d[i] != 0) break;
  }
  // audio elementary
  if (countFrames(d, n, adtsFrameLen) >= 2) return StreamFormat::ES_AAC_ADTS;
  if (countFrames(d, n, ac3FrameLen) >= 2) return StreamFormat::ES_AC3;
  if (countFrames(d, n, mpegAudioFrameLen) >= 3) return StreamFormat::ES_MPEG_AUDIO;
  // AV1 OBU
  if (looksLikeAv1Obu(d, n)) return StreamFormat::ES_AV1_OBU;
  // Annex B video
  StreamFormat v = annexB(d, n);
  if (v != StreamFormat::Unknown) return v;
  // weaker TS detection: any chain of 3 in a larger window
  if (n >= 188 * 3) {
    for (size_t start = 0; start + 188 * 2 < n && start < 2048; ++start)
      if (d[start] == 0x47 && d[start + 188] == 0x47 && d[start + 376] == 0x47) return StreamFormat::TS188;
  }
  return StreamFormat::Unknown;
}

StreamFormat detectStreamFormatFile(const std::string& path, size_t maxBytes) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return StreamFormat::Unknown;
  std::vector<uint8_t> buf(maxBytes);
  f.read(reinterpret_cast<char*>(buf.data()), std::streamsize(maxBytes));
  size_t got = size_t(f.gcount());
  return detectStreamFormat(buf.data(), got);
}

}  // namespace ts
}  // namespace mats
