#include "mats/st2110/Sdp.h"

#include <cstdlib>

#include "mats/core/StringUtil.h"

namespace mats {
namespace st2110 {

namespace {

bool parseConnection(const std::string& v, SdpConnection* c) {
  std::vector<std::string> f = split(v, ' ');
  if (f.size() < 3) return false;
  c->netType = f[0];
  c->addrType = f[1];
  std::vector<std::string> a = split(f[2], '/', true);
  c->address = a[0];
  c->ttl = -1;
  c->count = 1;
  if (c->addrType == "IP4") {
    if (a.size() > 1) c->ttl = std::atoi(a[1].c_str());
    if (a.size() > 2) c->count = std::atoi(a[2].c_str());
  } else if (a.size() > 1) {
    c->count = std::atoi(a[1].c_str());
  }
  return true;
}

std::string connectionToString(const SdpConnection& c) {
  std::string s = c.netType + " " + c.addrType + " " + c.address;
  if (c.addrType == "IP4" && c.ttl >= 0) s += "/" + std::to_string(c.ttl);
  if (c.count > 1) s += "/" + std::to_string(c.count);
  return s;
}

SdpAttribute parseAttribute(const std::string& v) {
  SdpAttribute a;
  size_t colon = v.find(':');
  if (colon == std::string::npos) {
    a.name = v;
  } else {
    a.name = v.substr(0, colon);
    a.value = v.substr(colon + 1);
    a.hasValue = true;
  }
  return a;
}

std::string attributeToString(const SdpAttribute& a) { return a.hasValue ? a.name + ":" + a.value : a.name; }

bool parseRate(const std::string& v, int* num, int* den) {
  std::string s = trim(v);
  size_t slash = s.find('/');
  if (slash != std::string::npos) {
    int n = std::atoi(s.substr(0, slash).c_str());
    int d = std::atoi(s.substr(slash + 1).c_str());
    if (n <= 0 || d <= 0) return false;
    *num = n;
    *den = d;
    return true;
  }
  if (s.find('.') != std::string::npos) {
    double f = std::atof(s.c_str());
    if (f <= 0) return false;
    if (nearestStandardRate(f, num, den)) return true;
    *num = int(f * 1000.0 + 0.5);
    *den = 1000;
    return true;
  }
  int n = std::atoi(s.c_str());
  if (n <= 0) return false;
  *num = n;
  *den = 1;
  return true;
}

}  // namespace

// ------------------------------------------------------------------------------------------------ SdpMedia

const SdpAttribute* SdpMedia::findAttribute(const std::string& name) const {
  for (const auto& a : attributes)
    if (a.name == name) return &a;
  return nullptr;
}

std::string SdpMedia::attribute(const std::string& name, const std::string& def) const {
  const SdpAttribute* a = findAttribute(name);
  return a ? a->value : def;
}

void SdpMedia::setAttribute(const std::string& name, const std::string& value) {
  for (auto& a : attributes)
    if (a.name == name) {
      a.value = value;
      a.hasValue = true;
      return;
    }
  attributes.push_back({name, value, true});
}

void SdpMedia::addFlag(const std::string& name) {
  if (!hasAttribute(name)) attributes.push_back({name, "", false});
}

int SdpMedia::payloadType() const {
  if (!formats.empty()) return std::atoi(formats[0].c_str());
  return -1;
}

namespace {
// returns the rtpmap value without the payload type, e.g. "raw/90000"
std::string rtpmapFor(const SdpMedia& m) {
  int pt = m.payloadType();
  for (const auto& a : m.attributes) {
    if (a.name != "rtpmap") continue;
    size_t sp = a.value.find(' ');
    if (sp == std::string::npos) continue;
    if (std::atoi(a.value.substr(0, sp).c_str()) != pt && pt >= 0) continue;
    return trim(a.value.substr(sp + 1));
  }
  return "";
}
}  // namespace

std::string SdpMedia::encodingName() const {
  std::vector<std::string> f = split(rtpmapFor(*this), '/', true);
  if (!f.empty() && !f[0].empty()) return f[0];
  // static payload types
  if (payloadType() == 33) return "MP2T";
  return "";
}

int SdpMedia::clockRate() const {
  std::vector<std::string> f = split(rtpmapFor(*this), '/', true);
  if (f.size() > 1) return std::atoi(f[1].c_str());
  if (payloadType() == 33) return 90000;
  return 0;
}

int SdpMedia::encodingChannels() const {
  std::vector<std::string> f = split(rtpmapFor(*this), '/', true);
  if (f.size() > 2) return std::atoi(f[2].c_str());
  return 1;
}

FmtpParams SdpMedia::fmtp() const {
  FmtpParams out;
  int pt = payloadType();
  for (const auto& a : attributes) {
    if (a.name != "fmtp") continue;
    size_t sp = a.value.find(' ');
    std::string fmt = sp == std::string::npos ? a.value : a.value.substr(0, sp);
    if (pt >= 0 && std::atoi(fmt.c_str()) != pt) continue;
    if (sp == std::string::npos) return out;
    for (const std::string& part : split(a.value.substr(sp + 1), ';')) {
      std::string p = trim(part);
      if (p.empty()) continue;
      size_t eq = p.find('=');
      if (eq == std::string::npos) out.push_back({p, ""});
      else out.push_back({trim(p.substr(0, eq)), trim(p.substr(eq + 1))});
    }
    return out;
  }
  return out;
}

std::string SdpMedia::fmtpValue(const std::string& key, const std::string& def) const {
  for (const auto& kv : fmtp())
    if (iequals(kv.first, key)) return kv.second;
  return def;
}

bool SdpMedia::hasFmtpKey(const std::string& key) const {
  for (const auto& kv : fmtp())
    if (iequals(kv.first, key)) return true;
  return false;
}

void SdpMedia::setRtpmap(int pt, const std::string& encoding, int clock, int channels) {
  std::string v = std::to_string(pt) + " " + encoding + "/" + std::to_string(clock);
  if (channels > 0) v += "/" + std::to_string(channels);
  setAttribute("rtpmap", v);
}

void SdpMedia::setFmtp(int pt, const FmtpParams& params) {
  std::string v = std::to_string(pt) + " ";
  bool first = true;
  for (const auto& kv : params) {
    if (!first) v += " ";
    first = false;
    v += kv.second.empty() ? kv.first : kv.first + "=" + kv.second;
    v += ";";
  }
  setAttribute("fmtp", v);
}

double SdpMedia::ptimeMs() const {
  const SdpAttribute* a = findAttribute("ptime");
  if (!a) return -1;
  return std::atof(a->value.c_str());
}

bool SdpMedia::sourceFilter(uint32_t* dst, uint32_t* src) const {
  for (const auto& a : attributes) {
    if (a.name != "source-filter") continue;
    std::vector<std::string> f = split(trim(a.value), ' ');
    // incl IN IP4 <dest> <src...>
    if (f.size() < 5 || f[0] != "incl") continue;
    uint32_t d = 0, s = 0;
    if (f[3] != "*" && !parseIpv4(f[3], &d)) continue;
    if (!parseIpv4(f[4], &s)) continue;
    if (dst) *dst = d;
    if (src) *src = s;
    return true;
  }
  return false;
}

bool SdpMedia::operator==(const SdpMedia& o) const {
  return media == o.media && port == o.port && portCount == o.portCount && proto == o.proto && formats == o.formats &&
         information == o.information && connection == o.connection && bandwidth == o.bandwidth &&
         attributes == o.attributes;
}

// ------------------------------------------------------------------------------------------------ SdpSession

Status SdpSession::parse(const std::string& text, SdpSession* out) {
  SdpSession s;
  s.timing.clear();
  bool sawVersion = false;
  SdpMedia* cur = nullptr;
  int lineNo = 0;
  for (std::string line : split(text, '\n', true)) {
    ++lineNo;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    if (line.size() < 2 || line[1] != '=')
      return Status::Error(strf("SDP line %d: malformed '%s'", lineNo, line.c_str()));
    char type = line[0];
    std::string v = line.substr(2);
    switch (type) {
      case 'v':
        s.version = std::atoi(v.c_str());
        sawVersion = true;
        break;
      case 'o': {
        std::vector<std::string> f = split(v, ' ');
        if (f.size() < 6) return Status::Error(strf("SDP line %d: bad origin", lineNo));
        s.originUser = f[0];
        s.originSessionId = f[1];
        s.originSessionVersion = f[2];
        s.originNetType = f[3];
        s.originAddrType = f[4];
        s.originAddress = f[5];
        break;
      }
      case 's': s.name = v; break;
      case 'i':
        if (cur) cur->information = v;
        else s.information = v;
        break;
      case 'c': {
        SdpConnection c;
        if (!parseConnection(v, &c)) return Status::Error(strf("SDP line %d: bad connection", lineNo));
        if (cur) cur->connection = c;
        else s.connection = c;
        break;
      }
      case 't': s.timing.push_back(v); break;
      case 'b':
        if (cur) cur->bandwidth.push_back(v);
        break;
      case 'a':
        if (cur) cur->attributes.push_back(parseAttribute(v));
        else s.attributes.push_back(parseAttribute(v));
        break;
      case 'm': {
        std::vector<std::string> f = split(v, ' ');
        if (f.size() < 3) return Status::Error(strf("SDP line %d: bad media line", lineNo));
        SdpMedia m;
        m.media = f[0];
        std::vector<std::string> pp = split(f[1], '/', true);
        m.port = std::atoi(pp[0].c_str());
        if (pp.size() > 1) m.portCount = std::atoi(pp[1].c_str());
        m.proto = f[2];
        for (size_t i = 3; i < f.size(); ++i) m.formats.push_back(f[i]);
        s.media.push_back(m);
        cur = &s.media.back();
        break;
      }
      default:
        break;  // u=, e=, p=, r=, z=, k= are ignored
    }
  }
  if (!sawVersion) return Status::Error("SDP: missing v= line");
  if (s.timing.empty()) s.timing.push_back("0 0");
  *out = s;
  return Status::Ok();
}

std::string SdpSession::toString() const {
  std::string o;
  auto line = [&o](char t, const std::string& v) {
    o += t;
    o += '=';
    o += v;
    o += "\r\n";
  };
  line('v', std::to_string(version));
  line('o', originUser + " " + originSessionId + " " + originSessionVersion + " " + originNetType + " " + originAddrType +
                " " + originAddress);
  line('s', name.empty() ? "-" : name);
  if (!information.empty()) line('i', information);
  if (connection.valid()) line('c', connectionToString(connection));
  for (const auto& t : timing) line('t', t);
  for (const auto& a : attributes) line('a', attributeToString(a));
  for (const auto& m : media) {
    std::string mv = m.media + " " + std::to_string(m.port);
    if (m.portCount > 1) mv += "/" + std::to_string(m.portCount);
    mv += " " + m.proto;
    for (const auto& f : m.formats) mv += " " + f;
    line('m', mv);
    if (!m.information.empty()) line('i', m.information);
    if (m.connection.valid()) line('c', connectionToString(m.connection));
    for (const auto& b : m.bandwidth) line('b', b);
    for (const auto& a : m.attributes) line('a', attributeToString(a));
  }
  return o;
}

std::vector<std::vector<std::string>> SdpSession::groups(const std::string& semantics) const {
  std::vector<std::vector<std::string>> out;
  for (const auto& a : attributes) {
    if (a.name != "group") continue;
    std::vector<std::string> f = split(trim(a.value), ' ');
    if (f.empty()) continue;
    if (!semantics.empty() && !iequals(f[0], semantics)) continue;
    out.push_back(f);
  }
  return out;
}

SdpConnection SdpSession::connectionFor(const SdpMedia& m) const { return m.connection.valid() ? m.connection : connection; }

bool SdpSession::destination(const SdpMedia& m, Endpoint* out) const {
  SdpConnection c = connectionFor(m);
  uint32_t ip = 0;
  if (!c.valid() || !parseIpv4(c.address, &ip)) {
    uint32_t d = 0;
    if (!m.sourceFilter(&d, nullptr) || d == 0) return false;
    ip = d;
  }
  if (m.port <= 0 || m.port > 65535) return false;
  out->ip = ip;
  out->port = uint16_t(m.port);
  return true;
}

const SdpMedia* SdpSession::findMid(const std::string& mid) const {
  for (const auto& m : media)
    if (m.mid() == mid) return &m;
  return nullptr;
}

bool SdpSession::operator==(const SdpSession& o) const {
  return version == o.version && originUser == o.originUser && originSessionId == o.originSessionId &&
         originSessionVersion == o.originSessionVersion && originNetType == o.originNetType &&
         originAddrType == o.originAddrType && originAddress == o.originAddress && name == o.name &&
         information == o.information && connection == o.connection && timing == o.timing &&
         attributes == o.attributes && media == o.media;
}

// ------------------------------------------------------------------------------------------------ typed parameters

FlowProtocol protocolFromSdp(const SdpMedia& m) {
  std::string enc = toLower(m.encodingName());
  if (enc == "raw") return FlowProtocol::St2110_20;
  if (enc == "jxsv") return FlowProtocol::St2110_22;
  if (enc == "l16" || enc == "l24") return FlowProtocol::St2110_30;
  if (enc == "am824") return FlowProtocol::St2110_31;
  if (enc == "smpte291") return FlowProtocol::St2110_40;
  if (enc == "smpte2022-6") return FlowProtocol::St2022_6;
  if (enc == "mp2t") return FlowProtocol::MpegTsRtp;
  return FlowProtocol::Unknown;
}

bool videoFormatFromSdp(const SdpMedia& m, VideoFormat* out) {
  VideoFormat f;
  f.source = "sdp";
  bool haveSampling = false, haveW = false, haveH = false, haveRate = false, haveDepth = false;
  for (const auto& kv : m.fmtp()) {
    std::string k = toLower(kv.first);
    const std::string& v = kv.second;
    if (k == "sampling") {
      f.sampling = samplingFromName(v);
      haveSampling = f.sampling != Sampling::Unknown;
    } else if (k == "width") {
      f.width = std::atoi(v.c_str());
      haveW = f.width > 0;
    } else if (k == "height") {
      f.height = std::atoi(v.c_str());
      haveH = f.height > 0;
    } else if (k == "exactframerate") {
      haveRate = parseRate(v, &f.rateNum, &f.rateDen);
    } else if (k == "depth") {
      f.depth = std::atoi(v.c_str());
      haveDepth = f.depth > 0;
    } else if (k == "colorimetry") {
      f.colorimetry = v;
    } else if (k == "tcs") {
      f.tcs = v;
    } else if (k == "pm") {
      std::string u = toUpper(v);
      f.packing = u == "2110BPM" ? Packing::BPM : (u == "2110GPM" ? Packing::GPM : Packing::Unknown);
    } else if (k == "tp") {
      f.senderType = senderTypeFromSdp(v);
    } else if (k == "ssn") {
      f.ssn = v;
    } else if (k == "interlace") {
      f.interlaced = v.empty() || v == "1";
    } else if (k == "segmented") {
      f.segmented = v.empty() || v == "1";
    } else if (k == "troff") {
      f.troffUs = std::atoi(v.c_str());
    } else if (k == "cmax") {
      f.cmax = std::atoi(v.c_str());
    }
  }
  *out = f;
  return haveSampling && haveW && haveH && haveRate && haveDepth;
}

FmtpParams videoFormatToFmtp(const VideoFormat& f) {
  FmtpParams p;
  p.push_back({"sampling", samplingName(f.sampling)});
  p.push_back({"width", std::to_string(f.width)});
  p.push_back({"height", std::to_string(f.height)});
  p.push_back({"exactframerate", f.rateString()});
  p.push_back({"depth", std::to_string(f.depth)});
  if (!f.tcs.empty()) p.push_back({"TCS", f.tcs});
  if (!f.colorimetry.empty()) p.push_back({"colorimetry", f.colorimetry});
  if (f.packing != Packing::Unknown) p.push_back({"PM", packingName(f.packing)});
  p.push_back({"SSN", f.ssn.empty() ? "ST2110-20:2017" : f.ssn});
  if (f.senderType != SenderType::Unknown) p.push_back({"TP", senderTypeSdpName(f.senderType)});
  if (f.interlaced) p.push_back({"interlace", ""});
  if (f.segmented) p.push_back({"segmented", ""});
  if (f.troffUs >= 0) p.push_back({"TROFF", std::to_string(f.troffUs)});
  if (f.cmax >= 0) p.push_back({"CMAX", std::to_string(f.cmax)});
  return p;
}

bool audioFormatFromSdp(const SdpMedia& m, AudioFormat* out) {
  AudioFormat a;
  a.source = "sdp";
  a.encoding = toUpper(m.encodingName());
  a.sampleRate = m.clockRate();
  a.channels = m.encodingChannels();
  a.ptimeMs = m.ptimeMs();
  if (a.ptimeMs <= 0) a.ptimeMs = 1.0;  // ST 2110-30 default packet time
  a.channelOrder = m.fmtpValue("channel-order");
  *out = a;
  return (a.encoding == "L16" || a.encoding == "L24" || a.encoding == "AM824") && a.sampleRate > 0 && a.channels > 0;
}

std::vector<std::pair<int, int>> ancDidSdidFromSdp(const SdpMedia& m) {
  std::vector<std::pair<int, int>> out;
  for (const auto& kv : m.fmtp()) {
    if (!iequals(kv.first, "DID_SDID")) continue;
    std::string v = kv.second;
    size_t a = v.find('{'), b = v.find('}');
    if (a == std::string::npos || b == std::string::npos || b < a) continue;
    std::vector<std::string> f = split(v.substr(a + 1, b - a - 1), ',');
    if (f.size() != 2) continue;
    int did = int(std::strtol(trim(f[0]).c_str(), nullptr, 0));
    int sdid = int(std::strtol(trim(f[1]).c_str(), nullptr, 0));
    out.push_back({did, sdid});
  }
  return out;
}

Json sdpToJson(const SdpSession& s) {
  Json j = Json::object();
  j["name"] = s.name;
  j["origin"] = s.originAddress;
  Json media = Json::array();
  for (const auto& m : s.media) {
    Json mj = Json::object();
    mj["media"] = m.media;
    mj["port"] = m.port;
    mj["encoding"] = m.encodingName();
    mj["clockRate"] = m.clockRate();
    mj["payloadType"] = m.payloadType();
    mj["protocol"] = protocolName(protocolFromSdp(m));
    mj["mid"] = m.mid();
    Endpoint d;
    if (s.destination(m, &d)) mj["destination"] = d.toString();
    Json fm = Json::object();
    for (const auto& kv : m.fmtp()) fm[kv.first] = kv.second;
    mj["fmtp"] = fm;
    media.push_back(mj);
  }
  j["media"] = media;
  Json groups = Json::array();
  for (const auto& g : s.groups()) {
    Json gj = Json::array();
    for (const auto& x : g) gj.push_back(x);
    groups.push_back(gj);
  }
  j["groups"] = groups;
  return j;
}

}  // namespace st2110
}  // namespace mats
