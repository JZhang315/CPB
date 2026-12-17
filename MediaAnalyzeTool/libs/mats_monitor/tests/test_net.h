// Small loopback socket helpers shared by the mats_monitor tests.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "mats/core/Platform.h"

namespace mats_test {

// UDP socket bound to 127.0.0.1:<ephemeral>.
class UdpReceiver {
 public:
  UdpReceiver() {
    mats::platformNetworkInit();
    sock_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock_ == mats::kInvalidSocket) return;
    sockaddr_in a;
    std::memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = 0;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(sock_, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) return;
    sockaddr_in b;
    std::memset(&b, 0, sizeof(b));
    socklen_t len = sizeof(b);
    if (getsockname(sock_, reinterpret_cast<sockaddr*>(&b), &len) == 0) port_ = ntohs(b.sin_port);
  }
  ~UdpReceiver() {
    if (sock_ != mats::kInvalidSocket) mats::closeSocket(sock_);
  }
  UdpReceiver(const UdpReceiver&) = delete;
  UdpReceiver& operator=(const UdpReceiver&) = delete;
  bool ok() const { return port_ != 0; }
  uint16_t port() const { return port_; }
  mats::SocketHandle handle() const { return sock_; }

  // Receives one datagram (empty on timeout). `from` (optional) receives the sender address.
  std::vector<uint8_t> receive(int timeoutMs, sockaddr_in* from = nullptr) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(sock_, &rfds);
    timeval tv;
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    if (select(int(sock_ + 1), &rfds, nullptr, nullptr, &tv) <= 0) return {};
    std::vector<uint8_t> buf(65536);
    sockaddr_in src;
    std::memset(&src, 0, sizeof(src));
    socklen_t slen = sizeof(src);
#if MATS_PLATFORM_WINDOWS
    const int n = recvfrom(sock_, reinterpret_cast<char*>(buf.data()), int(buf.size()), 0, reinterpret_cast<sockaddr*>(&src), &slen);
#else
    const ssize_t n = recvfrom(sock_, buf.data(), buf.size(), 0, reinterpret_cast<sockaddr*>(&src), &slen);
#endif
    if (n <= 0) return {};
    buf.resize(size_t(n));
    if (from) *from = src;
    return buf;
  }

  bool sendTo(const std::vector<uint8_t>& data, const sockaddr_in& to) {
#if MATS_PLATFORM_WINDOWS
    return sendto(sock_, reinterpret_cast<const char*>(data.data()), int(data.size()), 0, reinterpret_cast<const sockaddr*>(&to), int(sizeof(to))) ==
           int(data.size());
#else
    return sendto(sock_, data.data(), data.size(), 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) == ssize_t(data.size());
#endif
  }

  bool sendTo(const std::vector<uint8_t>& data, uint16_t port) {
    sockaddr_in to;
    std::memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return sendTo(data, to);
  }

 private:
  mats::SocketHandle sock_ = mats::kInvalidSocket;
  uint16_t port_ = 0;
};

struct HttpResult {
  int status = 0;
  std::string headers;
  std::string body;
};

// Minimal blocking HTTP/1.1 client for 127.0.0.1 (the server closes the connection after the response).
inline HttpResult httpRequest(uint16_t port, const std::string& path, const std::string& method = "GET",
                              const std::string& extraHeaders = std::string(), const std::string& body = std::string()) {
  HttpResult r;
  mats::platformNetworkInit();
  mats::SocketHandle s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == mats::kInvalidSocket) return r;
  sockaddr_in a;
  std::memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) {
    mats::closeSocket(s);
    return r;
  }
  std::string req = method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n" + extraHeaders;
  if (!body.empty()) req += "Content-Length: " + std::to_string(body.size()) + "\r\n";
  req += "\r\n" + body;
  size_t sent = 0;
  while (sent < req.size()) {
#if MATS_PLATFORM_WINDOWS
    const int n = send(s, req.data() + sent, int(req.size() - sent), 0);
#else
    const ssize_t n = send(s, req.data() + sent, req.size() - sent, 0);
#endif
    if (n <= 0) break;
    sent += size_t(n);
  }
  std::string raw;
  char buf[8192];
  for (;;) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(s, &rfds);
    timeval tv;
    tv.tv_sec = 5;
    tv.tv_usec = 0;
    if (select(int(s + 1), &rfds, nullptr, nullptr, &tv) <= 0) break;
#if MATS_PLATFORM_WINDOWS
    const int n = recv(s, buf, int(sizeof(buf)), 0);
#else
    const ssize_t n = recv(s, buf, sizeof(buf), 0);
#endif
    if (n <= 0) break;
    raw.append(buf, size_t(n));
  }
  mats::closeSocket(s);
  const size_t hdrEnd = raw.find("\r\n\r\n");
  if (raw.compare(0, 9, "HTTP/1.1 ") != 0 || hdrEnd == std::string::npos) return r;
  r.status = std::atoi(raw.c_str() + 9);
  r.headers = raw.substr(0, hdrEnd);
  r.body = raw.substr(hdrEnd + 4);
  return r;
}

}  // namespace mats_test
