#include "NetUtil.h"

#include <cstdlib>
#include <cstring>
#include <vector>

#if MATS_PLATFORM_POSIX
#  include <net/if.h>
#  include <poll.h>
#endif

#include "mats/core/StringUtil.h"

namespace mats {
namespace net {
namespace detail {

#if MATS_PLATFORM_WINDOWS
using OptLen = int;
using SockLen = int;
#else
using OptLen = socklen_t;
using SockLen = socklen_t;
#endif

// ---------------------------------------------------------------- SockAddr

int SockAddr::port() const {
  if (family() == AF_INET) return ntohs(reinterpret_cast<const sockaddr_in*>(&storage)->sin_port);
  if (family() == AF_INET6) return ntohs(reinterpret_cast<const sockaddr_in6*>(&storage)->sin6_port);
  return -1;
}

void SockAddr::setPort(int port) {
  if (family() == AF_INET) reinterpret_cast<sockaddr_in*>(&storage)->sin_port = htons(uint16_t(port));
  else if (family() == AF_INET6) reinterpret_cast<sockaddr_in6*>(&storage)->sin6_port = htons(uint16_t(port));
}

std::string SockAddr::address() const {
  char buf[INET6_ADDRSTRLEN + 1] = {0};
  const void* src = nullptr;
  if (family() == AF_INET) src = &reinterpret_cast<const sockaddr_in*>(&storage)->sin_addr;
  else if (family() == AF_INET6) src = &reinterpret_cast<const sockaddr_in6*>(&storage)->sin6_addr;
  if (!src) return "";
#if MATS_PLATFORM_WINDOWS
  if (!inet_ntop(family(), const_cast<void*>(src), buf, sizeof(buf) - 1)) return "";
#else
  if (!inet_ntop(family(), src, buf, sizeof(buf) - 1)) return "";
#endif
  return buf;
}

std::string SockAddr::toString() const {
  std::string a = address();
  if (family() == AF_INET6) a = "[" + a + "]";
  int p = port();
  if (p >= 0) a += ":" + std::to_string(p);
  return a;
}

bool SockAddr::isMulticast() const {
  if (family() == AF_INET) {
    uint32_t a = ntohl(reinterpret_cast<const sockaddr_in*>(&storage)->sin_addr.s_addr);
    return (a >> 28) == 14;
  }
  if (family() == AF_INET6) return reinterpret_cast<const sockaddr_in6*>(&storage)->sin6_addr.s6_addr[0] == 0xff;
  return false;
}

// ---------------------------------------------------------------- resolve

static bool resolveImpl(const std::string& host, int port, int family, int flags, SockAddr* out, std::string* error) {
  platformNetworkInit();
  addrinfo hints;
  std::memset(&hints, 0, sizeof(hints));
  hints.ai_family = family;
  hints.ai_socktype = SOCK_DGRAM;
  hints.ai_flags = flags | AI_NUMERICSERV;
  std::string portText = std::to_string(port < 0 ? 0 : port);
  addrinfo* res = nullptr;
  int rc = getaddrinfo(host.empty() ? nullptr : host.c_str(), portText.c_str(), &hints, &res);
  if (rc != 0 || !res) {
    if (error) {
#if MATS_PLATFORM_WINDOWS
      *error = "cannot resolve '" + host + "': " + socketErrorString(WSAGetLastError());
#else
      *error = "cannot resolve '" + host + "': " + std::string(gai_strerror(rc));
#endif
    }
    return false;
  }
  // prefer IPv4 when unspecified and both are offered
  addrinfo* pick = res;
  if (family == AF_UNSPEC) {
    for (addrinfo* a = res; a; a = a->ai_next)
      if (a->ai_family == AF_INET) {
        pick = a;
        break;
      }
  }
  SockAddr sa;
  std::memcpy(&sa.storage, pick->ai_addr, pick->ai_addrlen);
  sa.length = int(pick->ai_addrlen);
  freeaddrinfo(res);
  *out = sa;
  return true;
}

bool resolveAddress(const std::string& host, int port, int family, bool passive, SockAddr* out, std::string* error) {
  return resolveImpl(host, port, family, passive ? AI_PASSIVE : 0, out, error);
}

bool parseNumericAddress(const std::string& host, int port, SockAddr* out) {
  std::string h = host;
  if (!h.empty() && h[0] == '[' && h.back() == ']') h = h.substr(1, h.size() - 2);
  return resolveImpl(h, port, AF_UNSPEC, AI_NUMERICHOST, out, nullptr);
}

// ---------------------------------------------------------------- waits

int waitReadableAny(const SocketHandle* sockets, size_t n, int timeoutMs, bool* ready) {
  if (n == 0) return 0;
  if (timeoutMs < 0) timeoutMs = 0;
  for (size_t i = 0; i < n && ready; ++i) ready[i] = false;
#if MATS_PLATFORM_POSIX
  std::vector<pollfd> fds(n);
  for (size_t i = 0; i < n; ++i) {
    fds[i].fd = sockets[i];
    fds[i].events = POLLIN;
    fds[i].revents = 0;
  }
  int rc = ::poll(fds.data(), nfds_t(n), timeoutMs);
  if (rc < 0) return errno == EINTR ? 0 : -1;
  int count = 0;
  for (size_t i = 0; i < n; ++i) {
    if (fds[i].revents & (POLLIN | POLLERR | POLLHUP)) {
      if (ready) ready[i] = true;
      ++count;
    }
  }
  return count;
#else
  fd_set rs;
  FD_ZERO(&rs);
  for (size_t i = 0; i < n; ++i) FD_SET(sockets[i], &rs);
  timeval tv;
  tv.tv_sec = timeoutMs / 1000;
  tv.tv_usec = (timeoutMs % 1000) * 1000;
  int rc = ::select(0, &rs, nullptr, nullptr, &tv);
  if (rc == SOCKET_ERROR) return -1;
  int count = 0;
  for (size_t i = 0; i < n; ++i) {
    if (FD_ISSET(sockets[i], &rs)) {
      if (ready) ready[i] = true;
      ++count;
    }
  }
  return count;
#endif
}

int waitReadable(SocketHandle s, int timeoutMs) { return waitReadableAny(&s, 1, timeoutMs, nullptr); }

int waitWritable(SocketHandle s, int timeoutMs) {
  if (timeoutMs < 0) timeoutMs = 0;
#if MATS_PLATFORM_POSIX
  pollfd p;
  p.fd = s;
  p.events = POLLOUT;
  p.revents = 0;
  int rc = ::poll(&p, 1, timeoutMs);
  if (rc < 0) return errno == EINTR ? 0 : -1;
  if (rc == 0) return 0;
  return 1;
#else
  fd_set ws, es;
  FD_ZERO(&ws);
  FD_ZERO(&es);
  FD_SET(s, &ws);
  FD_SET(s, &es);
  timeval tv;
  tv.tv_sec = timeoutMs / 1000;
  tv.tv_usec = (timeoutMs % 1000) * 1000;
  int rc = ::select(0, nullptr, &ws, &es, &tv);
  if (rc == SOCKET_ERROR) return -1;
  if (rc == 0) return 0;
  return 1;  // writable or exception: caller checks SO_ERROR
#endif
}

// ---------------------------------------------------------------- options

bool setOpt(SocketHandle s, int level, int name, const void* value, int length) {
  return ::setsockopt(s, level, name, reinterpret_cast<const char*>(value), OptLen(length)) == 0;
}

bool setOptInt(SocketHandle s, int level, int name, int value) { return setOpt(s, level, name, &value, sizeof(value)); }

bool getOptInt(SocketHandle s, int level, int name, int* value) {
  OptLen len = sizeof(int);
  int v = 0;
  if (::getsockopt(s, level, name, reinterpret_cast<char*>(&v), &len) != 0) return false;
  *value = v;
  return true;
}

bool setRecvBuffer(SocketHandle s, int bytes, int* actual) {
  bool ok = setOptInt(s, SOL_SOCKET, SO_RCVBUF, bytes);
#if defined(SO_RCVBUFFORCE)
  int got = 0;
  if (getOptInt(s, SOL_SOCKET, SO_RCVBUF, &got) && got < bytes) setOptInt(s, SOL_SOCKET, SO_RCVBUFFORCE, bytes);
#endif
  if (actual) {
    int v = 0;
    *actual = getOptInt(s, SOL_SOCKET, SO_RCVBUF, &v) ? v : 0;
  }
  return ok;
}

bool setReuseAddr(SocketHandle s) { return setOptInt(s, SOL_SOCKET, SO_REUSEADDR, 1); }

bool setReusePort(SocketHandle s) {
#if defined(SO_REUSEPORT) && !MATS_PLATFORM_WINDOWS
  return setOptInt(s, SOL_SOCKET, SO_REUSEPORT, 1);
#else
  (void)s;
  return true;
#endif
}

// ---------------------------------------------------------------- I/O

int lastError() { return MATS_SOCKET_ERRNO; }

bool isWouldBlock(int err) {
#if MATS_PLATFORM_WINDOWS
  return err == WSAEWOULDBLOCK;
#else
  return err == EWOULDBLOCK || err == EAGAIN;
#endif
}

bool isInterrupted(int err) { return err == MATS_EINTR; }

std::string errorString(int err) { return socketErrorString(err); }

int recvFrom(SocketHandle s, uint8_t* buffer, size_t size, SockAddr* from) {
  SockAddr tmp;
  SockAddr* f = from ? from : &tmp;
  SockLen fromLen = SockLen(sizeof(f->storage));
#if MATS_PLATFORM_WINDOWS
  int n = ::recvfrom(s, reinterpret_cast<char*>(buffer), int(size), 0, f->sa(), &fromLen);
  if (n == SOCKET_ERROR) {
    int err = WSAGetLastError();
    if (err == WSAEWOULDBLOCK || err == WSAEINTR) return -2;
    if (err == WSAEMSGSIZE) {  // datagram larger than buffer: truncated, keep what we have
      f->length = int(fromLen);
      return int(size);
    }
    return -1;
  }
#else
  ssize_t n = ::recvfrom(s, buffer, size, 0, f->sa(), &fromLen);
  if (n < 0) {
    int err = errno;
    if (err == EAGAIN || err == EWOULDBLOCK || err == EINTR) return -2;
    return -1;
  }
#endif
  f->length = int(fromLen);
  return int(n);
}

int recvBytes(SocketHandle s, uint8_t* buffer, size_t size) {
#if MATS_PLATFORM_WINDOWS
  int n = ::recv(s, reinterpret_cast<char*>(buffer), int(size), 0);
  if (n == SOCKET_ERROR) {
    int err = WSAGetLastError();
    if (err == WSAEWOULDBLOCK || err == WSAEINTR) return -2;
    return -1;
  }
  return n;
#else
  ssize_t n = ::recv(s, buffer, size, 0);
  if (n < 0) {
    int err = errno;
    if (err == EAGAIN || err == EWOULDBLOCK || err == EINTR) return -2;
    return -1;
  }
  return int(n);
#endif
}

int sendBytes(SocketHandle s, const uint8_t* buffer, size_t size) {
#if MATS_PLATFORM_WINDOWS
  int n = ::send(s, reinterpret_cast<const char*>(buffer), int(size), 0);
  if (n == SOCKET_ERROR) {
    int err = WSAGetLastError();
    if (err == WSAEWOULDBLOCK || err == WSAEINTR) return -2;
    return -1;
  }
  return n;
#else
  int flags = 0;
#  if defined(MSG_NOSIGNAL)
  flags |= MSG_NOSIGNAL;
#  endif
  ssize_t n = ::send(s, buffer, size, flags);
  if (n < 0) {
    int err = errno;
    if (err == EAGAIN || err == EWOULDBLOCK || err == EINTR) return -2;
    return -1;
  }
  return int(n);
#endif
}

int sendTo(SocketHandle s, const uint8_t* buffer, size_t size, const SockAddr& to) {
#if MATS_PLATFORM_WINDOWS
  int n = ::sendto(s, reinterpret_cast<const char*>(buffer), int(size), 0, to.sa(), to.length);
  if (n == SOCKET_ERROR) {
    int err = WSAGetLastError();
    if (err == WSAEWOULDBLOCK || err == WSAEINTR) return -2;
    return -1;
  }
  return n;
#else
  ssize_t n = ::sendto(s, buffer, size, 0, to.sa(), SockLen(to.length));
  if (n < 0) {
    int err = errno;
    if (err == EAGAIN || err == EWOULDBLOCK || err == EINTR) return -2;
    return -1;
  }
  return int(n);
#endif
}

Status sendAll(SocketHandle s, const uint8_t* buffer, size_t size, int timeoutMs) {
  size_t sent = 0;
  while (sent < size) {
    int n = sendBytes(s, buffer + sent, size - sent);
    if (n == -2) {
      int w = waitWritable(s, timeoutMs);
      if (w == 0) return Status::Error("send timeout");
      if (w < 0) return Status::Error("send wait failed: " + errorString(lastError()));
      continue;
    }
    if (n < 0) return Status::Error("send failed: " + errorString(lastError()));
    sent += size_t(n);
  }
  return Status::Ok();
}

Status connectWithTimeout(SocketHandle s, const SockAddr& addr, int timeoutMs) {
  int rc = ::connect(s, addr.sa(), SockLen(addr.length));
  if (rc == 0) return Status::Ok();
  int err = lastError();
#if MATS_PLATFORM_WINDOWS
  bool inProgress = err == WSAEWOULDBLOCK || err == WSAEINPROGRESS;
#else
  bool inProgress = err == EINPROGRESS || err == EWOULDBLOCK || err == EINTR;
#endif
  if (!inProgress) return Status::Error("connect to " + addr.toString() + " failed: " + errorString(err));
  int w = waitWritable(s, timeoutMs);
  if (w == 0) return Status::Error("connect to " + addr.toString() + " timed out");
  if (w < 0) return Status::Error("connect wait failed: " + errorString(lastError()));
  int soErr = 0;
  if (!getOptInt(s, SOL_SOCKET, SO_ERROR, &soErr)) return Status::Error("getsockopt(SO_ERROR) failed");
  if (soErr != 0) return Status::Error("connect to " + addr.toString() + " failed: " + errorString(soErr));
  return Status::Ok();
}

int boundPort(SocketHandle s) {
  SockAddr a;
  SockLen len = SockLen(sizeof(a.storage));
  if (::getsockname(s, a.sa(), &len) != 0) return -1;
  a.length = int(len);
  return a.port();
}

std::string boundAddress(SocketHandle s) {
  SockAddr a;
  SockLen len = SockLen(sizeof(a.storage));
  if (::getsockname(s, a.sa(), &len) != 0) return "";
  a.length = int(len);
  return a.address();
}

// ---------------------------------------------------------------- multicast

static unsigned int interfaceIndexFromText(const std::string& text) {
  if (text.empty()) return 0;
  bool numeric = true;
  for (char c : text)
    if (c < '0' || c > '9') numeric = false;
  if (numeric) return unsigned(std::atoi(text.c_str()));
#if MATS_PLATFORM_POSIX
  unsigned int idx = if_nametoindex(text.c_str());
  if (idx) return idx;
#endif
  // IPv6 address given: not resolvable to an index portably here -> 0 (default interface)
  return 0;
}

static Status multicastV4(SocketHandle s, const SockAddr& group, const std::string& source, const std::string& ifaddr,
                          bool join) {
  const sockaddr_in* g = reinterpret_cast<const sockaddr_in*>(&group.storage);
  in_addr iface;
  iface.s_addr = htonl(INADDR_ANY);
  if (!ifaddr.empty()) {
    SockAddr ia;
    if (!parseNumericAddress(ifaddr, 0, &ia) || ia.family() != AF_INET)
      return Status::Error("invalid IPv4 interface address '" + ifaddr + "'");
    iface = reinterpret_cast<const sockaddr_in*>(&ia.storage)->sin_addr;
  }
  if (source.empty()) {
    ip_mreq m;
    std::memset(&m, 0, sizeof(m));
    m.imr_multiaddr = g->sin_addr;
    m.imr_interface = iface;
    if (!setOpt(s, IPPROTO_IP, join ? IP_ADD_MEMBERSHIP : IP_DROP_MEMBERSHIP, &m, sizeof(m)))
      return Status::Error(std::string(join ? "IP_ADD_MEMBERSHIP" : "IP_DROP_MEMBERSHIP") + " failed: " +
                           errorString(lastError()));
    return Status::Ok();
  }
  SockAddr src;
  if (!parseNumericAddress(source, 0, &src) || src.family() != AF_INET)
    return Status::Error("invalid SSM source address '" + source + "'");
  ip_mreq_source ms;
  std::memset(&ms, 0, sizeof(ms));
  ms.imr_multiaddr = g->sin_addr;
  ms.imr_sourceaddr = reinterpret_cast<const sockaddr_in*>(&src.storage)->sin_addr;
  ms.imr_interface = iface;
  if (!setOpt(s, IPPROTO_IP, join ? IP_ADD_SOURCE_MEMBERSHIP : IP_DROP_SOURCE_MEMBERSHIP, &ms, sizeof(ms)))
    return Status::Error(std::string(join ? "IP_ADD_SOURCE_MEMBERSHIP" : "IP_DROP_SOURCE_MEMBERSHIP") +
                         " failed: " + errorString(lastError()));
  return Status::Ok();
}

static Status multicastV6(SocketHandle s, const SockAddr& group, const std::string& source, const std::string& ifaddr,
                          bool join) {
  const sockaddr_in6* g = reinterpret_cast<const sockaddr_in6*>(&group.storage);
  unsigned int ifIndex = interfaceIndexFromText(ifaddr);
  if (source.empty()) {
    ipv6_mreq m;
    std::memset(&m, 0, sizeof(m));
    m.ipv6mr_multiaddr = g->sin6_addr;
    m.ipv6mr_interface = ifIndex;
    if (!setOpt(s, IPPROTO_IPV6, join ? IPV6_JOIN_GROUP : IPV6_LEAVE_GROUP, &m, sizeof(m)))
      return Status::Error(std::string(join ? "IPV6_JOIN_GROUP" : "IPV6_LEAVE_GROUP") + " failed: " +
                           errorString(lastError()));
    return Status::Ok();
  }
#if defined(MCAST_JOIN_SOURCE_GROUP)
  SockAddr src;
  if (!parseNumericAddress(source, 0, &src) || src.family() != AF_INET6)
    return Status::Error("invalid IPv6 SSM source address '" + source + "'");
  group_source_req gsr;
  std::memset(&gsr, 0, sizeof(gsr));
  gsr.gsr_interface = ifIndex;
  std::memcpy(&gsr.gsr_group, &group.storage, sizeof(sockaddr_in6));
  std::memcpy(&gsr.gsr_source, &src.storage, sizeof(sockaddr_in6));
  if (!setOpt(s, IPPROTO_IPV6, join ? MCAST_JOIN_SOURCE_GROUP : MCAST_LEAVE_SOURCE_GROUP, &gsr, sizeof(gsr)))
    return Status::Error(std::string(join ? "MCAST_JOIN_SOURCE_GROUP" : "MCAST_LEAVE_SOURCE_GROUP") +
                         " failed: " + errorString(lastError()));
  return Status::Ok();
#else
  (void)join;
  return Status::Error("IPv6 source-specific multicast is not supported on this platform");
#endif
}

Status joinMulticast(SocketHandle s, const SockAddr& group, const std::string& source, const std::string& ifaddr) {
  if (group.family() == AF_INET) return multicastV4(s, group, source, ifaddr, true);
  if (group.family() == AF_INET6) return multicastV6(s, group, source, ifaddr, true);
  return Status::Error("unsupported address family for multicast join");
}

Status leaveMulticast(SocketHandle s, const SockAddr& group, const std::string& source, const std::string& ifaddr) {
  if (group.family() == AF_INET) return multicastV4(s, group, source, ifaddr, false);
  if (group.family() == AF_INET6) return multicastV6(s, group, source, ifaddr, false);
  return Status::Error("unsupported address family for multicast leave");
}

}  // namespace detail
}  // namespace net
}  // namespace mats
