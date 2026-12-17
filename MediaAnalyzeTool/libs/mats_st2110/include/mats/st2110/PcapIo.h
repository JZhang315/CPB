// Native pcap / pcapng reader and pcap writer (no libpcap dependency).
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "mats/core/Status.h"
#include "mats/st2110/Packet.h"

namespace mats {
namespace st2110 {

// Link-layer types handled by decodeFrame().
constexpr int kLinkTypeNull = 0;        // BSD loopback
constexpr int kLinkTypeEthernet = 1;
constexpr int kLinkTypeRaw = 101;       // raw IPv4/IPv6
constexpr int kLinkTypeRawAlt = 12;     // some systems use 12 for raw IP
constexpr int kLinkTypeLinuxSll = 113;
constexpr int kLinkTypeLinuxSll2 = 276;
constexpr int kLinkTypeIpv4 = 228;

enum class DecodeResult { Ok, NotIp, Ipv6, Fragment, NotUdp, Truncated, UnsupportedLink };

// Decodes one captured link-layer frame (Ethernet / VLAN / QinQ / SLL / raw IP) down to the UDP payload.
// Only the addressing/payload fields of `out` are written. IPv6 and IP fragments are reported, not decoded.
DecodeResult decodeFrame(int linkType, const uint8_t* data, size_t size, PacketView* out);

struct PcapStats {
  uint64_t frames = 0;           // link-layer frames read
  uint64_t udpPackets = 0;       // delivered UDP datagrams
  uint64_t nonIp = 0;
  uint64_t ipv6Skipped = 0;
  uint64_t fragmentsSkipped = 0;
  uint64_t nonUdp = 0;
  uint64_t truncated = 0;
  uint64_t unsupportedLink = 0;
  uint64_t otherBlocks = 0;      // pcapng blocks that carry no packet (or simple packet blocks without timestamp)
};

class PcapReader {
 public:
  PcapReader() = default;
  ~PcapReader();
  PcapReader(const PcapReader&) = delete;
  PcapReader& operator=(const PcapReader&) = delete;

  Status open(const std::string& path);
  void close();
  bool isOpen() const { return file_ != nullptr; }

  // Reads the next UDP datagram. Returns false at end of file or on error (see status()).
  // The returned view stays valid until the next call.
  bool next(PacketView* out);

  const Status& status() const { return status_; }
  const PcapStats& stats() const { return stats_; }
  bool isPcapng() const { return pcapng_; }
  // Timestamp source of the last delivered packet (PcapNano for ns resolution or finer).
  TimestampSource timestampSource() const { return lastTsSource_; }
  void setInputId(int id) { inputId_ = id; }
  // Optional override: treat all pcap timestamps as hardware/precise (e.g. from a capture card) or not.
  void setAssumePrecise(int mode) { assumePrecise_ = mode; }  // -1 auto (ns => precise), 0 never, 1 always
  uint64_t bytesRead() const { return bytesRead_; }
  uint64_t fileSize() const { return fileSize_; }

 private:
  struct Interface {
    int linkType = kLinkTypeEthernet;
    // timestamp units: value = ticks; ns = ticks * numer / denom (+ offset seconds)
    uint64_t tsPerSecond = 1000000;
    int64_t tsOffsetSec = 0;
  };
  bool readExact(void* dst, size_t n);
  bool nextClassic(PacketView* out);
  bool nextPcapng(PacketView* out);
  bool parseSectionHeader(const uint8_t* body, size_t size);
  void parseInterface(const uint8_t* body, size_t size);
  bool deliver(int linkType, int64_t tsNs, uint64_t tsPerSecond, const uint8_t* data, size_t caplen, uint32_t origLen,
               PacketView* out);
  uint32_t u32(const uint8_t* p) const;
  uint16_t u16(const uint8_t* p) const;

  std::FILE* file_ = nullptr;
  Status status_;
  PcapStats stats_;
  bool pcapng_ = false;
  bool swapped_ = false;
  bool classicNano_ = false;
  int classicLinkType_ = kLinkTypeEthernet;
  std::vector<Interface> interfaces_;
  std::vector<uint8_t> buffer_;
  int inputId_ = 0;
  int assumePrecise_ = -1;
  TimestampSource lastTsSource_ = TimestampSource::Unknown;
  uint64_t bytesRead_ = 0;
  uint64_t fileSize_ = 0;
};

// Builds an Ethernet II (+ optional 802.1Q) / IPv4 / UDP frame. Multicast destinations get the mapped
// 01:00:5e MAC. The IPv4 header checksum is filled in; the UDP checksum is left zero (allowed for IPv4).
std::vector<uint8_t> buildUdpFrame(const Endpoint& src, const Endpoint& dst, const uint8_t* payload, size_t size,
                                   int vlanId = -1, uint16_t ipId = 0, uint8_t ttl = 64, uint8_t dscp = 0);

// Classic pcap writer (Ethernet link type), nanosecond timestamps by default.
class PcapWriter {
 public:
  PcapWriter() = default;
  ~PcapWriter();
  PcapWriter(const PcapWriter&) = delete;
  PcapWriter& operator=(const PcapWriter&) = delete;

  Status open(const std::string& path, bool nanosecond = true, uint32_t snapLen = 65535);
  Status writeFrame(int64_t timestampNs, const uint8_t* frame, size_t size);
  Status writeUdp(int64_t timestampNs, const Endpoint& src, const Endpoint& dst, const uint8_t* payload, size_t size,
                  int vlanId = -1);
  void close();
  uint64_t packetsWritten() const { return packets_; }

 private:
  std::FILE* file_ = nullptr;
  bool nano_ = true;
  uint64_t packets_ = 0;
  uint16_t ipId_ = 0;
};

}  // namespace st2110
}  // namespace mats
