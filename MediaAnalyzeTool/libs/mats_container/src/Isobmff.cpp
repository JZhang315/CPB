// ISOBMFF box walker and field decoders.
#include "IsobmffImpl.h"

#include <algorithm>
#include <cstring>

#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats::container {

namespace {

struct BoxNameEntry {
  const char* type;
  const char* name;
};
const BoxNameEntry kBoxNames[] = {
    {"ftyp", "File Type Box"}, {"styp", "Segment Type Box"}, {"moov", "Movie Box"}, {"mvhd", "Movie Header Box"},
    {"trak", "Track Box"}, {"tkhd", "Track Header Box"}, {"tref", "Track Reference Box"}, {"trgr", "Track Group Box"},
    {"edts", "Edit Box"}, {"elst", "Edit List Box"}, {"mdia", "Media Box"}, {"mdhd", "Media Header Box"},
    {"hdlr", "Handler Reference Box"}, {"minf", "Media Information Box"}, {"vmhd", "Video Media Header Box"},
    {"smhd", "Sound Media Header Box"}, {"hmhd", "Hint Media Header Box"}, {"nmhd", "Null Media Header Box"},
    {"sthd", "Subtitle Media Header Box"}, {"gmhd", "Base Media Header (QuickTime)"}, {"gmin", "Base Media Info (QuickTime)"},
    {"dinf", "Data Information Box"}, {"dref", "Data Reference Box"}, {"url ", "Data Entry URL Box"},
    {"urn ", "Data Entry URN Box"}, {"stbl", "Sample Table Box"}, {"stsd", "Sample Description Box"},
    {"stts", "Decoding Time to Sample Box"}, {"ctts", "Composition Time to Sample Box"}, {"cslg", "Composition to Decode Box"},
    {"stss", "Sync Sample Box"}, {"stsh", "Shadow Sync Sample Box"}, {"stsc", "Sample To Chunk Box"},
    {"stsz", "Sample Size Box"}, {"stz2", "Compact Sample Size Box"}, {"stco", "Chunk Offset Box"},
    {"co64", "Chunk Large Offset Box"}, {"sdtp", "Independent and Disposable Samples Box"}, {"stdp", "Degradation Priority Box"},
    {"padb", "Padding Bits Box"}, {"sbgp", "Sample to Group Box"}, {"sgpd", "Sample Group Description Box"},
    {"subs", "Sub-Sample Information Box"}, {"saiz", "Sample Auxiliary Information Sizes Box"},
    {"saio", "Sample Auxiliary Information Offsets Box"}, {"senc", "Sample Encryption Box"}, {"tenc", "Track Encryption Box"},
    {"sinf", "Protection Scheme Information Box"}, {"frma", "Original Format Box"}, {"schm", "Scheme Type Box"},
    {"schi", "Scheme Information Box"}, {"pssh", "Protection System Specific Header Box"}, {"mvex", "Movie Extends Box"},
    {"mehd", "Movie Extends Header Box"}, {"trex", "Track Extends Box"}, {"trep", "Track Extension Properties Box"},
    {"moof", "Movie Fragment Box"}, {"mfhd", "Movie Fragment Header Box"}, {"traf", "Track Fragment Box"},
    {"tfhd", "Track Fragment Header Box"}, {"tfdt", "Track Fragment Decode Time Box"}, {"trun", "Track Fragment Run Box"},
    {"mfra", "Movie Fragment Random Access Box"}, {"tfra", "Track Fragment Random Access Box"},
    {"mfro", "Movie Fragment Random Access Offset Box"}, {"sidx", "Segment Index Box"}, {"ssix", "Subsegment Index Box"},
    {"emsg", "Event Message Box"}, {"prft", "Producer Reference Time Box"}, {"mdat", "Media Data Box"},
    {"free", "Free Space Box"}, {"skip", "Free Space Box"}, {"wide", "Wide Box (QuickTime)"}, {"udta", "User Data Box"},
    {"meta", "Metadata Box"}, {"ilst", "Metadata Item List (iTunes)"}, {"keys", "Metadata Item Keys"},
    {"data", "Metadata Value"}, {"mean", "Metadata Mean (reverse DNS)"}, {"name", "Metadata Name"},
    {"uuid", "UUID Box"}, {"avcC", "AVC Configuration Box"}, {"hvcC", "HEVC Configuration Box"},
    {"av1C", "AV1 Codec Configuration Box"}, {"vpcC", "VP Codec Configuration Box"}, {"esds", "Elementary Stream Descriptor Box"},
    {"dOps", "Opus Specific Box"}, {"dac3", "AC-3 Specific Box"}, {"dec3", "E-AC-3 Specific Box"}, {"dfLa", "FLAC Specific Box"},
    {"colr", "Colour Information Box"}, {"pasp", "Pixel Aspect Ratio Box"}, {"clap", "Clean Aperture Box"},
    {"fiel", "Field Handling Box"}, {"btrt", "Bit Rate Box"}, {"wave", "Sound Decompression Parameters (QuickTime)"},
    {"chan", "Audio Channel Layout (QuickTime)"}, {"chnl", "Channel Layout Box"}, {"iods", "Object Descriptor Box"},
    {"tapt", "Track Aperture Mode Dimensions (QuickTime)"}, {"clef", "Clean Aperture Dimensions"}, {"prof", "Production Aperture Dimensions"},
    {"enof", "Encoded Pixels Dimensions"}, {"pnot", "Preview Box (QuickTime)"}, {"load", "Track Load Settings"},
    {"ID32", "ID3v2 Box"}, {"chpl", "Chapter List (Nero)"}, {"elng", "Extended Language Box"}, {"kind", "Track Kind Box"},
    {"tx3g", "Timed Text Sample Entry"}, {"ftab", "Font Table"}, {"vttC", "WebVTT Configuration Box"}, {"vlab", "WebVTT Source Label"},
    {"xml ", "XML Box"}, {"bxml", "Binary XML Box"}, {"iloc", "Item Location Box"}, {"iinf", "Item Information Box"},
    {"pitm", "Primary Item Box"}, {"tsel", "Track Selection Box"}, {"ludt", "Loudness Box"}, {"tlou", "Track Loudness Info"},
    {"alou", "Album Loudness Info"}, {"sv3d", "Spherical Video Box"}, {"st3d", "Stereoscopic 3D Box"}, {"SmDm", "Mastering Display Metadata"},
    {"CoLL", "Content Light Level"}, {"mdcv", "Mastering Display Colour Volume"}, {"clli", "Content Light Level Info"},
    {"dvcC", "Dolby Vision Configuration"}, {"dvvC", "Dolby Vision Configuration"}, {"hvcE", "HEVC Enhancement Config"},
    {"lhvC", "L-HEVC Configuration"}, {"sbtl", "Subtitle Sample Entry"}, {"stpp", "XML Subtitle Sample Entry"},
    {"wvtt", "WebVTT Sample Entry"}, {"mp4s", "MPEG-4 Systems Sample Entry"}, {"rtp ", "RTP Hint Sample Entry"},
    {"tmcd", "Timecode Sample Entry"}, {"text", "Text Sample Entry (QuickTime)"}, {"gpmd", "GoPro Metadata"},
    {"leva", "Level Assignment Box"}, {"sgpd", "Sample Group Description Box"}, {"strk", "Sub Track Box"},
    {"glbl", "Global Headers (FFmpeg)"}, {"SDLN", "Sound Description (QuickTime)"}, {"hnti", "Hint Info"},
    {"ipro", "Item Protection Box"}, {"dmix", "Downmix Instructions"},
};

const char* kContainers[] = {"moov", "trak", "edts", "mdia", "minf", "dinf", "stbl", "mvex", "moof", "traf", "mfra",
                             "udta", "ilst", "sinf", "schi", "tref", "trgr", "wave", "gmhd", "tapt", "strk", "hnti",
                             "ipro", "ludt", "sv3d", "---"};

const char* kFullBoxes[] = {"mvhd", "tkhd", "mdhd", "hdlr", "vmhd", "smhd", "hmhd", "nmhd", "sthd", "elst", "dref", "url ",
                            "urn ", "stsd", "stts", "ctts", "stss", "stsc", "stsz", "stz2", "stco", "co64", "sdtp", "sbgp",
                            "sgpd", "subs", "saiz", "saio", "senc", "tenc", "schm", "mehd", "trex", "mfhd", "tfhd", "tfdt",
                            "trun", "tfra", "mfro", "sidx", "ssix", "emsg", "prft", "pssh", "esds", "vpcC", "dfLa", "iods",
                            "cslg", "stsh", "stdp", "padb", "kind", "xml ", "bxml", "iloc", "iinf", "pitm", "ipro", "tsel",
                            "chnl", "tlou", "alou", "elng", "trep", "leva", "ID32", "chpl", "mehd", "gmin", "data", "keys",
                            "stpp", "---"};

bool inList(const char* const* list, const std::string& t) {
  for (int i = 0; std::strcmp(list[i], "---") != 0; ++i)
    if (t == list[i]) return true;
  return false;
}

bool plausibleType(uint32_t type) {
  for (int i = 0; i < 4; ++i) {
    unsigned char c = static_cast<unsigned char>((type >> (8 * (3 - i))) & 0xFF);
    if (c < 0x20 && !(i == 0 && c == 0xA9)) return false;  // (c) 0xA9 handled below
    if (c == 0x7F) return false;
  }
  return true;
}

std::string readFixedString(const uint8_t* d, size_t n, size_t off, size_t len) {
  if (off >= n) return "";
  size_t avail = std::min(len, n - off);
  std::string s(reinterpret_cast<const char*>(d + off), avail);
  size_t z = s.find('\0');
  if (z != std::string::npos) s.resize(z);
  return s;
}

std::string readCString(const uint8_t* d, size_t n, size_t& pos) {
  std::string s;
  while (pos < n && d[pos] != 0) s.push_back(static_cast<char>(d[pos++]));
  if (pos < n) ++pos;  // terminator
  return s;
}

bool isPrintable(const std::string& s) {
  for (unsigned char c : s)
    if (c < 0x20 && c != '\n' && c != '\r' && c != '\t') return false;
  return true;
}

Json matrixJson(const uint8_t* d) {
  Json m = Json::array();
  for (int i = 0; i < 9; ++i) {
    uint32_t v = rd32(d + 4 * i);
    // 16.16 except the last column (2.30)
    if (i == 2 || i == 5 || i == 8) m.push_back(double(static_cast<int32_t>(v)) / 1073741824.0);
    else m.push_back(double(static_cast<int32_t>(v)) / 65536.0);
  }
  return m;
}

Json brandList(const uint8_t* d, size_t n, size_t off, std::vector<std::string>* out) {
  Json arr = Json::array();
  for (size_t p = off; p + 4 <= n; p += 4) {
    std::string b(reinterpret_cast<const char*>(d + p), 4);
    arr.push_back(b);
    if (out) out->push_back(b);
  }
  return arr;
}

const char* brandName(const std::string& b) {
  static const BoxNameEntry kB[] = {
      {"isom", "ISO Base Media v1"}, {"iso2", "ISO Base Media v2"}, {"iso3", "ISO Base Media v3"}, {"iso4", "ISO Base Media v4"},
      {"iso5", "ISO Base Media v5"}, {"iso6", "ISO Base Media v6"}, {"iso7", "ISO Base Media v7"}, {"iso8", "ISO Base Media v8"},
      {"iso9", "ISO Base Media v9"}, {"isoa", "ISO Base Media v10"}, {"isob", "ISO Base Media v11"}, {"isoc", "ISO Base Media v12"},
      {"avc1", "AVC extensions"}, {"mp41", "MP4 v1"}, {"mp42", "MP4 v2"}, {"mp71", "MPEG-7 metadata"}, {"qt  ", "QuickTime"},
      {"M4A ", "iTunes Audio"}, {"M4V ", "iTunes Video"}, {"M4P ", "iTunes Protected Audio"}, {"M4B ", "iTunes Audiobook"},
      {"3gp4", "3GPP release 4"}, {"3gp5", "3GPP release 5"}, {"3gp6", "3GPP release 6"}, {"3gp7", "3GPP release 7"},
      {"3gp8", "3GPP release 8"}, {"3gp9", "3GPP release 9"}, {"3g2a", "3GPP2"}, {"3g2b", "3GPP2 rev B"}, {"3g2c", "3GPP2 rev C"},
      {"dash", "DASH"}, {"msdh", "DASH media segment"}, {"msix", "DASH indexed media segment"}, {"sims", "DASH sub-indexed media segment"},
      {"lmsg", "DASH last media segment"}, {"risx", "DASH representation index segment"}, {"cmfc", "CMAF track"}, {"cmf2", "CMAF structural (2018)"},
      {"cmfs", "CMAF segment"}, {"cmff", "CMAF fragment"}, {"cmfl", "CMAF chunk"}, {"cfhd", "CMAF HD"}, {"cfsd", "CMAF SD"},
      {"chdf", "CMAF HDR"}, {"caaa", "CMAF AAC"}, {"caac", "CMAF AAC LC"}, {"hlsf", "HLS fMP4"}, {"piff", "PIFF"}, {"ccff", "UltraViolet CFF"},
      {"MSNV", "Sony PSP"}, {"f4v ", "Adobe F4V"}, {"heic", "HEIF image"}, {"heix", "HEIF image"}, {"mif1", "HEIF"}, {"msf1", "HEIF sequence"},
      {"avif", "AVIF"}, {"avis", "AVIF sequence"}, {"dby1", "Dolby"}, {"XAVC", "Sony XAVC"}, {"mmp4", "Mobile MP4"}, {"iso1", "ISO Base Media"},
      {"---", ""}};
  for (int i = 0; std::strcmp(kB[i].type, "---") != 0; ++i)
    if (b == kB[i].type) return kB[i].name;
  return nullptr;
}

const char* uuidName(const uint8_t* u, std::string* key) {
  static const struct {
    const char* hex;
    const char* name;
    const char* key;
  } kU[] = {
      {"6D1D9B0542D544E680E2141DAFF757B2", "PIFF Track Fragment Extended Header (tfxd)", "tfxd"},
      {"D4807EF2CA3946958E5426CB9E46A79F", "PIFF Track Fragment Reference (tfrf)", "tfrf"},
      {"A2394F525A9B4F14A2446C427C648DF4", "PIFF Sample Encryption", "piff_senc"},
      {"8974DBCE7BE74C5184F97148F9882554", "PIFF Track Encryption", "piff_tenc"},
      {"D08A4F1810F34A82B6C832D8ABA183D3", "PIFF Protection System Specific Header", "piff_pssh"},
      {"BE7ACFCB97A942E89C71999491E3AFAC", "XMP Metadata", "xmp"},
      {"5A6C1F6DB9A94A3DA8A8C3B02F2E7F0B", "Sony XAVC", "xavc"},
      {"FFCC8263F8554A938814587A02521FDD", "SPF Smooth Streaming", "spf"},
      {"B7A6C18C9D814CCBB99B16AFEE3DBDB5", "Manifest Information", "manifest"},
      {"ADB42B9A5B5B4A709B7A5D53F2EB4DF6", "DVB Content Protection", "dvbcp"},
  };
  std::string h = toHex(u, 16, true, "");
  for (const auto& e : kU)
    if (h == e.hex) {
      *key = e.key;
      return e.name;
    }
  return nullptr;
}

const char* psshSystemName(const uint8_t* u) {
  std::string h = toHex(u, 16, true, "");
  if (h == "EDEF8BA979D64ACEA3C827DCD51D21ED") return "Widevine";
  if (h == "9A04F07998404286AB92E65BE0885F95") return "PlayReady";
  if (h == "94CE86FB07FF4F43ADB893D2FA968CA2") return "FairPlay";
  if (h == "1077EFECC0B24D02ACE33C1E52E2FB4B") return "Common PSSH (cenc)";
  if (h == "E2719D58A985B3C9781AB030AF78D30E") return "ClearKey";
  if (h == "ADB41C242DBF4A6D958B4457C0D27B95") return "Nagra";
  if (h == "F239E769EFA348509C16A903C6932EFB") return "Adobe Primetime";
  if (h == "5E629AF538DA4063897797FFBD9902D4") return "Marlin";
  if (h == "3D5E6D359B9A41E8B843DD3C6E72C42C") return "Wiseplay";
  return "unknown";
}

const char* ilstTagKey(const std::string& t) {
  static const BoxNameEntry kT[] = {
      {"\xA9" "nam", "title"}, {"\xA9" "ART", "artist"}, {"\xA9" "alb", "album"}, {"\xA9" "day", "date"}, {"\xA9" "too", "encoder"},
      {"\xA9" "cmt", "comment"}, {"\xA9" "gen", "genre"}, {"gnre", "genre"}, {"desc", "description"}, {"cprt", "copyright"},
      {"trkn", "track"}, {"disk", "disc"}, {"covr", "cover"}, {"\xA9" "wrt", "composer"}, {"\xA9" "lyr", "lyrics"},
      {"\xA9" "grp", "grouping"}, {"aART", "album_artist"}, {"tvsh", "show"}, {"tven", "episode_id"}, {"tvsn", "season"},
      {"tves", "episode"}, {"\xA9" "swr", "software"}, {"\xA9" "xyz", "location"}, {"\xA9" "mak", "make"}, {"\xA9" "mod", "model"},
      {"\xA9" "enc", "encoded_by"}, {"ldes", "long_description"}, {"keyw", "keywords"}, {"purl", "podcast_url"},
      {"catg", "category"}, {"stik", "media_type"}, {"rtng", "rating"}, {"cpil", "compilation"}, {"pgap", "gapless"},
      {"tmpo", "tempo"}, {"hdvd", "hd_video"}, {"sonm", "sort_name"}, {"soar", "sort_artist"}, {"soal", "sort_album"},
      {"\xA9" "inf", "information"}, {"\xA9" "req", "requirements"}, {"\xA9" "cpy", "copyright"}, {"\xA9" "prd", "producer"},
      {"\xA9" "dir", "director"}, {"\xA9" "fmt", "format"}, {"\xA9" "src", "source"}, {"\xA9" "des", "description"}, {"---", ""}};
  for (int i = 0; std::strcmp(kT[i].type, "---") != 0; ++i)
    if (t == kT[i].type) return kT[i].name;
  return nullptr;
}

const char* handlerName(const std::string& h) {
  if (h == "vide") return "video";
  if (h == "soun") return "audio";
  if (h == "hint") return "hint";
  if (h == "meta") return "metadata";
  if (h == "subt" || h == "sbtl" || h == "clcp") return "subtitle";
  if (h == "text") return "text";
  if (h == "auxv") return "auxiliary video";
  if (h == "tmcd") return "timecode";
  if (h == "mdir") return "iTunes metadata";
  if (h == "mdta") return "QuickTime metadata";
  return "";
}

StreamDescriptor::Kind kindFromHandler(const std::string& h) {
  if (h == "vide" || h == "auxv") return StreamDescriptor::Kind::Video;
  if (h == "soun") return StreamDescriptor::Kind::Audio;
  if (h == "subt" || h == "sbtl" || h == "text" || h == "clcp") return StreamDescriptor::Kind::Subtitle;
  if (h == "meta" || h == "hint" || h == "tmcd") return StreamDescriptor::Kind::Data;
  return StreamDescriptor::Kind::Unknown;
}

Json tableNote(uint32_t count, uint32_t shown) {
  Json j = Json::object();
  j["entries"] = static_cast<long long>(count);
  j["shown"] = static_cast<long long>(shown);
  return j;
}

}  // namespace

// ------------------------------------------------------------------ public helpers
const char* isobmffBoxName(const std::string& type) {
  for (const auto& e : kBoxNames)
    if (type == e.type) return e.name;
  return "";
}

bool isobmffIsContainer(const std::string& type) { return inList(kContainers, type); }

bool readBoxHeader(FileReader& in, uint64_t pos, uint64_t end, BoxHeader* out) {
  if (!out || end < pos || end - pos < 8) return false;
  const uint8_t* p = in.view(pos, 8);
  if (!p) return false;
  out->offset = pos;
  uint32_t size32 = rd32(p);
  out->type = rd32(p + 4);
  out->typeStr = fourcc(out->type);
  // (c) prefixed iTunes atoms
  if (((out->type >> 24) & 0xFF) == 0xA9) out->typeStr[0] = static_cast<char>(0xA9);
  out->headerSize = 8;
  out->largeSize = false;
  out->sizeToEnd = false;
  if (size32 == 1) {
    if (end - pos < 16) {
      out->size = 1;  // signal: declared largesize but no room
      out->headerSize = 16;
      return true;
    }
    const uint8_t* q = in.view(pos, 16);
    if (!q) return false;
    out->size = rd64(q + 8);
    out->headerSize = 16;
    out->largeSize = true;
  } else if (size32 == 0) {
    out->sizeToEnd = true;
    out->size = 0;
  } else {
    out->size = size32;
  }
  if (out->type == 0x75756964 /* uuid */) {
    if (end - pos >= out->headerSize + 16) {
      const uint8_t* q = in.view(pos, static_cast<size_t>(out->headerSize + 16));
      if (q) std::memcpy(out->uuid, q + out->headerSize, 16);
    }
    out->headerSize += 16;
  }
  if (!plausibleType(out->type)) return out->size >= 8 || out->sizeToEnd;  // lenient: still a box structurally
  return true;
}

// ------------------------------------------------------------------ Impl: infrastructure
void IsobmffParser::Impl::finding(Severity sev, const std::string& code, const std::string& message, uint64_t offset,
                                  Json details, int maxPerCode) {
  int& n = findingCount[code];
  ++n;
  if (n > maxPerCode) return;
  Event e;
  e.category = "Container";
  e.code = code;
  e.severity = sev;
  e.message = message;
  e.source = rep->path;
  if (offset != UINT64_MAX) e.byteOffset = static_cast<int64_t>(offset);
  e.details = std::move(details);
  rep->findings.push_back(std::move(e));
}

void IsobmffParser::Impl::addChild(Node* parent, Node&& child) {
  ++boxCount;
  if (!parent) return;
  if (nodeCount >= opt.maxTreeNodes) {
    if (parent->note.find("children elided") == std::string::npos) parent->note += " [children elided: node cap]";
    return;
  }
  ++nodeCount;
  parent->children.push_back(std::move(child));
}

bool IsobmffParser::Impl::readPayload(const BoxHeader& h, uint64_t boxEnd, std::vector<uint8_t>* buf, size_t maxBytes) {
  uint64_t start = h.offset + h.headerSize;
  if (boxEnd <= start) {
    buf->clear();
    return true;
  }
  uint64_t len = boxEnd - start;
  uint64_t cap = maxBytes ? maxBytes : opt.maxBoxReadBytes;
  if (len > cap) len = cap;
  if (!in->contains(start, len)) {
    // clamp to file
    if (start >= fileSize) {
      buf->clear();
      return false;
    }
    len = fileSize - start;
  }
  return in->readVector(start, static_cast<size_t>(len), buf);
}

// ------------------------------------------------------------------ walker
void IsobmffParser::Impl::walk(uint64_t start, uint64_t end, int depth, Node* parent, const std::string& parentType) {
  if (depth > opt.maxTreeDepth) {
    if (parent) parent->note += " [max depth reached]";
    finding(Severity::Warning, "max_depth_reached", "box nesting deeper than " + std::to_string(opt.maxTreeDepth), start);
    return;
  }
  uint64_t pos = start;
  while (pos < end) {
    if (end - pos < 8) {
      if (parent && parentType != "root") parent->note += strf(" [%llu trailing bytes]", static_cast<unsigned long long>(end - pos));
      else if (parentType == "root") {
        finding(Severity::Warning, "box_size_overrun", strf("%llu trailing bytes at end of file are not a complete box", static_cast<unsigned long long>(end - pos)), pos);
        rep->truncated = true;
      }
      break;
    }
    BoxHeader h;
    if (!readBoxHeader(*in, pos, end, &h)) {
      finding(Severity::Error, "box_size_overrun", "cannot read box header", pos);
      if (parent) parent->truncated = true;
      rep->truncated = true;
      break;
    }
    if (h.sizeToEnd) h.size = end - pos;
    Node node;
    node.type = h.typeStr;
    node.name = isobmffBoxName(h.typeStr);
    node.offset = pos;
    node.headerSize = h.headerSize;
    if (h.size < h.headerSize) {
      node.size = end - pos;
      node.truncated = true;
      node.note = strf("declared size %llu smaller than header (%llu)", static_cast<unsigned long long>(h.size), static_cast<unsigned long long>(h.headerSize));
      finding(Severity::Error, "box_size_too_small", strf("box '%s' at %llu: %s", h.typeStr.c_str(), static_cast<unsigned long long>(pos), node.note.c_str()), pos);
      addChild(parent, std::move(node));
      if (parent) parent->truncated = true;
      break;
    }
    bool overrun = h.size > end - pos;
    uint64_t boxEnd = overrun ? end : pos + h.size;
    node.size = boxEnd - pos;
    if (overrun) {
      node.truncated = true;
      node.note = strf("declared size %llu exceeds %s (%llu bytes available)", static_cast<unsigned long long>(h.size),
                       parentType == "root" ? "file" : "parent", static_cast<unsigned long long>(end - pos));
      Json det = Json::object();
      det["box"] = h.typeStr;
      det["declaredSize"] = static_cast<unsigned long long>(h.size);
      det["available"] = static_cast<unsigned long long>(end - pos);
      finding(parentType == "root" && h.typeStr == "mdat" ? Severity::Warning : Severity::Error, "box_size_overrun",
              strf("box '%s' at %llu: %s", h.typeStr.c_str(), static_cast<unsigned long long>(pos), node.note.c_str()), pos, det);
      if (parentType == "root") rep->truncated = true;
    }
    parseBox(h, boxEnd, depth, &node, parent, parentType);
    addChild(parent, std::move(node));
    pos = boxEnd;
    if (overrun) break;
  }
}

// Decodes one box: fields + children. `node` is never null here (may be a scratch node when the tree is capped).
void IsobmffParser::Impl::parseBox(const BoxHeader& h, uint64_t boxEnd, int depth, Node* node, Node* parentNode,
                                   const std::string& parentType) {
  const std::string& t = h.typeStr;
  const uint64_t payloadStart = h.offset + h.headerSize;
  const uint64_t payloadLen = boxEnd > payloadStart ? boxEnd - payloadStart : 0;
  Json& f = node->fields;
  std::vector<uint8_t> buf;
  TrackBuild* trk = (curTrack >= 0 && curTrack < int(tracks.size())) ? &tracks[size_t(curTrack)] : nullptr;
  FragBuild* frag = (curFrag >= 0 && curFrag < int(frags.size())) ? &frags[size_t(curFrag)] : nullptr;
  TrafBuild* traf = (frag && curTraf >= 0 && curTraf < int(frag->trafs.size())) ? &frag->trafs[size_t(curTraf)] : nullptr;

  auto fullBox = [&](const std::vector<uint8_t>& b, int* version, uint32_t* flags) -> bool {
    if (b.size() < 4) return false;
    *version = b[0];
    *flags = rd24(b.data() + 1);
    f["version"] = *version;
    f["flags"] = strf("0x%06X", *flags);
    return true;
  };
  auto u32 = [&](const std::vector<uint8_t>& b, size_t off) -> uint32_t { return off + 4 <= b.size() ? rd32(b.data() + off) : 0; };
  auto u16 = [&](const std::vector<uint8_t>& b, size_t off) -> uint32_t { return off + 2 <= b.size() ? rd16(b.data() + off) : 0; };
  auto u64 = [&](const std::vector<uint8_t>& b, size_t off) -> uint64_t { return off + 8 <= b.size() ? rd64(b.data() + off) : 0; };
  auto children = [&](uint64_t from, const std::string& type) {
    bool elideTree = false;
    if (type == "moof") {
      if (++fragmentTreeCount > opt.maxTreeFragments) elideTree = true;
    }
    if (elideTree) {
      Node scratch;
      walk(from, boxEnd, depth + 1, &scratch, type);
      node->note = "children elided (fragment tree cap)";
    } else {
      walk(from, boxEnd, depth + 1, node, type);
    }
  };

  // ---- payload-only boxes
  if (t == "mdat") {
    ++mdatCount;
    mdatBytes += payloadLen;
    if (firstMdatOffset == UINT64_MAX) firstMdatOffset = h.offset;
    f["payloadOffset"] = static_cast<unsigned long long>(payloadStart);
    f["payloadSize"] = static_cast<unsigned long long>(payloadLen);
    node->note = "payload elided";
    if (lastMoofForMdat >= 0 && lastMoofForMdat < int(frags.size()) && frags[size_t(lastMoofForMdat)].mdatOffset == 0) {
      frags[size_t(lastMoofForMdat)].mdatOffset = h.offset;
      frags[size_t(lastMoofForMdat)].mdatSize = node->size;
    }
    return;
  }
  if (t == "free" || t == "skip" || t == "wide") {
    f["size"] = static_cast<unsigned long long>(payloadLen);
    if (payloadLen > 0 && payloadLen <= 64) {
      readPayload(h, boxEnd, &buf, 64);
      std::string s(reinterpret_cast<const char*>(buf.data()), buf.size());
      if (isPrintable(s) && !s.empty()) f["text"] = s;
    }
    return;
  }

  // ---- containers (plain)
  if (t == "moov") {
    hasMoov = true;
    moovOffset = h.offset;
    children(payloadStart, t);
    return;
  }
  if (t == "trak") {
    TrackBuild tb;
    tb.info.index = int(tracks.size());
    tracks.push_back(std::move(tb));
    curTrack = int(tracks.size()) - 1;
    children(payloadStart, t);
    curTrack = -1;
    return;
  }
  if (t == "moof") {
    if (!opt.parseFragments) {
      node->note = "fragment parsing disabled";
      return;
    }
    FragBuild fb;
    fb.moofOffset = h.offset;
    fb.moofSize = node->size;
    fb.hasStyp = pendingStyp;
    pendingStyp = false;
    frags.push_back(std::move(fb));
    curFrag = int(frags.size()) - 1;
    children(payloadStart, t);
    lastMoofForMdat = curFrag;
    curFrag = -1;
    return;
  }
  if (t == "traf") {
    if (frag) {
      TrafBuild tf;
      frag->trafs.push_back(tf);
      curTraf = int(frag->trafs.size()) - 1;
      TrafBuild& cur = frag->trafs.back();
      // implicit base: moof offset for the first traf, end of previous traf data otherwise (resolved in tfhd)
      cur.base = curTraf == 0 ? frag->moofOffset : frag->trafs[size_t(curTraf) - 1].dataEnd;
      cur.dataEnd = cur.base;
    }
    children(payloadStart, t);
    curTraf = -1;
    return;
  }
  if (t == "mvex") {
    hasMvex = true;
    children(payloadStart, t);
    return;
  }
  if (t == "mdia") { if (trk) trk->hasMdia = true; children(payloadStart, t); return; }
  if (t == "minf") { if (trk) trk->hasMinf = true; children(payloadStart, t); return; }
  if (t == "stbl") { if (trk) trk->hasStbl = true; children(payloadStart, t); return; }
  if (t == "edts") { if (trk) trk->hasEdts = true; children(payloadStart, t); return; }
  if (t == "udta") { children(payloadStart, t); return; }
  if (t == "meta") {
    // ISOBMFF meta is a FullBox; QuickTime meta (in udta) is not. Detect via the 'hdlr' child position.
    const uint8_t* p = in->view(payloadStart, 12);
    bool full = true;
    if (p && std::memcmp(p + 4, "hdlr", 4) == 0) full = false;
    if (full) {
      f["version"] = p ? int(p[0]) : 0;
      f["flags"] = p ? strf("0x%06X", rd24(p + 1)) : "0";
      f["fullBox"] = true;
      children(payloadStart + 4, t);
    } else {
      f["fullBox"] = false;
      children(payloadStart, t);
    }
    return;
  }
  if (t == "ilst") {
    // children are metadata items; decode each with its data children
    uint64_t pos = payloadStart;
    int depthItem = depth + 1;
    while (pos + 8 <= boxEnd) {
      BoxHeader ih;
      if (!readBoxHeader(*in, pos, boxEnd, &ih)) break;
      if (ih.sizeToEnd) ih.size = boxEnd - pos;
      if (ih.size < ih.headerSize) {
        finding(Severity::Error, "box_size_too_small", "ilst item with invalid size", pos);
        break;
      }
      uint64_t ie = std::min(boxEnd, pos + ih.size);
      Node item;
      item.offset = pos;
      item.size = ie - pos;
      item.headerSize = ih.headerSize;
      item.type = ih.typeStr;
      decodeIlstItem(ih, ie, depthItem, &item);
      addChild(node, std::move(item));
      pos = ie;
    }
    return;
  }
  if (t == "sinf" || t == "schi" || t == "tref" || t == "trgr" || t == "gmhd" || t == "tapt" || t == "strk" ||
      t == "hnti" || t == "ipro" || t == "ludt" || t == "sv3d" || t == "dinf" || t == "mfra") {
    if (t == "sinf" && trk) trk->info.encrypted = true;
    children(payloadStart, t);
    return;
  }
  if (t == "wave") {
    // QuickTime: children boxes, last one is a terminator (size 8, type 0)
    uint64_t pos = payloadStart;
    while (pos + 8 <= boxEnd) {
      const uint8_t* p = in->view(pos, 8);
      if (!p) break;
      if (rd32(p + 4) == 0) {
        Node term;
        term.type = "(terminator)";
        term.offset = pos;
        term.size = 8;
        term.headerSize = 8;
        addChild(node, std::move(term));
        break;
      }
      BoxHeader ch;
      if (!readBoxHeader(*in, pos, boxEnd, &ch)) break;
      if (ch.sizeToEnd) ch.size = boxEnd - pos;
      if (ch.size < ch.headerSize) break;
      uint64_t ce = std::min(boxEnd, pos + ch.size);
      Node cn;
      cn.type = ch.typeStr;
      cn.name = isobmffBoxName(ch.typeStr);
      cn.offset = pos;
      cn.size = ce - pos;
      cn.headerSize = ch.headerSize;
      parseBox(ch, ce, depth + 1, &cn, node, t);
      addChild(node, std::move(cn));
      pos = ce;
    }
    return;
  }

  // ---- read payload for leaf boxes (bounded)
  size_t cap = 0;
  if (t == "uuid" || t == "xml " || t == "ID32" || t == "pssh" || t == "senc" || t == "emsg" || t == "sdtp" ||
      t == "saiz" || t == "saio" || t == "subs" || t == "glbl" || t == "covr" || t == "data")
    cap = 1 << 20;  // 1 MiB preview cap
  if (!readPayload(h, boxEnd, &buf, cap)) {
    node->truncated = true;
    node->note += " [payload unreadable]";
    return;
  }
  const uint8_t* d = buf.data();
  const size_t n = buf.size();
  int version = 0;
  uint32_t flags = 0;
  const bool isFull = inList(kFullBoxes, t);
  size_t p = 0;
  if (isFull) {
    if (!fullBox(buf, &version, &flags)) {
      node->truncated = true;
      node->note += " [FullBox header missing]";
      finding(Severity::Error, "box_size_too_small", "FullBox '" + t + "' shorter than 4 bytes", h.offset);
      return;
    }
    p = 4;
  }
  const uint32_t showMax = opt.maxTableEntriesInTree;

  // ---------------------------------------------------------------- file level
  if (t == "ftyp" || t == "styp") {
    if (n < 8) {
      node->truncated = true;
      return;
    }
    std::string major(reinterpret_cast<const char*>(d), 4);
    f["major_brand"] = major;
    const char* bn = brandName(major);
    if (bn) f["major_brand_name"] = bn;
    f["minor_version"] = static_cast<long long>(rd32(d + 4));
    std::vector<std::string> compat;
    f["compatible_brands"] = brandList(d, n, 8, &compat);
    Json names = Json::array();
    for (const std::string& b : compat) {
      const char* cn = brandName(b);
      names.push_back(cn ? cn : "unknown");
      brands.insert(b);
      if (b == "cmfc" || b == "cmf2" || b == "cmfs" || b == "cmff" || b == "cmfl") isCmaf = true;
    }
    f["compatible_brand_names"] = names;
    brands.insert(major);
    if (t == "ftyp") {
      hasFtyp = true;
      if (rep->brand.empty()) {
        rep->brand = major;
        rep->compatibleBrands = compat;
      }
      if (!bn) {
        Json det = Json::object();
        det["brand"] = major;
        finding(Severity::Info, "brand_unsupported", "unknown major brand '" + major + "'", h.offset, det);
      }
    } else {
      pendingStyp = true;
    }
    return;
  }
  if (t == "mvhd") {
    hasMvhd = true;
    uint64_t creation, modification, duration;
    uint32_t timescale;
    if (version == 1) {
      creation = u64(buf, p); modification = u64(buf, p + 8); timescale = u32(buf, p + 16); duration = u64(buf, p + 20); p += 28;
    } else {
      creation = u32(buf, p); modification = u32(buf, p + 4); timescale = u32(buf, p + 8); duration = u32(buf, p + 12); p += 16;
    }
    f["creation_time"] = static_cast<unsigned long long>(creation);
    f["creation_time_iso"] = mp4TimeToIso(creation);
    f["modification_time"] = static_cast<unsigned long long>(modification);
    f["modification_time_iso"] = mp4TimeToIso(modification);
    f["timescale"] = timescale;
    f["duration"] = static_cast<unsigned long long>(duration);
    f["duration_sec"] = timescale ? double(duration) / timescale : 0.0;
    f["rate"] = fixed1616(u32(buf, p));
    f["volume"] = fixed88(static_cast<uint16_t>(u16(buf, p + 4)));
    if (p + 16 + 36 <= n) f["matrix"] = matrixJson(d + p + 16);
    f["next_track_ID"] = static_cast<long long>(u32(buf, p + 16 + 36 + 24));
    movieTimescale = timescale;
    movieDuration = duration;
    creationTime = mp4TimeToIso(creation);
    if (timescale == 0) finding(Severity::Error, "timescale_invalid", "mvhd timescale is 0", h.offset);
    return;
  }
  if (t == "tkhd") {
    uint64_t creation, modification, duration;
    uint32_t trackId;
    if (version == 1) {
      creation = u64(buf, p); modification = u64(buf, p + 8); trackId = u32(buf, p + 16); duration = u64(buf, p + 24); p += 32;
    } else {
      creation = u32(buf, p); modification = u32(buf, p + 4); trackId = u32(buf, p + 8); duration = u32(buf, p + 16); p += 20;
    }
    f["flag_track_enabled"] = (flags & 1) != 0;
    f["flag_track_in_movie"] = (flags & 2) != 0;
    f["flag_track_in_preview"] = (flags & 4) != 0;
    f["flag_track_size_is_aspect_ratio"] = (flags & 8) != 0;
    f["creation_time_iso"] = mp4TimeToIso(creation);
    f["modification_time_iso"] = mp4TimeToIso(modification);
    f["track_ID"] = trackId;
    f["duration"] = static_cast<unsigned long long>(duration);
    f["duration_sec"] = movieTimescale ? double(duration) / movieTimescale : 0.0;
    p += 8;  // reserved
    f["layer"] = int(static_cast<int16_t>(u16(buf, p)));
    f["alternate_group"] = int(u16(buf, p + 2));
    f["volume"] = fixed88(static_cast<uint16_t>(u16(buf, p + 4)));
    p += 8;
    if (p + 36 <= n) f["matrix"] = matrixJson(d + p);
    p += 36;
    double w = fixed1616(u32(buf, p)), hh = fixed1616(u32(buf, p + 4));
    f["width"] = w;
    f["height"] = hh;
    if (trk) {
      trk->hasTkhd = true;
      trk->info.id = trackId;
      trk->tkhdDuration = duration;
      trk->tkhdFlags = flags;
      trk->info.isEnabled = (flags & 1) != 0;
      trk->info.extra["tkhd_width"] = w;
      trk->info.extra["tkhd_height"] = hh;
      trk->info.extra["layer"] = int(static_cast<int16_t>(u16(buf, p - 44)));
      trk->info.extra["alternate_group"] = int(u16(buf, p - 42));
    }
    return;
  }
  if (t == "elst") {
    uint32_t count = u32(buf, p);
    p += 4;
    f["entry_count"] = static_cast<long long>(count);
    Json arr = Json::array();
    for (uint32_t i = 0; i < count; ++i) {
      EditEntry e;
      if (version == 1) {
        if (p + 20 > n) break;
        e.segmentDuration = u64(buf, p);
        e.mediaTime = static_cast<int64_t>(u64(buf, p + 8));
        p += 16;
      } else {
        if (p + 12 > n) break;
        e.segmentDuration = u32(buf, p);
        e.mediaTime = static_cast<int32_t>(u32(buf, p + 4));
        p += 8;
      }
      e.rate = double(static_cast<int16_t>(u16(buf, p))) + double(u16(buf, p + 2)) / 65536.0;
      p += 4;
      if (i < showMax) {
        Json ej = Json::object();
        ej["segment_duration"] = static_cast<unsigned long long>(e.segmentDuration);
        ej["segment_duration_sec"] = movieTimescale ? double(e.segmentDuration) / movieTimescale : 0.0;
        ej["media_time"] = static_cast<long long>(e.mediaTime);
        ej["media_rate"] = e.rate;
        ej["empty_edit"] = e.mediaTime == -1;
        arr.push_back(ej);
      }
      if (trk) trk->edits.push_back(e);
    }
    f["entries"] = arr;
    if (trk) trk->info.hasEditList = true;
    return;
  }
  if (t == "mdhd") {
    uint64_t creation, modification, duration;
    uint32_t timescale;
    if (version == 1) {
      creation = u64(buf, p); modification = u64(buf, p + 8); timescale = u32(buf, p + 16); duration = u64(buf, p + 20); p += 28;
    } else {
      creation = u32(buf, p); modification = u32(buf, p + 4); timescale = u32(buf, p + 8); duration = u32(buf, p + 12); p += 16;
    }
    uint16_t lang = static_cast<uint16_t>(u16(buf, p));
    std::string language = iso639FromPacked(lang & 0x7FFF);
    f["creation_time_iso"] = mp4TimeToIso(creation);
    f["modification_time_iso"] = mp4TimeToIso(modification);
    f["timescale"] = timescale;
    f["duration"] = static_cast<unsigned long long>(duration);
    f["duration_sec"] = timescale ? double(duration) / timescale : 0.0;
    f["language"] = language;
    f["language_packed"] = strf("0x%04X", lang);
    if (trk) {
      trk->hasMdhd = true;
      trk->info.timescale = timescale;
      trk->info.duration = duration;
      trk->info.language = language;
      if (timescale == 0) {
        Json det = Json::object();
        det["trackId"] = trk->info.id;
        finding(Severity::Error, "timescale_invalid", strf("mdhd timescale is 0 (track %u)", trk->info.id), h.offset, det);
      }
    }
    return;
  }
  if (t == "hdlr") {
    std::string preDefined = n >= p + 4 ? std::string(reinterpret_cast<const char*>(d + p), 4) : "";
    std::string handler = n >= p + 8 ? std::string(reinterpret_cast<const char*>(d + p + 4), 4) : "";
    f["pre_defined"] = isPrintable(preDefined) ? preDefined : hexPreview(d + p, 4);
    f["handler_type"] = handler;
    f["handler_type_name"] = handlerName(handler);
    std::string name;
    if (n > p + 20) {
      size_t np = p + 20;
      // QuickTime may store a Pascal string (length prefix)
      if (d[np] == n - np - 1 && d[np] != 0) name = std::string(reinterpret_cast<const char*>(d + np + 1), n - np - 1);
      else name = readFixedString(d, n, np, n - np);
    }
    f["name"] = name;
    if (parentType == "mdia" && trk) {
      trk->hasHdlr = true;
      trk->handler = handler;
      trk->info.handler = handler;
      trk->info.kind = kindFromHandler(handler);
      if (!name.empty() && trk->info.name.empty()) trk->info.extra["handler_name"] = name;
    } else if (parentType == "meta") {
      metaHandler = handler;
    }
    return;
  }
  if (t == "vmhd") {
    f["graphicsmode"] = int(u16(buf, p));
    Json op = Json::array();
    for (int i = 0; i < 3; ++i) op.push_back(int(u16(buf, p + 2 + 2 * size_t(i))));
    f["opcolor"] = op;
    return;
  }
  if (t == "smhd") {
    f["balance"] = fixed88(static_cast<uint16_t>(u16(buf, p)));
    return;
  }
  if (t == "hmhd") {
    f["maxPDUsize"] = int(u16(buf, p));
    f["avgPDUsize"] = int(u16(buf, p + 2));
    f["maxbitrate"] = static_cast<long long>(u32(buf, p + 4));
    f["avgbitrate"] = static_cast<long long>(u32(buf, p + 8));
    return;
  }
  if (t == "nmhd" || t == "sthd") return;
  if (t == "gmin") {
    f["graphicsmode"] = int(u16(buf, p));
    f["balance"] = fixed88(static_cast<uint16_t>(u16(buf, p + 8)));
    return;
  }
  if (t == "dref") {
    uint32_t count = u32(buf, p);
    f["entry_count"] = static_cast<long long>(count);
    children(payloadStart + 8, t);
    return;
  }
  if (t == "url " || t == "urn ") {
    f["self_contained"] = (flags & 1) != 0;
    if (p < n) {
      std::string s1 = readCString(d, n, p);
      if (t == "urn ") {
        f["name"] = s1;
        f["location"] = readCString(d, n, p);
      } else {
        f["location"] = s1;
      }
    }
    return;
  }

  // ---------------------------------------------------------------- sample table
  if (t == "stsd") {
    uint32_t count = u32(buf, p);
    f["entry_count"] = static_cast<long long>(count);
    if (trk) {
      trk->hasStsd = true;
      trk->stsdEntryCount = count;
    }
    parseSampleEntries(h, boxEnd, depth, node, count);
    return;
  }
  if (t == "stts") {
    uint32_t count = u32(buf, p);
    p += 4;
    f["entry_count"] = static_cast<long long>(count);
    Json arr = Json::array();
    uint64_t total = 0, totalDur = 0;
    uint32_t avail = static_cast<uint32_t>(std::min<uint64_t>(count, (n - std::min(n, p)) / 8));
    if (avail < count) node->note += " [entries truncated]";
    if (trk) trk->stts.reserve(avail);
    for (uint32_t i = 0; i < avail; ++i, p += 8) {
      SttsEntry e;
      e.count = u32(buf, p);
      e.delta = u32(buf, p + 4);
      total += e.count;
      totalDur += uint64_t(e.count) * e.delta;
      if (i < showMax) {
        Json ej = Json::object();
        ej["sample_count"] = static_cast<long long>(e.count);
        ej["sample_delta"] = static_cast<long long>(e.delta);
        arr.push_back(ej);
      }
      if (trk) trk->stts.push_back(e);
    }
    f["entries"] = arr;
    f["entries_shown"] = tableNote(count, std::min(count, showMax));
    f["total_samples"] = static_cast<unsigned long long>(total);
    f["total_duration"] = static_cast<unsigned long long>(totalDur);
    if (trk) {
      trk->hasStts = true;
      trk->sttsTotal = total;
    }
    return;
  }
  if (t == "ctts") {
    uint32_t count = u32(buf, p);
    p += 4;
    f["entry_count"] = static_cast<long long>(count);
    Json arr = Json::array();
    uint32_t avail = static_cast<uint32_t>(std::min<uint64_t>(count, (n - std::min(n, p)) / 8));
    bool negative = false;
    uint64_t total = 0;
    if (trk) trk->ctts.reserve(avail);
    for (uint32_t i = 0; i < avail; ++i, p += 8) {
      CttsEntry e;
      e.count = u32(buf, p);
      uint32_t raw = u32(buf, p + 4);
      e.offset = (version == 1) ? static_cast<int32_t>(raw) : (raw > 0x7FFFFFFF ? 0x7FFFFFFF : static_cast<int32_t>(raw));
      if (e.offset < 0) negative = true;
      total += e.count;
      if (i < showMax) {
        Json ej = Json::object();
        ej["sample_count"] = static_cast<long long>(e.count);
        ej["sample_offset"] = static_cast<long long>(e.offset);
        arr.push_back(ej);
      }
      if (trk) trk->ctts.push_back(e);
    }
    f["entries"] = arr;
    f["entries_shown"] = tableNote(count, std::min(count, showMax));
    f["total_samples"] = static_cast<unsigned long long>(total);
    if (trk) {
      trk->cttsVersion1 = version == 1;
      trk->cttsTotal = total;
    }
    if (version == 1) {
      Json det = Json::object();
      if (trk) det["trackId"] = trk->info.id;
      det["hasNegativeOffsets"] = negative;
      finding(Severity::Info, "ctts_v1", "ctts version 1 (signed composition offsets)", h.offset, det);
    }
    return;
  }
  if (t == "cslg") {
    bool v1 = version == 1;
    auto s64 = [&](size_t off) -> long long { return v1 ? static_cast<long long>(u64(buf, off)) : static_cast<int32_t>(u32(buf, off)); };
    size_t w = v1 ? 8 : 4;
    f["compositionToDTSShift"] = s64(p);
    f["leastDecodeToDisplayDelta"] = s64(p + w);
    f["greatestDecodeToDisplayDelta"] = s64(p + 2 * w);
    f["compositionStartTime"] = s64(p + 3 * w);
    f["compositionEndTime"] = s64(p + 4 * w);
    return;
  }
  if (t == "stss") {
    uint32_t count = u32(buf, p);
    p += 4;
    f["entry_count"] = static_cast<long long>(count);
    uint32_t avail = static_cast<uint32_t>(std::min<uint64_t>(count, (n - std::min(n, p)) / 4));
    Json arr = Json::array();
    if (trk) {
      trk->hasStss = true;
      trk->stss.reserve(avail);
    }
    for (uint32_t i = 0; i < avail; ++i, p += 4) {
      uint32_t s = u32(buf, p);
      if (i < showMax) arr.push_back(static_cast<long long>(s));
      if (trk) trk->stss.push_back(s);
    }
    f["sample_numbers"] = arr;
    f["entries_shown"] = tableNote(count, std::min(count, showMax));
    return;
  }
  if (t == "stsh") {
    f["entry_count"] = static_cast<long long>(u32(buf, p));
    return;
  }
  if (t == "stsc") {
    uint32_t count = u32(buf, p);
    p += 4;
    f["entry_count"] = static_cast<long long>(count);
    uint32_t avail = static_cast<uint32_t>(std::min<uint64_t>(count, (n - std::min(n, p)) / 12));
    Json arr = Json::array();
    if (trk) trk->stsc.reserve(avail);
    for (uint32_t i = 0; i < avail; ++i, p += 12) {
      StscEntry e;
      e.firstChunk = u32(buf, p);
      e.samplesPerChunk = u32(buf, p + 4);
      e.descIndex = u32(buf, p + 8);
      if (i < showMax) {
        Json ej = Json::object();
        ej["first_chunk"] = static_cast<long long>(e.firstChunk);
        ej["samples_per_chunk"] = static_cast<long long>(e.samplesPerChunk);
        ej["sample_description_index"] = static_cast<long long>(e.descIndex);
        arr.push_back(ej);
      }
      if (trk) trk->stsc.push_back(e);
    }
    f["entries"] = arr;
    f["entries_shown"] = tableNote(count, std::min(count, showMax));
    if (trk) trk->hasStsc = true;
    return;
  }
  if (t == "stsz" || t == "stz2") {
    uint32_t sampleSize = 0, fieldSize = 32;
    if (t == "stsz") {
      sampleSize = u32(buf, p);
      p += 4;
      f["sample_size"] = static_cast<long long>(sampleSize);
    } else {
      fieldSize = p + 4 <= n ? d[p + 3] : 0;
      p += 4;
      f["field_size"] = int(fieldSize);
    }
    uint32_t count = u32(buf, p);
    p += 4;
    f["sample_count"] = static_cast<long long>(count);
    if (trk) {
      trk->hasStsz = true;
      trk->stszCount = count;
      trk->stszDefault = sampleSize;
    }
    if (sampleSize == 0) {
      Json arr = Json::array();
      uint64_t total = 0;
      uint32_t maxSize = 0;
      uint32_t avail = count;
      if (fieldSize == 32) avail = static_cast<uint32_t>(std::min<uint64_t>(count, (n - std::min(n, p)) / 4));
      else if (fieldSize == 16) avail = static_cast<uint32_t>(std::min<uint64_t>(count, (n - std::min(n, p)) / 2));
      else if (fieldSize == 8) avail = static_cast<uint32_t>(std::min<uint64_t>(count, n - std::min(n, p)));
      else if (fieldSize == 4) avail = static_cast<uint32_t>(std::min<uint64_t>(count, 2 * (n - std::min(n, p))));
      else avail = 0;
      if (avail < count) node->note += " [entries truncated]";
      if (trk) trk->stsz.reserve(avail);
      for (uint32_t i = 0; i < avail; ++i) {
        uint32_t s = 0;
        if (fieldSize == 32) { s = u32(buf, p); p += 4; }
        else if (fieldSize == 16) { s = u16(buf, p); p += 2; }
        else if (fieldSize == 8) { s = d[p]; p += 1; }
        else { s = (i & 1) ? (d[p] & 0x0F) : (d[p] >> 4); if (i & 1) p += 1; }
        total += s;
        maxSize = std::max(maxSize, s);
        if (i < showMax) arr.push_back(static_cast<long long>(s));
        if (trk) trk->stsz.push_back(s);
      }
      f["entry_sizes"] = arr;
      f["entries_shown"] = tableNote(count, std::min(count, showMax));
      f["total_bytes"] = static_cast<unsigned long long>(total);
      f["max_sample_size"] = static_cast<long long>(maxSize);
    }
    return;
  }
  if (t == "stco" || t == "co64") {
    uint32_t count = u32(buf, p);
    p += 4;
    f["entry_count"] = static_cast<long long>(count);
    size_t w = t == "stco" ? 4 : 8;
    uint32_t avail = static_cast<uint32_t>(std::min<uint64_t>(count, (n - std::min(n, p)) / w));
    if (avail < count) node->note += " [entries truncated]";
    Json arr = Json::array();
    if (trk) trk->chunkOffsets.reserve(avail);
    for (uint32_t i = 0; i < avail; ++i, p += w) {
      uint64_t off = w == 4 ? u32(buf, p) : u64(buf, p);
      if (i < showMax) arr.push_back(static_cast<unsigned long long>(off));
      if (trk) trk->chunkOffsets.push_back(off);
    }
    f["chunk_offsets"] = arr;
    f["entries_shown"] = tableNote(count, std::min(count, showMax));
    if (trk) trk->hasStco = true;
    return;
  }
  if (t == "sdtp") {
    size_t count = n > p ? n - p : 0;
    f["sample_count"] = static_cast<long long>(count);
    Json arr = Json::array();
    size_t stats[4] = {0, 0, 0, 0};
    for (size_t i = 0; i < count; ++i) {
      uint8_t b = d[p + i];
      int dependsOn = (b >> 4) & 3;
      stats[dependsOn]++;
      if (i < showMax) {
        Json ej = Json::object();
        ej["is_leading"] = int(b >> 6);
        ej["sample_depends_on"] = dependsOn;
        ej["sample_is_depended_on"] = int((b >> 2) & 3);
        ej["sample_has_redundancy"] = int(b & 3);
        arr.push_back(ej);
      }
    }
    f["entries"] = arr;
    f["depends_on_unknown"] = static_cast<long long>(stats[0]);
    f["depends_on_others"] = static_cast<long long>(stats[1]);
    f["independent"] = static_cast<long long>(stats[2]);
    return;
  }
  if (t == "sbgp") {
    std::string gt = n >= p + 4 ? std::string(reinterpret_cast<const char*>(d + p), 4) : "";
    f["grouping_type"] = gt;
    p += 4;
    if (version == 1) {
      f["grouping_type_parameter"] = static_cast<long long>(u32(buf, p));
      p += 4;
    }
    uint32_t count = u32(buf, p);
    p += 4;
    f["entry_count"] = static_cast<long long>(count);
    Json arr = Json::array();
    for (uint32_t i = 0; i < count && p + 8 <= n && i < showMax; ++i, p += 8) {
      Json ej = Json::object();
      ej["sample_count"] = static_cast<long long>(u32(buf, p));
      ej["group_description_index"] = static_cast<long long>(u32(buf, p + 4));
      arr.push_back(ej);
    }
    f["entries"] = arr;
    return;
  }
  if (t == "sgpd") {
    std::string gt = n >= p + 4 ? std::string(reinterpret_cast<const char*>(d + p), 4) : "";
    f["grouping_type"] = gt;
    p += 4;
    uint32_t defaultLength = 0;
    if (version >= 1) {
      defaultLength = u32(buf, p);
      f["default_length"] = static_cast<long long>(defaultLength);
      p += 4;
    }
    if (version >= 2) {
      f["default_sample_description_index"] = static_cast<long long>(u32(buf, p));
      p += 4;
    }
    uint32_t count = u32(buf, p);
    p += 4;
    f["entry_count"] = static_cast<long long>(count);
    Json arr = Json::array();
    for (uint32_t i = 0; i < count && p < n && i < showMax; ++i) {
      uint32_t len = defaultLength;
      if (version >= 1 && defaultLength == 0) {
        len = u32(buf, p);
        p += 4;
      }
      Json ej = Json::object();
      if (gt == "roll" || gt == "prol") {
        ej["roll_distance"] = int(static_cast<int16_t>(u16(buf, p)));
        if (version == 0) len = 2;
      } else if (gt == "rap ") {
        ej["num_leading_samples_known"] = p < n ? int(d[p] >> 7) : 0;
        ej["num_leading_samples"] = p < n ? int(d[p] & 0x7F) : 0;
        if (version == 0) len = 1;
      } else if (gt == "sync") {
        ej["NAL_unit_type"] = p < n ? int(d[p] & 0x3F) : 0;
        if (version == 0) len = 1;
      } else if (gt == "seig") {
        ej["crypt_byte_block"] = p + 1 < n ? int(d[p + 1] >> 4) : 0;
        ej["skip_byte_block"] = p + 1 < n ? int(d[p + 1] & 0x0F) : 0;
        ej["isProtected"] = p + 2 < n ? int(d[p + 2]) : 0;
        ej["Per_Sample_IV_Size"] = p + 3 < n ? int(d[p + 3]) : 0;
        if (p + 20 <= n) ej["KID"] = toHex(d + p + 4, 16, true, "");
        if (version == 0) len = 20;
      } else if (gt == "tele") {
        ej["level_independently_decodable"] = p < n ? int(d[p] >> 7) : 0;
        if (version == 0) len = 1;
      } else {
        ej["hex"] = hexPreview(d + p, std::min<size_t>(len ? len : (n - p), n - p), 16);
        if (len == 0) len = static_cast<uint32_t>(n - p);
      }
      arr.push_back(ej);
      p += len;
    }
    f["entries"] = arr;
    return;
  }
  if (t == "subs") {
    f["entry_count"] = static_cast<long long>(u32(buf, p));
    return;
  }
  if (t == "saiz") {
    if (flags & 1) {
      f["aux_info_type"] = n >= p + 4 ? std::string(reinterpret_cast<const char*>(d + p), 4) : "";
      f["aux_info_type_parameter"] = static_cast<long long>(u32(buf, p + 4));
      p += 8;
    }
    f["default_sample_info_size"] = p < n ? int(d[p]) : 0;
    f["sample_count"] = static_cast<long long>(u32(buf, p + 1));
    return;
  }
  if (t == "saio") {
    if (flags & 1) {
      f["aux_info_type"] = n >= p + 4 ? std::string(reinterpret_cast<const char*>(d + p), 4) : "";
      f["aux_info_type_parameter"] = static_cast<long long>(u32(buf, p + 4));
      p += 8;
    }
    uint32_t count = u32(buf, p);
    p += 4;
    f["entry_count"] = static_cast<long long>(count);
    Json arr = Json::array();
    for (uint32_t i = 0; i < count && i < showMax; ++i) {
      if (version == 0) { arr.push_back(static_cast<long long>(u32(buf, p))); p += 4; }
      else { arr.push_back(static_cast<unsigned long long>(u64(buf, p))); p += 8; }
    }
    f["offsets"] = arr;
    return;
  }
  if (t == "senc") {
    uint32_t count = u32(buf, p);
    f["sample_count"] = static_cast<long long>(count);
    f["use_subsample_encryption"] = (flags & 2) != 0;
    if (traf) traf->sencSampleCount = count;
    return;
  }
  if (t == "tenc") {
    p += 1;  // reserved
    if (version >= 1) {
      f["default_crypt_byte_block"] = p < n ? int(d[p] >> 4) : 0;
      f["default_skip_byte_block"] = p < n ? int(d[p] & 0x0F) : 0;
    }
    p += 1;
    int isProtected = p < n ? d[p] : 0;
    int ivSize = p + 1 < n ? d[p + 1] : 0;
    f["default_isProtected"] = isProtected;
    f["default_Per_Sample_IV_Size"] = ivSize;
    std::string kid = p + 18 <= n ? toHex(d + p + 2, 16, true, "") : "";
    f["default_KID"] = kid;
    p += 18;
    if (isProtected == 1 && ivSize == 0 && p < n) {
      int civ = d[p];
      f["default_constant_IV_size"] = civ;
      if (p + 1 + size_t(civ) <= n) f["default_constant_IV"] = toHex(d + p + 1, size_t(civ), true, "");
    }
    if (trk) {
      trk->info.encrypted = true;
      trk->info.extra["default_KID"] = kid;
      trk->info.extra["per_sample_IV_size"] = ivSize;
    }
    return;
  }
  if (t == "frma") {
    std::string df = n >= 4 ? std::string(reinterpret_cast<const char*>(d), 4) : "";
    f["data_format"] = df;
    if (trk) {
      trk->info.extra["original_format"] = df;
      if (trk->info.sampleEntry == "encv" || trk->info.sampleEntry == "enca" || trk->info.sampleEntry == "enct" ||
          trk->info.sampleEntry == "encs") {
        trk->info.sampleEntry = df;
        trk->info.codec = codecFromSampleEntry(df, trk->oti);
      }
    }
    return;
  }
  if (t == "schm") {
    std::string st = n >= p + 4 ? std::string(reinterpret_cast<const char*>(d + p), 4) : "";
    f["scheme_type"] = st;
    f["scheme_version"] = strf("0x%08X", u32(buf, p + 4));
    if ((flags & 1) && n > p + 8) {
      size_t q = p + 8;
      f["scheme_uri"] = readCString(d, n, q);
    }
    if (trk) trk->info.encryptionScheme = st;
    return;
  }
  if (t == "pssh") {
    std::string sys = n >= p + 16 ? toHex(d + p, 16, true, "") : "";
    f["SystemID"] = sys;
    f["system_name"] = n >= p + 16 ? psshSystemName(d + p) : "";
    p += 16;
    if (version > 0) {
      uint32_t kidCount = u32(buf, p);
      p += 4;
      f["KID_count"] = static_cast<long long>(kidCount);
      Json kids = Json::array();
      for (uint32_t i = 0; i < kidCount && p + 16 <= n && i < showMax; ++i, p += 16) kids.push_back(toHex(d + p, 16, true, ""));
      f["KIDs"] = kids;
    }
    uint32_t dataSize = u32(buf, p);
    f["DataSize"] = static_cast<long long>(dataSize);
    p += 4;
    if (p < n) f["data_preview"] = hexPreview(d + p, std::min<size_t>(dataSize, n - p), 32);
    return;
  }

  // ---------------------------------------------------------------- movie extends / fragments
  if (t == "mehd") {
    hasMehd = true;
    mehdDuration = version == 1 ? u64(buf, p) : u32(buf, p);
    f["fragment_duration"] = static_cast<unsigned long long>(mehdDuration);
    f["fragment_duration_sec"] = movieTimescale ? double(mehdDuration) / movieTimescale : 0.0;
    return;
  }
  if (t == "trex") {
    uint32_t trackId = u32(buf, p);
    TrexDefaults td;
    td.descIndex = u32(buf, p + 4);
    td.duration = u32(buf, p + 8);
    td.size = u32(buf, p + 12);
    td.flags = u32(buf, p + 16);
    f["track_ID"] = trackId;
    f["default_sample_description_index"] = static_cast<long long>(td.descIndex);
    f["default_sample_duration"] = static_cast<long long>(td.duration);
    f["default_sample_size"] = static_cast<long long>(td.size);
    f["default_sample_flags"] = decodeSampleFlags(td.flags);
    trex[trackId] = td;
    return;
  }
  if (t == "trep") {
    f["track_ID"] = u32(buf, p);
    children(payloadStart + 8, t);
    return;
  }
  if (t == "mfhd") {
    uint32_t seq = u32(buf, p);
    f["sequence_number"] = static_cast<long long>(seq);
    if (frag) frag->seq = seq;
    return;
  }
  if (t == "tfhd") {
    uint32_t trackId = u32(buf, p);
    p += 4;
    f["track_ID"] = trackId;
    Json fl = Json::object();
    fl["base_data_offset_present"] = (flags & 0x1) != 0;
    fl["sample_description_index_present"] = (flags & 0x2) != 0;
    fl["default_sample_duration_present"] = (flags & 0x8) != 0;
    fl["default_sample_size_present"] = (flags & 0x10) != 0;
    fl["default_sample_flags_present"] = (flags & 0x20) != 0;
    fl["duration_is_empty"] = (flags & 0x10000) != 0;
    fl["default_base_is_moof"] = (flags & 0x20000) != 0;
    f["tf_flags"] = fl;
    TrafBuild tmp;
    TrafBuild& tb = traf ? *traf : tmp;
    tb.trackId = trackId;
    tb.tfhdFlags = flags;
    if (flags & 0x1) { tb.hasBaseDataOffset = true; tb.baseDataOffset = u64(buf, p); f["base_data_offset"] = static_cast<unsigned long long>(tb.baseDataOffset); p += 8; }
    if (flags & 0x2) { tb.descIndex = u32(buf, p); f["sample_description_index"] = static_cast<long long>(tb.descIndex); p += 4; }
    if (flags & 0x8) { tb.hasDefDuration = true; tb.defDuration = u32(buf, p); f["default_sample_duration"] = static_cast<long long>(tb.defDuration); p += 4; }
    if (flags & 0x10) { tb.hasDefSize = true; tb.defSize = u32(buf, p); f["default_sample_size"] = static_cast<long long>(tb.defSize); p += 4; }
    if (flags & 0x20) { tb.hasDefFlags = true; tb.defFlags = u32(buf, p); f["default_sample_flags"] = decodeSampleFlags(tb.defFlags); p += 4; }
    if (traf && frag) {
      if (tb.hasBaseDataOffset) tb.base = tb.baseDataOffset;
      else if (flags & 0x20000) tb.base = frag->moofOffset;
      // else keep implicit base set when the traf was opened
      tb.dataEnd = tb.base;
    }
    return;
  }
  if (t == "tfdt") {
    uint64_t bmdt = version == 1 ? u64(buf, p) : u32(buf, p);
    f["baseMediaDecodeTime"] = static_cast<unsigned long long>(bmdt);
    if (traf) {
      traf->hasTfdt = true;
      traf->tfdt = bmdt;
    }
    return;
  }
  if (t == "trun") {
    uint32_t count = u32(buf, p);
    p += 4;
    f["sample_count"] = static_cast<long long>(count);
    Json fl = Json::object();
    fl["data_offset_present"] = (flags & 0x1) != 0;
    fl["first_sample_flags_present"] = (flags & 0x4) != 0;
    fl["sample_duration_present"] = (flags & 0x100) != 0;
    fl["sample_size_present"] = (flags & 0x200) != 0;
    fl["sample_flags_present"] = (flags & 0x400) != 0;
    fl["sample_composition_time_offsets_present"] = (flags & 0x800) != 0;
    f["tr_flags"] = fl;
    TrunBuild tr;
    tr.flags = flags;
    tr.sampleCount = count;
    if (flags & 0x1) { tr.hasDataOffset = true; tr.dataOffset = static_cast<int32_t>(u32(buf, p)); f["data_offset"] = tr.dataOffset; p += 4; }
    if (flags & 0x4) { tr.hasFirstSampleFlags = true; tr.firstSampleFlags = u32(buf, p); f["first_sample_flags"] = decodeSampleFlags(tr.firstSampleFlags); p += 4; }
    size_t perSample = ((flags & 0x100) ? 4 : 0) + ((flags & 0x200) ? 4 : 0) + ((flags & 0x400) ? 4 : 0) + ((flags & 0x800) ? 4 : 0);
    uint32_t avail = count;
    if (perSample > 0) avail = static_cast<uint32_t>(std::min<uint64_t>(count, (n - std::min(n, p)) / perSample));
    if (avail < count) {
      node->note += " [sample table truncated]";
      finding(Severity::Error, "box_size_too_small", strf("trun declares %u samples but only %u fit in the box", count, avail), h.offset);
    }
    // defaults
    const TrexDefaults* tx = nullptr;
    if (traf) {
      auto it = trex.find(traf->trackId);
      if (it != trex.end()) tx = &it->second;
    }
    uint32_t defDur = traf && traf->hasDefDuration ? traf->defDuration : (tx ? tx->duration : 0);
    uint32_t defSize = traf && traf->hasDefSize ? traf->defSize : (tx ? tx->size : 0);
    uint32_t defFlags = traf && traf->hasDefFlags ? traf->defFlags : (tx ? tx->flags : 0);
    // data start
    if (traf) {
      uint64_t start;
      if (tr.hasDataOffset) start = static_cast<uint64_t>(static_cast<int64_t>(traf->base) + tr.dataOffset);
      else start = traf->truns.empty() ? traf->base : traf->dataEnd;
      tr.dataStart = start;
    }
    Json arr = Json::array();
    tr.samples.reserve(avail);
    uint64_t totalSize = 0, totalDur = 0;
    for (uint32_t i = 0; i < avail; ++i) {
      TrunSample s;
      s.duration = defDur;
      s.size = defSize;
      s.flags = (i == 0 && tr.hasFirstSampleFlags) ? tr.firstSampleFlags : defFlags;
      if (flags & 0x100) { s.duration = u32(buf, p); p += 4; }
      if (flags & 0x200) { s.size = u32(buf, p); p += 4; }
      if (flags & 0x400) { s.flags = u32(buf, p); p += 4; }
      if (flags & 0x800) {
        uint32_t raw = u32(buf, p);
        s.cto = version == 0 ? (raw > 0x7FFFFFFF ? 0x7FFFFFFF : static_cast<int32_t>(raw)) : static_cast<int32_t>(raw);
        p += 4;
      }
      totalSize += s.size;
      totalDur += s.duration;
      if (i < showMax) {
        Json ej = Json::object();
        ej["duration"] = static_cast<long long>(s.duration);
        ej["size"] = static_cast<long long>(s.size);
        ej["flags"] = strf("0x%08X", s.flags);
        ej["sync"] = (s.flags & 0x10000) == 0;
        if (flags & 0x800) ej["composition_time_offset"] = s.cto;
        arr.push_back(ej);
      }
      tr.samples.push_back(s);
    }
    tr.dataSize = totalSize;
    tr.duration = totalDur;
    f["samples"] = arr;
    f["entries_shown"] = tableNote(count, std::min(count, showMax));
    f["total_size"] = static_cast<unsigned long long>(totalSize);
    f["total_duration"] = static_cast<unsigned long long>(totalDur);
    f["data_start"] = static_cast<unsigned long long>(tr.dataStart);
    if (traf) {
      traf->dataEnd = tr.dataStart + totalSize;
      traf->truns.push_back(std::move(tr));
    }
    return;
  }
  if (t == "tfra") {
    uint32_t trackId = u32(buf, p);
    f["track_ID"] = trackId;
    uint32_t sz = u32(buf, p + 4);
    int lTraf = int((sz >> 4) & 3) + 1, lTrun = int((sz >> 2) & 3) + 1, lSample = int(sz & 3) + 1;
    f["length_size_of_traf_num"] = lTraf;
    f["length_size_of_trun_num"] = lTrun;
    f["length_size_of_sample_num"] = lSample;
    uint32_t count = u32(buf, p + 8);
    f["number_of_entry"] = static_cast<long long>(count);
    p += 12;
    Json arr = Json::array();
    auto rdN = [&](int len) -> uint32_t {
      uint32_t v = 0;
      for (int i = 0; i < len && p < n; ++i) v = (v << 8) | d[p++];
      return v;
    };
    for (uint32_t i = 0; i < count && p < n; ++i) {
      Json ej = Json::object();
      if (version == 1) { ej["time"] = static_cast<unsigned long long>(u64(buf, p)); ej["moof_offset"] = static_cast<unsigned long long>(u64(buf, p + 8)); p += 16; }
      else { ej["time"] = static_cast<long long>(u32(buf, p)); ej["moof_offset"] = static_cast<long long>(u32(buf, p + 4)); p += 8; }
      ej["traf_number"] = static_cast<long long>(rdN(lTraf));
      ej["trun_number"] = static_cast<long long>(rdN(lTrun));
      ej["sample_number"] = static_cast<long long>(rdN(lSample));
      if (i < showMax) arr.push_back(ej);
    }
    f["entries"] = arr;
    return;
  }
  if (t == "mfro") {
    f["size"] = static_cast<long long>(u32(buf, p));
    return;
  }
  if (t == "sidx") {
    SidxBuild sb;
    sb.offset = h.offset;
    sb.boxSize = node->size;
    sb.referenceId = u32(buf, p);
    sb.timescale = u32(buf, p + 4);
    p += 8;
    if (version == 0) { sb.earliestPresentationTime = u32(buf, p); sb.firstOffset = u32(buf, p + 4); p += 8; }
    else { sb.earliestPresentationTime = u64(buf, p); sb.firstOffset = u64(buf, p + 8); p += 16; }
    p += 2;
    uint32_t count = u16(buf, p);
    p += 2;
    f["reference_ID"] = sb.referenceId;
    f["timescale"] = sb.timescale;
    f["earliest_presentation_time"] = static_cast<unsigned long long>(sb.earliestPresentationTime);
    f["earliest_presentation_time_sec"] = sb.timescale ? double(sb.earliestPresentationTime) / sb.timescale : 0.0;
    f["first_offset"] = static_cast<unsigned long long>(sb.firstOffset);
    f["reference_count"] = static_cast<long long>(count);
    Json arr = Json::array();
    uint64_t totalDur = 0, totalSize = 0;
    for (uint32_t i = 0; i < count && p + 12 <= n; ++i, p += 12) {
      SidxRef r;
      uint32_t a = u32(buf, p);
      r.isSidx = (a >> 31) != 0;
      r.size = a & 0x7FFFFFFF;
      r.duration = u32(buf, p + 4);
      uint32_t c = u32(buf, p + 8);
      r.startsWithSap = (c >> 31) != 0;
      r.sapType = int((c >> 28) & 7);
      r.sapDelta = c & 0x0FFFFFFF;
      totalDur += r.duration;
      totalSize += r.size;
      if (i < showMax) {
        Json ej = Json::object();
        ej["reference_type"] = r.isSidx ? "sidx" : "media";
        ej["referenced_size"] = static_cast<unsigned long long>(r.size);
        ej["subsegment_duration"] = static_cast<long long>(r.duration);
        ej["subsegment_duration_sec"] = sb.timescale ? double(r.duration) / sb.timescale : 0.0;
        ej["starts_with_SAP"] = r.startsWithSap;
        ej["SAP_type"] = r.sapType;
        ej["SAP_delta_time"] = static_cast<long long>(r.sapDelta);
        arr.push_back(ej);
      }
      sb.refs.push_back(r);
    }
    f["references"] = arr;
    f["total_duration_sec"] = sb.timescale ? double(totalDur) / sb.timescale : 0.0;
    f["total_referenced_size"] = static_cast<unsigned long long>(totalSize);
    sidxs.push_back(std::move(sb));
    return;
  }
  if (t == "ssix") {
    uint32_t count = u32(buf, p);
    p += 4;
    f["subsegment_count"] = static_cast<long long>(count);
    Json arr = Json::array();
    for (uint32_t i = 0; i < count && p + 4 <= n && i < showMax; ++i) {
      uint32_t rc = u32(buf, p);
      p += 4;
      Json sj = Json::object();
      sj["ranges_count"] = static_cast<long long>(rc);
      Json ranges = Json::array();
      for (uint32_t k = 0; k < rc && p + 4 <= n; ++k, p += 4) {
        Json rj = Json::object();
        rj["level"] = int(d[p]);
        rj["range_size"] = static_cast<long long>(rd24(d + p + 1));
        if (k < 16) ranges.push_back(rj);
      }
      sj["ranges"] = ranges;
      arr.push_back(sj);
    }
    f["subsegments"] = arr;
    return;
  }
  if (t == "emsg") {
    if (version == 0) {
      f["scheme_id_uri"] = readCString(d, n, p);
      f["value"] = readCString(d, n, p);
      f["timescale"] = static_cast<long long>(u32(buf, p));
      f["presentation_time_delta"] = static_cast<long long>(u32(buf, p + 4));
      f["event_duration"] = static_cast<long long>(u32(buf, p + 8));
      f["id"] = static_cast<long long>(u32(buf, p + 12));
      p += 16;
    } else {
      f["timescale"] = static_cast<long long>(u32(buf, p));
      f["presentation_time"] = static_cast<unsigned long long>(u64(buf, p + 4));
      f["event_duration"] = static_cast<long long>(u32(buf, p + 12));
      f["id"] = static_cast<long long>(u32(buf, p + 16));
      p += 20;
      f["scheme_id_uri"] = readCString(d, n, p);
      f["value"] = readCString(d, n, p);
    }
    if (p < n) {
      std::string msg(reinterpret_cast<const char*>(d + p), n - p);
      f["message_data_size"] = static_cast<long long>(n - p);
      if (isPrintable(msg)) f["message_data"] = msg.size() > 4096 ? msg.substr(0, 4096) + "..." : msg;
      else f["message_data_hex"] = hexPreview(d + p, n - p, 64);
    }
    return;
  }
  if (t == "prft") {
    f["reference_track_ID"] = static_cast<long long>(u32(buf, p));
    uint64_t ntp = u64(buf, p + 4);
    f["ntp_timestamp"] = static_cast<unsigned long long>(ntp);
    f["ntp_seconds"] = static_cast<long long>(ntp >> 32);
    f["ntp_fraction"] = double(ntp & 0xFFFFFFFFu) / 4294967296.0;
    f["media_time"] = version == 0 ? static_cast<unsigned long long>(u32(buf, p + 12)) : static_cast<unsigned long long>(u64(buf, p + 12));
    return;
  }

  // ---------------------------------------------------------------- metadata
  if (t == "keys") {
    uint32_t count = u32(buf, p);
    p += 4;
    f["entry_count"] = static_cast<long long>(count);
    Json arr = Json::array();
    keys.clear();
    for (uint32_t i = 0; i < count && p + 8 <= n; ++i) {
      uint32_t ks = u32(buf, p);
      std::string ns(reinterpret_cast<const char*>(d + p + 4), 4);
      if (ks < 8 || p + ks > n) break;
      std::string key(reinterpret_cast<const char*>(d + p + 8), ks - 8);
      Json kj = Json::object();
      kj["namespace"] = ns;
      kj["key"] = key;
      if (i < showMax) arr.push_back(kj);
      keys.push_back(key);
      p += ks;
    }
    f["keys"] = arr;
    return;
  }
  if (parentType == "udta" && t != "meta") {
    // QuickTime user data items: international text (size16, lang16, text) or raw
    if (n >= 4) {
      uint32_t len = u16(buf, 0);
      uint16_t lang = static_cast<uint16_t>(u16(buf, 2));
      if (len + 4 <= n && len > 0) {
        std::string text(reinterpret_cast<const char*>(d + 4), len);
        if (isPrintable(text)) {
          f["text"] = text;
          f["language"] = lang < 0x400 ? strf("mac:%u", lang) : iso639FromPacked(lang);
          const char* key = ilstTagKey(t);
          if (key) tags[key] = text;
          node->name = key ? std::string("User data: ") + key : "User data item";
          return;
        }
      }
    }
    std::string s(reinterpret_cast<const char*>(d), n);
    if (isPrintable(s) && !s.empty()) f["text"] = s.size() > 1024 ? s.substr(0, 1024) + "..." : s;
    else f["hex"] = hexPreview(d, n, 64);
    const char* key = ilstTagKey(t);
    if (key && f.contains("text")) tags[key] = f["text"];
    if (t == "name" || key) node->name = "User data item";
    return;
  }
  if (t == "xml ") {
    std::string s(reinterpret_cast<const char*>(d + p), n - p);
    f["xml"] = s.size() > 4096 ? s.substr(0, 4096) + "..." : s;
    return;
  }
  if (t == "ID32") {
    f["language"] = iso639FromPacked(static_cast<uint16_t>(u16(buf, p) & 0x7FFF));
    f["id3v2_size"] = static_cast<long long>(n - std::min(n, p + 2));
    return;
  }
  if (t == "chpl") {
    p += 4;  // reserved
    uint32_t count = p < n ? d[p] : 0;
    ++p;
    f["chapter_count"] = int(count);
    Json arr = Json::array();
    for (uint32_t i = 0; i < count && p + 9 <= n; ++i) {
      Json cj = Json::object();
      cj["start_100ns"] = static_cast<unsigned long long>(u64(buf, p));
      uint8_t len = d[p + 8];
      p += 9;
      cj["title"] = readFixedString(d, n, p, len);
      p += len;
      arr.push_back(cj);
    }
    f["chapters"] = arr;
    return;
  }
  if (t == "elng") {
    f["extended_language"] = readCString(d, n, p);
    return;
  }
  if (t == "kind") {
    f["schemeURI"] = readCString(d, n, p);
    f["value"] = readCString(d, n, p);
    return;
  }
  if (t == "iods") {
    f["descriptor_hex"] = hexPreview(d + p, n - p, 32);
    return;
  }
  if (t == "tref" || t == "trgr") return;  // handled as containers
  if (parentType == "tref") {
    Json ids = Json::array();
    for (size_t q = 0; q + 4 <= n; q += 4) ids.push_back(static_cast<long long>(rd32(d + q)));
    f["track_IDs"] = ids;
    node->name = "Track Reference Type";
    if (trk) trk->info.extra["tref_" + t] = ids;
    return;
  }
  if (parentType == "trgr") {
    f["track_group_id"] = static_cast<long long>(u32(buf, p));
    node->name = "Track Group Type";
    return;
  }
  if (t == "uuid") {
    std::string key;
    const char* un = uuidName(h.uuid, &key);
    f["uuid"] = toHex(h.uuid, 16, true, "");
    node->name = un ? un : "UUID Box (unknown)";
    if (key == "tfxd" && n >= 4) {
      int v = d[0];
      f["version"] = v;
      if (v == 1) { f["fragment_absolute_time"] = static_cast<unsigned long long>(u64(buf, 4)); f["fragment_duration"] = static_cast<unsigned long long>(u64(buf, 12)); }
      else { f["fragment_absolute_time"] = static_cast<long long>(u32(buf, 4)); f["fragment_duration"] = static_cast<long long>(u32(buf, 8)); }
    } else if (key == "tfrf" && n >= 5) {
      int v = d[0];
      f["version"] = v;
      uint32_t cnt = d[4];
      f["fragment_count"] = int(cnt);
      Json arr = Json::array();
      size_t q = 5;
      for (uint32_t i = 0; i < cnt; ++i) {
        Json ej = Json::object();
        if (v == 1) { ej["fragment_absolute_time"] = static_cast<unsigned long long>(u64(buf, q)); ej["fragment_duration"] = static_cast<unsigned long long>(u64(buf, q + 8)); q += 16; }
        else { ej["fragment_absolute_time"] = static_cast<long long>(u32(buf, q)); ej["fragment_duration"] = static_cast<long long>(u32(buf, q + 4)); q += 8; }
        arr.push_back(ej);
      }
      f["fragments"] = arr;
    } else if (key == "xmp") {
      std::string s(reinterpret_cast<const char*>(d), n);
      f["xmp"] = s.size() > 4096 ? s.substr(0, 4096) + "..." : s;
    } else {
      f["hex"] = hexPreview(d, n, 64);
    }
    return;
  }

  // ---------------------------------------------------------------- sample entry children
  if (t == "avcC") {
    f = decodeAvcC(d, n);
    if (trk) {
      trk->info.codecConfig = f;
      if (f.get("numOfSequenceParameterSets", 0) == 0 && (trk->info.sampleEntry == "avc1" || trk->info.sampleEntry == "avc2")) trk->paramSetsMissing = true;
    }
    return;
  }
  if (t == "hvcC" || t == "lhvC" || t == "hvcE") {
    f = decodeHvcC(d, n);
    if (trk && t == "hvcC") {
      trk->info.codecConfig = f;
      if (f.get("spsCount", 0) == 0 && (trk->info.sampleEntry == "hvc1" || trk->info.sampleEntry == "hvc2")) trk->paramSetsMissing = true;
    }
    return;
  }
  if (t == "av1C") {
    f = decodeAv1C(d, n);
    if (trk) trk->info.codecConfig = f;
    return;
  }
  if (t == "vpcC") {
    Json v = decodeVpcC(d + p, n - p);
    for (auto& kv : v.asObject()) f[kv.first] = kv.second;
    if (trk) trk->info.codecConfig = f;
    return;
  }
  if (t == "esds") {
    Json e = decodeEsds(d + p, n - p);
    for (auto& kv : e.asObject()) f[kv.first] = kv.second;
    if (trk) {
      trk->oti = e.get("objectTypeIndication", 0);
      trk->info.codecConfig = f;
      if (trk->info.sampleEntry == "mp4a" || trk->info.sampleEntry == "mp4v" || trk->info.sampleEntry == "mp4s")
        trk->info.codec = codecFromSampleEntry(trk->info.sampleEntry, trk->oti);
    }
    return;
  }
  if (t == "dOps") { f = decodeDOps(d, n); if (trk) trk->info.codecConfig = f; return; }
  if (t == "dac3") { f = decodeDac3(d, n); if (trk) trk->info.codecConfig = f; return; }
  if (t == "dec3") { f = decodeDec3(d, n); if (trk) trk->info.codecConfig = f; return; }
  if (t == "dfLa") {
    Json v = decodeFlacStreamInfo(d + p, n - p);
    for (auto& kv : v.asObject()) f[kv.first] = kv.second;
    if (trk) trk->info.codecConfig = f;
    return;
  }
  if (t == "colr") {
    f = decodeColr(d, n);
    if (trk) trk->info.extra["colr"] = f;
    return;
  }
  if (t == "pasp") {
    f["hSpacing"] = static_cast<long long>(u32(buf, 0));
    f["vSpacing"] = static_cast<long long>(u32(buf, 4));
    if (trk) trk->info.extra["pasp"] = f;
    return;
  }
  if (t == "clap") {
    const char* names[8] = {"cleanApertureWidthN", "cleanApertureWidthD", "cleanApertureHeightN", "cleanApertureHeightD",
                            "horizOffN", "horizOffD", "vertOffN", "vertOffD"};
    for (int i = 0; i < 8; ++i) f[names[i]] = static_cast<int32_t>(u32(buf, 4 * size_t(i)));
    if (trk) trk->info.extra["clap"] = f;
    return;
  }
  if (t == "fiel") {
    int fields = n > 0 ? d[0] : 0, detail = n > 1 ? d[1] : 0;
    f["fields"] = fields;
    f["detail"] = detail;
    f["interlaced"] = fields == 2;
    if (trk) trk->info.extra["fiel"] = f;
    return;
  }
  if (t == "btrt") {
    f["bufferSizeDB"] = static_cast<long long>(u32(buf, 0));
    f["maxBitrate"] = static_cast<long long>(u32(buf, 4));
    f["avgBitrate"] = static_cast<long long>(u32(buf, 8));
    if (trk) trk->info.extra["btrt"] = f;
    return;
  }
  if (t == "chan") {
    f["mChannelLayoutTag"] = strf("0x%08X", u32(buf, p));
    f["mChannelBitmap"] = strf("0x%08X", u32(buf, p + 4));
    f["mNumberChannelDescriptions"] = static_cast<long long>(u32(buf, p + 8));
    return;
  }
  if (t == "chnl") {
    f["stream_structure"] = p < n ? int(d[p]) : 0;
    if (p < n && (d[p] & 1)) f["definedLayout"] = p + 1 < n ? int(d[p + 1]) : 0;
    return;
  }
  if (t == "frma" || t == "mp4a" || t == "glbl") {
    f["hex"] = hexPreview(d, n, 64);
    return;
  }
  if (t == "ftab") {
    uint32_t count = u16(buf, 0);
    f["entry_count"] = static_cast<long long>(count);
    Json arr = Json::array();
    size_t q = 2;
    for (uint32_t i = 0; i < count && q + 3 <= n; ++i) {
      Json ej = Json::object();
      ej["font_ID"] = int(u16(buf, q));
      uint8_t len = d[q + 2];
      ej["font_name"] = readFixedString(d, n, q + 3, len);
      q += 3 + size_t(len);
      arr.push_back(ej);
    }
    f["fonts"] = arr;
    return;
  }
  if (t == "vttC" || t == "vlab") {
    f["text"] = std::string(reinterpret_cast<const char*>(d), n);
    return;
  }
  if (t == "SmDm" || t == "mdcv") {
    size_t q = t == "SmDm" ? 4 : 0;
    const char* names[8] = {"primaryR_x", "primaryR_y", "primaryG_x", "primaryG_y", "primaryB_x", "primaryB_y", "whitePoint_x", "whitePoint_y"};
    for (int i = 0; i < 8; ++i) f[names[i]] = double(u16(buf, q + 2 * size_t(i))) / (t == "SmDm" ? 65536.0 : 50000.0);
    f["luminanceMax"] = t == "SmDm" ? double(u32(buf, q + 16)) / 65536.0 : double(u32(buf, q + 16)) / 10000.0;
    f["luminanceMin"] = t == "SmDm" ? double(u32(buf, q + 20)) / 65536.0 : double(u32(buf, q + 20)) / 10000.0;
    if (trk) trk->info.extra["masteringDisplay"] = f;
    return;
  }
  if (t == "CoLL" || t == "clli") {
    size_t q = t == "CoLL" ? 4 : 0;
    f["maxCLL"] = int(u16(buf, q));
    f["maxFALL"] = int(u16(buf, q + 2));
    if (trk) trk->info.extra["contentLightLevel"] = f;
    return;
  }
  if (t == "dvcC" || t == "dvvC") {
    f["dv_version_major"] = n > 0 ? int(d[0]) : 0;
    f["dv_version_minor"] = n > 1 ? int(d[1]) : 0;
    if (n >= 4) {
      f["dv_profile"] = int(d[2] >> 1);
      f["dv_level"] = int(((d[2] & 1) << 5) | (d[3] >> 3));
      f["rpu_present_flag"] = int((d[3] >> 2) & 1);
      f["el_present_flag"] = int((d[3] >> 1) & 1);
      f["bl_present_flag"] = int(d[3] & 1);
    }
    if (trk) trk->info.extra["dolbyVision"] = f;
    return;
  }
  if (t == "st3d") {
    f["stereo_mode"] = p < n ? int(d[p]) : 0;
    return;
  }
  if (t == "tapt" || t == "clef" || t == "prof" || t == "enof") {
    f["width"] = fixed1616(u32(buf, p));
    f["height"] = fixed1616(u32(buf, p + 4));
    return;
  }
  if (t == "pnot") {
    f["modification_time_iso"] = mp4TimeToIso(u32(buf, 0));
    f["atom_type"] = n >= 10 ? std::string(reinterpret_cast<const char*>(d + 6), 4) : "";
    return;
  }
  if (t == "load") {
    f["preload_start_time"] = static_cast<long long>(u32(buf, 0));
    f["preload_duration"] = static_cast<long long>(u32(buf, 4));
    return;
  }
  if (t == "tlou" || t == "alou") {
    f["hex"] = hexPreview(d + p, n - p, 32);
    return;
  }
  if (t == "name") {
    std::string s(reinterpret_cast<const char*>(d), n);
    if (isPrintable(s)) f["text"] = s;
    return;
  }

  // ---------------------------------------------------------------- unknown
  ++unknownBoxes[t];
  node->name = "Unknown box";
  node->note = "unknown box";
  f["hex"] = hexPreview(d, n, 64);
  Json det = Json::object();
  det["box"] = t;
  det["parent"] = parentType;
  det["size"] = static_cast<unsigned long long>(node->size);
  finding(Severity::Info, "unknown_box", strf("unknown box '%s' (%llu bytes) in %s", t.c_str(), static_cast<unsigned long long>(node->size), parentType.c_str()), h.offset, det, 20);
  (void)parentNode;
}

// ------------------------------------------------------------------ stsd entries
void IsobmffParser::Impl::parseSampleEntries(const BoxHeader& h, uint64_t boxEnd, int depth, Node* node, uint32_t count) {
  uint64_t pos = h.offset + h.headerSize + 8;
  for (uint32_t i = 0; i < count && pos + 8 <= boxEnd; ++i) {
    BoxHeader eh;
    if (!readBoxHeader(*in, pos, boxEnd, &eh)) break;
    if (eh.sizeToEnd) eh.size = boxEnd - pos;
    if (eh.size < eh.headerSize) {
      finding(Severity::Error, "box_size_too_small", "sample entry with invalid size", pos);
      node->truncated = true;
      break;
    }
    uint64_t ee = pos + eh.size;
    Node en;
    en.type = eh.typeStr;
    en.offset = pos;
    en.headerSize = eh.headerSize;
    if (ee > boxEnd) {
      ee = boxEnd;
      en.truncated = true;
      finding(Severity::Error, "box_size_overrun", "sample entry '" + eh.typeStr + "' exceeds stsd", pos);
    }
    en.size = ee - pos;
    parseSampleEntry(eh, ee, depth + 1, &en);
    addChild(node, std::move(en));
    pos = ee;
  }
}

void IsobmffParser::Impl::parseSampleEntry(const BoxHeader& h, uint64_t boxEnd, int depth, Node* node) {
  TrackBuild* trk = (curTrack >= 0 && curTrack < int(tracks.size())) ? &tracks[size_t(curTrack)] : nullptr;
  const std::string& t = h.typeStr;
  std::vector<uint8_t> buf;
  readPayload(h, boxEnd, &buf, 4096);
  const uint8_t* d = buf.data();
  const size_t n = buf.size();
  Json& f = node->fields;
  auto u16 = [&](size_t off) -> uint32_t { return off + 2 <= n ? rd16(d + off) : 0; };
  auto u32 = [&](size_t off) -> uint32_t { return off + 4 <= n ? rd32(d + off) : 0; };
  std::string handler = trk ? trk->handler : "";
  const char* bn = isobmffBoxName(t);
  f["data_reference_index"] = int(u16(6));
  size_t fixed = 8;
  bool isFirstEntry = trk && trk->info.sampleEntry.empty();
  if (isFirstEntry) {
    trk->info.sampleEntry = t;
    trk->info.codec = codecFromSampleEntry(t, 0);
    if (t == "encv") trk->info.kind = StreamDescriptor::Kind::Video;
    if (t == "enca") trk->info.kind = StreamDescriptor::Kind::Audio;
  }
  StreamDescriptor::Kind kind = kindFromHandler(handler);
  if (kind == StreamDescriptor::Kind::Unknown) {
    if (t == "encv" || t == "avc1" || t == "hvc1" || t == "hev1" || t == "mp4v" || t == "av01") kind = StreamDescriptor::Kind::Video;
    else if (t == "enca" || t == "mp4a" || t == "ac-3" || t == "ec-3" || t == "Opus") kind = StreamDescriptor::Kind::Audio;
  }
  if (kind == StreamDescriptor::Kind::Video) {
    node->name = bn && *bn ? bn : "Visual Sample Entry";
    f["width"] = int(u16(8 + 16));
    f["height"] = int(u16(8 + 18));
    f["horizresolution"] = fixed1616(u32(8 + 20));
    f["vertresolution"] = fixed1616(u32(8 + 24));
    f["frame_count"] = int(u16(8 + 32));
    uint8_t nameLen = n > 8 + 34 ? d[8 + 34] : 0;
    if (nameLen > 31) nameLen = 31;
    f["compressorname"] = readFixedString(d, n, 8 + 35, nameLen);
    f["depth"] = int(u16(8 + 66));
    fixed = 8 + 70;
    if (isFirstEntry) {
      trk->info.width = int(u16(8 + 16));
      trk->info.height = int(u16(8 + 18));
      trk->info.extra["compressorname"] = f["compressorname"];
      trk->info.extra["depth"] = f["depth"];
    }
  } else if (kind == StreamDescriptor::Kind::Audio) {
    node->name = bn && *bn ? bn : "Audio Sample Entry";
    int version = int(u16(8));
    f["version"] = version;
    f["revision_level"] = int(u16(10));
    f["vendor"] = n >= 16 ? std::string(reinterpret_cast<const char*>(d + 12), 4) : "";
    int channels = int(u16(16)), sampleSize = int(u16(18));
    f["channelcount"] = channels;
    f["samplesize"] = sampleSize;
    f["compression_id"] = int(static_cast<int16_t>(u16(20)));
    f["packet_size"] = int(u16(22));
    double sampleRate = fixed1616(u32(24));
    f["samplerate"] = sampleRate;
    fixed = 8 + 20;
    if (version == 1) {
      f["samples_per_packet"] = static_cast<long long>(u32(28));
      f["bytes_per_packet"] = static_cast<long long>(u32(32));
      f["bytes_per_frame"] = static_cast<long long>(u32(36));
      f["bytes_per_sample"] = static_cast<long long>(u32(40));
      fixed = 8 + 36;
    } else if (version == 2) {
      uint32_t structSize = u32(28);
      f["sizeOfStructOnly"] = static_cast<long long>(structSize);
      uint64_t bits = n >= 40 ? rd64(d + 32) : 0;
      double rate = 0;
      std::memcpy(&rate, &bits, sizeof(rate));
      f["audioSampleRate"] = rate;
      f["numAudioChannels"] = static_cast<long long>(u32(40));
      f["constBitsPerChannel"] = static_cast<long long>(u32(48));
      f["formatSpecificFlags"] = strf("0x%08X", u32(52));
      f["constBytesPerAudioPacket"] = static_cast<long long>(u32(56));
      f["constLPCMFramesPerAudioPacket"] = static_cast<long long>(u32(60));
      sampleRate = rate;
      channels = int(u32(40));
      sampleSize = int(u32(48));
      fixed = structSize >= 72 && structSize < 4096 ? structSize - 8 + 8 : 8 + 64;
      if (fixed < 72) fixed = 72;
    }
    if (isFirstEntry) {
      trk->info.sampleRate = int(sampleRate + 0.5);
      trk->info.channels = channels;
      trk->info.bitsPerSample = sampleSize;
    }
  } else if (t == "tx3g") {
    node->name = "Timed Text Sample Entry";
    f["displayFlags"] = strf("0x%08X", u32(8));
    f["horizontal_justification"] = n > 12 ? int(static_cast<int8_t>(d[12])) : 0;
    f["vertical_justification"] = n > 13 ? int(static_cast<int8_t>(d[13])) : 0;
    f["background_color_rgba"] = strf("0x%08X", u32(14));
    f["default_text_box"] = strf("%d,%d,%d,%d", int(u16(18)), int(u16(20)), int(u16(22)), int(u16(24)));
    f["font_ID"] = int(u16(30));
    f["font_size"] = n > 33 ? int(d[33]) : 0;
    fixed = 8 + 30;
  } else if (t == "stpp") {
    node->name = "XML Subtitle Sample Entry";
    size_t q = 8;
    f["namespace"] = readCString(d, n, q);
    f["schema_location"] = readCString(d, n, q);
    f["auxiliary_mime_types"] = readCString(d, n, q);
    fixed = q;
  } else if (t == "wvtt") {
    node->name = "WebVTT Sample Entry";
    fixed = 8;
  } else if (t == "mp4s") {
    node->name = "MPEG-4 Systems Sample Entry";
    fixed = 8;
  } else if (t == "tmcd") {
    node->name = "Timecode Sample Entry";
    f["flags"] = strf("0x%08X", u32(12));
    f["timescale"] = static_cast<long long>(u32(16));
    f["frame_duration"] = static_cast<long long>(u32(20));
    f["number_of_frames"] = n > 24 ? int(d[24]) : 0;
    fixed = 8 + 26;
  } else if (t == "mett" || t == "metx" || t == "urim") {
    node->name = "Metadata Sample Entry";
    size_t q = 8;
    if (t == "mett") { f["content_encoding"] = readCString(d, n, q); f["mime_format"] = readCString(d, n, q); }
    else if (t == "metx") { f["content_encoding"] = readCString(d, n, q); f["namespace"] = readCString(d, n, q); f["schema_location"] = readCString(d, n, q); }
    fixed = q;
  } else {
    node->name = bn && *bn ? bn : "Sample Entry";
    f["hex"] = hexPreview(d, n, 64);
    fixed = n;  // do not try to parse children of unknown entries
  }
  uint64_t childStart = h.offset + h.headerSize + fixed;
  if (childStart + 8 <= boxEnd) walk(childStart, boxEnd, depth + 1, node, t);
  if (isFirstEntry) trk->info.extra["sampleEntryFields"] = f;
}

// ------------------------------------------------------------------ ilst items
void IsobmffParser::Impl::decodeIlstItem(const BoxHeader& h, uint64_t boxEnd, int depth, Node* node) {
  (void)depth;
  std::string itemType = h.typeStr;
  std::string keyName;
  const char* known = ilstTagKey(itemType);
  if (metaHandler == "mdta" || !known) {
    uint32_t idx = h.type;
    if (idx >= 1 && idx <= keys.size()) {
      keyName = keys[idx - 1];
      node->type = strf("[%u]", idx);
    }
  }
  if (known) keyName = known;
  node->name = keyName.empty() ? "Metadata item" : "Metadata item: " + keyName;
  if (!keyName.empty()) node->fields["key"] = keyName;
  uint64_t pos = h.offset + h.headerSize;
  Json value;
  std::string mean, name;
  while (pos + 8 <= boxEnd) {
    BoxHeader ch;
    if (!readBoxHeader(*in, pos, boxEnd, &ch)) break;
    if (ch.sizeToEnd) ch.size = boxEnd - pos;
    if (ch.size < ch.headerSize) break;
    uint64_t ce = std::min(boxEnd, pos + ch.size);
    Node cn;
    cn.type = ch.typeStr;
    cn.name = isobmffBoxName(ch.typeStr);
    cn.offset = pos;
    cn.size = ce - pos;
    cn.headerSize = ch.headerSize;
    std::vector<uint8_t> buf;
    readPayload(ch, ce, &buf, 1 << 20);
    const uint8_t* d = buf.data();
    size_t n = buf.size();
    if (ch.typeStr == "data" && n >= 8) {
      uint32_t typeInd = rd32(d) & 0xFFFFFF;
      uint32_t locale = rd32(d + 4);
      cn.fields["type_indicator"] = static_cast<long long>(typeInd);
      cn.fields["locale"] = static_cast<long long>(locale);
      const uint8_t* v = d + 8;
      size_t vn = n - 8;
      Json val;
      switch (typeInd) {
        case 1: cn.fields["type_name"] = "UTF-8"; val = std::string(reinterpret_cast<const char*>(v), vn); break;
        case 2: cn.fields["type_name"] = "UTF-16"; val = hexPreview(v, vn, 32); break;
        case 13: cn.fields["type_name"] = "JPEG"; val = strf("JPEG image, %llu bytes", static_cast<unsigned long long>(ce - pos - ch.headerSize - 8)); break;
        case 14: cn.fields["type_name"] = "PNG"; val = strf("PNG image, %llu bytes", static_cast<unsigned long long>(ce - pos - ch.headerSize - 8)); break;
        case 21: case 65: case 66: case 67: {
          cn.fields["type_name"] = "signed integer";
          int64_t iv = 0;
          for (size_t i = 0; i < vn && i < 8; ++i) iv = (iv << 8) | v[i];
          if (vn == 1) iv = static_cast<int8_t>(v[0]);
          else if (vn == 2) iv = static_cast<int16_t>(rd16(v));
          else if (vn == 4) iv = static_cast<int32_t>(rd32(v));
          val = static_cast<long long>(iv);
          break;
        }
        case 22: case 74: case 75: case 76: case 77: {
          cn.fields["type_name"] = "unsigned integer";
          uint64_t uv = 0;
          for (size_t i = 0; i < vn && i < 8; ++i) uv = (uv << 8) | v[i];
          val = static_cast<unsigned long long>(uv);
          break;
        }
        case 0:
        default: {
          cn.fields["type_name"] = typeInd == 0 ? "implicit/binary" : "other";
          if ((itemType == "trkn" || itemType == "disk") && vn >= 6) {
            Json tj = Json::object();
            tj["number"] = int(rd16(v + 2));
            tj["total"] = int(rd16(v + 4));
            val = tj;
          } else if (itemType == "gnre" && vn >= 2) {
            val = int(rd16(v));
          } else if (itemType == "covr") {
            val = strf("image, %llu bytes", static_cast<unsigned long long>(ce - pos - ch.headerSize - 8));
          } else {
            std::string s(reinterpret_cast<const char*>(v), vn);
            val = isPrintable(s) ? Json(s) : Json(hexPreview(v, vn, 32));
          }
          break;
        }
      }
      cn.fields["value"] = val;
      if (value.isNull()) value = val;
    } else if (ch.typeStr == "mean" && n > 4) {
      mean = std::string(reinterpret_cast<const char*>(d + 4), n - 4);
      cn.fields["text"] = mean;
    } else if (ch.typeStr == "name" && n > 4) {
      name = std::string(reinterpret_cast<const char*>(d + 4), n - 4);
      cn.fields["text"] = name;
    } else {
      cn.fields["hex"] = hexPreview(d, n, 32);
    }
    addChild(node, std::move(cn));
    pos = ce;
  }
  if (itemType == "----" && !name.empty()) keyName = mean.empty() ? name : mean + "." + name;
  if (!keyName.empty() && !value.isNull()) {
    node->fields["value"] = value;
    tags[keyName] = value;
  } else if (!value.isNull()) {
    node->fields["value"] = value;
    tags[itemType] = value;
  }
}

// ------------------------------------------------------------------ IsobmffParser
IsobmffParser::IsobmffParser() : impl_(new Impl) {}
IsobmffParser::~IsobmffParser() = default;

Status IsobmffParser::parse(FileReader& in, const InspectorOptions& options, ContainerReport* report) {
  if (!report) return Status::Error("null report");
  if (!in.isOpen()) return Status::Error("reader not open");
  *impl_ = Impl();
  Impl& im = *impl_;
  im.in = &in;
  im.opt = options;
  im.rep = report;
  im.fileSize = in.size();
  report->format = ContainerFormat::ISOBMFF;
  report->fileSize = in.size();
  report->root = Node();
  report->root.type = "root";
  report->root.name = "ISOBMFF file";
  report->root.size = in.size();
  im.nodeCount = 1;
  im.walk(0, in.size(), 0, &report->root, "root");
  im.finalize();
  return Status::Ok();
}

}  // namespace mats::container
