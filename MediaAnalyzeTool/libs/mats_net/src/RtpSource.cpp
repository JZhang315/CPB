#include "mats/net/RtpSource.h"

#include "NetUtil.h"
#include "mats/core/Log.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace net {

namespace {
SourceOptions forceRtp(const SourceOptions& base) {
  SourceOptions o = base;
  o.rtpMode = RtpMode::Force;
  return o;
}
}  // namespace

struct RtpSource::FecImpl {
  SocketHandle sockets[2] = {kInvalidSocket, kInvalidSocket};  // [0] = port+2 (column), [1] = port+4 (row)
  bool joined[2] = {false, false};
  detail::SockAddr groups[2];
  std::vector<uint8_t> buffer;
  FecImpl() : buffer(65536) {}
};

RtpSource::RtpSource(const std::string& url, const SourceOptions& options)
    : UdpSource(url, forceRtp(options)), fec_(new FecImpl) {}

RtpSource::~RtpSource() { RtpSource::close(); }

Status RtpSource::open() {
  Status s = UdpSource::open();
  if (!s.ok()) return s;
  if (!options_.rtpFecDetect) return s;
  const ParsedUrl& u = parsedUrl();
  // SMPTE 2022-1: column FEC on port + 2, row FEC on port + 4 (same destination address)
  for (int i = 0; i < 2; ++i) {
    int port = u.port + (i == 0 ? 2 : 4);
    if (port > 65535) continue;
    detail::SockAddr addr;
    std::string err;
    std::string host = u.host;
    if (!detail::resolveAddress(host, port, AF_UNSPEC, host.empty(), &addr, &err)) continue;
    SocketHandle s2 = ::socket(addr.family(), SOCK_DGRAM, IPPROTO_UDP);
    if (s2 == kInvalidSocket) continue;
    detail::setReuseAddr(s2);
    detail::setReusePort(s2);
    detail::setRecvBuffer(s2, 1 << 20, nullptr);
    detail::SockAddr bindAddr = addr;
#if MATS_PLATFORM_WINDOWS
    if (addr.isMulticast()) {
      std::string bindHost = options_.ifaddr.empty() || addr.family() == AF_INET6 ? "" : options_.ifaddr;
      detail::resolveAddress(bindHost, port, addr.family(), true, &bindAddr, &err);
    }
#endif
    if (::bind(s2, bindAddr.sa(), bindAddr.length) != 0) {
      detail::SockAddr any;
      if (addr.isMulticast() || !detail::resolveAddress("", port, addr.family(), true, &any, &err) ||
          ::bind(s2, any.sa(), any.length) != 0) {
        MATS_LOG_DEBUG("net", "rtp: FEC port %d not available: %s", port,
                       detail::errorString(detail::lastError()).c_str());
        closeSocket(s2);
        continue;
      }
    }
    if (addr.isMulticast()) {
      Status js = detail::joinMulticast(s2, addr, options_.sourceAddress, options_.ifaddr);
      if (!js.ok()) {
        closeSocket(s2);
        continue;
      }
      fec_->joined[i] = true;
    }
    setSocketNonBlocking(s2, true);
    fec_->sockets[i] = s2;
    fec_->groups[i] = addr;
  }
  return Status::Ok();
}

void RtpSource::close() {
  if (fec_) {
    for (int i = 0; i < 2; ++i) {
      if (fec_->sockets[i] != kInvalidSocket) {
        if (fec_->joined[i]) detail::leaveMulticast(fec_->sockets[i], fec_->groups[i], options_.sourceAddress, options_.ifaddr);
        closeSocket(fec_->sockets[i]);
        fec_->sockets[i] = kInvalidSocket;
      }
      fec_->joined[i] = false;
    }
  }
  UdpSource::close();
}

void RtpSource::onPollExtra(int timeoutMs) {
  if (!fec_) return;
  SocketHandle socks[2];
  int idx[2];
  size_t n = 0;
  for (int i = 0; i < 2; ++i) {
    if (fec_->sockets[i] != kInvalidSocket) {
      socks[n] = fec_->sockets[i];
      idx[n] = i;
      ++n;
    }
  }
  if (n == 0) return;
  bool ready[2] = {false, false};
  int r = detail::waitReadableAny(socks, n, timeoutMs, ready);
  if (r <= 0) return;
  for (size_t k = 0; k < n; ++k) {
    if (!ready[k]) continue;
    for (int j = 0; j < 64; ++j) {
      int got = detail::recvFrom(socks[k], fec_->buffer.data(), fec_->buffer.size(), nullptr);
      if (got <= 0) break;
      // FEC packets are RTP packets (RFC 2733 / SMPTE 2022-1 payload); count only.
      recordFecPacket(idx[k] == 1);
    }
  }
}

std::string RtpSource::description() const {
  std::string d = UdpSource::description();
  if (fec_ && (fec_->sockets[0] != kInvalidSocket || fec_->sockets[1] != kInvalidSocket))
    d += " (FEC detection on +2/+4)";
  return d;
}

}  // namespace net
}  // namespace mats
