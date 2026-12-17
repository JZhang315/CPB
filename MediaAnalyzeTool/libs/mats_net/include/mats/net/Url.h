// URL parsing / resolution helpers used by all mats_net input sources.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace mats {
namespace net {

// Result of parseUrl(). Plain file system paths are accepted and reported with scheme "file".
struct ParsedUrl {
  std::string original;
  std::string scheme;    // lower case: "udp", "rtp", "srt", "http", "https", "file", "dvb", "rtmp", "rtsp", "rist", ...
  std::string userInfo;  // text before '@' in the authority: SSM source for udp://src@group:port, "user:pass" for http
  std::string host;      // IPv6 without brackets; empty for "udp://:1234" (bind to any)
  int port = -1;         // -1 when absent
  std::string path;      // raw path including leading '/', "" when absent. For scheme "file": the file system path.
  std::string query;     // raw query without '?'
  std::string fragment;  // raw fragment without '#'
  std::map<std::string, std::string> params;  // decoded query parameters, keys lower case; "a" (no '=') -> "1"

  bool hasParam(const std::string& key) const;
  std::string param(const std::string& key, const std::string& def = "") const;
  int paramInt(const std::string& key, int def) const;
  int64_t paramInt64(const std::string& key, int64_t def) const;
  double paramDouble(const std::string& key, double def) const;
  bool paramBool(const std::string& key, bool def) const;  // 1/0, true/false, yes/no, on/off
  bool isIpv6Host() const;
  std::string hostPort() const;  // "host:port" ("[v6]:port"); host only when port < 0
  // scheme://[userInfo@]host[:port]/path (no query / fragment)
  std::string base() const;
  // Full URL without fragment (scheme://authority/path?query)
  std::string withoutFragment() const;
};

// Parses "scheme://[user@]host[:port][/path][?query][#frag]". IPv6 hosts must be bracketed.
// Strings without "://" (and Windows drive paths like "C:\x") are treated as file paths (scheme "file").
// "file:///abs/path" and "file://relative" are both accepted.
bool parseUrl(const std::string& url, ParsedUrl* out, std::string* error = nullptr);

// Parses "a=1&b=x%20y&flag" into a map (decoded values, lower case keys, flag -> "1").
std::map<std::string, std::string> parseQuery(const std::string& query);

std::string urlDecode(const std::string& s);
// Percent-encodes everything except unreserved characters (and '/' when keepSlash).
std::string urlEncode(const std::string& s, bool keepSlash = true);

// RFC 3986 section 5.2 reference resolution (relative -> absolute). Absolute references are returned as is.
std::string resolveUrl(const std::string& base, const std::string& reference);
// "http://h/a/b.m3u8?x" -> "http://h/a/" ; "/a/b" -> "/a/"
std::string urlDirectory(const std::string& url);
// Lower case path extension without the dot, ignoring query/fragment ("m3u8", "ts", "mpd", "").
std::string urlPathExtension(const std::string& url);
// Path component without query/fragment.
std::string urlPath(const std::string& url);
// Removes the query parameters whose (case-insensitive) key is listed; all other parameters are kept verbatim
// (in order). The fragment is dropped. Plain paths / URLs without query are returned unchanged.
std::string removeQueryParams(const std::string& url, const std::vector<std::string>& keys);
// Query keys consumed by the HTTP based sources (HttpSource/HlsSource/DashSource); they are removed before
// requests are sent so they never reach the server (CDN tokens etc. are kept).
const std::vector<std::string>& httpSourceOptionKeys();

// IPv4 224.0.0.0/4 or IPv6 ff00::/8 (numeric literals only).
bool isMulticastAddress(const std::string& host);
bool isIpv4Literal(const std::string& host);
bool isIpv6Literal(const std::string& host);

}  // namespace net
}  // namespace mats
