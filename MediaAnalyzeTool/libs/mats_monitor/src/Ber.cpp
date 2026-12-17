#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "mats/core/StringUtil.h"
#include "mats/monitor/Snmp.h"

namespace mats {
namespace monitor {

// ---------------------------------------------------------------- Oid
Oid::Oid(const std::string& dotted) {
  if (!parse(dotted, this)) arcs.clear();
}

bool Oid::parse(const std::string& dotted, Oid* out) {
  std::vector<uint32_t> arcs;
  std::string s = trim(dotted);
  if (!s.empty() && s[0] == '.') s.erase(0, 1);
  if (s.empty()) return false;
  for (const auto& part : split(s, '.', true)) {
    if (part.empty()) return false;
    for (char c : part)
      if (c < '0' || c > '9') return false;
    unsigned long long v = std::strtoull(part.c_str(), nullptr, 10);
    if (v > 0xFFFFFFFFull) return false;
    arcs.push_back(uint32_t(v));
  }
  if (out) out->arcs = std::move(arcs);
  return true;
}

std::string Oid::toString() const {
  std::string s;
  for (size_t i = 0; i < arcs.size(); ++i) {
    if (i) s += '.';
    s += std::to_string(arcs[i]);
  }
  return s;
}

Oid Oid::child(uint32_t arc) const {
  Oid o = *this;
  o.arcs.push_back(arc);
  return o;
}

Oid Oid::append(const Oid& suffix) const {
  Oid o = *this;
  o.arcs.insert(o.arcs.end(), suffix.arcs.begin(), suffix.arcs.end());
  return o;
}

bool Oid::startsWith(const Oid& prefix) const {
  if (prefix.arcs.size() > arcs.size()) return false;
  for (size_t i = 0; i < prefix.arcs.size(); ++i)
    if (arcs[i] != prefix.arcs[i]) return false;
  return true;
}

int Oid::compare(const Oid& o) const {
  const size_t n = std::min(arcs.size(), o.arcs.size());
  for (size_t i = 0; i < n; ++i) {
    if (arcs[i] < o.arcs[i]) return -1;
    if (arcs[i] > o.arcs[i]) return 1;
  }
  if (arcs.size() < o.arcs.size()) return -1;
  if (arcs.size() > o.arcs.size()) return 1;
  return 0;
}

namespace ber {

// ---------------------------------------------------------------- Value constructors
Value Value::integer(int64_t v) {
  Value x;
  x.tag = kInteger;
  x.intValue = v;
  return x;
}
Value Value::octetString(const std::string& s) {
  Value x;
  x.tag = kOctetString;
  x.bytes = s;
  return x;
}
Value Value::null() { return Value(); }
Value Value::oidValue(const Oid& o) {
  Value x;
  x.tag = kOid;
  x.oid = o;
  return x;
}
Value Value::ipAddress(const std::string& dotted) {
  Value x;
  x.tag = kIpAddress;
  x.bytes.assign(4, '\0');
  const std::vector<std::string> p = split(dotted, '.');
  if (p.size() == 4)
    for (size_t i = 0; i < 4; ++i) x.bytes[i] = char(uint8_t(std::atoi(p[i].c_str()) & 0xFF));
  return x;
}
Value Value::counter32(uint32_t v) {
  Value x;
  x.tag = kCounter32;
  x.uintValue = v;
  return x;
}
Value Value::gauge32(uint32_t v) {
  Value x;
  x.tag = kGauge32;
  x.uintValue = v;
  return x;
}
Value Value::timeTicks(uint32_t v) {
  Value x;
  x.tag = kTimeTicks;
  x.uintValue = v;
  return x;
}
Value Value::counter64(uint64_t v) {
  Value x;
  x.tag = kCounter64;
  x.uintValue = v;
  return x;
}
Value Value::exception(uint8_t tag) {
  Value x;
  x.tag = tag;
  return x;
}
Value Value::sequence(std::vector<Value> items, uint8_t tag) {
  Value x;
  x.tag = tag;
  x.children = std::move(items);
  return x;
}

std::string Value::ipAddressString() const {
  if (bytes.size() != 4) return "";
  return strf("%u.%u.%u.%u", uint8_t(bytes[0]), uint8_t(bytes[1]), uint8_t(bytes[2]), uint8_t(bytes[3]));
}

std::string Value::toString() const {
  switch (tag) {
    case kInteger: return std::to_string(intValue);
    case kOctetString: return bytes;
    case kNull: return "null";
    case kOid: return oid.toString();
    case kIpAddress: return ipAddressString();
    case kCounter32:
    case kGauge32:
    case kTimeTicks:
    case kCounter64: return std::to_string(uintValue);
    case kNoSuchObject: return "noSuchObject";
    case kNoSuchInstance: return "noSuchInstance";
    case kEndOfMibView: return "endOfMibView";
    default: break;
  }
  if (isConstructed()) return strf("constructed(0x%02X, %zu items)", tag, children.size());
  return strf("tag 0x%02X", tag);
}

Json Value::toJson() const {
  Json j = Json::object();
  j["tag"] = int(tag);
  switch (tag) {
    case kInteger: j["value"] = static_cast<long long>(intValue); break;
    case kCounter32:
    case kGauge32:
    case kTimeTicks:
    case kCounter64: j["value"] = static_cast<unsigned long long>(uintValue); break;
    case kOctetString: j["value"] = bytes; break;
    case kOid: j["value"] = oid.toString(); break;
    case kIpAddress: j["value"] = ipAddressString(); break;
    case kNull: j["value"] = Json(); break;
    default:
      if (isConstructed()) {
        Json a = Json::array();
        for (const auto& c : children) a.push_back(c.toJson());
        j["value"] = a;
      } else {
        j["value"] = toString();
      }
  }
  return j;
}

// ---------------------------------------------------------------- encoding
void encodeLength(std::vector<uint8_t>& out, size_t len) {
  if (len < 0x80) {
    out.push_back(uint8_t(len));
    return;
  }
  uint8_t tmp[8];
  int n = 0;
  size_t v = len;
  while (v) {
    tmp[n++] = uint8_t(v & 0xFF);
    v >>= 8;
  }
  out.push_back(uint8_t(0x80 | n));
  for (int i = n - 1; i >= 0; --i) out.push_back(tmp[i]);
}

namespace {
void encodeIntegerContent(std::vector<uint8_t>& out, int64_t v) {
  // minimal two's complement
  uint8_t tmp[9];
  int n = 0;
  bool more = true;
  while (more) {
    tmp[n++] = uint8_t(v & 0xFF);
    const int64_t rest = v >> 8;  // arithmetic shift
    const bool signBit = (tmp[n - 1] & 0x80) != 0;
    more = !((rest == 0 && !signBit) || (rest == -1 && signBit));
    v = rest;
    if (n >= 9) break;
  }
  for (int i = n - 1; i >= 0; --i) out.push_back(tmp[i]);
}

void encodeUnsignedContent(std::vector<uint8_t>& out, uint64_t v) {
  uint8_t tmp[9];
  int n = 0;
  do {
    tmp[n++] = uint8_t(v & 0xFF);
    v >>= 8;
  } while (v);
  if (tmp[n - 1] & 0x80) tmp[n++] = 0;  // keep positive
  for (int i = n - 1; i >= 0; --i) out.push_back(tmp[i]);
}

void encodeSubId(std::vector<uint8_t>& out, uint32_t v) {
  uint8_t tmp[5];
  int n = 0;
  do {
    tmp[n++] = uint8_t(v & 0x7F);
    v >>= 7;
  } while (v);
  for (int i = n - 1; i >= 0; --i) out.push_back(uint8_t(tmp[i] | (i ? 0x80 : 0)));
}

void encodeOidContent(std::vector<uint8_t>& out, const Oid& o) {
  const auto& a = o.arcs;
  if (a.empty()) {
    out.push_back(0);  // 0.0
    return;
  }
  const uint32_t first = a[0];
  const uint32_t second = a.size() > 1 ? a[1] : 0;
  // first two arcs combine into 40*X+Y (X <= 2); Y may exceed 39 only for X == 2
  encodeSubId(out, first * 40u + second);
  for (size_t i = 2; i < a.size(); ++i) encodeSubId(out, a[i]);
}

void putTlv(std::vector<uint8_t>& out, uint8_t tag, const std::vector<uint8_t>& content) {
  out.push_back(tag);
  encodeLength(out, content.size());
  out.insert(out.end(), content.begin(), content.end());
}
}  // namespace

void encodeTo(std::vector<uint8_t>& out, const Value& v) {
  std::vector<uint8_t> content;
  switch (v.tag) {
    case kInteger: encodeIntegerContent(content, v.intValue); break;
    case kCounter32:
    case kGauge32:
    case kTimeTicks: encodeUnsignedContent(content, v.uintValue & 0xFFFFFFFFull); break;
    case kCounter64: encodeUnsignedContent(content, v.uintValue); break;
    case kOctetString:
    case kOpaque:
    case kIpAddress: content.assign(v.bytes.begin(), v.bytes.end()); break;
    case kOid: encodeOidContent(content, v.oid); break;
    case kNull:
    case kNoSuchObject:
    case kNoSuchInstance:
    case kEndOfMibView: break;
    default:
      if (v.isConstructed()) {
        for (const auto& c : v.children) encodeTo(content, c);
      } else {
        content.assign(v.bytes.begin(), v.bytes.end());
      }
  }
  putTlv(out, v.tag, content);
}

std::vector<uint8_t> encode(const Value& v) {
  std::vector<uint8_t> out;
  encodeTo(out, v);
  return out;
}

// ---------------------------------------------------------------- decoding
bool decodeLength(const uint8_t* data, size_t len, size_t* value, size_t* headerBytes) {
  if (len < 1) return false;
  const uint8_t b = data[0];
  if (b < 0x80) {
    *value = b;
    *headerBytes = 1;
    return true;
  }
  const int n = b & 0x7F;
  if (n == 0 || n > 4 || len < size_t(1 + n)) return false;  // indefinite form not allowed in SNMP
  size_t v = 0;
  for (int i = 0; i < n; ++i) v = (v << 8) | data[1 + i];
  *value = v;
  *headerBytes = size_t(1 + n);
  return true;
}

namespace {
constexpr int kMaxDepth = 16;  // SNMP messages nest ~5 levels; bounds recursion on hostile input
bool decodeImpl(const uint8_t* data, size_t len, Value* out, size_t* consumed, std::string* err, int depth);
}  // namespace

bool decode(const uint8_t* data, size_t len, Value* out, size_t* consumed, std::string* err) {
  return decodeImpl(data, len, out, consumed, err, 0);
}

namespace {
bool decodeImpl(const uint8_t* data, size_t len, Value* out, size_t* consumed, std::string* err, int depth) {
  auto fail = [&](const char* m) {
    if (err) *err = m;
    return false;
  };
  if (len < 2) return fail("truncated TLV");
  const uint8_t tag = data[0];
  size_t clen = 0, hdr = 0;
  if (!decodeLength(data + 1, len - 1, &clen, &hdr)) return fail("bad length");
  if (clen > len - 1 - hdr) return fail("content exceeds buffer");
  const size_t total = 1 + hdr + clen;
  const uint8_t* c = data + 1 + hdr;
  Value v;
  v.tag = tag;
  switch (tag) {
    case kInteger: {
      if (clen == 0 || clen > 8) return fail("bad integer length");
      // sign-extend without left-shifting a negative value (undefined before C++20)
      uint64_t x = (c[0] & 0x80) ? ~uint64_t(0) : 0;
      for (size_t i = 0; i < clen; ++i) x = (x << 8) | c[i];
      v.intValue = int64_t(x);
      break;
    }
    case kCounter32:
    case kGauge32:
    case kTimeTicks:
    case kCounter64: {
      if (clen == 0 || clen > 9) return fail("bad unsigned length");
      uint64_t x = 0;
      for (size_t i = 0; i < clen; ++i) x = (x << 8) | c[i];
      v.uintValue = x;
      break;
    }
    case kOctetString:
    case kOpaque:
    case kIpAddress: v.bytes.assign(reinterpret_cast<const char*>(c), clen); break;
    case kOid: {
      if (clen == 0) return fail("empty OID");
      std::vector<uint32_t> subs;
      uint64_t acc = 0;
      int count = 0;
      for (size_t i = 0; i < clen; ++i) {
        acc = (acc << 7) | (c[i] & 0x7F);
        if (++count > 5) return fail("OID sub-identifier too large");
        if (!(c[i] & 0x80)) {
          if (acc > 0xFFFFFFFFull) return fail("OID sub-identifier exceeds 32 bits");
          subs.push_back(uint32_t(acc));
          acc = 0;
          count = 0;
        }
      }
      if (count != 0) return fail("truncated OID sub-identifier");
      if (subs[0] < 40) {
        v.oid.arcs.push_back(0);
        v.oid.arcs.push_back(subs[0]);
      } else if (subs[0] < 80) {
        v.oid.arcs.push_back(1);
        v.oid.arcs.push_back(subs[0] - 40);
      } else {
        v.oid.arcs.push_back(2);
        v.oid.arcs.push_back(subs[0] - 80);
      }
      for (size_t i = 1; i < subs.size(); ++i) v.oid.arcs.push_back(subs[i]);
      break;
    }
    case kNull:
    case kNoSuchObject:
    case kNoSuchInstance:
    case kEndOfMibView:
      if (clen != 0) return fail("null with content");
      break;
    default:
      if (v.isConstructed()) {
        if (depth >= kMaxDepth) return fail("nesting too deep");
        size_t pos = 0;
        while (pos < clen) {
          Value child;
          size_t used = 0;
          if (!decodeImpl(c + pos, clen - pos, &child, &used, err, depth + 1)) return false;
          v.children.push_back(std::move(child));
          pos += used;
        }
      } else {
        v.bytes.assign(reinterpret_cast<const char*>(c), clen);
      }
  }
  *out = std::move(v);
  if (consumed) *consumed = total;
  return true;
}
}  // namespace

}  // namespace ber
}  // namespace monitor
}  // namespace mats
