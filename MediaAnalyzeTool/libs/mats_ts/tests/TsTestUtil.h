#pragma once
// Helpers for building synthetic transport streams in tests.
#include <algorithm>
#include <cstdint>
#include <functional>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "mats/core/Bytes.h"
#include "mats/core/Crc32.h"
#include "mats/core/FileUtil.h"

namespace tsutil {

using Bytes = std::vector<uint8_t>;

inline std::string testdata(const std::string& name) { return std::string(MATS_TESTDATA_DIR) + "/" + name; }

inline Bytes fromHex(const std::string& hex) {
  Bytes out;
  int hi = -1;
  for (char c : hex) {
    int v;
    if (c >= '0' && c <= '9') v = c - '0';
    else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
    else continue;
    if (hi < 0) hi = v;
    else {
      out.push_back(uint8_t(hi << 4 | v));
      hi = -1;
    }
  }
  return out;
}

struct PacketSpec {
  uint16_t pid = 0;
  bool pusi = false;
  bool tei = false;
  uint8_t scrambling = 0;
  uint8_t cc = 0;
  bool payload = true;
  bool adaptation = false;
  bool discontinuity = false;
  bool randomAccess = false;
  int64_t pcr = -1;  // 27 MHz
  Bytes data;        // payload bytes (padded with 0xFF / adaptation stuffing)
  bool stuffWithAf = false;  // true: pad with adaptation field stuffing (PES), false: 0xFF payload stuffing (sections)
};

inline Bytes makePacket(const PacketSpec& s) {
  Bytes p(188, 0xFF);
  p[0] = 0x47;
  p[1] = uint8_t((s.tei ? 0x80 : 0) | (s.pusi ? 0x40 : 0) | ((s.pid >> 8) & 0x1F));
  p[2] = uint8_t(s.pid & 0xFF);
  size_t pos = 4;
  // adaptation field content
  Bytes af;
  bool needAf = s.adaptation || s.pcr >= 0 || s.discontinuity || s.randomAccess;
  if (needAf) {
    uint8_t flags = uint8_t((s.discontinuity ? 0x80 : 0) | (s.randomAccess ? 0x40 : 0) | (s.pcr >= 0 ? 0x10 : 0));
    af.push_back(flags);
    if (s.pcr >= 0) {
      int64_t base = s.pcr / 300, ext = s.pcr % 300;
      af.push_back(uint8_t(base >> 25));
      af.push_back(uint8_t(base >> 17));
      af.push_back(uint8_t(base >> 9));
      af.push_back(uint8_t(base >> 1));
      af.push_back(uint8_t(((base & 1) << 7) | 0x7E | ((ext >> 8) & 1)));
      af.push_back(uint8_t(ext));
    }
  }
  size_t dataLen = s.payload ? s.data.size() : 0;
  if (dataLen > 184) dataLen = 184;
  if (s.payload && s.stuffWithAf && dataLen + (needAf ? 1 + af.size() : 0) < 184) {
    // pad with adaptation field stuffing so the payload fills the end of the packet
    size_t afTotal = 184 - dataLen;  // includes the length byte
    if (!needAf) {
      needAf = true;
      if (afTotal >= 2) af.push_back(0x00);
    }
    while (af.size() + 1 < afTotal) af.push_back(0xFF);
  }
  if (!s.payload) {
    needAf = true;
    if (af.empty()) af.push_back(0x00);
    while (af.size() < 183) af.push_back(0xFF);
  }
  uint8_t afc = uint8_t((needAf ? 2 : 0) | (s.payload ? 1 : 0));
  p[3] = uint8_t((s.scrambling << 6) | (afc << 4) | (s.cc & 0x0F));
  if (needAf) {
    p[pos++] = uint8_t(af.size());
    std::memcpy(&p[pos], af.data(), af.size());
    pos += af.size();
  }
  if (s.payload && dataLen) std::memcpy(&p[pos], s.data.data(), std::min(dataLen, 188 - pos));
  return p;
}

// Long-form PSI section with CRC.
inline Bytes makeSection(uint8_t tid, uint16_t ext, uint8_t version, uint8_t secNum, uint8_t lastSec, const Bytes& body,
                         bool privateBit = false) {
  Bytes s;
  size_t len = 5 + body.size() + 4;
  s.push_back(tid);
  s.push_back(uint8_t(0x80 | (privateBit ? 0x40 : 0) | 0x30 | ((len >> 8) & 0x0F)));
  s.push_back(uint8_t(len & 0xFF));
  s.push_back(uint8_t(ext >> 8));
  s.push_back(uint8_t(ext));
  s.push_back(uint8_t(0xC1 | ((version & 0x1F) << 1)));
  s.push_back(secNum);
  s.push_back(lastSec);
  s.insert(s.end(), body.begin(), body.end());
  uint32_t crc = mats::crc32Mpeg2(s.data(), s.size());
  s.push_back(uint8_t(crc >> 24));
  s.push_back(uint8_t(crc >> 16));
  s.push_back(uint8_t(crc >> 8));
  s.push_back(uint8_t(crc));
  return s;
}

inline Bytes makePat(uint16_t tsid, uint8_t version, const std::vector<std::pair<uint16_t, uint16_t>>& programs) {
  Bytes body;
  for (auto& p : programs) {
    body.push_back(uint8_t(p.first >> 8));
    body.push_back(uint8_t(p.first));
    body.push_back(uint8_t(0xE0 | (p.second >> 8)));
    body.push_back(uint8_t(p.second));
  }
  return makeSection(0x00, tsid, version, 0, 0, body);
}

struct EsSpec {
  uint8_t streamType;
  uint16_t pid;
  Bytes descriptors;
};

inline Bytes makePmt(uint16_t program, uint8_t version, uint16_t pcrPid, const std::vector<EsSpec>& es, const Bytes& progDesc = Bytes()) {
  Bytes body;
  body.push_back(uint8_t(0xE0 | (pcrPid >> 8)));
  body.push_back(uint8_t(pcrPid));
  body.push_back(uint8_t(0xF0 | (progDesc.size() >> 8)));
  body.push_back(uint8_t(progDesc.size()));
  body.insert(body.end(), progDesc.begin(), progDesc.end());
  for (auto& e : es) {
    body.push_back(e.streamType);
    body.push_back(uint8_t(0xE0 | (e.pid >> 8)));
    body.push_back(uint8_t(e.pid));
    body.push_back(uint8_t(0xF0 | (e.descriptors.size() >> 8)));
    body.push_back(uint8_t(e.descriptors.size()));
    body.insert(body.end(), e.descriptors.begin(), e.descriptors.end());
  }
  return makeSection(0x02, program, version, 0, 0, body);
}

// Splits a section into TS packets (pointer_field 0 in the first packet, 0xFF stuffing at the end).
inline std::vector<Bytes> packetizeSection(uint16_t pid, const Bytes& section, uint8_t& cc) {
  std::vector<Bytes> out;
  size_t pos = 0;
  bool first = true;
  while (pos < section.size() || first) {
    PacketSpec s;
    s.pid = pid;
    s.pusi = first;
    s.cc = cc;
    cc = uint8_t((cc + 1) & 0x0F);
    if (first) s.data.push_back(0x00);
    size_t room = 184 - s.data.size();
    size_t take = std::min(room, section.size() - pos);
    s.data.insert(s.data.end(), section.begin() + std::ptrdiff_t(pos), section.begin() + std::ptrdiff_t(pos + take));
    pos += take;
    out.push_back(makePacket(s));
    first = false;
  }
  return out;
}

inline void writePts(uint8_t* p, uint8_t prefix, int64_t pts) {
  p[0] = uint8_t((prefix << 4) | (((pts >> 30) & 7) << 1) | 1);
  p[1] = uint8_t(pts >> 22);
  p[2] = uint8_t((((pts >> 15) & 0x7F) << 1) | 1);
  p[3] = uint8_t(pts >> 7);
  p[4] = uint8_t(((pts & 0x7F) << 1) | 1);
}

inline Bytes makePes(uint8_t streamId, int64_t pts, int64_t dts, const Bytes& payload, bool bounded = true) {
  Bytes h = {0x00, 0x00, 0x01, streamId, 0, 0, 0x84, 0x00, 0x00};
  if (pts >= 0 && dts >= 0) {
    h[7] = 0xC0;
    h[8] = 10;
    h.resize(19);
    writePts(&h[9], 3, pts);
    writePts(&h[14], 1, dts);
  } else if (pts >= 0) {
    h[7] = 0x80;
    h[8] = 5;
    h.resize(14);
    writePts(&h[9], 2, pts);
  }
  h.insert(h.end(), payload.begin(), payload.end());
  if (bounded) {
    size_t len = h.size() - 6;
    h[4] = uint8_t(len >> 8);
    h[5] = uint8_t(len);
  }
  return h;
}

// Splits a PES packet into TS packets using adaptation-field stuffing; optional PCR in the first packet.
inline std::vector<Bytes> packetizePes(uint16_t pid, const Bytes& pes, uint8_t& cc, int64_t pcr = -1) {
  std::vector<Bytes> out;
  size_t pos = 0;
  bool first = true;
  while (pos < pes.size()) {
    PacketSpec s;
    s.pid = pid;
    s.pusi = first;
    s.cc = cc;
    s.stuffWithAf = true;
    if (first && pcr >= 0) s.pcr = pcr;
    cc = uint8_t((cc + 1) & 0x0F);
    size_t room = 184 - ((first && pcr >= 0) ? 8 : 0);
    size_t take = std::min(room, pes.size() - pos);
    s.data.assign(pes.begin() + std::ptrdiff_t(pos), pes.begin() + std::ptrdiff_t(pos + take));
    pos += take;
    out.push_back(makePacket(s));
    first = false;
  }
  return out;
}

inline void append(Bytes& out, const std::vector<Bytes>& pkts) {
  for (auto& p : pkts) out.insert(out.end(), p.begin(), p.end());
}
inline void append(Bytes& out, const Bytes& p) { out.insert(out.end(), p.begin(), p.end()); }

inline bool loadFile(const std::string& path, Bytes* out) { return mats::readFile(path, out).ok(); }

// Constant bitrate synthetic stream: PAT, PMT (program 1, PMT PID 0x100), H.264 video PID 0x101 (one small PES per
// frame), PCR on adaptation-only packets of the video PID, null packets as filler. PCR values are exact for the packet
// position, so PCR accuracy is perfect unless a test perturbs them.
struct SynthStream {
  double rateBps = 2e6;
  double patMs = 100, pmtMs = 100, pcrMs = 20, pesMs = 40;
  uint16_t pmtPid = 0x100, videoPid = 0x101;
  int64_t pcrBase = 27000000;  // 1 s
  // return false to replace the item by a null packet. kinds: 'A' PAT, 'M' PMT, 'C' PCR, 'V' video PES
  std::function<bool(char kind, double t)> keep;
  // allows tweaking each emitted packet (index, kind, packet)
  std::function<void(size_t idx, char kind, Bytes& pkt)> mutate;

  Bytes build(double seconds) {
    Bytes out;
    const double pktSec = 188.0 * 8.0 / rateBps;
    const size_t n = size_t(seconds / pktSec);
    double nextPat = 0, nextPmt = 0, nextPcr = 0, nextPes = 0;
    uint8_t ccPat = 0, ccPmt = 0, ccVid = 0, ccNull = 0;
    Bytes pat = makePat(1, 0, {{1, pmtPid}});
    Bytes pmt = makePmt(1, 0, videoPid, {{0x1B, videoPid, {}}});
    for (size_t i = 0; i < n; ++i) {
      const double t = double(i) * pktSec;
      char kind = 'N';
      Bytes pkt;
      if (t >= nextPat) {
        nextPat += patMs / 1000.0;
        kind = 'A';
        if (!keep || keep(kind, t)) pkt = packetizeSection(0, pat, ccPat)[0];
      } else if (t >= nextPmt) {
        nextPmt += pmtMs / 1000.0;
        kind = 'M';
        if (!keep || keep(kind, t)) pkt = packetizeSection(pmtPid, pmt, ccPmt)[0];
      } else if (t >= nextPcr) {
        nextPcr += pcrMs / 1000.0;
        kind = 'C';
        if (!keep || keep(kind, t)) {
          PacketSpec s;
          s.pid = videoPid;
          s.payload = false;
          s.cc = uint8_t((ccVid + 15) & 0x0F);  // adaptation only: CC not incremented
          s.pcr = pcrBase + int64_t(double(i) * 188.0 * 8.0 * 27e6 / rateBps + 0.5);
          pkt = makePacket(s);
        }
      } else if (t >= nextPes) {
        nextPes += pesMs / 1000.0;
        kind = 'V';
        if (!keep || keep(kind, t)) {
          int64_t pts = (pcrBase / 300 + int64_t(t * 90000.0) + 45000) % (int64_t(1) << 33);
          Bytes es = {0x00, 0x00, 0x00, 0x01, 0x09, 0xF0, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84};
          pkt = packetizePes(videoPid, makePes(0xE0, pts, -1, es), ccVid)[0];
        }
      }
      if (pkt.empty()) {
        PacketSpec s;
        s.pid = 0x1FFF;
        s.cc = ccNull;
        pkt = makePacket(s);
        if (kind != 'N') kind = 'n';
      }
      if (mutate) mutate(i, kind, pkt);
      out.insert(out.end(), pkt.begin(), pkt.end());
    }
    return out;
  }
};

}  // namespace tsutil
