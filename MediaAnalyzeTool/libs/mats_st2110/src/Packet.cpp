#include "mats/st2110/Packet.h"

#include <cstdlib>

#include "mats/core/StringUtil.h"

namespace mats {
namespace st2110 {

const char* timestampSourceName(TimestampSource s) {
  switch (s) {
    case TimestampSource::PcapMicro: return "pcap-us";
    case TimestampSource::PcapNano: return "pcap-ns";
    case TimestampSource::Hardware: return "hardware";
    case TimestampSource::Kernel: return "kernel-software";
    case TimestampSource::Userspace: return "userspace-software";
    case TimestampSource::Synthetic: return "synthetic";
    case TimestampSource::Unknown: break;
  }
  return "unknown";
}

bool timestampIsPrecise(TimestampSource s) {
  return s == TimestampSource::PcapNano || s == TimestampSource::Hardware || s == TimestampSource::Synthetic;
}

std::string ipv4ToString(uint32_t ip) {
  return strf("%u.%u.%u.%u", unsigned(ip >> 24), unsigned((ip >> 16) & 0xFF), unsigned((ip >> 8) & 0xFF),
              unsigned(ip & 0xFF));
}

std::string Endpoint::toString() const { return ipv4ToString(ip) + ":" + std::to_string(port); }

bool parseIpv4(const std::string& text, uint32_t* ip) {
  std::vector<std::string> parts = split(trim(text), '.', true);
  if (parts.size() != 4) return false;
  uint32_t v = 0;
  for (const auto& p : parts) {
    if (p.empty() || p.size() > 3) return false;
    for (char c : p)
      if (c < '0' || c > '9') return false;
    int n = std::atoi(p.c_str());
    if (n > 255) return false;
    v = (v << 8) | uint32_t(n);
  }
  *ip = v;
  return true;
}

bool parseEndpoint(const std::string& text, Endpoint* out, int defaultPort) {
  std::string t = trim(text);
  // tolerate "udp://" / "rtp://" prefixes and "@" (VLC style)
  size_t scheme = t.find("://");
  if (scheme != std::string::npos) t = t.substr(scheme + 3);
  if (!t.empty() && t[0] == '@') t = t.substr(1);
  size_t colon = t.rfind(':');
  std::string host = colon == std::string::npos ? t : t.substr(0, colon);
  uint32_t ip = 0;
  if (!parseIpv4(host, &ip)) return false;
  int port = defaultPort;
  if (colon != std::string::npos) {
    std::string ps = t.substr(colon + 1);
    if (ps.empty()) return false;
    for (char c : ps)
      if (c < '0' || c > '9') return false;
    port = std::atoi(ps.c_str());
  }
  if (port < 0 || port > 65535) return false;
  out->ip = ip;
  out->port = uint16_t(port);
  return true;
}

PacketView Packet::view() const {
  PacketView v;
  v.timestampNs = timestampNs;
  v.tsSource = tsSource;
  v.src = src;
  v.dst = dst;
  v.inputId = inputId;
  v.vlanId = vlanId;
  v.dscp = dscp;
  v.ttl = ttl;
  v.wireLength = wireLength;
  v.payload = payload.data();
  v.payloadSize = payload.size();
  return v;
}

Packet Packet::fromView(const PacketView& v) {
  Packet p;
  p.timestampNs = v.timestampNs;
  p.tsSource = v.tsSource;
  p.src = v.src;
  p.dst = v.dst;
  p.inputId = v.inputId;
  p.vlanId = v.vlanId;
  p.dscp = v.dscp;
  p.ttl = v.ttl;
  p.wireLength = v.wireLength;
  if (v.payload && v.payloadSize) p.payload.assign(v.payload, v.payload + v.payloadSize);
  return p;
}

}  // namespace st2110
}  // namespace mats
