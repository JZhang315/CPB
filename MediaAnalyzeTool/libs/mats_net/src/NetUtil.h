// Internal portable socket helpers (Winsock / BSD sockets). Not installed, not part of the public API.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>

#include "mats/core/Platform.h"
#include "mats/core/Status.h"

namespace mats {
namespace net {
namespace detail {

struct SockAddr {
  sockaddr_storage storage;
  int length = 0;
  SockAddr() { std::memset(&storage, 0, sizeof(storage)); }
  const sockaddr* sa() const { return reinterpret_cast<const sockaddr*>(&storage); }
  sockaddr* sa() { return reinterpret_cast<sockaddr*>(&storage); }
  int family() const { return storage.ss_family; }
  int port() const;
  void setPort(int port);
  std::string address() const;            // numeric host
  std::string toString() const;           // host:port / [v6]:port
  bool isMulticast() const;
  bool valid() const { return length > 0; }
};

// Resolves host (numeric or DNS; empty = wildcard) + port. family: AF_UNSPEC/AF_INET/AF_INET6.
bool resolveAddress(const std::string& host, int port, int family, bool passive, SockAddr* out, std::string* error);
// Numeric-only parse (no DNS).
bool parseNumericAddress(const std::string& host, int port, SockAddr* out);

// select()/poll() based waits. Return 1 ready, 0 timeout, -1 error.
int waitReadable(SocketHandle s, int timeoutMs);
int waitWritable(SocketHandle s, int timeoutMs);
// Waits for any of n sockets; ready[i] set for readable ones. Returns number ready, 0 timeout, -1 error.
int waitReadableAny(const SocketHandle* sockets, size_t n, int timeoutMs, bool* ready);

bool setOpt(SocketHandle s, int level, int name, const void* value, int length);
bool setOptInt(SocketHandle s, int level, int name, int value);
bool getOptInt(SocketHandle s, int level, int name, int* value);
bool setRecvBuffer(SocketHandle s, int bytes, int* actual);
bool setReuseAddr(SocketHandle s);
bool setReusePort(SocketHandle s);  // SO_REUSEPORT on POSIX where available; no-op (true) elsewhere

// Returns received bytes (>= 0), -1 error, -2 would block / interrupted.
int recvFrom(SocketHandle s, uint8_t* buffer, size_t size, SockAddr* from);
int recvBytes(SocketHandle s, uint8_t* buffer, size_t size);   // 0 = orderly close
int sendBytes(SocketHandle s, const uint8_t* buffer, size_t size);
int sendTo(SocketHandle s, const uint8_t* buffer, size_t size, const SockAddr& to);
// Sends the whole buffer with per-wait timeout (non-blocking socket). Status error on failure/timeout.
Status sendAll(SocketHandle s, const uint8_t* buffer, size_t size, int timeoutMs);

// Non-blocking connect with timeout.
Status connectWithTimeout(SocketHandle s, const SockAddr& addr, int timeoutMs);

int lastError();
bool isWouldBlock(int err);
bool isInterrupted(int err);
std::string errorString(int err);

int boundPort(SocketHandle s);
std::string boundAddress(SocketHandle s);

// Multicast join (IPv4 IGMP / IPv6 MLD, optional SSM source). ifaddr: IPv4 interface address, or IPv6
// interface index / name.
Status joinMulticast(SocketHandle s, const SockAddr& group, const std::string& source, const std::string& ifaddr);
Status leaveMulticast(SocketHandle s, const SockAddr& group, const std::string& source, const std::string& ifaddr);

}  // namespace detail
}  // namespace net
}  // namespace mats
