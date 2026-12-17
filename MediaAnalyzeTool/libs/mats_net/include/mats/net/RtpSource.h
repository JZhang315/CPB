// RTP/UDP input (RFC 3550, MP2T payload type 33 or dynamic): UdpSource with RTP forced on plus
// SMPTE 2022-1 FEC stream detection (ports +2 / +4; counted only, no reconstruction).
#pragma once
#include "mats/net/UdpSource.h"

namespace mats {
namespace net {

class RtpSource : public UdpSource {
 public:
  // url: rtp://[src@]host:port?fec=0|1&reorder=ms&... (all UdpSource options apply)
  explicit RtpSource(const std::string& url, const SourceOptions& options = SourceOptions());
  ~RtpSource() override;

  Status open() override;
  void close() override;
  std::string description() const override;

 protected:
  void onPollExtra(int timeoutMs) override;

 private:
  struct FecImpl;
  std::unique_ptr<FecImpl> fec_;
};

}  // namespace net
}  // namespace mats
