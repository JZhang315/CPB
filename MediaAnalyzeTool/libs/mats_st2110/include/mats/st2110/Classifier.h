// Heuristic flow classification for flows without SDP.
#pragma once
#include <string>
#include <vector>

#include "mats/st2110/Packet.h"
#include "mats/st2110/Types.h"

namespace mats {
namespace st2110 {

struct ClassifyResult {
  bool decided = false;
  FlowProtocol protocol = FlowProtocol::Unknown;
  AudioFormat audio;        // for -30 (estimated encoding / channels / packet time)
  std::string reason;
};

// Classifies a flow from its first packets (same 5-tuple/SSRC, arrival order). With `final` set the classifier must
// decide (falls back to RtpOther / UdpOther).
//  - PTP: UDP 319/320 with a valid PTPv2 header
//  - MPEG-TS: payload of 188-byte packets with sync bytes (plain UDP or RTP)
//  - RTCP: RTP version 2 with packet type 200..207
//  - ST 2022-6: RTP payload = HBRMT header + 1376 bytes
//  - ST 2110-40: RFC 8331 payload whose length/ANC_Count/parity/checksums are all consistent
//  - ST 2110-20: RFC 4175 SRD chain exactly covering the payload in two packets with the same RTP timestamp
//  - ST 2110-22: RFC 9134 header followed by the JPEG XS SOC marker, or consecutive packet counters
//  - ST 2110-30: constant payload size and RTP timestamp step consistent with L16/L24 at 44.1/48/96 kHz
ClassifyResult classifyFlow(const std::vector<Packet>& packets, bool final);

}  // namespace st2110
}  // namespace mats
