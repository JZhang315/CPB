#include "mats/net/Interfaces.h"

#include <cstdlib>
#include <cstring>
#include <vector>

#include "mats/core/Platform.h"
#include "mats/core/StringUtil.h"

#if MATS_PLATFORM_WINDOWS
#  include <iphlpapi.h>
#else
#  include <ifaddrs.h>
#  include <net/if.h>
#  if defined(__linux__)
#    include <netpacket/packet.h>
#  endif
#endif

namespace mats {
namespace net {

namespace {
std::string macString(const unsigned char* b, size_t n) {
  if (n < 6) return "";
  return strf("%02x:%02x:%02x:%02x:%02x:%02x", b[0], b[1], b[2], b[3], b[4], b[5]);
}

std::string addrText(const sockaddr* sa) {
  char buf[INET6_ADDRSTRLEN + 1] = {0};
  if (sa->sa_family == AF_INET) {
    const sockaddr_in* a = reinterpret_cast<const sockaddr_in*>(sa);
#if MATS_PLATFORM_WINDOWS
    inet_ntop(AF_INET, const_cast<in_addr*>(&a->sin_addr), buf, sizeof(buf) - 1);
#else
    inet_ntop(AF_INET, &a->sin_addr, buf, sizeof(buf) - 1);
#endif
  } else if (sa->sa_family == AF_INET6) {
    const sockaddr_in6* a = reinterpret_cast<const sockaddr_in6*>(sa);
#if MATS_PLATFORM_WINDOWS
    inet_ntop(AF_INET6, const_cast<in6_addr*>(&a->sin6_addr), buf, sizeof(buf) - 1);
#else
    inet_ntop(AF_INET6, &a->sin6_addr, buf, sizeof(buf) - 1);
#endif
  }
  return buf;
}
}  // namespace

std::vector<NetworkInterface> listNetworkInterfaces() {
  std::vector<NetworkInterface> out;
  platformNetworkInit();
#if MATS_PLATFORM_WINDOWS
  ULONG size = 16 * 1024;
  std::vector<unsigned char> buffer(size);
  ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
  DWORD rc = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
  if (rc == ERROR_BUFFER_OVERFLOW) {
    buffer.resize(size);
    rc = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
  }
  if (rc != NO_ERROR) return out;
  for (IP_ADAPTER_ADDRESSES* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); a; a = a->Next) {
    NetworkInterface ni;
    ni.name = a->AdapterName ? a->AdapterName : "";
    if (a->FriendlyName) {
      int len = WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1, nullptr, 0, nullptr, nullptr);
      if (len > 0) {
        std::string s(size_t(len), '\0');
        WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1, &s[0], len, nullptr, nullptr);
        while (!s.empty() && s.back() == '\0') s.pop_back();
        ni.name = s;
      }
    }
    if (a->Description) {
      int len = WideCharToMultiByte(CP_UTF8, 0, a->Description, -1, nullptr, 0, nullptr, nullptr);
      if (len > 0) {
        std::string s(size_t(len), '\0');
        WideCharToMultiByte(CP_UTF8, 0, a->Description, -1, &s[0], len, nullptr, nullptr);
        while (!s.empty() && s.back() == '\0') s.pop_back();
        ni.description = s;
      }
    }
    ni.index = int(a->IfIndex ? a->IfIndex : a->Ipv6IfIndex);
    ni.up = a->OperStatus == IfOperStatusUp;
    ni.loopback = a->IfType == IF_TYPE_SOFTWARE_LOOPBACK;
    ni.multicast = (a->Flags & IP_ADAPTER_NO_MULTICAST) == 0;
    if (a->PhysicalAddressLength >= 6) ni.mac = macString(a->PhysicalAddress, a->PhysicalAddressLength);
    for (IP_ADAPTER_UNICAST_ADDRESS* u = a->FirstUnicastAddress; u; u = u->Next) {
      const sockaddr* sa = u->Address.lpSockaddr;
      if (!sa) continue;
      if (sa->sa_family == AF_INET) ni.ipv4.push_back(addrText(sa));
      else if (sa->sa_family == AF_INET6) ni.ipv6.push_back(addrText(sa));
    }
    out.push_back(ni);
  }
#else
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) != 0) return out;
  for (ifaddrs* a = list; a; a = a->ifa_next) {
    if (!a->ifa_name) continue;
    NetworkInterface* ni = nullptr;
    for (NetworkInterface& e : out)
      if (e.name == a->ifa_name) ni = &e;
    if (!ni) {
      NetworkInterface e;
      e.name = a->ifa_name;
      e.index = int(if_nametoindex(a->ifa_name));
      e.up = (a->ifa_flags & IFF_UP) != 0 && (a->ifa_flags & IFF_RUNNING) != 0;
      e.loopback = (a->ifa_flags & IFF_LOOPBACK) != 0;
      e.multicast = (a->ifa_flags & IFF_MULTICAST) != 0;
      out.push_back(e);
      ni = &out.back();
    }
    if (!a->ifa_addr) continue;
    if (a->ifa_addr->sa_family == AF_INET) ni->ipv4.push_back(addrText(a->ifa_addr));
    else if (a->ifa_addr->sa_family == AF_INET6) ni->ipv6.push_back(addrText(a->ifa_addr));
#  if defined(__linux__)
    else if (a->ifa_addr->sa_family == AF_PACKET) {
      const sockaddr_ll* ll = reinterpret_cast<const sockaddr_ll*>(a->ifa_addr);
      if (ll->sll_halen >= 6) ni->mac = macString(ll->sll_addr, ll->sll_halen);
    }
#  endif
  }
  freeifaddrs(list);
#endif
  return out;
}

std::vector<std::string> listIpv4Addresses(bool includeLoopback) {
  std::vector<std::string> out;
  for (const NetworkInterface& ni : listNetworkInterfaces()) {
    if (!ni.up) continue;
    if (ni.loopback && !includeLoopback) continue;
    for (const std::string& a : ni.ipv4) out.push_back(a);
  }
  return out;
}

int interfaceIndexFor(const std::string& nameOrAddress) {
  if (nameOrAddress.empty()) return 0;
  for (const NetworkInterface& ni : listNetworkInterfaces()) {
    if (ni.name == nameOrAddress) return ni.index;
    for (const std::string& a : ni.ipv4)
      if (a == nameOrAddress) return ni.index;
    for (const std::string& a : ni.ipv6)
      if (a == nameOrAddress) return ni.index;
  }
  bool numeric = !nameOrAddress.empty();
  for (char c : nameOrAddress)
    if (c < '0' || c > '9') numeric = false;
  return numeric ? std::atoi(nameOrAddress.c_str()) : 0;
}

}  // namespace net
}  // namespace mats
