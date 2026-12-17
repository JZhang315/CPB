#include "mats/st2110/UdpIo.h"

#include <chrono>
#include <cstring>

#include "mats/core/Time.h"

#if MATS_PLATFORM_POSIX
#  include <sys/uio.h>
#  include <time.h>
#endif

namespace mats {
namespace st2110 {

namespace {

sockaddr_in makeAddr(uint32_t ip, uint16_t port) {
  sockaddr_in a;
  std::memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(ip);
  a.sin_port = htons(port);
  return a;
}

int64_t localClockNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

}  // namespace

// ------------------------------------------------------------------------------------------------ receiver

UdpReceiver::~UdpReceiver() { close(); }

void UdpReceiver::close() {
  for (auto& s : sockets_) closeSocket(s.fd);
  sockets_.clear();
}

int64_t UdpReceiver::nowNs() const {
#if MATS_PLATFORM_WINDOWS
  LARGE_INTEGER c;
  QueryPerformanceCounter(&c);
  int64_t f = qpcFrequency_ > 0 ? qpcFrequency_ : 1;
  int64_t ns = (c.QuadPart / f) * 1000000000LL + ((c.QuadPart % f) * 1000000000LL) / f;
  return ns + wallOffsetNs_;
#else
  return localClockNs() + wallOffsetNs_;
#endif
}

Status UdpReceiver::open(const UdpReceiverConfig& config) {
  close();
  platformNetworkInit();
  config_ = config;
  buffer_.assign(65536, 0);
#if MATS_PLATFORM_WINDOWS
  LARGE_INTEGER f, c;
  QueryPerformanceFrequency(&f);
  qpcFrequency_ = f.QuadPart;
  QueryPerformanceCounter(&c);
  int64_t local = (c.QuadPart / qpcFrequency_) * 1000000000LL + ((c.QuadPart % qpcFrequency_) * 1000000000LL) / qpcFrequency_;
  wallOffsetNs_ = nowWallNs() - local;
#else
  wallOffsetNs_ = nowWallNs() - localClockNs();
#endif
  if (config.endpoints.empty()) return Status::Error("no UDP endpoint configured");
  uint32_t ifaceIp = 0;
  if (!config.interfaceIp.empty() && !parseIpv4(config.interfaceIp, &ifaceIp))
    return Status::Error("bad interface address: " + config.interfaceIp);

  for (const Endpoint& ep : config.endpoints) {
    Sock s;
    s.endpoint = ep;
    s.fd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s.fd == kInvalidSocket) {
      close();
      return Status::Error("socket() failed: " + socketErrorString());
    }
    int one = 1;
    setsockopt(s.fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));
    int rcv = config.receiveBufferBytes;
    if (rcv > 0) setsockopt(s.fd, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcv), sizeof(rcv));
#if MATS_PLATFORM_POSIX && defined(SO_TIMESTAMPNS)
    if (config.kernelTimestamps) setsockopt(s.fd, SOL_SOCKET, SO_TIMESTAMPNS, &one, sizeof(one));
#endif
#if MATS_PLATFORM_WINDOWS
    // Windows cannot bind to a multicast address: bind to the wildcard address (per-socket membership filters).
    uint32_t bindIp = ep.isMulticast() ? 0u : ep.ip;
#else
    // Linux: binding to the group address restricts the socket to that group.
    uint32_t bindIp = ep.ip;
#endif
    sockaddr_in addr = makeAddr(bindIp, ep.port);
    if (::bind(s.fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
      std::string err = socketErrorString();
      closeSocket(s.fd);
      close();
      return Status::Error("bind " + ep.toString() + " failed: " + err);
    }
    if (ep.isMulticast()) {
      int rc;
      if (config.sourceIp) {
        ip_mreq_source m;
        std::memset(&m, 0, sizeof(m));
        m.imr_multiaddr.s_addr = htonl(ep.ip);
        m.imr_sourceaddr.s_addr = htonl(config.sourceIp);
        m.imr_interface.s_addr = htonl(ifaceIp);
        rc = setsockopt(s.fd, IPPROTO_IP, IP_ADD_SOURCE_MEMBERSHIP, reinterpret_cast<const char*>(&m), sizeof(m));
      } else {
        ip_mreq m;
        std::memset(&m, 0, sizeof(m));
        m.imr_multiaddr.s_addr = htonl(ep.ip);
        m.imr_interface.s_addr = htonl(ifaceIp);
        rc = setsockopt(s.fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, reinterpret_cast<const char*>(&m), sizeof(m));
      }
      if (rc != 0) {
        std::string err = socketErrorString();
        closeSocket(s.fd);
        close();
        return Status::Error("multicast join " + ep.toString() + " failed: " + err);
      }
    }
    setSocketNonBlocking(s.fd, true);
    sockets_.push_back(s);
  }
  return Status::Ok();
}

int UdpReceiver::readOne(const Sock& s, Packet* out) {
  sockaddr_in from;
  std::memset(&from, 0, sizeof(from));
  int64_t ts = 0;
  TimestampSource src = TimestampSource::Userspace;
#if MATS_PLATFORM_POSIX
  iovec iov;
  iov.iov_base = buffer_.data();
  iov.iov_len = buffer_.size();
  alignas(8) char control[256];
  msghdr msg;
  std::memset(&msg, 0, sizeof(msg));
  msg.msg_name = &from;
  msg.msg_namelen = sizeof(from);
  msg.msg_iov = &iov;
  msg.msg_iovlen = 1;
  msg.msg_control = control;
  msg.msg_controllen = sizeof(control);
  ssize_t n = ::recvmsg(s.fd, &msg, 0);
  int64_t fallback = nowNs();
  if (n < 0) {
    int e = MATS_SOCKET_ERRNO;
    return (e == EAGAIN || e == MATS_EWOULDBLOCK || e == MATS_EINTR) ? 0 : -1;
  }
#  if defined(SCM_TIMESTAMPNS)
  for (cmsghdr* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
    if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_TIMESTAMPNS) {
      timespec tsp;
      std::memcpy(&tsp, CMSG_DATA(c), sizeof(tsp));
      ts = int64_t(tsp.tv_sec) * 1000000000LL + int64_t(tsp.tv_nsec);
      src = TimestampSource::Kernel;
    }
  }
#  endif
  if (src != TimestampSource::Kernel) ts = fallback;
#else
  int fromLen = int(sizeof(from));
  int n = ::recvfrom(s.fd, reinterpret_cast<char*>(buffer_.data()), int(buffer_.size()), 0,
                     reinterpret_cast<sockaddr*>(&from), &fromLen);
  ts = nowNs();
  if (n < 0) {
    int e = MATS_SOCKET_ERRNO;
    return (e == MATS_EWOULDBLOCK || e == MATS_EINTR) ? 0 : -1;
  }
#endif
  out->timestampNs = ts;
  out->tsSource = src;
  out->src = Endpoint(ntohl(from.sin_addr.s_addr), ntohs(from.sin_port));
  out->dst = s.endpoint;
  out->inputId = config_.inputId;
  out->vlanId = -1;
  out->wireLength = uint32_t(n) + 42;
  out->payload.assign(buffer_.data(), buffer_.data() + n);
  lastSource_ = src;
  ++packets_;
  return 1;
}

int UdpReceiver::receive(Packet* out, int timeoutMs) {
  if (sockets_.empty()) return -1;
  // Fast path: try to read without waiting (round robin over sockets).
  for (size_t k = 0; k < sockets_.size(); ++k) {
    size_t i = (nextIndex_ + k) % sockets_.size();
    int r = readOne(sockets_[i], out);
    if (r != 0) {
      nextIndex_ = (i + 1) % sockets_.size();
      return r;
    }
  }
  fd_set set;
  FD_ZERO(&set);
  SocketHandle maxFd = sockets_[0].fd;
  for (const auto& s : sockets_) {
    FD_SET(s.fd, &set);
    if (s.fd > maxFd) maxFd = s.fd;
  }
  timeval tv;
  tv.tv_sec = timeoutMs / 1000;
  tv.tv_usec = (timeoutMs % 1000) * 1000;
#if MATS_PLATFORM_WINDOWS
  int rc = ::select(0, &set, nullptr, nullptr, &tv);
#else
  int rc = ::select(int(maxFd) + 1, &set, nullptr, nullptr, &tv);
#endif
  if (rc < 0) return MATS_SOCKET_ERRNO == MATS_EINTR ? 0 : -1;
  if (rc == 0) return 0;
  for (size_t k = 0; k < sockets_.size(); ++k) {
    size_t i = (nextIndex_ + k) % sockets_.size();
    if (!FD_ISSET(sockets_[i].fd, &set)) continue;
    int r = readOne(sockets_[i], out);
    if (r != 0) {
      nextIndex_ = (i + 1) % sockets_.size();
      return r;
    }
  }
  return 0;
}

// ------------------------------------------------------------------------------------------------ sender

UdpSender::~UdpSender() { close(); }

void UdpSender::close() {
  closeSocket(fd_);
  fd_ = kInvalidSocket;
}

Status UdpSender::open(const Endpoint& dst, const std::string& interfaceIp, int ttl, bool multicastLoop) {
  close();
  platformNetworkInit();
  dst_ = dst;
  fd_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (fd_ == kInvalidSocket) return Status::Error("socket() failed: " + socketErrorString());
  int sndbuf = 8 * 1024 * 1024;
  setsockopt(fd_, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&sndbuf), sizeof(sndbuf));
  if (dst.isMulticast()) {
#if MATS_PLATFORM_WINDOWS
    DWORD t = DWORD(ttl);
    DWORD loop = multicastLoop ? 1 : 0;
#else
    unsigned char t = static_cast<unsigned char>(ttl);
    unsigned char loop = multicastLoop ? 1 : 0;
#endif
    setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_TTL, reinterpret_cast<const char*>(&t), sizeof(t));
    setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_LOOP, reinterpret_cast<const char*>(&loop), sizeof(loop));
    if (!interfaceIp.empty()) {
      uint32_t ip = 0;
      if (!parseIpv4(interfaceIp, &ip)) {
        close();
        return Status::Error("bad interface address: " + interfaceIp);
      }
      in_addr a;
      a.s_addr = htonl(ip);
      setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&a), sizeof(a));
    }
  }
  return Status::Ok();
}

Status UdpSender::sendTo(const Endpoint& dst, const uint8_t* data, size_t size) {
  if (fd_ == kInvalidSocket) return Status::Error("sender not open");
  sockaddr_in a = makeAddr(dst.ip, dst.port);
#if MATS_PLATFORM_WINDOWS
  int n = ::sendto(fd_, reinterpret_cast<const char*>(data), int(size), 0, reinterpret_cast<sockaddr*>(&a), sizeof(a));
#else
  ssize_t n = ::sendto(fd_, data, size, 0, reinterpret_cast<sockaddr*>(&a), sizeof(a));
#endif
  if (n < 0 || size_t(n) != size) return Status::Error("sendto failed: " + socketErrorString());
  ++packets_;
  return Status::Ok();
}

}  // namespace st2110
}  // namespace mats
