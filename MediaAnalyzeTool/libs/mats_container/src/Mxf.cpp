#include "mats/container/Mxf.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats::container {

namespace {
const uint8_t kPartitionPrefix[13] = {0x06, 0x0E, 0x2B, 0x34, 0x02, 0x05, 0x01, 0x01, 0x0D, 0x01, 0x02, 0x01, 0x01};

bool isPartitionKey(const uint8_t* k) {
  if (std::memcmp(k, kPartitionPrefix, 13) != 0) return false;
  return (k[13] >= 0x02 && k[13] <= 0x04) && (k[14] >= 0x01 && k[14] <= 0x04);
}

// BER length; returns number of length bytes consumed (0 on error).
int readBer(const uint8_t* d, size_t n, uint64_t* len) {
  if (n == 0) return 0;
  if (d[0] < 0x80) {
    *len = d[0];
    return 1;
  }
  int cnt = d[0] & 0x7F;
  if (cnt == 0 || cnt > 8 || size_t(cnt) + 1 > n) return 0;
  uint64_t v = 0;
  for (int i = 0; i < cnt; ++i) v = (v << 8) | d[1 + i];
  *len = v;
  return cnt + 1;
}

const char* partitionKindName(uint8_t b13) {
  switch (b13) {
    case 0x02: return "Header";
    case 0x03: return "Body";
    case 0x04: return "Footer";
    default: return "Unknown";
  }
}
const char* partitionStatusName(uint8_t b14) {
  switch (b14) {
    case 0x01: return "Open and Incomplete";
    case 0x02: return "Closed and Incomplete";
    case 0x03: return "Open and Complete";
    case 0x04: return "Closed and Complete";
    default: return "Unknown";
  }
}

struct KnownKey {
  const uint8_t key[16];
  const char* name;
};
// Partial set of well known top-level KLV keys (metadata sets use 06 0E 2B 34 02 53 01 01 0D 01 01 01 01 01 xx 00).
std::string klvKeyName(const uint8_t* k) {
  if (isPartitionKey(k)) return std::string(partitionKindName(k[13])) + " Partition Pack (" + partitionStatusName(k[14]) + ")";
  static const uint8_t kPrimer[13] = {0x06, 0x0E, 0x2B, 0x34, 0x02, 0x05, 0x01, 0x01, 0x0D, 0x01, 0x02, 0x01, 0x01};
  if (std::memcmp(k, kPrimer, 13) == 0 && k[13] == 0x05 && k[14] == 0x01) return "Primer Pack";
  if (std::memcmp(k, kPrimer, 13) == 0 && k[13] == 0x11 && k[14] == 0x01) return "Random Index Pack";
  static const uint8_t kFill1[13] = {0x06, 0x0E, 0x2B, 0x34, 0x01, 0x01, 0x01, 0x01, 0x03, 0x01, 0x02, 0x10, 0x01};
  static const uint8_t kFill2[13] = {0x06, 0x0E, 0x2B, 0x34, 0x01, 0x01, 0x01, 0x02, 0x03, 0x01, 0x02, 0x10, 0x01};
  if (std::memcmp(k, kFill1, 13) == 0 || std::memcmp(k, kFill2, 13) == 0) return "KLV Fill";
  static const uint8_t kIndex[13] = {0x06, 0x0E, 0x2B, 0x34, 0x02, 0x53, 0x01, 0x01, 0x0D, 0x01, 0x02, 0x01, 0x01};
  if (std::memcmp(k, kIndex, 13) == 0 && k[13] == 0x10 && k[14] == 0x01) return "Index Table Segment";
  static const uint8_t kSet[12] = {0x06, 0x0E, 0x2B, 0x34, 0x02, 0x53, 0x01, 0x01, 0x0D, 0x01, 0x01, 0x01};
  if (std::memcmp(k, kSet, 12) == 0 && k[12] == 0x01 && k[13] == 0x01) {
    switch (k[14]) {
      case 0x2F: return "Preface";
      case 0x30: return "Identification";
      case 0x18: return "Content Storage";
      case 0x23: return "Essence Container Data";
      case 0x36: return "Material Package";
      case 0x37: return "Source Package";
      case 0x3B: return "Timeline Track";
      case 0x39: return "Event Track";
      case 0x3A: return "Static Track";
      case 0x0F: return "Sequence";
      case 0x11: return "Source Clip";
      case 0x14: return "Timecode Component";
      case 0x44: return "Multiple Descriptor";
      case 0x51: return "MPEG-2 Video Descriptor";
      case 0x28: return "CDCI Essence Descriptor";
      case 0x29: return "RGBA Essence Descriptor";
      case 0x42: return "Generic Sound Essence Descriptor";
      case 0x47: return "AES3 Audio Descriptor";
      case 0x48: return "Wave Audio Descriptor";
      case 0x5A: return "JPEG 2000 Picture Sub-Descriptor";
      case 0x6E: return "AVC Sub-Descriptor";
      case 0x43: return "Generic Data Essence Descriptor";
      case 0x5B: return "VBI Data Descriptor";
      case 0x5C: return "ANC Data Descriptor";
      case 0x7B: return "DM Framework (Descriptive Metadata)";
      case 0x41: return "DM Segment";
      case 0x45: return "DM Source Clip";
      case 0x27: return "Generic Picture Essence Descriptor";
      default: return strf("Structural Metadata Set 0x%02X", k[14]);
    }
  }
  static const uint8_t kEssence[4] = {0x06, 0x0E, 0x2B, 0x34};
  if (std::memcmp(k, kEssence, 4) == 0 && k[4] == 0x01 && k[5] == 0x02 && k[6] == 0x01 && k[7] == 0x01 && k[8] == 0x0D && k[9] == 0x01 && k[10] == 0x03 && k[11] == 0x01) {
    return strf("Essence Element (item type 0x%02X, track 0x%02X%02X)", k[12], k[14], k[15]);
  }
  static const uint8_t kSysItem[9] = {0x06, 0x0E, 0x2B, 0x34, 0x02, 0x05, 0x01, 0x01, 0x0D};
  if (std::memcmp(k, kSysItem, 9) == 0 && k[9] == 0x01 && k[10] == 0x03 && k[11] == 0x01 && k[12] == 0x04) return "System Item (CP)";
  return "";
}
}  // namespace

int64_t mxfFindPartitionPack(const uint8_t* head, size_t n) {
  if (!head || n < 16) return -1;
  size_t limit = std::min<size_t>(n - 16, 65536);
  for (size_t i = 0; i <= limit; ++i)
    if (isPartitionKey(head + i)) return static_cast<int64_t>(i);
  return -1;
}

std::string mxfOperationalPatternName(const uint8_t* ul) {
  static const uint8_t kOpPrefix[7] = {0x06, 0x0E, 0x2B, 0x34, 0x04, 0x01, 0x01};
  if (std::memcmp(ul, kOpPrefix, 7) != 0) return "";
  if (!(ul[8] == 0x0D && ul[9] == 0x01 && ul[10] == 0x02 && ul[11] == 0x01)) return "";
  if (ul[12] == 0x10) return "OPAtom";
  if (ul[12] >= 1 && ul[12] <= 3 && ul[13] >= 1 && ul[13] <= 3) {
    std::string s = "OP";
    s.push_back(static_cast<char>('0' + ul[12]));
    s.push_back(static_cast<char>('a' + ul[13] - 1));
    return s;
  }
  return strf("OP(0x%02X,0x%02X)", ul[12], ul[13]);
}

std::string mxfEssenceContainerName(const uint8_t* ul) {
  static const uint8_t kPrefix[4] = {0x06, 0x0E, 0x2B, 0x34};
  if (std::memcmp(ul, kPrefix, 4) != 0 || ul[4] != 0x04 || ul[5] != 0x01 || ul[6] != 0x01) return "";
  if (!(ul[8] == 0x0D && ul[9] == 0x01 && ul[10] == 0x03 && ul[11] == 0x01 && ul[12] == 0x02)) return "";
  switch (ul[13]) {
    case 0x01: return "D-10 (SMPTE 386M)";
    case 0x02: return "DV (SMPTE 383M)";
    case 0x03: return "D-11 (HDCAM)";
    case 0x04: return ul[14] == 0x60 ? "MPEG ES (SMPTE 381M, frame wrapped)" : "MPEG-2 ES (SMPTE 381M)";
    case 0x05: return "Uncompressed Picture (SMPTE 384M)";
    case 0x06: return "AES3 / BWF Audio (SMPTE 382M)";
    case 0x07: return "MPEG PES (SMPTE 381M)";
    case 0x08: return "MPEG PS (SMPTE 381M)";
    case 0x09: return "MPEG TS (SMPTE 381M)";
    case 0x0A: return "A-law Audio (SMPTE 388M)";
    case 0x0B: return "Encrypted (SMPTE 429-6)";
    case 0x0C: return "JPEG 2000 (SMPTE 422M)";
    case 0x0D: return "VBI Data (SMPTE 436M)";
    case 0x0E: return "ANC Data (SMPTE 436M)";
    case 0x0F: return "DNxHD / VC-3 (SMPTE 2019-4)";
    case 0x10: return "AVC Byte Stream (SMPTE RP 2008)";
    case 0x11: return "VC-3 (SMPTE 2019-4)";
    case 0x12: return "VC-1 (SMPTE 2037)";
    case 0x13: return "Timed Text (SMPTE 429-5)";
    case 0x14: return "Clip-wrapped Aux Data";
    case 0x15: return "VC-2 (Dirac)";
    case 0x16: return "ProRes (SMPTE RDD 44)";
    case 0x17: return "DNxHR";
    case 0x18: return "ACES";
    case 0x19: return "HEVC (SMPTE RDD 46 / ST 2109)";
    case 0x1A: return "Immersive Audio (IAB)";
    case 0x1B: return "JPEG XS";
    case 0x1C: return "JPEG XR";
    case 0x1D: return "FFV1 (RDD 48)";
    case 0x7F: return "Generic Container (multiple wrappings)";
    default: return strf("Essence container 0x%02X", ul[13]);
  }
}

Status MxfParser::parse(FileReader& in, const InspectorOptions& options, ContainerReport* report) {
  if (!report) return Status::Error("null report");
  if (!in.isOpen()) return Status::Error("reader not open");
  (void)options;
  report->format = ContainerFormat::MXF;
  report->fileSize = in.size();
  report->partial = true;
  report->root = Node();
  report->root.type = "root";
  report->root.name = "MXF file (header partition only)";
  report->root.size = in.size();
  std::vector<uint8_t> head;
  size_t headLen = static_cast<size_t>(std::min<uint64_t>(in.size(), 65536 + 16));
  in.readVector(0, headLen, &head);
  int64_t pp = mxfFindPartitionPack(head.data(), head.size());
  auto finding = [&](Severity sev, const std::string& code, const std::string& msg, uint64_t off) {
    Event e;
    e.category = "Container";
    e.code = code;
    e.severity = sev;
    e.message = msg;
    e.source = report->path;
    e.byteOffset = static_cast<int64_t>(off);
    report->findings.push_back(e);
  };
  if (pp < 0) {
    finding(Severity::Error, "mxf_partition_missing", "no partition pack key found", 0);
    return Status::Ok();
  }
  if (pp > 0) {
    Node runIn;
    runIn.type = "run-in";
    runIn.name = "Run-in bytes";
    runIn.offset = 0;
    runIn.size = static_cast<uint64_t>(pp);
    report->root.children.push_back(runIn);
    report->summary["runInBytes"] = static_cast<long long>(pp);
  }
  // Walk KLV packets of the header partition (bounded: stop at the first essence element or after 4096 packets).
  uint64_t pos = static_cast<uint64_t>(pp);
  uint64_t end = in.size();
  int packets = 0;
  bool headerDecoded = false;
  Json essenceList = Json::array();
  uint64_t headerByteCount = 0, headerEnd = 0;
  while (pos + 17 <= end && packets < 4096) {
    const uint8_t* k = in.view(pos, static_cast<size_t>(std::min<uint64_t>(25, end - pos)));
    if (!k) break;
    const size_t avail = static_cast<size_t>(std::min<uint64_t>(25, end - pos));
    if (k[0] != 0x06 || k[1] != 0x0E || k[2] != 0x2B || k[3] != 0x34) {
      finding(Severity::Warning, "mxf_klv_invalid", strf("KLV key at %llu does not start with the SMPTE UL designator", static_cast<unsigned long long>(pos)), pos);
      break;
    }
    uint64_t len = 0;
    int lb = readBer(k + 16, avail - 16, &len);
    if (!lb) {
      finding(Severity::Error, "mxf_klv_invalid", "invalid BER length", pos);
      break;
    }
    Node node;
    node.type = toHex(k, 16, true, "");
    node.name = klvKeyName(k);
    if (node.name.empty()) node.name = "KLV packet";
    node.offset = pos;
    node.headerSize = 16 + static_cast<uint64_t>(lb);
    uint64_t valueOff = pos + node.headerSize;
    bool overrun = len > end - valueOff;
    node.size = node.headerSize + (overrun ? end - valueOff : len);
    if (overrun) {
      node.truncated = true;
      finding(Severity::Error, "box_size_overrun", strf("KLV at %llu declares %llu bytes beyond end of file", static_cast<unsigned long long>(pos), static_cast<unsigned long long>(len)), pos);
      report->truncated = true;
    }
    node.fields = Json::object();
    node.fields["key"] = node.type;
    node.fields["length"] = static_cast<unsigned long long>(len);
    if (isPartitionKey(k) && !headerDecoded) {
      std::vector<uint8_t> v;
      size_t vn = static_cast<size_t>(std::min<uint64_t>(len, 4096));
      if (in.readVector(valueOff, vn, &v) && vn >= 88) {
        const uint8_t* d = v.data();
        Json& f = node.fields;
        f["kind"] = partitionKindName(k[13]);
        f["status"] = partitionStatusName(k[14]);
        f["MajorVersion"] = int(rd16(d));
        f["MinorVersion"] = int(rd16(d + 2));
        f["KAGSize"] = static_cast<long long>(rd32(d + 4));
        f["ThisPartition"] = static_cast<unsigned long long>(rd64(d + 8));
        f["PreviousPartition"] = static_cast<unsigned long long>(rd64(d + 16));
        f["FooterPartition"] = static_cast<unsigned long long>(rd64(d + 24));
        headerByteCount = rd64(d + 32);
        f["HeaderByteCount"] = static_cast<unsigned long long>(headerByteCount);
        f["IndexByteCount"] = static_cast<unsigned long long>(rd64(d + 40));
        f["IndexSID"] = static_cast<long long>(rd32(d + 48));
        f["BodyOffset"] = static_cast<unsigned long long>(rd64(d + 52));
        f["BodySID"] = static_cast<long long>(rd32(d + 60));
        std::string op = mxfOperationalPatternName(d + 64);
        f["OperationalPattern"] = toHex(d + 64, 16, true, "");
        f["OperationalPatternName"] = op;
        uint32_t count = rd32(d + 80), itemSize = rd32(d + 84);
        f["EssenceContainerCount"] = static_cast<long long>(count);
        Json ecs = Json::array();
        for (uint32_t i = 0; i < count && itemSize == 16 && 88 + 16 * size_t(i + 1) <= vn; ++i) {
          Json ec = Json::object();
          ec["ul"] = toHex(d + 88 + 16 * size_t(i), 16, true, "");
          ec["name"] = mxfEssenceContainerName(d + 88 + 16 * size_t(i));
          ecs.push_back(ec);
          essenceList.push_back(ec);
        }
        f["EssenceContainers"] = ecs;
        report->brand = op.empty() ? "MXF" : op;
        report->summary["partitionPack"] = f;
        headerDecoded = true;
        headerEnd = valueOff + len + headerByteCount;
        if (k[13] != 0x02) finding(Severity::Warning, "mxf_header_partition_missing", "first partition pack is not a header partition", pos);
        if (k[14] == 0x01 || k[14] == 0x03) finding(Severity::Info, "mxf_partition_open", "header partition is open (file may be growing / unfinished)", pos);
      } else {
        finding(Severity::Error, "box_size_too_small", "partition pack shorter than 88 bytes", pos);
      }
    }
    const bool isEssence = node.name.rfind("Essence Element", 0) == 0;
    report->root.children.push_back(std::move(node));
    ++packets;
    pos = valueOff + len;
    if (overrun) break;
    // stop after the header partition's metadata (do not scan essence)
    if (headerDecoded && headerEnd && pos >= headerEnd) break;
    if (isEssence) break;
  }
  if (pos < end) {
    Node rest;
    rest.type = "body";
    rest.name = "Remaining partitions / essence (not parsed)";
    rest.offset = pos;
    rest.size = end - pos;
    rest.note = "not parsed (MXF support is partial)";
    report->root.children.push_back(rest);
  }
  report->summary["klvPacketsListed"] = packets;
  report->summary["essenceContainers"] = essenceList;
  report->summary["partial"] = true;
  report->summary["note"] = "MXF: header partition pack decoded only; metadata sets, index tables and essence are not parsed";
  MediaDescriptor& md = report->descriptor;
  md.path = report->path;
  md.container = "mxf";
  md.containerLong = "Material eXchange Format" + (report->brand.empty() || report->brand == "MXF" ? std::string() : " (" + report->brand + ")");
  md.sizeBytes = static_cast<int64_t>(in.size());
  md.metadata = Json::object();
  md.metadata["essenceContainers"] = essenceList;
  finding(Severity::Info, "mxf_partial_support", "MXF structure parsing is partial (header partition pack only)", 0);
  return Status::Ok();
}

}  // namespace mats::container
