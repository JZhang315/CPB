// Local network interface enumeration (getifaddrs / GetAdaptersAddresses) for GUI interface selectors.
#pragma once
#include <string>
#include <vector>

namespace mats {
namespace net {

struct NetworkInterface {
  std::string name;              // "eth0" / adapter friendly name on Windows
  std::string description;       // Windows adapter description, "" on POSIX
  int index = 0;                 // interface index (for IPv6 multicast joins)
  std::vector<std::string> ipv4; // dotted addresses
  std::vector<std::string> ipv6;
  std::string mac;               // "aa:bb:cc:dd:ee:ff" when known
  bool up = false;
  bool loopback = false;
  bool multicast = false;
};

std::vector<NetworkInterface> listNetworkInterfaces();
// Convenience: all IPv4 addresses of interfaces that are up (optionally without loopback).
std::vector<std::string> listIpv4Addresses(bool includeLoopback = false);
// Interface index for an interface name or an IPv4/IPv6 address ("" / unknown -> 0).
int interfaceIndexFor(const std::string& nameOrAddress);

}  // namespace net
}  // namespace mats
