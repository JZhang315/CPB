// Common packet representation shared by pcap/pcapng input, live UDP input and the test-pattern generator.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mats {
namespace st2110 {

// Where a receive timestamp comes from. Only Hardware / PcapNano (assumed hardware capture) / Synthetic timestamps
// are precise enough for ST 2110-21 measurements; everything else is flagged "estimated" by the analysers.
enum class TimestampSource {
  Unknown = 0,
  PcapMicro,   // pcap/pcapng with microsecond resolution
  PcapNano,    // pcap/pcapng with nanosecond (or finer) resolution - assumed to come from a capture NIC
  Hardware,    // NIC hardware timestamp (live)
  Kernel,      // kernel software timestamp (SO_TIMESTAMPNS)
  Userspace,   // user space clock read after recv() (steady_clock / QueryPerformanceCounter)
  Synthetic,   // ideal timestamps from the test-pattern generator
};
const char* timestampSourceName(TimestampSource s);
// True when the timestamps are considered precise (hardware / ns capture / synthetic).
bool timestampIsPrecise(TimestampSource s);

// IPv4 address (host byte order) + UDP port.
struct Endpoint {
  uint32_t ip = 0;
  uint16_t port = 0;

  Endpoint() = default;
  Endpoint(uint32_t ipAddr, uint16_t udpPort) : ip(ipAddr), port(udpPort) {}
  bool operator==(const Endpoint& o) const { return ip == o.ip && port == o.port; }
  bool operator!=(const Endpoint& o) const { return !(*this == o); }
  bool operator<(const Endpoint& o) const { return ip != o.ip ? ip < o.ip : port < o.port; }
  bool isMulticast() const { return (ip >> 28) == 0xE; }
  std::string toString() const;  // "239.1.1.1:5004"
};

std::string ipv4ToString(uint32_t ip);
bool parseIpv4(const std::string& text, uint32_t* ip);
// "239.1.1.1:5004" (port mandatory unless defaultPort >= 0).
bool parseEndpoint(const std::string& text, Endpoint* out, int defaultPort = -1);

// Non-owning view of one received UDP datagram. The payload pointer is valid only during the callback / until the
// producing reader advances.
struct PacketView {
  int64_t timestampNs = 0;                       // receive time, ns since epoch (TAI or UTC; see docs/ST2110.md)
  TimestampSource tsSource = TimestampSource::Unknown;
  Endpoint src;
  Endpoint dst;
  int inputId = 0;                               // capture input / network index
  int vlanId = -1;                               // outer VLAN id or -1
  uint8_t dscp = 0;
  uint8_t ttl = 0;
  uint32_t wireLength = 0;                       // L2 frame length in bytes (0 = unknown -> payload + 42)
  const uint8_t* payload = nullptr;              // UDP payload
  size_t payloadSize = 0;

  uint32_t wireBytes() const { return wireLength ? wireLength : uint32_t(payloadSize + 42); }
};

// Owning packet (for queues between threads).
struct Packet {
  int64_t timestampNs = 0;
  TimestampSource tsSource = TimestampSource::Unknown;
  Endpoint src;
  Endpoint dst;
  int inputId = 0;
  int vlanId = -1;
  uint8_t dscp = 0;
  uint8_t ttl = 0;
  uint32_t wireLength = 0;
  std::vector<uint8_t> payload;

  PacketView view() const;
  static Packet fromView(const PacketView& v);
};

// Consumer interface.
class PacketSink {
 public:
  virtual ~PacketSink() = default;
  virtual void onPacket(const PacketView& packet) = 0;
};

// TAI - UTC offset in seconds valid since 2017-01-01 (no leap second announced since).
constexpr int64_t kTaiUtcOffsetSec = 37;

}  // namespace st2110
}  // namespace mats
