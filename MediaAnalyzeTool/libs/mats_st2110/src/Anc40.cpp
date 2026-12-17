#include "mats/st2110/Anc40.h"

#include <algorithm>

#include "mats/core/BitReader.h"
#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace st2110 {

uint16_t ancWord(uint8_t v) {
  int ones = 0;
  for (uint8_t b = v; b; b = uint8_t(b & (b - 1))) ++ones;
  uint16_t b8 = uint16_t(ones & 1);
  return uint16_t(v | (b8 << 8) | ((b8 ^ 1) << 9));
}

bool ancWordParityOk(uint16_t w) { return ancWord(uint8_t(w & 0xFF)) == (w & 0x3FF); }

uint16_t ancChecksum(uint16_t did, uint16_t sdid, uint16_t dc, const std::vector<uint16_t>& udw) {
  uint32_t sum = (did & 0x1FFu) + (sdid & 0x1FFu) + (dc & 0x1FFu);
  for (uint16_t w : udw) sum += w & 0x1FFu;
  sum &= 0x1FF;
  return uint16_t(sum | ((((sum >> 8) & 1) ^ 1) << 9));
}

namespace {
class BitWriter {
 public:
  void put(uint32_t v, int n) {
    for (int i = n - 1; i >= 0; --i) {
      if ((bits_ & 7) == 0) out_.push_back(0);
      if ((v >> i) & 1) out_.back() = uint8_t(out_.back() | (0x80 >> (bits_ & 7)));
      ++bits_;
    }
  }
  void align32() {
    while (bits_ % 32) put(0, 1);
  }
  std::vector<uint8_t>& bytes() { return out_; }

 private:
  std::vector<uint8_t> out_;
  size_t bits_ = 0;
};
}  // namespace

Status parseRfc8331(const uint8_t* p, size_t size, Rfc8331Header* header, std::vector<AncPacket>* packets) {
  if (size < 8) return Status::Error("RFC 8331 payload shorter than 8 bytes");
  Rfc8331Header h;
  h.extSeqHigh = rd16(p);
  h.length = rd16(p + 2);
  h.ancCount = p[4];
  h.field = p[5] >> 6;
  if (header) *header = h;
  if (size_t(h.length) + 8 > size) return Status::Error("RFC 8331 length exceeds payload");
  BitReader br(p + 8, h.length);
  for (int i = 0; i < h.ancCount; ++i) {
    if (br.bitsLeft() < 32 + 40) return Status::Error(strf("ANC packet %d truncated", i));
    size_t start = br.bitPos();
    AncPacket a;
    a.c = br.flag();
    a.lineNumber = int(br.u(11));
    a.horizontalOffset = int(br.u(12));
    a.s = br.flag();
    a.streamNum = int(br.u(7));
    a.did = uint16_t(br.u(10));
    a.sdid = uint16_t(br.u(10));
    a.dataCount = uint16_t(br.u(10));
    int n = a.dataCount & 0xFF;
    if (br.bitsLeft() < size_t(10) * size_t(n + 1)) return Status::Error(strf("ANC packet %d user data truncated", i));
    a.udw.resize(size_t(n));
    for (int k = 0; k < n; ++k) a.udw[size_t(k)] = uint16_t(br.u(10));
    a.checksum = uint16_t(br.u(10));
    a.parityOk = ancWordParityOk(a.did) && ancWordParityOk(a.sdid) && ancWordParityOk(a.dataCount);
    a.checksumOk = ancChecksum(a.did, a.sdid, a.dataCount, a.udw) == (a.checksum & 0x3FF);
    size_t used = br.bitPos() - start;
    br.skip((32 - used % 32) % 32);
    if (packets) packets->push_back(std::move(a));
  }
  return Status::Ok();
}

std::vector<uint8_t> buildRfc8331Payload(uint16_t extSeqHigh, int field, const std::vector<AncPacket>& packets) {
  BitWriter w;
  for (const AncPacket& a : packets) {
    w.put(a.c ? 1 : 0, 1);
    w.put(uint32_t(a.lineNumber), 11);
    w.put(uint32_t(a.horizontalOffset), 12);
    w.put(a.s ? 1 : 0, 1);
    w.put(uint32_t(a.streamNum), 7);
    uint16_t did = ancWord(uint8_t(a.did));
    uint16_t sdid = ancWord(uint8_t(a.sdid));
    uint16_t dc = ancWord(uint8_t(a.udw.size()));
    w.put(did, 10);
    w.put(sdid, 10);
    w.put(dc, 10);
    for (uint16_t u : a.udw) w.put(u & 0x3FF, 10);
    w.put(ancChecksum(did, sdid, dc, a.udw), 10);
    w.align32();
  }
  std::vector<uint8_t> body = std::move(w.bytes());
  std::vector<uint8_t> out(8 + body.size(), 0);
  wr16(out.data(), extSeqHigh);
  wr16(out.data() + 2, uint16_t(body.size()));
  out[4] = uint8_t(packets.size());
  out[5] = uint8_t((field & 3) << 6);
  std::copy(body.begin(), body.end(), out.begin() + 8);
  return out;
}

AncPacket makeAncPacket(uint8_t did, uint8_t sdid, const std::vector<uint8_t>& data, int line, int hOffset) {
  AncPacket a;
  a.lineNumber = line;
  a.horizontalOffset = hOffset;
  a.did = ancWord(did);
  a.sdid = ancWord(sdid);
  a.dataCount = ancWord(uint8_t(data.size()));
  for (uint8_t b : data) a.udw.push_back(ancWord(b));
  a.checksum = ancChecksum(a.did, a.sdid, a.dataCount, a.udw);
  return a;
}

const char* ancTypeName(uint8_t did, uint8_t sdid) {
  switch ((unsigned(did) << 8) | sdid) {
    case 0x6060: return "Timecode (ST 12-2 ATC)";
    case 0x6101: return "CEA-708 captions (ST 334-1)";
    case 0x6102: return "CEA-608 captions (ST 334-1)";
    case 0x6201: return "Program description (RP 207)";
    case 0x6202: return "Data broadcast (ST 334-1)";
    case 0x6203: return "VBI data (RP 208)";
    case 0x6464: return "LTC (RP 196)";
    case 0x647F: return "VITC (RP 196)";
    case 0x4101: return "Payload ID (ST 352)";
    case 0x4105: return "AFD / bar data (ST 2016-3)";
    case 0x4106: return "Pan-scan (ST 2016-4)";
    case 0x4107: return "SCTE-104 (ST 2010)";
    case 0x4108: return "DVB/SCTE VBI (ST 2031)";
    case 0x4301: return "Inter-station control (BT.1685)";
    case 0x4302: return "OP-47 subtitles (RDD 8)";
    case 0x4303: return "OP-47 multipacket (RDD 8)";
    case 0x4404: return "KLV metadata (RP 214)";
    case 0x4501: case 0x4502: case 0x4503: case 0x4504: case 0x4505:
    case 0x4506: case 0x4507: case 0x4508: case 0x4509: return "Audio metadata (ST 2020)";
    case 0x5001: return "WSS (RDD 8)";
    case 0x5101: return "Film codes (RP 215)";
    default: break;
  }
  if (did >= 0xE4 && did <= 0xE7) return "HD audio data (ST 299)";
  if (did >= 0xE0 && did <= 0xE3) return "HD audio control (ST 299)";
  if (did == 0x80) return "Marked for deletion";
  if (did >= 0x80) return "Type 1 ANC";
  return "Unregistered / unknown";
}

std::string Timecode::toString() const {
  return strf("%02d:%02d:%02d%c%02d", hours, minutes, seconds, dropFrame ? ';' : ':', frames);
}

Timecode timecodeFromFrames(int64_t count, int fps) {
  Timecode tc;
  if (fps <= 0) fps = 30;
  if (count < 0) count = 0;
  tc.frames = int(count % fps);
  int64_t secs = count / fps;
  tc.seconds = int(secs % 60);
  tc.minutes = int((secs / 60) % 60);
  tc.hours = int((secs / 3600) % 24);
  return tc;
}

std::vector<uint8_t> encodeAtc(const Timecode& tc) {
  int n[16] = {0};
  n[0] = tc.frames % 10;
  n[2] = ((tc.frames / 10) & 3) | (tc.dropFrame ? 4 : 0) | (tc.colorFrame ? 8 : 0);
  n[4] = tc.seconds % 10;
  n[6] = (tc.seconds / 10) & 7;
  n[8] = tc.minutes % 10;
  n[10] = (tc.minutes / 10) & 7;
  n[12] = tc.hours % 10;
  n[14] = (tc.hours / 10) & 3;
  for (int i = 0; i < 8; ++i) n[2 * i + 1] = int((tc.userBits >> (4 * i)) & 0xF);
  std::vector<uint8_t> udw(16);
  for (int i = 0; i < 16; ++i) {
    int dbbBit = i < 8 ? (tc.dbb1 >> i) & 1 : (tc.dbb2 >> (i - 8)) & 1;
    udw[size_t(i)] = uint8_t((n[i] << 4) | (dbbBit << 3));
  }
  return udw;
}

bool decodeAtc(const AncPacket& p, Timecode* out) {
  if (p.did8() != 0x60 || p.sdid8() != 0x60 || p.udw.size() < 16) return false;
  int n[16];
  Timecode tc;
  tc.dbb1 = tc.dbb2 = 0;
  for (int i = 0; i < 16; ++i) {
    uint8_t v = uint8_t(p.udw[size_t(i)] & 0xFF);
    n[i] = (v >> 4) & 0xF;
    int bit = (v >> 3) & 1;
    if (i < 8) tc.dbb1 |= bit << i;
    else tc.dbb2 |= bit << (i - 8);
  }
  tc.frames = (n[2] & 3) * 10 + n[0];
  tc.dropFrame = (n[2] & 4) != 0;
  tc.colorFrame = (n[2] & 8) != 0;
  tc.seconds = (n[6] & 7) * 10 + n[4];
  tc.minutes = (n[10] & 7) * 10 + n[8];
  tc.hours = (n[14] & 3) * 10 + n[12];
  tc.userBits = 0;
  for (int i = 0; i < 8; ++i) tc.userBits |= uint32_t(n[2 * i + 1]) << (4 * i);
  if (tc.frames > 59 || tc.seconds > 59 || tc.minutes > 59 || tc.hours > 23) return false;
  *out = tc;
  return true;
}

Json AncStats::toJson() const {
  Json j = Json::object();
  j["rtpPackets"] = rtpPackets;
  j["ancPackets"] = ancPackets;
  j["emptyRtpPackets"] = emptyRtpPackets;
  j["parseErrors"] = parseErrors;
  j["parityErrors"] = parityErrors;
  j["checksumErrors"] = checksumErrors;
  j["undeclaredTypes"] = undeclaredTypes;
  j["lastField"] = lastField;
  Json t = Json::array();
  for (const auto& x : types) {
    Json e = Json::object();
    e["did"] = strf("0x%02X", x.did);
    e["sdid"] = strf("0x%02X", x.sdid);
    e["name"] = x.name;
    e["count"] = x.count;
    e["lastLine"] = x.lastLine;
    e["lastDataCount"] = x.lastDataCount;
    e["checksumErrors"] = x.checksumErrors;
    e["declared"] = x.declared;
    t.push_back(e);
  }
  j["types"] = t;
  if (hasTimecode) {
    j["timecode"] = lastTimecode.toString();
    j["timecodeUserBits"] = strf("%08X", lastTimecode.userBits);
  }
  if (lastAfdCode >= 0) j["afdCode"] = lastAfdCode;
  return j;
}

void AncAnalyzer::setDeclared(const std::vector<std::pair<int, int>>& d) {
  declared_ = d;
  for (auto& t : st_.types)
    for (const auto& x : declared_)
      if (x.first == t.did && x.second == t.sdid) t.declared = true;
}

void AncAnalyzer::resetCounters() {
  AncStats fresh;
  fresh.types = st_.types;
  for (auto& t : fresh.types) {
    t.count = 0;
    t.checksumErrors = 0;
  }
  fresh.hasTimecode = st_.hasTimecode;
  fresh.lastTimecode = st_.lastTimecode;
  fresh.lastAfdCode = st_.lastAfdCode;
  st_ = fresh;
}

AncTypeCount& AncAnalyzer::typeFor(uint8_t did, uint8_t sdid) {
  for (auto& t : st_.types)
    if (t.did == did && t.sdid == sdid) return t;
  AncTypeCount t;
  t.did = did;
  t.sdid = sdid;
  t.name = ancTypeName(did, sdid);
  for (const auto& x : declared_)
    if (x.first == did && x.second == sdid) t.declared = true;
  st_.types.push_back(t);
  return st_.types.back();
}

void AncAnalyzer::onPacket(const PacketView& pv, const RtpHeader& h) {
  ++st_.rtpPackets;
  Rfc8331Header hdr;
  std::vector<AncPacket> pkts;
  Status s = parseRfc8331(pv.payload + h.headerSize, h.payloadSize, &hdr, &pkts);
  if (!s.ok()) {
    ++st_.parseErrors;
    if (events_) events_->emit(Severity::Warning, "anc_parse_error", s.message(), pv.timestampNs);
  }
  st_.lastField = hdr.field;
  if (hdr.ancCount == 0) ++st_.emptyRtpPackets;
  for (const AncPacket& a : pkts) {
    ++st_.ancPackets;
    AncTypeCount& t = typeFor(a.did8(), a.sdid8());
    ++t.count;
    t.lastLine = a.lineNumber;
    t.lastDataCount = a.dataCount8();
    if (!a.parityOk) ++st_.parityErrors;
    if (!a.checksumOk) {
      ++st_.checksumErrors;
      ++t.checksumErrors;
      if (events_)
        events_->emit(Severity::Warning, "anc_checksum_error",
                      strf("ANC checksum error (DID 0x%02X SDID 0x%02X)", a.did8(), a.sdid8()), pv.timestampNs);
    }
    if (!declared_.empty() && !t.declared) ++st_.undeclaredTypes;
    Timecode tc;
    if (decodeAtc(a, &tc)) {
      st_.hasTimecode = true;
      st_.lastTimecode = tc;
    }
    if (a.did8() == 0x41 && a.sdid8() == 0x05 && !a.udw.empty()) st_.lastAfdCode = (a.udw[0] >> 3) & 0xF;
  }
}

}  // namespace st2110
}  // namespace mats
