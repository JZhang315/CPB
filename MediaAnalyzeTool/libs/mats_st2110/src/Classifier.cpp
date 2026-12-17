#include "mats/st2110/Classifier.h"

#include <cmath>

#include "mats/st2110/Anc40.h"
#include "mats/st2110/Hbrmt.h"
#include "mats/st2110/Jxs22.h"
#include "mats/st2110/Ptp.h"
#include "mats/st2110/Rfc4175.h"
#include "mats/st2110/Rtp.h"

namespace mats {
namespace st2110 {

namespace {

bool isTsPayload(const uint8_t* d, size_t n) {
  if (n == 0 || n % 188 != 0) return false;
  for (size_t i = 0; i < n; i += 188)
    if (d[i] != 0x47) return false;
  return true;
}

bool isStrictAnc(const uint8_t* d, size_t n, bool* keepAlive) {
  *keepAlive = false;
  Rfc8331Header h;
  std::vector<AncPacket> pk;
  if (!parseRfc8331(d, n, &h, &pk).ok()) return false;
  if (size_t(h.length) + 8 != n) return false;
  if ((d[5] & 0x3F) != 0 || d[6] != 0 || d[7] != 0) return false;  // reserved bits
  if (h.ancCount == 0) {
    *keepAlive = h.length == 0;
    return false;
  }
  for (const auto& a : pk)
    if (!a.parityOk || !a.checksumOk) return false;
  return true;
}

bool isStrict4175(const uint8_t* d, size_t n) {
  Rfc4175Packet r;
  if (!parseRfc4175(d, n, &r)) return false;
  if (r.trailingBytes != 0 || r.srdCount > 3) return false;
  for (int i = 0; i < r.srdCount; ++i)
    if (r.srd[i].length == 0) return false;
  return true;
}

}  // namespace

ClassifyResult classifyFlow(const std::vector<Packet>& packets, bool final) {
  ClassifyResult res;
  if (packets.empty()) return res;
  const Packet& p0 = packets.front();
  auto decide = [&res](FlowProtocol p, const char* why) {
    res.decided = true;
    res.protocol = p;
    res.reason = why;
    return res;
  };

  // PTP
  bool ptpPort = p0.dst.port == kPtpEventPort || p0.dst.port == kPtpGeneralPort || p0.src.port == kPtpEventPort ||
                 p0.src.port == kPtpGeneralPort;
  if (ptpPort) {
    PtpMessage m;
    if (parsePtp(p0.payload.data(), p0.payload.size(), &m)) return decide(FlowProtocol::Ptp, "PTPv2 header on UDP 319/320");
  }
  if (isTsPayload(p0.payload.data(), p0.payload.size())) return decide(FlowProtocol::MpegTsUdp, "188-byte TS packets");
  if (looksLikeRtcp(p0.payload.data(), p0.payload.size())) return decide(FlowProtocol::Rtcp, "RTCP packet type");

  std::vector<RtpHeader> hdr(packets.size());
  for (size_t i = 0; i < packets.size(); ++i) {
    if (!parseRtp(packets[i].payload.data(), packets[i].payload.size(), &hdr[i]))
      return decide(FlowProtocol::UdpOther, "not RTP");
  }
  const RtpHeader& h0 = hdr[0];
  const uint8_t* d0 = p0.payload.data() + h0.headerSize;
  size_t n0 = h0.payloadSize;

  if (isTsPayload(d0, n0)) return decide(FlowProtocol::MpegTsRtp, "RTP payload of 188-byte TS packets");

  HbrmtHeader hb;
  if ((n0 == 8 + kHbrmtMediaBytes || n0 == 12 + kHbrmtMediaBytes) && parseHbrmtHeader(d0, n0, &hb) &&
      hb.headerSize + kHbrmtMediaBytes == n0)
    return decide(FlowProtocol::St2022_6, "HBRMT header + 1376 byte payload");

  bool keepAlive = false;
  bool anyKeepAlive = false;
  for (size_t i = 0; i < packets.size(); ++i) {
    const uint8_t* d = packets[i].payload.data() + hdr[i].headerSize;
    if (isStrictAnc(d, hdr[i].payloadSize, &keepAlive)) return decide(FlowProtocol::St2110_40, "RFC 8331 ANC packet(s)");
    anyKeepAlive = anyKeepAlive || keepAlive;
  }

  // RFC 4175: two consecutive packets with the same RTP timestamp both parse exactly (or one large packet when final)
  for (size_t i = 1; i < packets.size(); ++i) {
    if (hdr[i].timestamp != hdr[i - 1].timestamp) continue;
    const uint8_t* a = packets[i - 1].payload.data() + hdr[i - 1].headerSize;
    const uint8_t* b = packets[i].payload.data() + hdr[i].headerSize;
    if (isStrict4175(a, hdr[i - 1].payloadSize) && isStrict4175(b, hdr[i].payloadSize))
      return decide(FlowProtocol::St2110_20, "RFC 4175 SRD headers");
  }

  // RFC 9134 JPEG XS
  for (size_t i = 0; i < packets.size(); ++i) {
    const uint8_t* d = packets[i].payload.data() + hdr[i].headerSize;
    JxsHeader j;
    if (parseJxsHeader(d, hdr[i].payloadSize, &j) && j.sepCounter == 0 && j.packetCounter == 0 &&
        hdr[i].payloadSize >= 6 && d[4] == 0xFF && d[5] == 0x10)
      return decide(FlowProtocol::St2110_22, "RFC 9134 header + JPEG XS SOC marker");
  }
  if (packets.size() >= 4) {
    int consecutive = 0;
    for (size_t i = 1; i < packets.size(); ++i) {
      JxsHeader a, b;
      if (hdr[i].timestamp != hdr[i - 1].timestamp) continue;
      if (!parseJxsHeader(packets[i - 1].payload.data() + hdr[i - 1].headerSize, hdr[i - 1].payloadSize, &a) ||
          !parseJxsHeader(packets[i].payload.data() + hdr[i].headerSize, hdr[i].payloadSize, &b))
        continue;
      if (((b.sepCounter << 11) | b.packetCounter) == ((a.sepCounter << 11) | a.packetCounter) + 1 &&
          a.frameCounter == b.frameCounter)
        ++consecutive;
    }
    if (consecutive >= 3) return decide(FlowProtocol::St2110_22, "RFC 9134 packet counters");
  }

  // ST 2110-30: constant size, constant timestamp step
  if (packets.size() >= 3) {
    bool constant = true;
    int64_t step = int64_t(int32_t(hdr[1].timestamp - hdr[0].timestamp));
    for (size_t i = 1; i < packets.size() && constant; ++i) {
      int64_t s = int64_t(int32_t(hdr[i].timestamp - hdr[i - 1].timestamp));
      int64_t seqStep = seqDiff(hdr[i].sequence, hdr[i - 1].sequence, 16);
      if (hdr[i].payloadSize != n0 || seqStep != 1 || s != step) constant = false;
    }
    if (constant && step > 0 && step <= 960 && n0 % size_t(step) == 0) {
      size_t bpf = n0 / size_t(step);
      AudioFormat a;
      if (bpf % 3 == 0 && bpf / 3 >= 1 && bpf / 3 <= 64) {
        a.encoding = "L24";
        a.channels = int(bpf / 3);
      } else if (bpf % 2 == 0 && bpf / 2 >= 1 && bpf / 2 <= 64) {
        a.encoding = "L16";
        a.channels = int(bpf / 2);
      }
      if (!a.encoding.empty()) {
        double interval = double(packets.back().timestampNs - p0.timestampNs) / double(packets.size() - 1);
        a.sampleRate = 48000;
        if (interval > 0) {
          double rate = double(step) / (interval / 1e9);
          const int cands[3] = {44100, 48000, 96000};
          double best = 1e18;
          for (int c : cands)
            if (std::fabs(rate - c) < best) {
              best = std::fabs(rate - c);
              a.sampleRate = c;
            }
        }
        a.ptimeMs = 1000.0 * double(step) / double(a.sampleRate);
        a.source = "heuristic";
        res.audio = a;
        return decide(FlowProtocol::St2110_30, "constant L16/L24 packet size and timestamp step");
      }
    }
  }

  if (final) {
    if (anyKeepAlive) return decide(FlowProtocol::St2110_40, "RFC 8331 empty packets");
    return decide(FlowProtocol::RtpOther, "RTP, payload format not recognised");
  }
  return res;
}

}  // namespace st2110
}  // namespace mats
