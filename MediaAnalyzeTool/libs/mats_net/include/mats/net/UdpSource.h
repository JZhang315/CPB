// UDP input (IPv4/IPv6 unicast + multicast, SSM) with inter-arrival statistics, input loss detection,
// optional RTP depacketisation (auto-detected or forced) and the RFC 4445 MDI meter.
#pragma once
#include <memory>
#include <string>

#include "mats/net/InputSource.h"
#include "mats/net/MdiMeter.h"
#include "mats/net/Rtp.h"

namespace mats {
namespace net {

class UdpSource : public InputSource {
 public:
  // url: udp://[src@]host:port?ifaddr=&buffer=&timeout=&fifo=&rtp=&reorder=&mdi=&df=&nominal=
  explicit UdpSource(const std::string& url, const SourceOptions& options = SourceOptions());
  ~UdpSource() override;

  Status open() override;
  void close() override;
  void interrupt() override;
  Status read(DataChunk* chunk, int timeoutMs) override;
  std::string description() const override;
  const QosStats* qos() const override;
  QosStats qosSnapshot() const override;
  bool isNetwork() const override { return true; }

  bool rtpActive() const;        // RTP header parsing active (forced or detected)
  bool isMulticast() const;
  std::string groupAddress() const;
  int localPort() const;         // bound port (useful with port 0)
  const MdiMeter* mdiMeter() const;  // nullptr when disabled; reading thread only (use qosSnapshot().mdi elsewhere)
  const ParsedUrl& parsedUrl() const;

 protected:
  struct Impl;
  Impl* impl() { return impl_.get(); }
  const Impl* impl() const { return impl_.get(); }
  // Called from the receive loop on every iteration (RtpSource drains its FEC sockets here).
  virtual void onPollExtra(int /*timeoutMs*/) {}
  // SMPTE 2022-1 FEC packet seen on port +4 (row) / +2 (column): updates RtpStats FEC counters.
  void recordFecPacket(bool rowStream);

 private:
  bool allowEvent(const std::string& code, int64_t nowNs);
  void checkInputLoss(int64_t nowMono);
  void receiveAvailable();
  void processDatagram(const uint8_t* data, size_t size, int64_t mono, int64_t wall);
  void flushReorder(int64_t nowMono, bool all);

  std::unique_ptr<Impl> impl_;
};

}  // namespace net
}  // namespace mats
