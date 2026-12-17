#include "mats/net/Url.h"

#include <cctype>
#include <cstdlib>

#include "mats/core/StringUtil.h"

namespace mats {
namespace net {

namespace {

bool isUnreserved(unsigned char c) {
  return std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~';
}

int hexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool parsePort(const std::string& text, int* port) {
  if (text.empty() || text.size() > 5) return false;
  for (char c : text)
    if (!std::isdigit(static_cast<unsigned char>(c))) return false;
  long v = std::strtol(text.c_str(), nullptr, 10);
  if (v < 0 || v > 65535) return false;
  *port = int(v);
  return true;
}

bool validScheme(const std::string& s) {
  if (s.empty() || !std::isalpha(static_cast<unsigned char>(s[0]))) return false;
  for (char c : s) {
    unsigned char u = static_cast<unsigned char>(c);
    if (!(std::isalnum(u) || c == '+' || c == '-' || c == '.')) return false;
  }
  return true;
}

// Generic RFC 3986 appendix B style split used by resolveUrl (no file path heuristics).
struct UriParts {
  bool hasScheme = false, hasAuthority = false, hasQuery = false, hasFragment = false;
  std::string scheme, authority, path, query, fragment;
};

UriParts splitUri(const std::string& uri) {
  UriParts u;
  std::string rest = uri;
  size_t hash = rest.find('#');
  if (hash != std::string::npos) {
    u.hasFragment = true;
    u.fragment = rest.substr(hash + 1);
    rest = rest.substr(0, hash);
  }
  size_t q = rest.find('?');
  if (q != std::string::npos) {
    u.hasQuery = true;
    u.query = rest.substr(q + 1);
    rest = rest.substr(0, q);
  }
  size_t colon = rest.find(':');
  size_t slash = rest.find('/');
  if (colon != std::string::npos && colon > 0 && (slash == std::string::npos || colon < slash) &&
      validScheme(rest.substr(0, colon))) {
    u.hasScheme = true;
    u.scheme = rest.substr(0, colon);
    rest = rest.substr(colon + 1);
  }
  if (rest.compare(0, 2, "//") == 0) {
    u.hasAuthority = true;
    size_t end = rest.find('/', 2);
    u.authority = end == std::string::npos ? rest.substr(2) : rest.substr(2, end - 2);
    rest = end == std::string::npos ? "" : rest.substr(end);
  }
  u.path = rest;
  return u;
}

std::string removeDotSegments(const std::string& input) {
  std::string in = input;
  std::string out;
  while (!in.empty()) {
    if (in.compare(0, 3, "../") == 0) {
      in.erase(0, 3);
    } else if (in.compare(0, 2, "./") == 0) {
      in.erase(0, 2);
    } else if (in.compare(0, 3, "/./") == 0) {
      in.erase(0, 2);
    } else if (in == "/.") {
      in = "/";
    } else if (in.compare(0, 4, "/../") == 0) {
      in.erase(0, 3);
      size_t p = out.rfind('/');
      out = p == std::string::npos ? "" : out.substr(0, p);
    } else if (in == "/..") {
      in = "/";
      size_t p = out.rfind('/');
      out = p == std::string::npos ? "" : out.substr(0, p);
    } else if (in == "." || in == "..") {
      in.clear();
    } else {
      size_t start = (in[0] == '/') ? 1 : 0;
      size_t next = in.find('/', start);
      std::string seg = next == std::string::npos ? in : in.substr(0, next);
      out += seg;
      in = next == std::string::npos ? "" : in.substr(next);
    }
  }
  return out;
}

std::string mergePaths(const UriParts& base, const std::string& refPath) {
  if (base.hasAuthority && base.path.empty()) return "/" + refPath;
  size_t p = base.path.rfind('/');
  if (p == std::string::npos) return refPath;
  return base.path.substr(0, p + 1) + refPath;
}

std::string composeUri(const UriParts& u) {
  std::string r;
  if (u.hasScheme) r += u.scheme + ":";
  if (u.hasAuthority) r += "//" + u.authority;
  r += u.path;
  if (u.hasQuery) r += "?" + u.query;
  if (u.hasFragment) r += "#" + u.fragment;
  return r;
}

}  // namespace

// ---------------------------------------------------------------- ParsedUrl

bool ParsedUrl::hasParam(const std::string& key) const { return params.find(toLower(key)) != params.end(); }

std::string ParsedUrl::param(const std::string& key, const std::string& def) const {
  auto it = params.find(toLower(key));
  return it == params.end() ? def : it->second;
}

int ParsedUrl::paramInt(const std::string& key, int def) const {
  auto it = params.find(toLower(key));
  if (it == params.end() || it->second.empty()) return def;
  char* end = nullptr;
  long v = std::strtol(it->second.c_str(), &end, 10);
  if (end == it->second.c_str()) return def;
  return int(v);
}

int64_t ParsedUrl::paramInt64(const std::string& key, int64_t def) const {
  auto it = params.find(toLower(key));
  if (it == params.end() || it->second.empty()) return def;
  char* end = nullptr;
  long long v = std::strtoll(it->second.c_str(), &end, 10);
  if (end == it->second.c_str()) return def;
  // allow k/M/G suffixes (e.g. maxbw=10M)
  if (*end == 'k' || *end == 'K') v *= 1000;
  else if (*end == 'M' || *end == 'm') v *= 1000000;
  else if (*end == 'G' || *end == 'g') v *= 1000000000LL;
  return int64_t(v);
}

double ParsedUrl::paramDouble(const std::string& key, double def) const {
  auto it = params.find(toLower(key));
  if (it == params.end() || it->second.empty()) return def;
  char* end = nullptr;
  double v = std::strtod(it->second.c_str(), &end);
  if (end == it->second.c_str()) return def;
  if (*end == 'k' || *end == 'K') v *= 1000.0;
  else if (*end == 'M' || *end == 'm') v *= 1000000.0;
  else if (*end == 'G' || *end == 'g') v *= 1000000000.0;
  return v;
}

bool ParsedUrl::paramBool(const std::string& key, bool def) const {
  auto it = params.find(toLower(key));
  if (it == params.end()) return def;
  std::string v = toLower(trim(it->second));
  if (v == "1" || v == "true" || v == "yes" || v == "on" || v.empty()) return true;
  if (v == "0" || v == "false" || v == "no" || v == "off") return false;
  return def;
}

bool ParsedUrl::isIpv6Host() const { return host.find(':') != std::string::npos; }

std::string ParsedUrl::hostPort() const {
  std::string h = isIpv6Host() ? "[" + host + "]" : host;
  if (port >= 0) h += ":" + std::to_string(port);
  return h;
}

std::string ParsedUrl::base() const {
  if (scheme == "file") return "file://" + path;
  std::string r = scheme + "://";
  if (!userInfo.empty()) r += userInfo + "@";
  r += hostPort();
  r += path;
  return r;
}

std::string ParsedUrl::withoutFragment() const {
  std::string r = base();
  if (!query.empty()) r += "?" + query;
  return r;
}

// ---------------------------------------------------------------- functions

std::map<std::string, std::string> parseQuery(const std::string& query) {
  std::map<std::string, std::string> out;
  for (const std::string& kv : split(query, '&')) {
    if (kv.empty()) continue;
    size_t eq = kv.find('=');
    std::string k = toLower(urlDecode(eq == std::string::npos ? kv : kv.substr(0, eq)));
    std::string v = eq == std::string::npos ? "1" : urlDecode(kv.substr(eq + 1));
    if (!k.empty()) out[k] = v;
  }
  return out;
}

bool parseUrl(const std::string& url, ParsedUrl* out, std::string* error) {
  ParsedUrl p;
  p.original = url;
  std::string s = trim(url);
  if (s.empty()) {
    if (error) *error = "empty URL";
    return false;
  }
  size_t sep = s.find("://");
  bool isPath = sep == std::string::npos || sep == 0 || !validScheme(s.substr(0, sep));
  if (!isPath && sep == 1) isPath = true;  // "C://..." style drive letters
  if (isPath) {
    p.scheme = "file";
    p.path = s;
    *out = p;
    return true;
  }
  p.scheme = toLower(s.substr(0, sep));
  std::string rest = s.substr(sep + 3);
  size_t hash = rest.find('#');
  if (hash != std::string::npos) {
    p.fragment = rest.substr(hash + 1);
    rest = rest.substr(0, hash);
  }
  size_t q = rest.find('?');
  if (q != std::string::npos) {
    p.query = rest.substr(q + 1);
    rest = rest.substr(0, q);
  }
  p.params = parseQuery(p.query);
  if (p.scheme == "file") {
    // file:///abs, file://relative, file://localhost/abs, file:///C:/x
    if (rest.compare(0, 10, "localhost/") == 0) rest = rest.substr(9);
    if (rest.size() >= 3 && rest[0] == '/' && std::isalpha(static_cast<unsigned char>(rest[1])) && rest[2] == ':')
      rest = rest.substr(1);
    p.path = urlDecode(rest);
    *out = p;
    return true;
  }
  size_t slash = rest.find('/');
  std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
  p.path = slash == std::string::npos ? "" : rest.substr(slash);
  size_t at = authority.rfind('@');
  if (at != std::string::npos) {
    p.userInfo = authority.substr(0, at);
    authority = authority.substr(at + 1);
  }
  if (!authority.empty() && authority[0] == '[') {
    size_t close = authority.find(']');
    if (close == std::string::npos) {
      if (error) *error = "unterminated IPv6 literal";
      return false;
    }
    p.host = authority.substr(1, close - 1);
    std::string after = authority.substr(close + 1);
    if (!after.empty()) {
      if (after[0] != ':' || !parsePort(after.substr(1), &p.port)) {
        if (error) *error = "invalid port";
        return false;
      }
    }
  } else {
    size_t colons = 0;
    for (char c : authority)
      if (c == ':') ++colons;
    if (colons > 1) {
      p.host = authority;  // bare IPv6 without brackets (lenient)
    } else if (colons == 1) {
      size_t colon = authority.rfind(':');
      p.host = authority.substr(0, colon);
      std::string portText = authority.substr(colon + 1);
      if (!portText.empty() && !parsePort(portText, &p.port)) {
        if (error) *error = "invalid port '" + portText + "'";
        return false;
      }
    } else {
      p.host = authority;
    }
  }
  *out = p;
  return true;
}

std::string urlDecode(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size()) {
      int hi = hexValue(s[i + 1]), lo = hexValue(s[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out.push_back(char(hi * 16 + lo));
        i += 2;
        continue;
      }
    }
    if (s[i] == '+') {
      out.push_back(' ');
      continue;
    }
    out.push_back(s[i]);
  }
  return out;
}

std::string urlEncode(const std::string& s, bool keepSlash) {
  static const char* kHex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : s) {
    if (isUnreserved(c) || (keepSlash && c == '/')) {
      out.push_back(char(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[c >> 4]);
      out.push_back(kHex[c & 15]);
    }
  }
  return out;
}

std::string resolveUrl(const std::string& base, const std::string& reference) {
  UriParts r = splitUri(reference);
  if (r.hasScheme) {
    r.path = removeDotSegments(r.path);
    return composeUri(r);
  }
  UriParts b = splitUri(base);
  UriParts t;
  if (r.hasAuthority) {
    t.hasAuthority = true;
    t.authority = r.authority;
    t.path = removeDotSegments(r.path);
    t.hasQuery = r.hasQuery;
    t.query = r.query;
  } else {
    if (r.path.empty()) {
      t.path = b.path;
      if (r.hasQuery) {
        t.hasQuery = true;
        t.query = r.query;
      } else {
        t.hasQuery = b.hasQuery;
        t.query = b.query;
      }
    } else {
      if (r.path[0] == '/') t.path = removeDotSegments(r.path);
      else t.path = removeDotSegments(mergePaths(b, r.path));
      t.hasQuery = r.hasQuery;
      t.query = r.query;
    }
    t.hasAuthority = b.hasAuthority;
    t.authority = b.authority;
  }
  t.hasScheme = b.hasScheme;
  t.scheme = b.scheme;
  t.hasFragment = r.hasFragment;
  t.fragment = r.fragment;
  return composeUri(t);
}

std::string urlDirectory(const std::string& url) {
  UriParts u = splitUri(url);
  u.hasQuery = u.hasFragment = false;
  u.query.clear();
  u.fragment.clear();
  size_t p = u.path.rfind('/');
  if (p == std::string::npos) u.path = u.hasAuthority ? "/" : "";
  else u.path = u.path.substr(0, p + 1);
  return composeUri(u);
}

std::string urlPath(const std::string& url) {
  UriParts u = splitUri(url);
  return u.path;
}

std::string urlPathExtension(const std::string& url) {
  std::string path = urlPath(url);
  size_t slash = path.rfind('/');
  std::string last = slash == std::string::npos ? path : path.substr(slash + 1);
  size_t dot = last.rfind('.');
  if (dot == std::string::npos || dot + 1 >= last.size()) return "";
  return toLower(last.substr(dot + 1));
}

bool isIpv4Literal(const std::string& host) {
  int parts = 0;
  size_t i = 0;
  while (i <= host.size()) {
    size_t dot = host.find('.', i);
    std::string part = host.substr(i, dot == std::string::npos ? std::string::npos : dot - i);
    if (part.empty() || part.size() > 3) return false;
    for (char c : part)
      if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    if (std::atoi(part.c_str()) > 255) return false;
    ++parts;
    if (dot == std::string::npos) break;
    i = dot + 1;
  }
  return parts == 4;
}

bool isIpv6Literal(const std::string& hostIn) {
  std::string host = hostIn;
  if (!host.empty() && host[0] == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
  size_t pct = host.find('%');
  if (pct != std::string::npos) host = host.substr(0, pct);
  if (host.find(':') == std::string::npos) return false;
  for (char c : host) {
    if (!(hexValue(c) >= 0 || c == ':' || c == '.')) return false;
  }
  return true;
}

bool isMulticastAddress(const std::string& host) {
  if (isIpv4Literal(host)) {
    int first = std::atoi(host.c_str());
    return first >= 224 && first <= 239;
  }
  if (isIpv6Literal(host)) {
    std::string h = host;
    if (!h.empty() && h[0] == '[') h = h.substr(1);
    return h.size() >= 2 && (h[0] == 'f' || h[0] == 'F') && (h[1] == 'f' || h[1] == 'F');
  }
  return false;
}

std::string removeQueryParams(const std::string& url, const std::vector<std::string>& keys) {
  ParsedUrl p;
  if (!parseUrl(url, &p) || p.query.empty()) return url;
  if (p.scheme == "file" && url.find("://") == std::string::npos) return url;
  std::vector<std::string> keep;
  for (const std::string& kv : split(p.query, '&')) {
    size_t eq = kv.find('=');
    std::string k = toLower(urlDecode(eq == std::string::npos ? kv : kv.substr(0, eq)));
    bool drop = false;
    for (const std::string& key : keys)
      if (k == key) drop = true;
    if (!drop) keep.push_back(kv);
  }
  std::string out = p.base();
  if (!keep.empty()) out += "?" + join(keep, "&");
  return out;
}

const std::vector<std::string>& httpSourceOptionKeys() {
  static const std::vector<std::string> kKeys = {"conntimeout", "readtimeout", "verify",      "chunk",  "reconnect",
                                                 "reconnectdelay", "reconnectmax", "hint",    "variant", "maxbandwidth",
                                                 "livestart",   "video",       "audio",        "delay",  "useragent",
                                                 "type",        "align"};
  return kKeys;
}

}  // namespace net
}  // namespace mats
