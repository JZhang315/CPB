// Small self-contained UDP (multicast) receive/send helpers with per-packet receive timestamps.
//
// Timestamp quality:
//  - Linux: kernel software timestamps via SO_TIMESTAMPNS / recvmsg (CLOCK_REALTIME, i.e. UTC). If the kernel does
//    not deliver one, a steady_clock reading (aligned to the wall clock once at open) is used instead.
//  - Windows: QueryPerformanceCounter reading taken right after the receive call returns, aligned to the wall clock
//    once at open. No NIC hardware timestamps are available through Winsock, so all Windows live timing results are
//    software estimates (jitter of the scheduler / interrupt moderation is included in every measurement).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Platform.h"
#include "mats/core/Status.h"
#include "mats/st2110/Packet.h"

namespace mats {
namespace st2110 {

struct UdpReceiverConfig {
  std::vector<Endpoint> endpoints;          // multicast groups or unicast/local addresses with port (one socket each)
  std::string interfaceIp;                  // local interface address used for IGMP joins ("" = OS default)
  uint32_t sourceIp = 0;                    // SSM source filter (0 = any source / ASM)
  int receiveBufferBytes = 32 * 1024 * 1024;
  int inputId = 0;
  bool kernelTimestamps = true;             // Linux: request SO_TIMESTAMPNS
};

class UdpReceiver {
 public:
  UdpReceiver() = default;
  ~UdpReceiver();
  UdpReceiver(const UdpReceiver&) = delete;
  UdpReceiver& operator=(const UdpReceiver&) = delete;

  Status open(const UdpReceiverConfig& config);
  void close();
  bool isOpen() const { return !sockets_.empty(); }

  // Waits up to timeoutMs for one datagram on any of the sockets.
  // Returns 1 when a packet was stored in *out, 0 on timeout, -1 on error.
  int receive(Packet* out, int timeoutMs);

  // Timestamp source of the most recently received packet.
  TimestampSource timestampSource() const { return lastSource_; }
  uint64_t packetsReceived() const { return packets_; }

  // Current time in the same clock domain as the receive timestamps (wall-aligned ns).
  int64_t nowNs() const;

 private:
  struct Sock {
    SocketHandle fd = kInvalidSocket;
    Endpoint endpoint;
  };
  int readOne(const Sock& s, Packet* out);

  UdpReceiverConfig config_;
  std::vector<Sock> sockets_;
  std::vector<uint8_t> buffer_;
  size_t nextIndex_ = 0;
  uint64_t packets_ = 0;
  TimestampSource lastSource_ = TimestampSource::Unknown;
  int64_t wallOffsetNs_ = 0;  // wall - local clock at open
#if MATS_PLATFORM_WINDOWS
  int64_t qpcFrequency_ = 0;
#endif
};

class UdpSender {
 public:
  UdpSender() = default;
  ~UdpSender();
  UdpSender(const UdpSender&) = delete;
  UdpSender& operator=(const UdpSender&) = delete;

  // `dst` is the default destination for send(). For multicast: TTL, loopback and the outgoing interface apply.
  Status open(const Endpoint& dst, const std::string& interfaceIp = "", int ttl = 16, bool multicastLoop = true);
  Status send(const uint8_t* data, size_t size) { return sendTo(dst_, data, size); }
  Status sendTo(const Endpoint& dst, const uint8_t* data, size_t size);
  void close();
  bool isOpen() const { return fd_ != kInvalidSocket; }
  uint64_t packetsSent() const { return packets_; }

 private:
  SocketHandle fd_ = kInvalidSocket;
  Endpoint dst_;
  uint64_t packets_ = 0;
};

}  // namespace st2110
}  // namespace mats
