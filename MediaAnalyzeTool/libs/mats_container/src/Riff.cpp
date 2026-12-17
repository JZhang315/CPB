// RIFF parser: AVI (OpenDML) and WAVE / RF64 / BWF.
#include "mats/container/Riff.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>

#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats::container {

namespace {

struct NameEntry {
  const char* id;
  const char* name;
};
const NameEntry kChunkNames[] = {
    {"RIFF", "RIFF container"}, {"RF64", "RF64 container"}, {"BW64", "BW64 container"}, {"LIST", "List"},
    {"hdrl", "AVI header list"}, {"avih", "AVI main header"}, {"strl", "Stream list"}, {"strh", "Stream header"},
    {"strf", "Stream format"}, {"strn", "Stream name"}, {"strd", "Stream codec data"}, {"indx", "OpenDML index"},
    {"vprp", "Video properties"}, {"odml", "OpenDML header list"}, {"dmlh", "OpenDML header"}, {"movi", "Movie data"},
    {"idx1", "Legacy index"}, {"JUNK", "Padding"}, {"INFO", "Info list"}, {"ISFT", "Software"}, {"INAM", "Title"},
    {"IART", "Artist"}, {"ICMT", "Comment"}, {"ICRD", "Creation date"}, {"ICOP", "Copyright"}, {"IGNR", "Genre"},
    {"IPRD", "Product"}, {"ISBJ", "Subject"}, {"IENG", "Engineer"}, {"ITCH", "Technician"}, {"IKEY", "Keywords"},
    {"ISRC", "Source"}, {"IMED", "Medium"}, {"ITRK", "Track number"}, {"ILNG", "Language"}, {"fmt ", "Wave format"},
    {"fact", "Fact (sample count)"}, {"data", "Wave data"}, {"bext", "Broadcast extension (BWF)"}, {"iXML", "iXML metadata"},
    {"cue ", "Cue points"}, {"smpl", "Sampler info"}, {"inst", "Instrument"}, {"plst", "Playlist"}, {"labl", "Label"},
    {"note", "Note"}, {"ltxt", "Labeled text"}, {"adtl", "Associated data list"}, {"ds64", "RF64 data size 64"},
    {"axml", "AXML metadata"}, {"chna", "ADM channel allocation"}, {"PEAK", "Peak"}, {"levl", "Peak envelope"},
    {"link", "Link"}, {"cart", "CART (AES46)"}, {"_PMX", "XMP metadata"}, {"id3 ", "ID3 tag"}, {"ID3 ", "ID3 tag"},
    {"rec ", "Record list"}, {"segm", "Segment"}, {"umid", "UMID"}, {"minf", "Minimum info"}, {"afsp", "AFsp"},
};

const char* kAviFlagNames[][2] = {{"HASINDEX", "0x10"}, {"MUSTUSEINDEX", "0x20"}, {"ISINTERLEAVED", "0x100"},
                                  {"TRUSTCKTYPE", "0x800"}, {"WASCAPTUREFILE", "0x10000"}, {"COPYRIGHTED", "0x20000"}};
const uint32_t kAviFlagValues[] = {0x10, 0x20, 0x100, 0x800, 0x10000, 0x20000};

std::string fixedStr(const uint8_t* d, size_t n, size_t off, size_t len) {
  if (off >= n) return "";
  size_t avail = std::min(len, n - off);
  std::string s(reinterpret_cast<const char*>(d + off), avail);
  size_t z = s.find('\0');
  if (z != std::string::npos) s.resize(z);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
  return s;
}
std::string fcc4(const uint8_t* d, size_t n, size_t off) {
  if (off + 4 > n) return "";
  std::string s(reinterpret_cast<const char*>(d + off), 4);
  for (char& c : s)
    if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E) c = '.';
  return s;
}
std::string guidStr(const uint8_t* g) {
  return strf("%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X", rd32le(g), rd16le(g + 4), rd16le(g + 6), g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
}
bool isPrintableText(const std::string& s) {
  for (unsigned char c : s)
    if (c < 0x20 && c != '\n' && c != '\r' && c != '\t') return false;
  return true;
}
// Parses "01wb" -> stream 1, suffix "wb". Returns -1 when not a stream chunk.
int streamIdOf(const std::string& id, std::string* suffix) {
  if (id.size() != 4) return -1;
  auto hex = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
  };
  if (id[0] == 'i' && id[1] == 'x') {
    int a = hex(id[2]), b = hex(id[3]);
    if (a < 0 || b < 0) return -1;
    *suffix = "ix";
    return a * 16 + b;
  }
  int a = hex(id[0]), b = hex(id[1]);
  if (a < 0 || b < 0) return -1;
  *suffix = id.substr(2);
  return a * 16 + b;
}

struct IndexEntry {
  uint64_t offset = 0;  // absolute offset of the chunk data (after the 8 byte header)
  uint32_t size = 0;
  bool key = false;
};

struct StreamB {
  TrackInfo info;
  std::string fccType, fccHandler;
  uint32_t scale = 0, rate = 0, length = 0, sampleSize = 0, start = 0, initialFrames = 0, flags = 0;
  Json strh, strf;
  bool hasIndx = false;
  std::vector<uint64_t> superIndexOffsets;  // ix## chunk offsets from indx
  // movi scan
  uint64_t chunks = 0, emptyChunks = 0, bytes = 0;
  uint32_t maxChunk = 0;
  // index derived
  uint64_t idxEntries = 0, idxKeyframes = 0;
  std::vector<IndexEntry> odmlEntries;  // from ix## standard indexes
  std::deque<std::pair<double, uint64_t>> window;
  uint64_t windowBytes = 0, maxWindowBytes = 0;
  uint64_t chunkIndex = 0;
  uint64_t lastKey = 0, maxGop = 0;
  bool haveKey = false;
};

struct Idx1Entry {
  uint32_t ckid = 0, flags = 0, offset = 0, length = 0;
};

}  // namespace

// ------------------------------------------------------------------ public decoders
const char* riffChunkName(const std::string& id) {
  for (const NameEntry& e : kChunkNames)
    if (id == e.id) return e.name;
  return "";
}

const char* waveFormatTagName(uint32_t tag) {
  switch (tag) {
    case 0x0001: return "PCM";
    case 0x0002: return "MS ADPCM";
    case 0x0003: return "IEEE float";
    case 0x0006: return "A-law";
    case 0x0007: return "mu-law";
    case 0x0011: return "IMA ADPCM";
    case 0x0031: return "GSM 6.10";
    case 0x0050: return "MPEG-1 Layer 1/2";
    case 0x0055: return "MPEG Layer 3";
    case 0x0092: return "Dolby AC-3 (SPDIF)";
    case 0x0160: return "WMA v1";
    case 0x0161: return "WMA v2";
    case 0x0162: return "WMA Pro";
    case 0x0163: return "WMA Lossless";
    case 0x00FF: return "AAC";
    case 0x1600: return "MPEG-2 AAC";
    case 0x1610: return "AAC LATM";
    case 0x2000: return "AC-3";
    case 0x2001: return "DTS";
    case 0x566F: return "Vorbis";
    case 0x704F: return "Opus";
    case 0xF1AC: return "FLAC";
    case 0xFFFE: return "WAVE_FORMAT_EXTENSIBLE";
    case 0xFFFF: return "development";
    default: return "unknown";
  }
}

Json decodeBitmapInfoHeader(const uint8_t* d, size_t n) {
  Json j = Json::object();
  if (!d || n < 40) {
    j["error"] = "BITMAPINFOHEADER shorter than 40 bytes";
    if (d && n >= 12) {
      j["biSize"] = static_cast<long long>(rd32le(d));
      j["biWidth"] = static_cast<int32_t>(rd32le(d + 4));
      j["biHeight"] = static_cast<int32_t>(rd32le(d + 8));
    }
    return j;
  }
  int32_t h = static_cast<int32_t>(rd32le(d + 8));
  j["biSize"] = static_cast<long long>(rd32le(d));
  j["biWidth"] = static_cast<int32_t>(rd32le(d + 4));
  j["biHeight"] = h;
  j["topDown"] = h < 0;
  j["biPlanes"] = int(rd16le(d + 12));
  j["biBitCount"] = int(rd16le(d + 14));
  uint32_t comp = rd32le(d + 16);
  j["biCompression"] = comp == 0 ? std::string("RGB") : comp == 3 ? std::string("BITFIELDS") : fcc4(d, n, 16);
  j["biCompressionValue"] = static_cast<long long>(comp);
  j["biSizeImage"] = static_cast<long long>(rd32le(d + 20));
  j["biXPelsPerMeter"] = static_cast<int32_t>(rd32le(d + 24));
  j["biYPelsPerMeter"] = static_cast<int32_t>(rd32le(d + 28));
  j["biClrUsed"] = static_cast<long long>(rd32le(d + 32));
  j["biClrImportant"] = static_cast<long long>(rd32le(d + 36));
  if (n > 40) j["extraData"] = hexPreview(d + 40, n - 40, 48);
  return j;
}

Json decodeWaveFormatEx(const uint8_t* d, size_t n) {
  Json j = Json::object();
  if (!d || n < 14) {
    j["error"] = "WAVEFORMAT shorter than 14 bytes";
    return j;
  }
  uint32_t tag = rd16le(d);
  j["wFormatTag"] = static_cast<long long>(tag);
  j["wFormatTagHex"] = strf("0x%04X", tag);
  j["formatName"] = waveFormatTagName(tag);
  j["nChannels"] = int(rd16le(d + 2));
  j["nSamplesPerSec"] = static_cast<long long>(rd32le(d + 4));
  j["nAvgBytesPerSec"] = static_cast<long long>(rd32le(d + 8));
  j["nBlockAlign"] = int(rd16le(d + 12));
  int bits = n >= 16 ? int(rd16le(d + 14)) : 0;
  if (n >= 16) j["wBitsPerSample"] = bits;
  uint32_t cb = n >= 18 ? rd16le(d + 16) : 0;
  if (n >= 18) j["cbSize"] = static_cast<long long>(cb);
  bool isFloat = tag == 3;
  if (tag == 0xFFFE && n >= 40) {
    j["wValidBitsPerSample"] = int(rd16le(d + 18));
    uint32_t mask = rd32le(d + 20);
    j["dwChannelMask"] = strf("0x%08X", mask);
    Json chans = Json::array();
    static const char* kSpk[] = {"FL", "FR", "FC", "LFE", "BL", "BR", "FLC", "FRC", "BC", "SL", "SR", "TC", "TFL", "TFC", "TFR", "TBL", "TBC", "TBR"};
    for (int i = 0; i < 18; ++i)
      if (mask & (1u << i)) chans.push_back(kSpk[i]);
    j["channelMaskNames"] = chans;
    j["SubFormat"] = guidStr(d + 24);
    uint32_t sub = rd16le(d + 24);
    j["SubFormatTag"] = strf("0x%04X", sub);
    j["SubFormatName"] = waveFormatTagName(sub);
    isFloat = sub == 3;
    j["codec"] = codecFromWaveFormatTag(sub, bits, isFloat);
  } else if (tag == 0x0055 && n >= 30) {
    j["wID"] = int(rd16le(d + 18));
    uint32_t fl = rd32le(d + 20);
    j["fdwFlags"] = strf("0x%08X", fl);
    j["paddingMode"] = (fl & 3) == 0 ? "ISO" : (fl & 3) == 1 ? "on" : "off";
    j["nBlockSize"] = int(rd16le(d + 24));
    j["nFramesPerBlock"] = int(rd16le(d + 26));
    j["nCodecDelay"] = int(rd16le(d + 28));
    j["codec"] = "mp3";
  } else {
    j["codec"] = codecFromWaveFormatTag(tag, bits, isFloat);
    if (cb && n > 18) j["extraData"] = hexPreview(d + 18, std::min<size_t>(cb, n - 18), 48);
  }
  return j;
}

Json decodeAviMainHeader(const uint8_t* d, size_t n) {
  Json j = Json::object();
  if (!d || n < 40) {
    j["error"] = "avih shorter than 40 bytes";
    return j;
  }
  uint32_t usPerFrame = rd32le(d);
  j["dwMicroSecPerFrame"] = static_cast<long long>(usPerFrame);
  j["fps"] = usPerFrame ? 1e6 / double(usPerFrame) : 0.0;
  j["dwMaxBytesPerSec"] = static_cast<long long>(rd32le(d + 4));
  j["dwPaddingGranularity"] = static_cast<long long>(rd32le(d + 8));
  uint32_t flags = rd32le(d + 12);
  j["dwFlags"] = strf("0x%08X", flags);
  Json fl = Json::array();
  for (size_t i = 0; i < 6; ++i)
    if (flags & kAviFlagValues[i]) fl.push_back(kAviFlagNames[i][0]);
  j["flagNames"] = fl;
  j["dwTotalFrames"] = static_cast<long long>(rd32le(d + 16));
  j["dwInitialFrames"] = static_cast<long long>(rd32le(d + 20));
  j["dwStreams"] = static_cast<long long>(rd32le(d + 24));
  j["dwSuggestedBufferSize"] = static_cast<long long>(rd32le(d + 28));
  j["dwWidth"] = static_cast<long long>(rd32le(d + 32));
  j["dwHeight"] = static_cast<long long>(rd32le(d + 36));
  return j;
}

Json decodeAviStreamHeader(const uint8_t* d, size_t n) {
  Json j = Json::object();
  if (!d || n < 48) {
    j["error"] = "strh shorter than 48 bytes";
    return j;
  }
  j["fccType"] = fcc4(d, n, 0);
  uint32_t handler = rd32le(d + 4);
  j["fccHandler"] = handler == 0 ? std::string("") : fcc4(d, n, 4);
  j["fccHandlerValue"] = static_cast<long long>(handler);
  uint32_t flags = rd32le(d + 8);
  j["dwFlags"] = strf("0x%08X", flags);
  j["disabled"] = (flags & 0x1) != 0;
  j["palChanges"] = (flags & 0x10000) != 0;
  j["wPriority"] = int(rd16le(d + 12));
  j["wLanguage"] = int(rd16le(d + 14));
  j["dwInitialFrames"] = static_cast<long long>(rd32le(d + 16));
  uint32_t scale = rd32le(d + 20), rate = rd32le(d + 24);
  j["dwScale"] = static_cast<long long>(scale);
  j["dwRate"] = static_cast<long long>(rate);
  j["rateScale"] = scale ? double(rate) / double(scale) : 0.0;
  j["dwStart"] = static_cast<long long>(rd32le(d + 28));
  j["dwLength"] = static_cast<long long>(rd32le(d + 32));
  j["durationSec"] = rate ? double(rd32le(d + 32)) * double(scale) / double(rate) : 0.0;
  j["dwSuggestedBufferSize"] = static_cast<long long>(rd32le(d + 36));
  j["dwQuality"] = static_cast<int32_t>(rd32le(d + 40));
  j["dwSampleSize"] = static_cast<long long>(rd32le(d + 44));
  if (n >= 56) j["rcFrame"] = strf("%d,%d,%d,%d", int(static_cast<int16_t>(rd16le(d + 48))), int(static_cast<int16_t>(rd16le(d + 50))), int(static_cast<int16_t>(rd16le(d + 52))), int(static_cast<int16_t>(rd16le(d + 54))));
  return j;
}

Json decodeBext(const uint8_t* d, size_t n) {
  Json j = Json::object();
  if (!d || n < 602) {
    j["error"] = "bext shorter than 602 bytes";
    return j;
  }
  j["Description"] = fixedStr(d, n, 0, 256);
  j["Originator"] = fixedStr(d, n, 256, 32);
  j["OriginatorReference"] = fixedStr(d, n, 288, 32);
  j["OriginationDate"] = fixedStr(d, n, 320, 10);
  j["OriginationTime"] = fixedStr(d, n, 330, 8);
  uint64_t timeRef = uint64_t(rd32le(d + 338)) | (uint64_t(rd32le(d + 342)) << 32);
  j["TimeReference"] = static_cast<unsigned long long>(timeRef);
  int version = rd16le(d + 346);
  j["Version"] = version;
  j["UMID"] = toHex(d + 348, 64, true, "");
  if (version >= 2) {
    j["LoudnessValue"] = double(static_cast<int16_t>(rd16le(d + 412))) / 100.0;
    j["LoudnessRange"] = double(static_cast<int16_t>(rd16le(d + 414))) / 100.0;
    j["MaxTruePeakLevel"] = double(static_cast<int16_t>(rd16le(d + 416))) / 100.0;
    j["MaxMomentaryLoudness"] = double(static_cast<int16_t>(rd16le(d + 418))) / 100.0;
    j["MaxShortTermLoudness"] = double(static_cast<int16_t>(rd16le(d + 420))) / 100.0;
  }
  if (n > 602) {
    std::string ch(reinterpret_cast<const char*>(d + 602), n - 602);
    while (!ch.empty() && (ch.back() == '\0' || ch.back() == ' ')) ch.pop_back();
    j["CodingHistory"] = ch.size() > 2048 ? ch.substr(0, 2048) + "..." : ch;
  }
  return j;
}

// ------------------------------------------------------------------ parser
struct RiffParser::Impl {
  FileReader* in = nullptr;
  InspectorOptions opt;
  ContainerReport* rep = nullptr;
  uint64_t fileSize = 0;
  std::string form;
  bool isAvi = false, isWave = false, isRf64 = false;
  uint64_t riffDeclaredSize = 0;
  // AVI
  Json avih;
  uint32_t avihFlags = 0, avihTotalFrames = 0, avihStreams = 0;
  bool hasAvih = false;
  std::vector<StreamB> streams;
  int curStream = -1;
  uint64_t moviOffset = UINT64_MAX, moviDataStart = 0, moviEnd = 0;
  uint64_t moviChunks = 0, moviBytes = 0, moviScanned = 0;
  bool stoppedAtMaxChunks = false;
  bool hasIdx1 = false, hasIndx = false, hasOdml = false;
  uint32_t dmlhTotalFrames = 0;
  std::vector<Idx1Entry> idx1;
  bool idx1Relative = true, idx1Resolved = false;
  uint64_t idx1Offset = 0;
  size_t riffChunkCount = 0;  // RIFF/AVIX top-level chunks
  // WAVE
  Json fmt;
  bool hasFmt = false, hasData = false;
  uint64_t dataOffset = 0, dataDeclared = 0, dataActual = 0;
  uint64_t ds64RiffSize = 0, ds64DataSize = 0, ds64SampleCount = 0;
  bool hasDs64 = false, hasFact = false, hasBext = false, hasIxml = false;
  uint32_t factSamples = 0;
  Json bext, info = Json::object();
  // tree
  size_t nodeCount = 0, chunkCount = 0;
  uint32_t moviTreeChunks = 0;
  std::map<std::string, int> unknownChunks, findingCount;

  void finding(Severity sev, const std::string& code, const std::string& msg, uint64_t offset = UINT64_MAX, Json details = Json(), int maxPerCode = 50) {
    int& c = findingCount[code];
    if (++c > maxPerCode) return;
    Event e;
    e.category = "Container";
    e.code = code;
    e.severity = sev;
    e.message = msg;
    e.source = rep->path;
    if (offset != UINT64_MAX) e.byteOffset = static_cast<int64_t>(offset);
    e.details = std::move(details);
    rep->findings.push_back(std::move(e));
  }
  void addChild(Node* parent, Node&& child) {
    ++chunkCount;
    if (!parent) return;
    if (nodeCount >= opt.maxTreeNodes) {
      if (parent->note.find("elided") == std::string::npos) parent->note += " [children elided: node cap]";
      return;
    }
    ++nodeCount;
    parent->children.push_back(std::move(child));
  }
  StreamB* streamAt(int id) { return (id >= 0 && id < int(streams.size())) ? &streams[size_t(id)] : nullptr; }

  void walk(uint64_t start, uint64_t end, int depth, Node* parent, const std::string& parentForm);
  void chunk(const std::string& id, uint64_t offset, uint64_t payload, uint64_t size, Node* node, const std::string& parentForm);
  void scanMovi(uint64_t start, uint64_t end, int depth, Node* node);
  void parseIdx1(uint64_t payload, uint64_t size, Node* node);
  void parseIndx(const uint8_t* d, size_t n, Node* node, StreamB* st, uint64_t chunkOffset);
  void parseStandardIndex(const uint8_t* d, size_t n, StreamB* st, Node* node);
  void finalize();
};

void RiffParser::Impl::walk(uint64_t start, uint64_t end, int depth, Node* parent, const std::string& parentForm) {
  if (depth > opt.maxTreeDepth) {
    finding(Severity::Warning, "max_depth_reached", "chunk nesting deeper than " + std::to_string(opt.maxTreeDepth), start);
    return;
  }
  uint64_t pos = start;
  while (pos < end) {
    if (end - pos < 8) {
      if (parent && end - pos > 1) parent->note += strf(" [%llu trailing bytes]", static_cast<unsigned long long>(end - pos));
      break;
    }
    const uint8_t* p = in->view(pos, 8);
    if (!p) {
      finding(Severity::Error, "riff_chunk_overrun", "cannot read chunk header", pos);
      rep->truncated = true;
      break;
    }
    std::string id = fcc4(p, 8, 0);
    uint64_t size = rd32le(p + 4);
    uint64_t payload = pos + 8;
    bool sizeUnknown = false;
    if (size == 0xFFFFFFFFu && (id == "RF64" || id == "BW64" || id == "data" || id == "RIFF")) {
      sizeUnknown = true;
      if (id == "data" && hasDs64 && ds64DataSize) size = ds64DataSize;
      else if ((id == "RF64" || id == "BW64") && hasDs64 && ds64RiffSize) size = ds64RiffSize;
      else size = end - payload;  // ds64 not seen yet (it must follow the header): resolved later for RF64
    }
    Node node;
    node.type = id;
    node.name = riffChunkName(id);
    node.offset = pos;
    node.headerSize = 8;
    node.fields = Json::object();
    if (sizeUnknown) node.fields["declaredSize"] = "0xFFFFFFFF (RF64)";
    bool overrun = size > end - payload;
    uint64_t chunkEnd = overrun ? end : payload + size;
    if (overrun) {
      node.truncated = true;
      node.note = strf("declared size %llu exceeds %s (%llu available)", static_cast<unsigned long long>(size), parentForm == "root" ? "file" : "parent", static_cast<unsigned long long>(end - payload));
      Json det = Json::object();
      det["chunk"] = id;
      det["declaredSize"] = static_cast<unsigned long long>(size);
      det["available"] = static_cast<unsigned long long>(end - payload);
      // A WAVE data chunk / movi list that runs to EOF is reported as a size mismatch instead.
      bool soft = (id == "data" && isWave) || (id == "RIFF" && parentForm == "root");
      finding(soft ? Severity::Warning : Severity::Error, "riff_chunk_overrun", strf("chunk '%s' at %llu: %s", id.c_str(), static_cast<unsigned long long>(pos), node.note.c_str()), pos, det);
      if (parentForm == "root") rep->truncated = true;
    }
    node.size = chunkEnd - pos;
    chunk(id, pos, payload, chunkEnd > payload ? chunkEnd - payload : 0, &node, parentForm);
    if (id == "RIFF" || id == "LIST" || id == "RF64" || id == "BW64") {
      std::string formType = "";
      const uint8_t* q = in->view(payload, 4);
      if (q && chunkEnd >= payload + 4) formType = fcc4(q, 4, 0);
      node.type = id + ":" + formType;
      node.headerSize = 12;
      node.fields["formType"] = formType;
      if (id != "LIST") {
        ++riffChunkCount;
        if (parentForm == "root" && form.empty()) {
          form = formType;
          isRf64 = id == "RF64" || id == "BW64";
          riffDeclaredSize = size;
          isAvi = formType == "AVI ";
          isWave = formType == "WAVE";
          node.name = isAvi ? "AVI file" : isWave ? "WAVE file" : riffChunkName(id);
        } else if (formType == "AVIX") {
          hasOdml = true;
          node.name = "OpenDML extension RIFF (AVIX)";
        }
      } else {
        node.name = riffChunkName(formType);
        if (node.name.empty()) node.name = "List";
      }
      if (formType == "movi") {
        if (moviOffset == UINT64_MAX) {
          moviOffset = pos;
          moviDataStart = payload;
          moviEnd = chunkEnd;
        }
        scanMovi(payload + 4, chunkEnd, depth + 1, &node);
      } else if (formType == "strl") {
        StreamB sb;
        sb.info.index = int(streams.size());
        sb.info.id = static_cast<uint32_t>(streams.size());
        streams.push_back(std::move(sb));
        curStream = int(streams.size()) - 1;
        walk(payload + 4, chunkEnd, depth + 1, &node, formType);
        curStream = -1;
      } else if (formType == "odml") {
        hasOdml = true;
        walk(payload + 4, chunkEnd, depth + 1, &node, formType);
      } else {
        walk(payload + 4, chunkEnd, depth + 1, &node, formType);
      }
    }
    addChild(parent, std::move(node));
    // padding to even
    uint64_t next = chunkEnd;
    if ((size & 1) && !overrun) {
      if (next < end) {
        // verify the pad byte is really padding: the next chunk id must not start here
        const uint8_t* q = in->view(next, std::min<uint64_t>(8, end - next) >= 8 ? 8 : 1);
        bool padded = true;
        if (q && end - next >= 8) {
          std::string nid = fcc4(q, 8, 0);
          std::string sfx;
          bool plausibleHere = nid == "LIST" || nid == "JUNK" || nid == "idx1" || nid == "RIFF" || streamIdOf(nid, &sfx) >= 0 || riffChunkName(nid)[0] != '\0';
          if (plausibleHere && q[0] != 0) padded = false;
        }
        if (!padded) {
          finding(Severity::Warning, "riff_odd_size_unpadded", strf("chunk '%s' at %llu has odd size %llu without pad byte", id.c_str(), static_cast<unsigned long long>(pos), static_cast<unsigned long long>(size)), pos);
        } else {
          ++next;
        }
      }
    }
    pos = next;
    if (overrun) break;
  }
}

void RiffParser::Impl::chunk(const std::string& id, uint64_t offset, uint64_t payload, uint64_t size, Node* node, const std::string& parentForm) {
  Json& f = node->fields;
  f["size"] = static_cast<unsigned long long>(size);
  if (id == "RIFF" || id == "LIST" || id == "RF64" || id == "BW64") return;  // handled by walk
  if (id == "data" && isWave) {
    hasData = true;
    dataOffset = payload;
    dataDeclared = node->fields.contains("declaredSize") ? (hasDs64 ? ds64DataSize : 0xFFFFFFFFull) : size;
    dataActual = size;
    node->note = "payload elided";
    f["payloadOffset"] = static_cast<unsigned long long>(payload);
    return;
  }
  std::vector<uint8_t> buf;
  uint64_t cap = std::min<uint64_t>(size, (id == "idx1") ? opt.maxBoxReadBytes : (1 << 20));
  if (cap && !in->readVector(payload, static_cast<size_t>(cap), &buf)) {
    node->truncated = true;
    node->note += " [payload unreadable]";
    return;
  }
  const uint8_t* d = buf.data();
  const size_t n = buf.size();
  StreamB* st = streamAt(curStream);

  if (id == "avih") {
    f = decodeAviMainHeader(d, n);
    f["size"] = static_cast<unsigned long long>(size);
    avih = f;
    hasAvih = true;
    avihFlags = n >= 16 ? rd32le(d + 12) : 0;
    avihTotalFrames = n >= 20 ? rd32le(d + 16) : 0;
    avihStreams = n >= 28 ? rd32le(d + 24) : 0;
    return;
  }
  if (id == "strh") {
    f = decodeAviStreamHeader(d, n);
    f["size"] = static_cast<unsigned long long>(size);
    if (st && n >= 48) {
      st->strh = f;
      st->fccType = fcc4(d, n, 0);
      st->fccHandler = rd32le(d + 4) ? fcc4(d, n, 4) : "";
      st->flags = rd32le(d + 8);
      st->initialFrames = rd32le(d + 16);
      st->scale = rd32le(d + 20);
      st->rate = rd32le(d + 24);
      st->start = rd32le(d + 28);
      st->length = rd32le(d + 32);
      st->sampleSize = rd32le(d + 44);
      TrackInfo& ti = st->info;
      ti.handler = st->fccType;
      ti.kind = st->fccType == "vids" ? StreamDescriptor::Kind::Video : st->fccType == "auds" ? StreamDescriptor::Kind::Audio : (st->fccType == "txts" || st->fccType == "sbtl") ? StreamDescriptor::Kind::Subtitle : StreamDescriptor::Kind::Data;
      ti.isEnabled = (st->flags & 1) == 0;
      ti.sampleEntry = st->fccHandler;
      if (ti.kind == StreamDescriptor::Kind::Video) {
        ti.codec = codecFromAviFourcc(st->fccHandler);
        if (st->scale && st->rate) ti.frameRate = double(st->rate) / double(st->scale);
      }
      ti.timescale = st->rate;
      ti.duration = uint64_t(st->length) * st->scale;
      ti.durationSec = st->rate ? double(ti.duration) / st->rate : 0.0;
      ti.extra["strh"] = f;
      if (st->flags & 1) ti.isDefault = false;
    }
    return;
  }
  if (id == "strf") {
    if (st && st->fccType == "vids") {
      f = decodeBitmapInfoHeader(d, n);
      st->strf = f;
      st->info.codecConfig = f;
      st->info.width = f.get("biWidth", 0);
      st->info.height = std::abs(f.get("biHeight", 0));
      std::string comp = f.get("biCompression", "");
      if (st->fccHandler.empty() || st->info.codec == "unknown" || st->info.codec.empty()) st->info.codec = codecFromAviFourcc(comp);
      if (comp != "RGB" && comp != "BITFIELDS" && !comp.empty() && st->info.sampleEntry.empty()) st->info.sampleEntry = comp;
      st->info.bitsPerSample = f.get("biBitCount", 0);
    } else if (st && st->fccType == "auds") {
      f = decodeWaveFormatEx(d, n);
      st->strf = f;
      st->info.codecConfig = f;
      st->info.codec = f.get("codec", "unknown");
      st->info.sampleEntry = f.get("wFormatTagHex", "");
      st->info.sampleRate = f.get("nSamplesPerSec", 0);
      st->info.channels = f.get("nChannels", 0);
      st->info.bitsPerSample = f.get("wBitsPerSample", 0);
      st->info.extra["avgBytesPerSec"] = f.get("nAvgBytesPerSec", 0);
    } else {
      f["hex"] = hexPreview(d, n, 64);
    }
    f["size"] = static_cast<unsigned long long>(size);
    return;
  }
  if (id == "strn") {
    std::string s = fixedStr(d, n, 0, n);
    f["name"] = s;
    if (st) st->info.name = s;
    return;
  }
  if (id == "strd") {
    f["hex"] = hexPreview(d, n, 64);
    return;
  }
  if (id == "indx") {
    hasIndx = true;
    if (st) st->hasIndx = true;
    parseIndx(d, n, node, st, offset);
    return;
  }
  if (id == "vprp") {
    if (n >= 36) {
      f["VideoFormatToken"] = static_cast<long long>(rd32le(d));
      f["VideoStandard"] = static_cast<long long>(rd32le(d + 4));
      f["dwVerticalRefreshRate"] = static_cast<long long>(rd32le(d + 8));
      f["dwHTotalInT"] = static_cast<long long>(rd32le(d + 12));
      f["dwVTotalInLines"] = static_cast<long long>(rd32le(d + 16));
      f["dwFrameAspectRatio"] = strf("%u:%u", rd16le(d + 22), rd16le(d + 20));
      f["dwFrameWidthInPixels"] = static_cast<long long>(rd32le(d + 24));
      f["dwFrameHeightInLines"] = static_cast<long long>(rd32le(d + 28));
      f["nbFieldPerFrame"] = static_cast<long long>(rd32le(d + 32));
      if (st) {
        st->info.extra["vprp"] = f;
        uint32_t arX = rd16le(d + 22), arY = rd16le(d + 20);
        if (arX && arY) st->info.extra["frameAspectRatio"] = strf("%u:%u", arX, arY);
      }
    }
    return;
  }
  if (id == "dmlh") {
    dmlhTotalFrames = n >= 4 ? rd32le(d) : 0;
    f["dwTotalFrames"] = static_cast<long long>(dmlhTotalFrames);
    hasOdml = true;
    return;
  }
  if (id == "idx1") {
    hasIdx1 = true;
    idx1Offset = offset;
    parseIdx1(payload, size, node);
    return;
  }
  if (id == "JUNK") {
    return;
  }
  if (parentForm == "INFO") {
    std::string s = fixedStr(d, n, 0, n);
    f["text"] = s;
    info[id] = s;
    if (node->name.empty()) node->name = "Info item";
    return;
  }
  if (id == "fmt ") {
    f = decodeWaveFormatEx(d, n);
    f["size"] = static_cast<unsigned long long>(size);
    fmt = f;
    hasFmt = true;
    return;
  }
  if (id == "fact") {
    factSamples = n >= 4 ? rd32le(d) : 0;
    hasFact = true;
    f["dwSampleLength"] = static_cast<long long>(factSamples);
    return;
  }
  if (id == "ds64") {
    if (n >= 28) {
      ds64RiffSize = rd64le(d);
      ds64DataSize = rd64le(d + 8);
      ds64SampleCount = rd64le(d + 16);
      hasDs64 = true;
      f["riffSize"] = static_cast<unsigned long long>(ds64RiffSize);
      f["dataSize"] = static_cast<unsigned long long>(ds64DataSize);
      f["sampleCount"] = static_cast<unsigned long long>(ds64SampleCount);
      f["tableLength"] = static_cast<long long>(rd32le(d + 24));
    } else {
      f["error"] = "ds64 too short";
    }
    return;
  }
  if (id == "bext") {
    f = decodeBext(d, n);
    f["size"] = static_cast<unsigned long long>(size);
    bext = f;
    hasBext = true;
    return;
  }
  if (id == "iXML") {
    hasIxml = true;
    std::string s(reinterpret_cast<const char*>(d), n);
    f["xml"] = s.size() > 4096 ? s.substr(0, 4096) + "..." : s;
    return;
  }
  if (id == "axml" || id == "_PMX") {
    std::string s(reinterpret_cast<const char*>(d), n);
    f["xml"] = s.size() > 4096 ? s.substr(0, 4096) + "..." : s;
    return;
  }
  if (id == "cue ") {
    uint32_t count = n >= 4 ? rd32le(d) : 0;
    f["dwCuePoints"] = static_cast<long long>(count);
    Json arr = Json::array();
    for (uint32_t i = 0; i < count && 4 + 24 * size_t(i + 1) <= n && i < opt.maxTableEntriesInTree; ++i) {
      const uint8_t* e = d + 4 + 24 * size_t(i);
      Json cj = Json::object();
      cj["dwName"] = static_cast<long long>(rd32le(e));
      cj["dwPosition"] = static_cast<long long>(rd32le(e + 4));
      cj["fccChunk"] = fcc4(e, 24, 8);
      cj["dwChunkStart"] = static_cast<long long>(rd32le(e + 12));
      cj["dwBlockStart"] = static_cast<long long>(rd32le(e + 16));
      cj["dwSampleOffset"] = static_cast<long long>(rd32le(e + 20));
      arr.push_back(cj);
    }
    f["cuePoints"] = arr;
    return;
  }
  if (id == "smpl") {
    if (n >= 36) {
      f["dwManufacturer"] = static_cast<long long>(rd32le(d));
      f["dwProduct"] = static_cast<long long>(rd32le(d + 4));
      f["dwSamplePeriod"] = static_cast<long long>(rd32le(d + 8));
      f["dwMIDIUnityNote"] = static_cast<long long>(rd32le(d + 12));
      f["dwMIDIPitchFraction"] = static_cast<long long>(rd32le(d + 16));
      f["dwSMPTEFormat"] = static_cast<long long>(rd32le(d + 20));
      f["dwSMPTEOffset"] = static_cast<long long>(rd32le(d + 24));
      uint32_t loops = rd32le(d + 28);
      f["cSampleLoops"] = static_cast<long long>(loops);
      Json arr = Json::array();
      for (uint32_t i = 0; i < loops && 36 + 24 * size_t(i + 1) <= n && i < opt.maxTableEntriesInTree; ++i) {
        const uint8_t* e = d + 36 + 24 * size_t(i);
        Json lj = Json::object();
        lj["dwIdentifier"] = static_cast<long long>(rd32le(e));
        lj["dwType"] = static_cast<long long>(rd32le(e + 4));
        lj["dwStart"] = static_cast<long long>(rd32le(e + 8));
        lj["dwEnd"] = static_cast<long long>(rd32le(e + 12));
        lj["dwFraction"] = static_cast<long long>(rd32le(e + 16));
        lj["dwPlayCount"] = static_cast<long long>(rd32le(e + 20));
        arr.push_back(lj);
      }
      f["loops"] = arr;
    }
    return;
  }
  if (id == "inst") {
    if (n >= 7) {
      f["unshiftedNote"] = int(d[0]);
      f["fineTune"] = int(static_cast<int8_t>(d[1]));
      f["gain"] = int(static_cast<int8_t>(d[2]));
      f["lowNote"] = int(d[3]);
      f["highNote"] = int(d[4]);
      f["lowVelocity"] = int(d[5]);
      f["highVelocity"] = int(d[6]);
    }
    return;
  }
  if (id == "labl" || id == "note") {
    f["dwName"] = n >= 4 ? static_cast<long long>(rd32le(d)) : 0;
    f["text"] = fixedStr(d, n, 4, n > 4 ? n - 4 : 0);
    return;
  }
  if (id == "ltxt") {
    if (n >= 20) {
      f["dwName"] = static_cast<long long>(rd32le(d));
      f["dwSampleLength"] = static_cast<long long>(rd32le(d + 4));
      f["dwPurposeID"] = fcc4(d, n, 8);
      f["text"] = fixedStr(d, n, 20, n - 20);
    }
    return;
  }
  if (id == "chna") {
    if (n >= 4) {
      f["numTracks"] = int(rd16le(d));
      f["numUIDs"] = int(rd16le(d + 2));
    }
    return;
  }
  if (id == "id3 " || id == "ID3 ") {
    f["id3Size"] = static_cast<unsigned long long>(size);
    return;
  }
  if (id == "cart") {
    if (n >= 64 + 64 + 64) {
      f["Version"] = fixedStr(d, n, 0, 4);
      f["Title"] = fixedStr(d, n, 4, 64);
      f["Artist"] = fixedStr(d, n, 68, 64);
      f["CutID"] = fixedStr(d, n, 132, 64);
    }
    return;
  }
  if (id == "PEAK") {
    if (n >= 8) {
      f["version"] = static_cast<long long>(rd32le(d));
      f["timestamp"] = static_cast<long long>(rd32le(d + 4));
    }
    return;
  }
  // unknown chunk
  ++unknownChunks[id];
  node->name = "Unknown chunk";
  node->note = "unknown chunk";
  std::string s(reinterpret_cast<const char*>(d), std::min<size_t>(n, 256));
  if (!s.empty() && isPrintableText(s) && n <= 256) f["text"] = s;
  else f["hex"] = hexPreview(d, n, 64);
  Json det = Json::object();
  det["chunk"] = id;
  det["parent"] = parentForm;
  det["size"] = static_cast<unsigned long long>(size);
  finding(Severity::Info, "unknown_chunk", strf("unknown chunk '%s' (%llu bytes) in %s", id.c_str(), static_cast<unsigned long long>(size), parentForm.c_str()), offset, det, 20);
}

void RiffParser::Impl::scanMovi(uint64_t start, uint64_t end, int depth, Node* node) {
  uint64_t pos = start;
  while (pos < end) {
    if (end - pos < 8) {
      if (end - pos > 1) node->note += strf(" [%llu trailing bytes]", static_cast<unsigned long long>(end - pos));
      break;
    }
    if (opt.maxChunks && moviScanned >= opt.maxChunks) {
      stoppedAtMaxChunks = true;
      rep->partial = true;
      node->note += " [scan stopped: maxChunks]";
      break;
    }
    const uint8_t* p = in->view(pos, 8);
    if (!p) {
      rep->truncated = true;
      break;
    }
    std::string id = fcc4(p, 8, 0);
    uint64_t size = rd32le(p + 4);
    uint64_t payload = pos + 8;
    bool overrun = size > end - payload;
    uint64_t chunkEnd = overrun ? end : payload + size;
    ++moviScanned;
    ++moviChunks;
    std::string sfx;
    int sid = streamIdOf(id, &sfx);
    Node cn;
    cn.type = id;
    cn.offset = pos;
    cn.headerSize = 8;
    cn.size = chunkEnd - pos;
    bool keepNode = moviTreeChunks < opt.maxTreeMoviChunks;
    if (overrun) {
      cn.truncated = true;
      finding(Severity::Error, "riff_chunk_overrun", strf("movi chunk '%s' at %llu declares %llu bytes, %llu available", id.c_str(), static_cast<unsigned long long>(pos), static_cast<unsigned long long>(size), static_cast<unsigned long long>(end - payload)), pos);
      if (moviEnd == fileSize || end == fileSize) rep->truncated = true;
    }
    if (id == "LIST") {
      const uint8_t* q = in->view(payload, 4);
      std::string formType = (q && chunkEnd >= payload + 4) ? fcc4(q, 4, 0) : "";
      cn.type = "LIST:" + formType;
      cn.headerSize = 12;
      cn.name = formType == "rec " ? "Record (interleave group)" : "List";
      if (depth < opt.maxTreeDepth) scanMovi(payload + 4, chunkEnd, depth + 1, &cn);
      --moviChunks;  // lists are not media chunks
    } else if (sid >= 0 && sfx == "ix") {
      cn.name = "OpenDML standard index";
      std::vector<uint8_t> buf;
      uint64_t cap = std::min<uint64_t>(size, opt.maxBoxReadBytes);
      if (in->readVector(payload, static_cast<size_t>(cap), &buf)) parseStandardIndex(buf.data(), buf.size(), streamAt(sid), &cn);
      hasIndx = true;
      --moviChunks;
    } else if (sid >= 0) {
      StreamB* st = streamAt(sid);
      cn.name = sfx == "dc" ? "Compressed video frame" : sfx == "db" ? "Uncompressed video frame" : sfx == "wb" ? "Audio data" : sfx == "tx" ? "Text" : sfx == "pc" ? "Palette change" : "Stream chunk";
      cn.fields = Json::object();
      cn.fields["stream"] = sid;
      cn.fields["size"] = static_cast<unsigned long long>(size);
      moviBytes += size;
      if (st) {
        st->chunks++;
        if (size == 0) st->emptyChunks++;
        st->bytes += size;
        st->maxChunk = std::max<uint32_t>(st->maxChunk, static_cast<uint32_t>(std::min<uint64_t>(size, 0xFFFFFFFFu)));
        if (st->rate && st->scale) {
          double tsec;
          if (st->sampleSize) tsec = double(st->bytes - size) / st->sampleSize * st->scale / st->rate;
          else tsec = double(st->chunkIndex) * st->scale / st->rate;
          st->window.emplace_back(tsec, size);
          st->windowBytes += size;
          while (!st->window.empty() && st->window.front().first <= tsec - 1.0) {
            st->windowBytes -= st->window.front().second;
            st->window.pop_front();
          }
          st->maxWindowBytes = std::max(st->maxWindowBytes, st->windowBytes);
        }
        st->chunkIndex++;
      } else {
        finding(Severity::Warning, "avi_chunk_unknown_stream", strf("movi chunk '%s' at %llu references stream %d which has no strl", id.c_str(), static_cast<unsigned long long>(pos), sid), pos);
      }
    } else if (id == "JUNK") {
      cn.name = "Padding";
      --moviChunks;
    } else {
      cn.name = "Unknown chunk";
      ++unknownChunks[id];
      finding(Severity::Info, "unknown_chunk", strf("unknown movi chunk '%s' at %llu", id.c_str(), static_cast<unsigned long long>(pos)), pos, Json(), 20);
      --moviChunks;
    }
    if (keepNode) {
      ++moviTreeChunks;
      addChild(node, std::move(cn));
    } else {
      ++chunkCount;
      if (node->note.find("chunk nodes elided") == std::string::npos) node->note += " [further chunk nodes elided]";
    }
    uint64_t next = chunkEnd;
    if ((size & 1) && !overrun && next < end) ++next;
    pos = next;
    if (overrun) break;
  }
}

void RiffParser::Impl::parseIdx1(uint64_t payload, uint64_t size, Node* node) {
  uint64_t count = size / 16;
  const uint64_t cap = 4u * 1024 * 1024;
  if (count > cap) {
    node->note = "index truncated to 4M entries";
    count = cap;
  }
  idx1.clear();
  idx1.reserve(static_cast<size_t>(count));
  std::vector<uint8_t> buf;
  uint64_t pos = payload;
  uint64_t remaining = count;
  while (remaining) {
    uint64_t batch = std::min<uint64_t>(remaining, 65536);
    if (!in->readVector(pos, static_cast<size_t>(batch * 16), &buf)) break;
    for (uint64_t i = 0; i < batch; ++i) {
      const uint8_t* e = buf.data() + i * 16;
      Idx1Entry en;
      en.ckid = rd32le(e);
      en.flags = rd32le(e + 4);
      en.offset = rd32le(e + 8);
      en.length = rd32le(e + 12);
      idx1.push_back(en);
    }
    pos += batch * 16;
    remaining -= batch;
  }
  node->fields["entryCount"] = static_cast<unsigned long long>(idx1.size());
  // resolve relative/absolute using the first entries
  if (moviOffset != UINT64_MAX) {
    size_t checked = 0, relOk = 0, absOk = 0;
    for (size_t i = 0; i < idx1.size() && checked < 8; ++i, ++checked) {
      const Idx1Entry& en = idx1[i];
      const uint8_t* q = in->view(moviOffset + 8 + en.offset, 4);
      if (q && rd32le(q) == en.ckid) ++relOk;
      const uint8_t* r = in->view(en.offset, 4);
      if (r && rd32le(r) == en.ckid) ++absOk;
    }
    idx1Relative = relOk >= absOk;
    idx1Resolved = (relOk + absOk) > 0;
    node->fields["offsetsRelativeToMovi"] = idx1Relative;
    node->fields["offsetsResolved"] = idx1Resolved;
    if (!idx1Resolved && !idx1.empty()) finding(Severity::Warning, "avi_index_invalid", "idx1 entries do not point at matching chunks (neither relative nor absolute)", idx1Offset);
  }
  Json arr = Json::array();
  std::map<int, std::pair<uint64_t, uint64_t>> perStream;  // entries, keyframes
  for (size_t i = 0; i < idx1.size(); ++i) {
    const Idx1Entry& en = idx1[i];
    std::string cid = fourcc(uint32_t((en.ckid & 0xFF) << 24 | (en.ckid & 0xFF00) << 8 | (en.ckid >> 8 & 0xFF00) | (en.ckid >> 24)));
    std::string sfx;
    int sid = streamIdOf(cid, &sfx);
    if (i < opt.maxTableEntriesInTree) {
      Json ej = Json::object();
      ej["ckid"] = cid;
      ej["dwFlags"] = strf("0x%08X", en.flags);
      ej["keyframe"] = (en.flags & 0x10) != 0;
      ej["dwChunkOffset"] = static_cast<long long>(en.offset);
      ej["absoluteOffset"] = static_cast<unsigned long long>(idx1Relative && moviOffset != UINT64_MAX ? moviOffset + 8 + en.offset : en.offset);
      ej["dwChunkLength"] = static_cast<long long>(en.length);
      arr.push_back(ej);
    }
    if (sid >= 0 && sfx != "ix") {
      auto& ps = perStream[sid];
      ps.first++;
      if (en.flags & 0x10) ps.second++;
    }
  }
  node->fields["entries"] = arr;
  for (auto& kv : perStream) {
    StreamB* st = streamAt(kv.first);
    if (!st) continue;
    st->idxEntries = kv.second.first;
    st->idxKeyframes = kv.second.second;
  }
}

void RiffParser::Impl::parseIndx(const uint8_t* d, size_t n, Node* node, StreamB* st, uint64_t chunkOffset) {
  Json& f = node->fields;
  if (n < 24) {
    f["error"] = "indx too short";
    return;
  }
  int longsPerEntry = rd16le(d);
  int subType = d[2], indexType = d[3];
  uint32_t entries = rd32le(d + 4);
  f["wLongsPerEntry"] = longsPerEntry;
  f["bIndexSubType"] = subType;
  f["bIndexType"] = indexType;
  f["bIndexTypeName"] = indexType == 0 ? "AVI_INDEX_OF_INDEXES" : indexType == 1 ? "AVI_INDEX_OF_CHUNKS" : indexType == 0x80 ? "AVI_INDEX_IS_DATA" : "unknown";
  f["nEntriesInUse"] = static_cast<long long>(entries);
  f["dwChunkId"] = fcc4(d, n, 8);
  if (indexType == 0) {
    Json arr = Json::array();
    for (uint32_t i = 0; i < entries && 24 + 16 * size_t(i + 1) <= n; ++i) {
      const uint8_t* e = d + 24 + 16 * size_t(i);
      uint64_t off = rd64le(e);
      Json ej = Json::object();
      ej["qwOffset"] = static_cast<unsigned long long>(off);
      ej["dwSize"] = static_cast<long long>(rd32le(e + 8));
      ej["dwDuration"] = static_cast<long long>(rd32le(e + 12));
      if (i < opt.maxTableEntriesInTree) arr.push_back(ej);
      if (st && st->superIndexOffsets.size() < 65536) st->superIndexOffsets.push_back(off);
    }
    f["entries"] = arr;
  } else if (indexType == 1) {
    parseStandardIndex(d, n, st, node);
  }
  (void)chunkOffset;
}

void RiffParser::Impl::parseStandardIndex(const uint8_t* d, size_t n, StreamB* st, Node* node) {
  Json& f = node->fields;
  if (!f.isObject()) f = Json::object();
  if (n < 24) {
    f["error"] = "standard index too short";
    return;
  }
  int longsPerEntry = rd16le(d);
  int indexType = d[3];
  uint32_t entries = rd32le(d + 4);
  uint64_t base = rd64le(d + 12);
  f["wLongsPerEntry"] = longsPerEntry;
  f["bIndexSubType"] = int(d[2]);
  f["bIndexType"] = indexType;
  f["nEntriesInUse"] = static_cast<long long>(entries);
  f["dwChunkId"] = fcc4(d, n, 8);
  f["qwBaseOffset"] = static_cast<unsigned long long>(base);
  if (indexType != 1 || longsPerEntry != 2) {
    f["note"] = "unsupported standard index layout";
    return;
  }
  Json arr = Json::array();
  uint64_t keys = 0;
  for (uint32_t i = 0; i < entries && 24 + 8 * size_t(i + 1) <= n; ++i) {
    const uint8_t* e = d + 24 + 8 * size_t(i);
    IndexEntry ie;
    ie.offset = base + rd32le(e);
    uint32_t sz = rd32le(e + 4);
    ie.size = sz & 0x7FFFFFFF;
    ie.key = (sz & 0x80000000u) == 0;
    if (ie.key) ++keys;
    if (i < opt.maxTableEntriesInTree) {
      Json ej = Json::object();
      ej["offset"] = static_cast<unsigned long long>(ie.offset);
      ej["size"] = static_cast<long long>(ie.size);
      ej["keyframe"] = ie.key;
      arr.push_back(ej);
    }
    if (st && st->odmlEntries.size() < 4u * 1024 * 1024) st->odmlEntries.push_back(ie);
  }
  f["entries"] = arr;
  f["keyframes"] = static_cast<unsigned long long>(keys);
}

void RiffParser::Impl::finalize() {
  Json& s = rep->summary;
  s["form"] = form;
  s["rf64"] = isRf64;
  s["chunkCount"] = static_cast<unsigned long long>(chunkCount);
  if (riffDeclaredSize && !isRf64) {
    uint64_t declaredTotal = riffDeclaredSize + 8;
    s["riffDeclaredSize"] = static_cast<unsigned long long>(declaredTotal);
    if (declaredTotal != fileSize && riffChunkCount <= 1) {
      Json det = Json::object();
      det["declared"] = static_cast<unsigned long long>(declaredTotal);
      det["fileSize"] = static_cast<unsigned long long>(fileSize);
      finding(declaredTotal > fileSize ? Severity::Error : Severity::Warning, "riff_size_mismatch", strf("RIFF header declares %llu bytes, file has %llu", static_cast<unsigned long long>(declaredTotal), static_cast<unsigned long long>(fileSize)), 0, det);
      if (declaredTotal > fileSize) rep->truncated = true;
    }
  }
  if (!info.empty()) s["info"] = info;
  if (!unknownChunks.empty()) {
    Json u = Json::object();
    for (const auto& kv : unknownChunks) u[kv.first] = kv.second;
    s["unknownChunks"] = u;
  }
  MediaDescriptor& md = rep->descriptor;
  md.path = rep->path;
  md.sizeBytes = static_cast<int64_t>(fileSize);
  Json tags = Json::object();
  static const struct { const char* id; const char* key; } kInfoKeys[] = {{"ISFT", "encoder"}, {"INAM", "title"}, {"IART", "artist"}, {"ICMT", "comment"}, {"ICRD", "date"}, {"ICOP", "copyright"}, {"IGNR", "genre"}, {"IPRD", "album"}, {"ISBJ", "subject"}, {"IENG", "engineer"}, {"ITCH", "technician"}, {"IKEY", "keywords"}, {"ISRC", "source"}, {"IMED", "medium"}, {"ITRK", "track"}, {"ILNG", "language"}};
  for (const auto& kv : info.asObject()) {
    const char* key = kv.first.c_str();
    for (const auto& ik : kInfoKeys)
      if (kv.first == ik.id) key = ik.key;
    tags[key] = kv.second;
  }

  if (isAvi) {
    rep->brand = "AVI ";
    md.container = "avi";
    md.containerLong = hasOdml ? "AVI (OpenDML)" : "AVI";
    s["avih"] = avih;
    s["hasIdx1"] = hasIdx1;
    s["hasIndx"] = hasIndx;
    s["openDml"] = hasOdml;
    s["moviChunks"] = static_cast<unsigned long long>(moviChunks);
    s["moviBytes"] = static_cast<unsigned long long>(moviBytes);
    s["moviOffset"] = moviOffset == UINT64_MAX ? Json() : Json(static_cast<unsigned long long>(moviOffset));
    s["idx1Entries"] = static_cast<unsigned long long>(idx1.size());
    s["interleaved"] = (avihFlags & 0x100) != 0;
    if (dmlhTotalFrames) s["dmlhTotalFrames"] = static_cast<long long>(dmlhTotalFrames);
    if (!hasAvih) finding(Severity::Error, "missing_mandatory_chunk", "avih chunk missing", UINT64_MAX);
    if (moviOffset == UINT64_MAX) finding(Severity::Error, "missing_mandatory_chunk", "movi list missing", UINT64_MAX);
    if (streams.empty()) finding(Severity::Error, "missing_mandatory_chunk", "no strl lists", UINT64_MAX);
    if (hasAvih && avihStreams != streams.size()) finding(Severity::Warning, "avi_stream_count_mismatch", strf("avih dwStreams = %u but %zu strl lists found", avihStreams, streams.size()), UINT64_MAX);
    if (!hasIdx1 && !hasIndx) finding(Severity::Warning, "avi_index_missing", "neither idx1 nor OpenDML indx present (seeking requires a full scan)", UINT64_MAX);
    if (hasAvih && (avihFlags & 0x10) && !hasIdx1) finding(Severity::Warning, "avi_index_missing", "avih has AVIF_HASINDEX but no idx1 chunk", UINT64_MAX);
    if (hasAvih && !(avihFlags & 0x100)) finding(Severity::Info, "avi_not_interleaved", "AVIF_ISINTERLEAVED not set", UINT64_MAX);
    if (fileSize > (1ull << 30) && !hasOdml && !hasIndx) finding(Severity::Warning, "avi_opendml_not_used_over_1gb", strf("file is %.2f GiB but uses no OpenDML (AVIX/indx) extensions", double(fileSize) / double(1ull << 30)), UINT64_MAX);
    if (fileSize > (1ull << 31) && !hasOdml) finding(Severity::Error, "avi_opendml_not_used_over_1gb", "file exceeds 2 GiB without OpenDML extensions (32-bit offsets overflow)", UINT64_MAX);
    double dur = 0.0;
    for (StreamB& st : streams) {
      TrackInfo& ti = st.info;
      Json det = Json::object();
      det["stream"] = ti.id;
      det["fccType"] = st.fccType;
      ti.sampleCount = st.chunks;
      ti.totalBytes = st.bytes;
      ti.maxSampleSize = st.maxChunk;
      ti.avgSampleSize = st.chunks ? static_cast<uint32_t>(st.bytes / st.chunks) : 0;
      ti.extra["chunks"] = static_cast<unsigned long long>(st.chunks);
      ti.extra["emptyChunks"] = static_cast<unsigned long long>(st.emptyChunks);
      ti.extra["nonEmptyChunks"] = static_cast<unsigned long long>(st.chunks - st.emptyChunks);
      ti.extra["idx1Entries"] = static_cast<unsigned long long>(st.idxEntries);
      ti.extra["dwLength"] = static_cast<long long>(st.length);
      ti.extra["dwSampleSize"] = static_cast<long long>(st.sampleSize);
      if (!st.odmlEntries.empty()) {
        uint64_t k = 0;
        for (const IndexEntry& ie : st.odmlEntries) k += ie.key ? 1 : 0;
        ti.keyFrameCount = k;
        ti.extra["odmlIndexEntries"] = static_cast<unsigned long long>(st.odmlEntries.size());
        // GOP from odml entries
        uint64_t last = 0, maxGop = 0;
        bool have = false;
        for (size_t i = 0; i < st.odmlEntries.size(); ++i)
          if (st.odmlEntries[i].key) {
            if (have) maxGop = std::max<uint64_t>(maxGop, i - last);
            last = i;
            have = true;
          }
        if (have && st.odmlEntries.size() > last + 1) maxGop = std::max<uint64_t>(maxGop, st.odmlEntries.size() - last);
        ti.maxGop = static_cast<uint32_t>(maxGop);
      } else if (hasIdx1 && st.idxEntries) {
        ti.keyFrameCount = st.idxKeyframes;
        // GOP from idx1
        uint64_t idx = 0, last = 0, maxGop = 0;
        bool have = false;
        for (const Idx1Entry& en : idx1) {
          std::string cid = fourcc(uint32_t((en.ckid & 0xFF) << 24 | (en.ckid & 0xFF00) << 8 | (en.ckid >> 8 & 0xFF00) | (en.ckid >> 24)));
          std::string sfx;
          if (streamIdOf(cid, &sfx) != int(ti.id) || sfx == "ix") continue;
          if (en.flags & 0x10) {
            if (have) maxGop = std::max<uint64_t>(maxGop, idx - last);
            last = idx;
            have = true;
          }
          ++idx;
        }
        if (have && idx > last + 1) maxGop = std::max<uint64_t>(maxGop, idx - last);
        ti.maxGop = static_cast<uint32_t>(maxGop);
      } else if (ti.kind == StreamDescriptor::Kind::Audio) {
        ti.keyFrameCount = st.chunks;
      }
      // duration from strh; fall back to chunk count
      if (ti.durationSec <= 0.0 && st.rate && st.scale) {
        uint64_t units = st.sampleSize ? st.bytes / st.sampleSize : st.chunks;
        ti.duration = units * st.scale;
        ti.durationSec = double(ti.duration) / st.rate;
      }
      if (ti.durationSec > 0) ti.avgBitrate = double(st.bytes) * 8.0 / ti.durationSec;
      ti.maxBitrate = double(st.maxWindowBytes) * 8.0;
      if (ti.durationSec > 0 && ti.durationSec < 1.0) ti.maxBitrate = std::max(ti.maxBitrate, ti.avgBitrate);
      dur = std::max(dur, ti.durationSec);
      ti.codecString = codecStringRfc6381(ti);
      if (ti.kind == StreamDescriptor::Kind::Video && ti.codecString == ti.codec) ti.codecString = ti.sampleEntry.empty() ? ti.codec : ti.sampleEntry;
      // findings
      if (st.fccType == "vids" && hasAvih && avihTotalFrames != st.chunks && !stoppedAtMaxChunks && ti.index == 0) {
        Json d2 = det;
        d2["dwTotalFrames"] = static_cast<long long>(avihTotalFrames);
        d2["videoChunks"] = static_cast<unsigned long long>(st.chunks);
        finding(Severity::Warning, "avi_frame_count_mismatch", strf("avih dwTotalFrames = %u but %llu video chunks found in movi", avihTotalFrames, static_cast<unsigned long long>(st.chunks)), UINT64_MAX, d2);
      }
      if (!stoppedAtMaxChunks && st.rate && st.scale) {
        uint64_t expected = st.sampleSize ? st.bytes / st.sampleSize : st.chunks;
        if (st.length != expected) {
          Json d2 = det;
          d2["dwLength"] = static_cast<long long>(st.length);
          d2["counted"] = static_cast<unsigned long long>(expected);
          finding(Severity::Warning, "avi_stream_length_mismatch", strf("stream %u: strh dwLength = %u but movi contains %llu %s", ti.id, st.length, static_cast<unsigned long long>(expected), st.sampleSize ? "samples" : "chunks"), UINT64_MAX, d2);
        }
      }
      if (hasIdx1 && idx1Resolved && st.idxEntries && st.idxEntries != st.chunks && !stoppedAtMaxChunks) {
        Json d2 = det;
        d2["idx1Entries"] = static_cast<unsigned long long>(st.idxEntries);
        d2["chunks"] = static_cast<unsigned long long>(st.chunks);
        finding(Severity::Warning, "avi_index_mismatch", strf("stream %u: idx1 has %llu entries but movi has %llu chunks", ti.id, static_cast<unsigned long long>(st.idxEntries), static_cast<unsigned long long>(st.chunks)), UINT64_MAX, d2);
      }
      if (st.chunks == 0 && !stoppedAtMaxChunks) finding(Severity::Warning, "track_without_samples", strf("stream %u (%s) has no chunks in movi", ti.id, st.fccType.c_str()), UINT64_MAX, det);
      if (st.fccType == "vids" && st.scale && st.rate && hasAvih) {
        double fpsHdr = avih.get("fps", 0.0);
        if (fpsHdr > 0 && std::abs(fpsHdr - ti.frameRate) > 0.01 * fpsHdr && ti.index == 0) finding(Severity::Info, "avi_frame_rate_mismatch", strf("avih implies %.3f fps, strh %.3f fps", fpsHdr, ti.frameRate), UINT64_MAX, det);
      }
      if (st.hasIndx && st.odmlEntries.empty() && !st.superIndexOffsets.empty()) ti.extra["superIndexEntries"] = static_cast<unsigned long long>(st.superIndexOffsets.size());
      rep->tracks.push_back(ti);
    }
    md.durationSec = dur;
    if (dur > 0) md.bitrate = static_cast<int64_t>(double(fileSize) * 8.0 / dur);
  } else if (isWave) {
    rep->brand = isRf64 ? "RF64" : "WAVE";
    md.container = "wav";
    md.containerLong = isRf64 ? "RF64 / BW64 Wave" : (hasBext ? "Broadcast Wave (BWF)" : "RIFF WAVE");
    s["fmt"] = fmt;
    s["hasFact"] = hasFact;
    s["hasBext"] = hasBext;
    s["hasIxml"] = hasIxml;
    s["dataOffset"] = static_cast<unsigned long long>(dataOffset);
    s["dataSizeDeclared"] = static_cast<unsigned long long>(dataDeclared);
    s["dataSizeActual"] = static_cast<unsigned long long>(dataActual);
    if (!hasFmt) finding(Severity::Error, "missing_mandatory_chunk", "fmt chunk missing", UINT64_MAX);
    if (!hasData) finding(Severity::Error, "missing_mandatory_chunk", "data chunk missing", UINT64_MAX);
    if (fileSize > 0xFFFFFFFFull && !isRf64) finding(Severity::Error, "wave_rf64_required", "WAVE file exceeds 4 GiB without RF64 header", 0);
    if (hasData) {
      uint64_t declared = dataDeclared;
      if (declared == 0xFFFFFFFFull && !hasDs64) finding(Severity::Warning, "wave_data_size_mismatch", "data chunk size is 0xFFFFFFFF (streaming/unfinished file) without ds64", dataOffset - 8);
      else if (declared != dataActual) {
        Json det = Json::object();
        det["declared"] = static_cast<unsigned long long>(declared);
        det["actual"] = static_cast<unsigned long long>(dataActual);
        finding(Severity::Warning, "wave_data_size_mismatch", strf("data chunk declares %llu bytes but %llu are present", static_cast<unsigned long long>(declared), static_cast<unsigned long long>(dataActual)), dataOffset - 8, det);
      }
    }
    if (hasFmt) {
      TrackInfo ti;
      ti.id = 0;
      ti.index = 0;
      ti.kind = StreamDescriptor::Kind::Audio;
      ti.handler = "auds";
      ti.codec = fmt.get("codec", "unknown");
      ti.sampleEntry = fmt.get("wFormatTagHex", "");
      ti.codecConfig = fmt;
      ti.sampleRate = fmt.get("nSamplesPerSec", 0);
      ti.channels = fmt.get("nChannels", 0);
      ti.bitsPerSample = fmt.get("wBitsPerSample", 0);
      int blockAlign = fmt.get("nBlockAlign", 0);
      int avgBytes = fmt.get("nAvgBytesPerSec", 0);
      ti.timescale = static_cast<uint32_t>(ti.sampleRate);
      uint64_t frames = 0;
      if (hasDs64 && ds64SampleCount) frames = ds64SampleCount;
      else if (blockAlign > 0) frames = dataActual / static_cast<uint64_t>(blockAlign);
      if (hasFact && factSamples && (ti.codec.rfind("pcm", 0) != 0)) frames = factSamples;
      ti.sampleCount = frames;
      ti.duration = frames;
      if (ti.sampleRate > 0) ti.durationSec = double(frames) / ti.sampleRate;
      if (ti.durationSec <= 0 && avgBytes > 0) ti.durationSec = double(dataActual) / avgBytes;
      ti.totalBytes = dataActual;
      ti.maxSampleSize = static_cast<uint32_t>(blockAlign);
      ti.avgSampleSize = static_cast<uint32_t>(blockAlign);
      ti.keyFrameCount = frames;
      ti.avgBitrate = avgBytes > 0 ? double(avgBytes) * 8.0 : (ti.durationSec > 0 ? double(dataActual) * 8.0 / ti.durationSec : 0.0);
      ti.maxBitrate = ti.avgBitrate;
      ti.codecString = codecStringRfc6381(ti);
      ti.extra["blockAlign"] = blockAlign;
      ti.extra["avgBytesPerSec"] = avgBytes;
      if (hasBext) ti.extra["bext"] = bext;
      if (hasFact) ti.extra["factSamples"] = static_cast<long long>(factSamples);
      if (ti.codec.rfind("pcm", 0) == 0 && blockAlign > 0 && ti.channels > 0 && ti.bitsPerSample > 0 && blockAlign != ti.channels * ((ti.bitsPerSample + 7) / 8))
        finding(Severity::Warning, "wave_block_align_invalid", strf("nBlockAlign %d does not match channels x bytes per sample", blockAlign), UINT64_MAX);
      if (hasFact && factSamples && blockAlign > 0 && ti.codec.rfind("pcm", 0) == 0 && factSamples != frames) finding(Severity::Info, "wave_fact_mismatch", strf("fact dwSampleLength %u differs from %llu frames in data", factSamples, static_cast<unsigned long long>(frames)), UINT64_MAX);
      rep->tracks.push_back(ti);
      md.durationSec = ti.durationSec;
      md.bitrate = static_cast<int64_t>(ti.avgBitrate);
    }
    if (hasBext) {
      Json det = bext;
      std::string msg = "BWF bext chunk present";
      if (bext.contains("LoudnessValue")) msg += strf(" (loudness %.2f LUFS, range %.2f LU, true peak %.2f dBTP)", bext.get("LoudnessValue", 0.0), bext.get("LoudnessRange", 0.0), bext.get("MaxTruePeakLevel", 0.0));
      finding(Severity::Info, "wave_bext_present", msg, UINT64_MAX, det);
      s["bext"] = bext;
      for (const char* k : {"Description", "Originator", "OriginatorReference", "OriginationDate", "OriginationTime"})
        if (bext.contains(k) && !bext.get(k, "").empty()) tags[std::string("bext_") + k] = bext.get(k, "");
    }
  } else {
    rep->brand = form;
    md.container = "riff";
    md.containerLong = "RIFF (" + form + ")";
    finding(Severity::Warning, "riff_form_unsupported", "RIFF form '" + form + "' is not AVI or WAVE", 0);
  }
  md.metadata = tags;
  // streams
  for (const TrackInfo& ti : rep->tracks) {
    StreamDescriptor sd;
    sd.index = ti.index;
    sd.id = static_cast<int>(ti.id);
    sd.kind = ti.kind;
    sd.codec = ti.codec;
    sd.codecLong = ti.sampleEntry;
    sd.width = ti.width;
    sd.height = ti.height;
    sd.frameRate = ti.frameRate;
    sd.sampleRate = ti.sampleRate;
    sd.channels = ti.channels;
    sd.audioBitDepth = ti.bitsPerSample;
    sd.bitrate = static_cast<int64_t>(ti.avgBitrate);
    sd.title = ti.name;
    sd.durationSec = ti.durationSec;
    sd.frameCount = static_cast<int64_t>(ti.sampleCount);
    sd.isDefault = ti.isDefault;
    sd.gopSize = static_cast<int>(ti.maxGop);
    if (ti.kind == StreamDescriptor::Kind::Video) sd.bitDepth = ti.bitsPerSample;
    if (ti.channels == 1) sd.channelLayout = "mono";
    else if (ti.channels == 2) sd.channelLayout = "stereo";
    else if (ti.channels == 6) sd.channelLayout = "5.1";
    sd.extra["codecString"] = ti.codecString;
    md.streams.push_back(std::move(sd));
  }
  if (!tags.empty()) s["metadata"] = tags;
  if (rep->truncated) {
    rep->root.truncated = true;
    s["truncated"] = true;
    if (!rep->hasFinding("file_truncated")) finding(Severity::Warning, "file_truncated", "file ends inside a declared chunk", fileSize);
  }
}

RiffParser::RiffParser() : impl_(new Impl) {}
RiffParser::~RiffParser() = default;

Status RiffParser::parse(FileReader& in, const InspectorOptions& options, ContainerReport* report) {
  if (!report) return Status::Error("null report");
  if (!in.isOpen()) return Status::Error("reader not open");
  *impl_ = Impl();
  Impl& im = *impl_;
  im.in = &in;
  im.opt = options;
  im.rep = report;
  im.fileSize = in.size();
  report->fileSize = in.size();
  report->root = Node();
  report->root.type = "root";
  report->root.name = "RIFF file";
  report->root.size = in.size();
  im.nodeCount = 1;
  im.walk(0, in.size(), 0, &report->root, "root");
  report->format = im.isWave ? ContainerFormat::RIFF_WAVE : im.isAvi ? ContainerFormat::RIFF_AVI : ContainerFormat::Unknown;
  im.finalize();
  if (report->format == ContainerFormat::Unknown) report->format = ContainerFormat::RIFF_AVI;  // generic RIFF reported under AVI
  if (options.includeSampleTable) {
    for (TrackInfo& t : report->tracks) {
      std::vector<SampleInfo> samples;
      if (sampleTable(in, t.id, 0, options.maxSamplesPerTrack, &samples).ok()) t.samples = std::move(samples);
    }
  }
  return Status::Ok();
}

Status RiffParser::sampleTable(FileReader& in, uint32_t streamId, uint64_t firstIndex, uint64_t count, std::vector<SampleInfo>* out) const {
  if (!out) return Status::Error("null output");
  out->clear();
  const Impl& im = *impl_;
  if (!im.rep) return Status::Error("parse() not called");
  uint64_t last = count ? firstIndex + count : UINT64_MAX;
  if (im.isWave) {
    if (streamId != 0) return Status::Error("WAVE has a single stream (id 0)");
    if (firstIndex == 0 && im.hasData) {
      SampleInfo s;
      s.index = 0;
      s.offset = im.dataOffset;
      s.size = static_cast<uint32_t>(std::min<uint64_t>(im.dataActual, 0xFFFFFFFFu));
      s.dts = 0;
      s.cts = 0;
      s.duration = static_cast<uint32_t>(std::min<uint64_t>(im.rep->tracks.empty() ? 0 : im.rep->tracks[0].sampleCount, 0xFFFFFFFFu));
      s.sync = true;
      out->push_back(s);
    }
    return Status::Ok();
  }
  const StreamB* st = nullptr;
  for (const StreamB& sb : im.streams)
    if (sb.info.id == streamId) st = &sb;
  if (!st) return Status::Error(strf("stream %u not found", streamId));
  uint64_t idx = 0;
  int64_t dts = 0;
  auto emit = [&](uint64_t dataOffset, uint32_t size, bool key, uint32_t flags) {
    uint32_t dur = st->sampleSize ? static_cast<uint32_t>((uint64_t(size) / std::max<uint32_t>(1, st->sampleSize)) * st->scale) : st->scale;
    if (idx >= firstIndex && idx < last) {
      SampleInfo s;
      s.index = idx;
      s.offset = dataOffset;
      s.size = size;
      s.dts = dts;
      s.cts = dts;
      s.duration = dur;
      s.sync = key;
      s.flags = flags;
      out->push_back(s);
    }
    dts += dur;
    ++idx;
    return idx < last;
  };
  if (!st->odmlEntries.empty()) {
    for (const IndexEntry& ie : st->odmlEntries)
      if (!emit(ie.offset, ie.size, ie.key, ie.key ? 0x10 : 0)) break;
    return Status::Ok();
  }
  if (im.hasIdx1 && im.idx1Resolved) {
    for (const Idx1Entry& en : im.idx1) {
      std::string cid = fourcc(uint32_t((en.ckid & 0xFF) << 24 | (en.ckid & 0xFF00) << 8 | (en.ckid >> 8 & 0xFF00) | (en.ckid >> 24)));
      std::string sfx;
      if (streamIdOf(cid, &sfx) != int(streamId) || sfx == "ix") continue;
      uint64_t off = (im.idx1Relative ? im.moviOffset + 8 + en.offset : en.offset) + 8;
      if (!emit(off, en.length, (en.flags & 0x10) != 0, en.flags)) break;
    }
    return Status::Ok();
  }
  // fallback: scan movi
  if (im.moviOffset == UINT64_MAX) return Status::Error("no index and no movi list");
  uint64_t pos = im.moviDataStart + 4, end = im.moviEnd;
  while (pos + 8 <= end) {
    const uint8_t* p = in.view(pos, 8);
    if (!p) break;
    std::string id = fcc4(p, 8, 0);
    uint64_t size = rd32le(p + 4);
    uint64_t payload = pos + 8;
    if (id == "LIST") {
      pos = payload + 4;
      continue;
    }
    std::string sfx;
    int sid = streamIdOf(id, &sfx);
    if (sid == int(streamId) && sfx != "ix") {
      if (!emit(payload, static_cast<uint32_t>(std::min<uint64_t>(size, 0xFFFFFFFFu)), false, 0)) break;
    }
    pos = payload + size + (size & 1);
  }
  return Status::Ok();
}

}  // namespace mats::container
