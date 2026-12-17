#include "mats/container/ContainerModel.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>

#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats::container {

const char* containerFormatName(ContainerFormat f) {
  switch (f) {
    case ContainerFormat::ISOBMFF: return "isobmff";
    case ContainerFormat::EBML: return "ebml";
    case ContainerFormat::RIFF_AVI: return "riff_avi";
    case ContainerFormat::RIFF_WAVE: return "riff_wave";
    case ContainerFormat::MXF: return "mxf";
    default: return "unknown";
  }
}

const char* kindName(StreamDescriptor::Kind k) { return streamKindName(k); }

// ------------------------------------------------------------------ Node
namespace {
// Parses "type[idx]" -> type, idx. Returns false on malformed index.
bool splitSegment(const std::string& seg, std::string* type, size_t* index) {
  *index = 0;
  size_t lb = seg.find('[');
  if (lb == std::string::npos) {
    *type = seg;
    return true;
  }
  size_t rb = seg.find(']', lb);
  if (rb == std::string::npos) return false;
  *type = seg.substr(0, lb);
  std::string num = seg.substr(lb + 1, rb - lb - 1);
  if (num.empty()) return true;
  size_t v = 0;
  for (char c : num) {
    if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    v = v * 10 + size_t(c - '0');
    if (v > 100000000) return false;
  }
  *index = v;
  return true;
}
}  // namespace

const Node* Node::findChild(const std::string& type, size_t index) const {
  size_t seen = 0;
  for (const Node& c : children) {
    if (c.type == type) {
      if (seen == index) return &c;
      ++seen;
    }
  }
  return nullptr;
}

size_t Node::countChildren(const std::string& type) const {
  size_t n = 0;
  for (const Node& c : children)
    if (c.type == type) ++n;
  return n;
}

size_t Node::nodeCount() const {
  size_t n = 1;
  for (const Node& c : children) n += c.nodeCount();
  return n;
}

const Node* Node::find(const std::string& path) const {
  const Node* cur = this;
  std::vector<std::string> segs = split(path, '/', false);
  for (const std::string& seg : segs) {
    std::string type;
    size_t idx = 0;
    if (!splitSegment(seg, &type, &idx)) return nullptr;
    if (type.empty()) continue;
    cur = cur->findChild(type, idx);
    if (!cur) return nullptr;
  }
  return cur;
}

Node* Node::find(const std::string& path) {
  return const_cast<Node*>(static_cast<const Node*>(this)->find(path));
}

Json Node::toJson(bool includeChildren) const {
  Json j = Json::object();
  j["type"] = type;
  if (!name.empty()) j["name"] = name;
  j["offset"] = static_cast<unsigned long long>(offset);
  j["size"] = static_cast<unsigned long long>(size);
  j["headerSize"] = static_cast<unsigned long long>(headerSize);
  if (!fields.isNull()) j["fields"] = fields;
  if (truncated) j["truncated"] = true;
  if (!note.empty()) j["note"] = note;
  if (includeChildren && !children.empty()) {
    Json arr = Json::array();
    for (const Node& c : children) arr.push_back(c.toJson(true));
    j["children"] = arr;
  } else if (!children.empty()) {
    j["childCount"] = static_cast<unsigned long long>(children.size());
  }
  return j;
}

Json toJson(const Node& tree) { return tree.toJson(true); }

// ------------------------------------------------------------------ SampleInfo / TrackInfo / FragmentInfo
Json SampleInfo::toJson() const {
  Json j = Json::object();
  j["index"] = static_cast<unsigned long long>(index);
  j["offset"] = static_cast<unsigned long long>(offset);
  j["size"] = size;
  j["dts"] = static_cast<long long>(dts);
  j["cts"] = static_cast<long long>(cts);
  j["duration"] = duration;
  j["sync"] = sync;
  if (flags) j["flags"] = flags;
  if (descriptionIndex != 1) j["descriptionIndex"] = descriptionIndex;
  return j;
}

Json TrackInfo::toJson() const {
  Json j = Json::object();
  j["id"] = id;
  j["index"] = index;
  j["kind"] = kindName(kind);
  if (!handler.empty()) j["handler"] = handler;
  if (!sampleEntry.empty()) j["sampleEntry"] = sampleEntry;
  j["codec"] = codec;
  if (!codecString.empty()) j["codecString"] = codecString;
  j["timescale"] = timescale;
  j["duration"] = static_cast<unsigned long long>(duration);
  j["durationSec"] = durationSec;
  if (kind == StreamDescriptor::Kind::Video) {
    j["width"] = width;
    j["height"] = height;
    j["frameRate"] = frameRate;
    j["keyFrameCount"] = static_cast<unsigned long long>(keyFrameCount);
    j["maxGop"] = maxGop;
  } else if (kind == StreamDescriptor::Kind::Audio) {
    j["sampleRate"] = sampleRate;
    j["channels"] = channels;
    if (bitsPerSample) j["bitsPerSample"] = bitsPerSample;
  }
  if (!language.empty()) j["language"] = language;
  if (!name.empty()) j["name"] = name;
  j["sampleCount"] = static_cast<unsigned long long>(sampleCount);
  j["totalBytes"] = static_cast<unsigned long long>(totalBytes);
  j["avgBitrate"] = avgBitrate;
  j["maxBitrate"] = maxBitrate;
  j["maxSampleSize"] = maxSampleSize;
  j["avgSampleSize"] = avgSampleSize;
  if (hasEditList) {
    j["editOffsetTicks"] = static_cast<long long>(editOffsetTicks);
    j["emptyEditTicks"] = static_cast<long long>(emptyEditTicks);
  }
  j["default"] = isDefault;
  if (isForced) j["forced"] = true;
  j["enabled"] = isEnabled;
  if (encrypted) {
    j["encrypted"] = true;
    j["encryptionScheme"] = encryptionScheme;
  }
  if (fragmented) {
    j["fragmented"] = true;
    j["fragmentCount"] = fragmentCount;
  }
  j["firstDts"] = static_cast<long long>(firstDts);
  j["minCts"] = static_cast<long long>(minCts);
  if (!codecConfig.isNull()) j["codecConfig"] = codecConfig;
  if (!extra.isNull()) j["extra"] = extra;
  if (!samples.empty()) {
    Json arr = Json::array();
    for (const SampleInfo& s : samples) arr.push_back(s.toJson());
    j["samples"] = arr;
  }
  return j;
}

Json FragmentInfo::toJson() const {
  Json j = Json::object();
  j["moofOffset"] = static_cast<unsigned long long>(moofOffset);
  j["moofSize"] = static_cast<unsigned long long>(moofSize);
  j["mdatOffset"] = static_cast<unsigned long long>(mdatOffset);
  j["mdatSize"] = static_cast<unsigned long long>(mdatSize);
  j["size"] = static_cast<unsigned long long>(size);
  j["sequenceNumber"] = sequenceNumber;
  if (hasStyp) j["styp"] = true;
  Json arr = Json::array();
  for (const FragmentTrackRun& t : tracks) {
    Json r = Json::object();
    r["trackId"] = t.trackId;
    r["hasTfdt"] = t.hasTfdt;
    r["baseMediaDecodeTime"] = static_cast<unsigned long long>(t.baseMediaDecodeTime);
    r["sampleCount"] = t.sampleCount;
    r["durationTicks"] = static_cast<unsigned long long>(t.durationTicks);
    r["dataSize"] = static_cast<unsigned long long>(t.dataSize);
    r["dataOffset"] = static_cast<unsigned long long>(t.dataOffset);
    r["firstSampleFlags"] = t.firstSampleFlags;
    r["firstSampleIsSync"] = t.firstSampleIsSync;
    r["trunCount"] = t.trunCount;
    arr.push_back(r);
  }
  j["tracks"] = arr;
  return j;
}

// ------------------------------------------------------------------ ContainerReport
const TrackInfo* ContainerReport::track(uint32_t id) const {
  for (const TrackInfo& t : tracks)
    if (t.id == id) return &t;
  return nullptr;
}

bool ContainerReport::hasFinding(const std::string& code) const {
  for (const Event& e : findings)
    if (e.code == code) return true;
  return false;
}

size_t ContainerReport::findingCount(Severity minSeverity) const {
  size_t n = 0;
  for (const Event& e : findings)
    if (static_cast<int>(e.severity) >= static_cast<int>(minSeverity)) ++n;
  return n;
}

Json ContainerReport::toJson(bool includeTree) const {
  Json j = Json::object();
  j["path"] = path;
  j["fileSize"] = static_cast<unsigned long long>(fileSize);
  j["format"] = containerFormatName(format);
  j["brand"] = brand;
  if (!compatibleBrands.empty()) {
    Json arr = Json::array();
    for (const std::string& b : compatibleBrands) arr.push_back(b);
    j["compatibleBrands"] = arr;
  }
  j["truncated"] = truncated;
  j["partial"] = partial;
  j["descriptor"] = descriptor.toJson();
  Json tracksJ = Json::array();
  for (const TrackInfo& t : tracks) tracksJ.push_back(t.toJson());
  j["tracks"] = tracksJ;
  if (!fragments.empty()) {
    Json fr = Json::array();
    for (const FragmentInfo& f : fragments) fr.push_back(f.toJson());
    j["fragments"] = fr;
  }
  Json fi = Json::array();
  for (const Event& e : findings) fi.push_back(e.toJson());
  j["findings"] = fi;
  if (!summary.isNull()) j["summary"] = summary;
  if (includeTree) j["tree"] = root.toJson(true);
  return j;
}

// ------------------------------------------------------------------ utilities
std::string iso639FromPacked(uint16_t packed) {
  if (packed == 0) return "";
  std::string s;
  for (int i = 2; i >= 0; --i) {
    int c = (packed >> (i * 5)) & 0x1F;
    if (c == 0) continue;
    s.push_back(static_cast<char>(c + 0x60));
  }
  return s;
}

double fixed1616(uint32_t v) { return double(v) / 65536.0; }
double fixed88(uint16_t v) { return double(v) / 256.0; }

std::string mp4TimeToIso(uint64_t secondsSince1904) {
  if (secondsSince1904 == 0) return "";
  // 1904-01-01 -> 1970-01-01 = 2082844800 s
  const int64_t kDelta = 2082844800LL;
  int64_t unixSec = static_cast<int64_t>(secondsSince1904) - kDelta;
  if (unixSec < -62135596800LL || unixSec > 253402300799LL) return "";
  // Civil-from-days algorithm (Howard Hinnant), avoids gmtime thread-safety / platform differences.
  int64_t days = unixSec / 86400;
  int64_t rem = unixSec % 86400;
  if (rem < 0) {
    rem += 86400;
    --days;
  }
  int64_t z = days + 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  int64_t doe = z - era * 146097;
  int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t y = yoe + era * 400;
  int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int64_t mp = (5 * doy + 2) / 153;
  int64_t d = doy - (153 * mp + 2) / 5 + 1;
  int64_t m = mp < 10 ? mp + 3 : mp - 9;
  if (m <= 2) ++y;
  return strf("%04lld-%02lld-%02lldT%02lld:%02lld:%02lldZ", static_cast<long long>(y), static_cast<long long>(m),
              static_cast<long long>(d), static_cast<long long>(rem / 3600), static_cast<long long>((rem / 60) % 60),
              static_cast<long long>(rem % 60));
}

std::string hexPreview(const uint8_t* data, size_t size, size_t maxBytes) {
  if (!data || size == 0) return "";
  size_t n = std::min(size, maxBytes);
  std::string s = toHex(data, n, true, " ");
  if (n < size) s += " ..";
  return s;
}

Json decodeSampleFlags(uint32_t flags) {
  Json j = Json::object();
  j["value"] = strf("0x%08X", flags);
  j["isLeading"] = int((flags >> 26) & 3);
  j["dependsOn"] = int((flags >> 24) & 3);
  j["isDependedOn"] = int((flags >> 22) & 3);
  j["hasRedundancy"] = int((flags >> 20) & 3);
  j["paddingValue"] = int((flags >> 17) & 7);
  j["isNonSync"] = ((flags >> 16) & 1) != 0;
  j["degradationPriority"] = int(flags & 0xFFFF);
  return j;
}

std::string codecFromSampleEntry(const std::string& fcc, int oti) {
  static const struct {
    const char* fourcc;
    const char* codec;
  } kMap[] = {
      {"avc1", "h264"},  {"avc2", "h264"},  {"avc3", "h264"},  {"avc4", "h264"},  {"hvc1", "hevc"},
      {"hev1", "hevc"},  {"hvc2", "hevc"},  {"hev2", "hevc"},  {"dvh1", "hevc"},  {"dvhe", "hevc"},
      {"vvc1", "vvc"},   {"vvi1", "vvc"},   {"av01", "av1"},   {"vp09", "vp9"},   {"vp08", "vp8"},
      {"s263", "h263"},  {"mjpa", "mjpeg"}, {"mjpb", "mjpeg"}, {"jpeg", "mjpeg"}, {"mjp2", "jpeg2000"},
      {"apch", "prores"}, {"apcn", "prores"}, {"apcs", "prores"}, {"apco", "prores"}, {"ap4h", "prores"},
      {"ap4x", "prores"}, {"dvc ", "dvvideo"}, {"dvcp", "dvvideo"}, {"dvpp", "dvvideo"}, {"dv5n", "dvvideo"},
      {"dv5p", "dvvideo"}, {"dvh5", "dvvideo"}, {"dvh6", "dvvideo"}, {"dvhq", "dvvideo"}, {"xd5a", "mpeg2video"},
      {"xdv2", "mpeg2video"}, {"mx5n", "mpeg2video"}, {"mx5p", "mpeg2video"}, {"mx4n", "mpeg2video"},
      {"mx4p", "mpeg2video"}, {"mx3n", "mpeg2video"}, {"mx3p", "mpeg2video"}, {"m2v1", "mpeg2video"},
      {"mp4v", "mpeg4"}, {"xvid", "mpeg4"}, {"XVID", "mpeg4"}, {"DIVX", "mpeg4"}, {"divx", "mpeg4"},
      {"raw ", "rawvideo"}, {"v210", "v210"}, {"2vuy", "uyvy422"}, {"yuv2", "yuyv422"}, {"png ", "png"},
      {"mp4a", "aac"},   {"ac-3", "ac3"},   {"sac3", "ac3"},   {"ec-3", "eac3"},  {"ac-4", "ac4"},
      {"Opus", "opus"},  {"fLaC", "flac"},  {".mp3", "mp3"},   {"mp3 ", "mp3"},   {"alac", "alac"},
      {"samr", "amr_nb"}, {"sawb", "amr_wb"}, {"dtsc", "dts"},  {"dtsh", "dts"},   {"dtsl", "dts"},
      {"dtse", "dts"},   {"dtsx", "dts"},   {"mlpa", "truehd"}, {"sowt", "pcm_s16le"}, {"twos", "pcm_s16be"},
      {"lpcm", "pcm"},   {"in24", "pcm_s24"}, {"in32", "pcm_s32"}, {"fl32", "pcm_f32"}, {"fl64", "pcm_f64"},
      {"raw ", "pcm_u8"}, {"NONE", "pcm_s16be"}, {"ulaw", "pcm_mulaw"}, {"alaw", "pcm_alaw"}, {"ima4", "adpcm_ima_qt"},
      {"tx3g", "tx3g"},  {"text", "text"},  {"wvtt", "webvtt"}, {"stpp", "ttml"},  {"c608", "eia_608"},
      {"c708", "eia_708"}, {"mp4s", "mpeg4_systems"}, {"sbtl", "subtitle"}, {"subp", "dvd_subtitle"},
      {"rtp ", "rtp_hint"}, {"tmcd", "timecode"}, {"mett", "metadata"}, {"metx", "metadata"}, {"urim", "metadata"},
      {"encv", "encrypted_video"}, {"enca", "encrypted_audio"}, {"enct", "encrypted_text"}, {"encs", "encrypted_subtitle"},
  };
  if (fcc == "mp4v" || fcc == "mp4a" || fcc == "mp4s") {
    switch (oti) {
      case 0x20: return "mpeg4";
      case 0x21: return "h264";
      case 0x23: return "hevc";
      case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: return "mpeg2video";
      case 0x6A: return "mpeg1video";
      case 0x6C: return "mjpeg";
      case 0x6E: return "jpeg2000";
      case 0x40: case 0x66: case 0x67: case 0x68: return "aac";
      case 0x69: case 0x6B: return "mp3";
      case 0xA5: return "ac3";
      case 0xA6: return "eac3";
      case 0xA9: case 0xAC: return "dts";
      case 0xAD: return "opus";
      case 0xDD: return "vorbis";
      case 0xE1: return "qcelp";
      default: break;
    }
  }
  for (const auto& m : kMap)
    if (fcc == m.fourcc) return m.codec;
  return fcc.empty() ? "unknown" : toLower(trim(fcc));
}

std::string codecFromMatroskaId(const std::string& id) {
  static const struct {
    const char* prefix;
    const char* codec;
  } kMap[] = {
      {"V_MPEG4/ISO/AVC", "h264"},    {"V_MPEGH/ISO/HEVC", "hevc"},   {"V_MPEGI/ISO/VVC", "vvc"},
      {"V_AV1", "av1"},               {"V_VP9", "vp9"},               {"V_VP8", "vp8"},
      {"V_MPEG4/ISO/SP", "mpeg4"},    {"V_MPEG4/ISO/ASP", "mpeg4"},   {"V_MPEG4/ISO/AP", "mpeg4"},
      {"V_MPEG4/MS/V3", "msmpeg4v3"}, {"V_MPEG2", "mpeg2video"},      {"V_MPEG1", "mpeg1video"},
      {"V_MJPEG", "mjpeg"},           {"V_THEORA", "theora"},         {"V_PRORES", "prores"},
      {"V_FFV1", "ffv1"},             {"V_UNCOMPRESSED", "rawvideo"}, {"V_REAL/", "real"},
      {"V_QUICKTIME", "quicktime"},   {"V_MS/VFW/FOURCC", "vfw"},     {"V_DIRAC", "dirac"},
      {"A_AAC/MPEG2/", "aac"},        {"A_AAC/MPEG4/", "aac"},        {"A_AAC", "aac"},
      {"A_AC3", "ac3"},               {"A_EAC3", "eac3"},             {"A_TRUEHD", "truehd"},
      {"A_MLP", "mlp"},               {"A_DTS", "dts"},               {"A_OPUS", "opus"},
      {"A_VORBIS", "vorbis"},         {"A_FLAC", "flac"},             {"A_MPEG/L3", "mp3"},
      {"A_MPEG/L2", "mp2"},           {"A_MPEG/L1", "mp1"},           {"A_PCM/INT/BIG", "pcm_s16be"},
      {"A_PCM/INT/LIT", "pcm_s16le"}, {"A_PCM/FLOAT/IEEE", "pcm_f32le"}, {"A_ALAC", "alac"},
      {"A_TTA1", "tta"},              {"A_WAVPACK4", "wavpack"},      {"A_REAL/", "real_audio"},
      {"A_MS/ACM", "acm"},            {"A_QUICKTIME", "quicktime_audio"},
      {"S_TEXT/UTF8", "subrip"},      {"S_TEXT/SSA", "ssa"},          {"S_TEXT/ASS", "ass"},
      {"S_TEXT/WEBVTT", "webvtt"},    {"S_TEXT/USF", "usf"},          {"S_IMAGE/BMP", "bmp_subtitle"},
      {"S_DVBSUB", "dvb_subtitle"},   {"S_VOBSUB", "dvd_subtitle"},   {"S_HDMV/PGS", "hdmv_pgs_subtitle"},
      {"S_HDMV/TEXTST", "hdmv_text_subtitle"}, {"S_KATE", "kate"},    {"S_ARIBSUB", "arib_caption"},
      {"B_VOBBTN", "vobbtn"},
  };
  for (const auto& m : kMap)
    if (startsWith(id, m.prefix)) return m.codec;
  return id.empty() ? "unknown" : toLower(id);
}

std::string codecFromAviFourcc(const std::string& fcc) {
  std::string u = toUpper(trim(fcc));
  static const struct {
    const char* fourcc;
    const char* codec;
  } kMap[] = {
      {"FMP4", "mpeg4"},  {"DIVX", "mpeg4"},   {"DX50", "mpeg4"},  {"XVID", "mpeg4"},  {"MP4V", "mpeg4"},
      {"DIV3", "msmpeg4v3"}, {"DIV4", "msmpeg4v3"}, {"MP43", "msmpeg4v3"}, {"MP42", "msmpeg4v2"}, {"MPG4", "msmpeg4v1"},
      {"H264", "h264"},   {"X264", "h264"},    {"AVC1", "h264"},   {"DAVC", "h264"},   {"H265", "hevc"},
      {"HEVC", "hevc"},   {"HVC1", "hevc"},    {"X265", "hevc"},   {"HM10", "hevc"},   {"AV01", "av1"},
      {"VP80", "vp8"},    {"VP90", "vp9"},     {"VP60", "vp6"},    {"VP6F", "vp6f"},   {"MJPG", "mjpeg"},
      {"LJPG", "ljpeg"},  {"DVSD", "dvvideo"}, {"DVHD", "dvvideo"}, {"DVSL", "dvvideo"}, {"MPG2", "mpeg2video"},
      {"MPEG", "mpeg1video"}, {"MPG1", "mpeg1video"}, {"HFYU", "huffyuv"}, {"FFV1", "ffv1"}, {"CVID", "cinepak"},
      {"IV50", "indeo5"}, {"IV41", "indeo4"},  {"IV32", "indeo3"}, {"WMV1", "wmv1"},   {"WMV2", "wmv2"},
      {"WMV3", "wmv3"},   {"WVC1", "vc1"},     {"VC-1", "vc1"},    {"UYVY", "uyvy422"}, {"YUY2", "yuyv422"},
      {"I420", "rawvideo"}, {"YV12", "rawvideo"}, {"DIB ", "rawvideo"}, {"H263", "h263"}, {"S263", "h263"},
      {"MSVC", "msvideo1"}, {"CRAM", "msvideo1"}, {"MRLE", "msrle"}, {"PNG ", "png"}, {"TSCC", "tscc"},
      {"ULRG", "utvideo"}, {"ULY0", "utvideo"}, {"ULY2", "utvideo"}, {"APCN", "prores"}, {"APCH", "prores"},
      {"AVDN", "dnxhd"},  {"AVDH", "dnxhd"},   {"FLV1", "flv1"},   {"SVQ3", "svq3"},   {"THEO", "theora"},
  };
  for (const auto& m : kMap)
    if (u == m.fourcc) return m.codec;
  if (u.empty() || u == "\x01" || u == "\x00") return "unknown";
  return toLower(u);
}

std::string codecFromWaveFormatTag(uint32_t tag, int bits, bool isFloat) {
  switch (tag) {
    case 0x0001:
      if (bits == 8) return "pcm_u8";
      if (bits == 24) return "pcm_s24le";
      if (bits == 32) return "pcm_s32le";
      return "pcm_s16le";
    case 0x0003: return bits == 64 ? "pcm_f64le" : "pcm_f32le";
    case 0x0006: return "pcm_alaw";
    case 0x0007: return "pcm_mulaw";
    case 0x0002: return "adpcm_ms";
    case 0x0011: return "adpcm_ima_wav";
    case 0x0031: return "gsm_ms";
    case 0x0050: return "mp2";
    case 0x0055: return "mp3";
    case 0x0160: return "wmav1";
    case 0x0161: return "wmav2";
    case 0x0162: return "wmapro";
    case 0x0163: return "wmalossless";
    case 0x2000: return "ac3";
    case 0x2001: return "dts";
    case 0x00FF: return "aac";
    case 0x1600: return "aac";
    case 0x1610: return "aac_latm";
    case 0x0092: return "ac3";
    case 0x566F: return "vorbis";
    case 0x704F: return "opus";
    case 0xF1AC: return "flac";
    case 0xFFFE: return isFloat ? "pcm_f32le" : (bits == 24 ? "pcm_s24le" : (bits == 32 ? "pcm_s32le" : "pcm_s16le"));
    default: return strf("wave_0x%04X", tag);
  }
}

namespace {
std::string hevcCodecString(const std::string& fcc, const Json& c) {
  // ISO/IEC 14496-15 Annex E: hvc1.<profile_space><profile_idc>.<compat flags reversed hex>.<tier><level>.<constraint bytes>
  int profileSpace = c.get("general_profile_space", 0);
  int profileIdc = c.get("general_profile_idc", 0);
  uint32_t compat = static_cast<uint32_t>(c.get("general_profile_compatibility_flags", int64_t(0)));
  int tier = c.get("general_tier_flag", 0);
  int level = c.get("general_level_idc", 0);
  uint32_t rev = 0;
  for (int i = 0; i < 32; ++i)
    if (compat & (1u << i)) rev |= 1u << (31 - i);
  std::string s = fcc + ".";
  if (profileSpace > 0 && profileSpace <= 3) s.push_back(static_cast<char>('A' + profileSpace - 1));
  s += std::to_string(profileIdc) + "." + strf("%X", rev) + "." + (tier ? "H" : "L") + std::to_string(level);
  std::string constraint = c.get("general_constraint_indicator_flags", std::string());  // 12 hex digits
  std::vector<std::string> bytes;
  for (size_t i = 0; i + 1 < constraint.size() && bytes.size() < 6; i += 2) bytes.push_back(constraint.substr(i, 2));
  while (!bytes.empty() && (bytes.back() == "00" || bytes.back() == "00")) bytes.pop_back();
  for (const std::string& b : bytes) s += "." + toUpper(b);
  return s;
}
}  // namespace

std::string codecStringRfc6381(const TrackInfo& t) {
  const std::string& fcc = t.sampleEntry;
  const Json& c = t.codecConfig;
  if (t.codec == "h264") {
    std::string base = (fcc == "avc3" || fcc == "avc2" || fcc == "avc4") ? fcc : "avc1";
    if (c.contains("AVCProfileIndication"))
      return base + strf(".%02X%02X%02X", c.get("AVCProfileIndication", 0) & 0xFF, c.get("profile_compatibility", 0) & 0xFF,
                         c.get("AVCLevelIndication", 0) & 0xFF);
    return base;
  }
  if (t.codec == "hevc") {
    std::string base = (fcc == "hev1" || fcc == "hvc1" || fcc == "dvh1" || fcc == "dvhe") ? fcc : "hvc1";
    if (c.contains("general_profile_idc")) return hevcCodecString(base, c);
    return base;
  }
  if (t.codec == "av1") {
    if (c.contains("seq_profile")) {
      int bitDepth = c.get("bitDepth", 8);
      std::string s = strf("av01.%d.%02d%s.%02d", c.get("seq_profile", 0), c.get("seq_level_idx_0", 0),
                           c.get("seq_tier_0", 0) ? "H" : "M", bitDepth);
      return s;
    }
    return "av01";
  }
  if (t.codec == "vp9") {
    if (c.contains("profile"))
      return strf("vp09.%02d.%02d.%02d", c.get("profile", 0), c.get("level", 0), c.get("bitDepth", 8));
    return "vp09";
  }
  if (t.codec == "vp8") return fcc == "vp08" ? "vp08" : "vp8";
  if (t.codec == "aac") {
    int oti = c.get("objectTypeIndication", 0x40);
    const Json* asc = c.find("audioSpecificConfig");
    if (fcc == "mp4a" || startsWith(fcc, "A_AAC") || oti != 0) {
      if (asc && asc->contains("audioObjectType"))
        return strf("mp4a.%02X.%d", oti ? oti : 0x40, asc->get("audioObjectType", 2));
      if (c.contains("audioObjectType")) return strf("mp4a.%02X.%d", oti ? oti : 0x40, c.get("audioObjectType", 2));
      return strf("mp4a.%02X", oti ? oti : 0x40);
    }
    return "mp4a.40.2";
  }
  if (t.codec == "mp3") return fcc == "mp4a" ? strf("mp4a.%02X", c.get("objectTypeIndication", 0x6B)) : "mp3";
  if (t.codec == "mpeg4") {
    if (c.contains("objectTypeIndication")) {
      const Json* dsi = c.find("decoderSpecificInfo");
      int pl = dsi ? dsi->get("profileAndLevelIndication", -1) : -1;
      if (pl >= 0) return strf("mp4v.%02X.%d", c.get("objectTypeIndication", 0x20), pl);
      return strf("mp4v.%02X", c.get("objectTypeIndication", 0x20));
    }
    return "mp4v.20";
  }
  if (t.codec == "mpeg2video") return c.contains("objectTypeIndication") ? strf("mp4v.%02X", c.get("objectTypeIndication", 0x61)) : "mp4v.61";
  if (t.codec == "ac3") return "ac-3";
  if (t.codec == "eac3") return "ec-3";
  if (t.codec == "ac4") return "ac-4";
  if (t.codec == "opus") return fcc == "Opus" ? "Opus" : "opus";
  if (t.codec == "flac") return fcc == "fLaC" ? "fLaC" : "flac";
  if (t.codec == "vorbis") return "vorbis";
  if (t.codec == "vvc") return fcc.empty() ? "vvc1" : fcc;
  if (t.codec == "webvtt") return fcc == "wvtt" ? "wvtt" : "webvtt";
  if (t.codec == "ttml") return "stpp.ttml.im1t";
  if (t.codec == "tx3g") return "tx3g";
  if (!fcc.empty() && fcc.size() == 4) return fcc;
  return t.codec;
}

}  // namespace mats::container
