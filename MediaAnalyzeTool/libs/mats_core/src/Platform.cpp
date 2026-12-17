#include "mats/core/Platform.h"

#include <cstring>
#include <mutex>

namespace mats {

void platformNetworkInit() {
#if MATS_PLATFORM_WINDOWS
  static std::once_flag once;
  std::call_once(once, [] {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
  });
#endif
}

void closeSocket(SocketHandle s) {
  if (s == kInvalidSocket) return;
#if MATS_PLATFORM_WINDOWS
  closesocket(s);
#else
  ::close(s);
#endif
}

bool setSocketNonBlocking(SocketHandle s, bool nonBlocking) {
#if MATS_PLATFORM_WINDOWS
  u_long mode = nonBlocking ? 1 : 0;
  return ioctlsocket(s, FIONBIO, &mode) == 0;
#else
  int flags = fcntl(s, F_GETFL, 0);
  if (flags < 0) return false;
  flags = nonBlocking ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
  return fcntl(s, F_SETFL, flags) == 0;
#endif
}

std::string socketErrorString(int err) {
#if MATS_PLATFORM_WINDOWS
  char* msg = nullptr;
  FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                 DWORD(err), MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), reinterpret_cast<LPSTR>(&msg), 0, nullptr);
  std::string s = msg ? msg : "unknown error";
  if (msg) LocalFree(msg);
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
  return s + " (" + std::to_string(err) + ")";
#else
  return std::string(strerror(err)) + " (" + std::to_string(err) + ")";
#endif
}

std::string hostName() {
  platformNetworkInit();
  char buf[256] = {0};
  if (gethostname(buf, sizeof(buf) - 1) != 0) return "localhost";
  return buf;
}

}  // namespace mats
