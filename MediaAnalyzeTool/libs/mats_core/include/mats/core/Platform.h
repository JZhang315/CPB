// Platform abstraction: include this instead of <winsock2.h>/<sys/socket.h> directly.
#pragma once

#if defined(_WIN32)
#  define MATS_PLATFORM_WINDOWS 1
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
#  include <BaseTsd.h>
typedef SSIZE_T ssize_t;
namespace mats {
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
}  // namespace mats
#  define MATS_SOCKET_ERRNO WSAGetLastError()
#  define MATS_EWOULDBLOCK WSAEWOULDBLOCK
#  define MATS_EINTR WSAEINTR
#else
#  define MATS_PLATFORM_POSIX 1
#  include <arpa/inet.h>
#  include <errno.h>
#  include <fcntl.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>
#  include <sys/select.h>
#  include <sys/socket.h>
#  include <sys/time.h>
#  include <sys/types.h>
#  include <unistd.h>
namespace mats {
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;
}  // namespace mats
#  define MATS_SOCKET_ERRNO errno
#  define MATS_EWOULDBLOCK EWOULDBLOCK
#  define MATS_EINTR EINTR
#endif

#include <cstdint>
#include <string>

namespace mats {

// Initialises Winsock once per process (no-op on POSIX). Safe to call repeatedly.
void platformNetworkInit();
// Closes a socket portably.
void closeSocket(SocketHandle s);
// Sets blocking / non-blocking mode.
bool setSocketNonBlocking(SocketHandle s, bool nonBlocking);
// Human readable last socket error.
std::string socketErrorString(int err = MATS_SOCKET_ERRNO);
// Local host name.
std::string hostName();

}  // namespace mats
