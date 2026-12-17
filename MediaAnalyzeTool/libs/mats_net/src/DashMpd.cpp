#include "mats/net/DashMpd.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "mats/core/StringUtil.h"
#include "mats/core/Xml.h"
#include "mats/net/Url.h"

namespace mats {
namespace net {

namespace {

enum TemplateBits : unsigned {
  kBitInit = 1u << 0,
  kBitMedia = 1u << 1,
  kBitIndex = 1u << 2,
  kBitStartNumber = 1u << 3,
  kBitTimescale = 1u << 4,
  kBitDuration = 1u << 5,
  kBitPto = 1u << 6,
  kBitAto = 1u << 7,
};

constexpr size_t kMaxGeneratedSegments = 200000;
constexpr double kEps = 1e-9;

std::string attrStr(const XmlNode& n, const char* key, const std::string& def = std::string()) {
  const std::string* v = n.attr(key);
  return v ? trim(*v) : def;
}

bool attrInt64(const XmlNode& n, const char* key, int64_t* out) {
  const std::string* v = n.attr(key);
  if (!v || v->empty()) return false;
  char* end = nullptr;
  long long x = std::strtoll(v->c_str(), &end, 10);
  if (end == v->c_str()) return false;
  *out = int64_t(x);
  return true;
}

int attrInt(const XmlNode& n, const char* key, int def) {
  int64_t v = 0;
  return attrInt64(n, key, &v) ? int(v) : def;
}

bool attrDurationSec(const XmlNode& n, const char* key, double* out) {
  const std::string* v = n.attr(key);
  if (!v || v->empty()) return false;
  return parseIso8601Duration(*v, out);
}

bool attrDouble(const XmlNode& n, const char* key, double* out) {
  const std::string* v = n.attr(key);
  if (!v || v->empty()) return false;
  char* end = nullptr;
  double x = std::strtod(v->c_str(), &end);
  if (end == v->c_str()) return false;
  *out = x;
  return true;
}

// First BaseURL child text resolved against the parent base; parent base when absent.
std::string baseUrlOf(const XmlNode& n, const std::string& parentBase) {
  const XmlNode* b = n.child("BaseURL");
  if (!b) return parentBase;
  std::string t = trim(b->text);
  if (t.empty()) return parentBase;
  return resolveUrl(parentBase, t);
}

bool parseRange(const std::string& text, int64_t* start, int64_t* end) {
  size_t dash = text.find('-');
  if (dash == std::string::npos) return false;
  std::string a = trim(text.substr(0, dash)), b = trim(text.substr(dash + 1));
  if (a.empty()) return false;
  *start = std::strtoll(a.c_str(), nullptr, 10);
  *end = b.empty() ? -1 : std::strtoll(b.c_str(), nullptr, 10);
  return true;
}

void parseTimeline(const XmlNode* tl, std::vector<DashTimelineEntry>* out) {
  out->clear();
  if (!tl) return;
  for (const XmlNode* s : tl->childrenNamed("S")) {
    DashTimelineEntry e;
    int64_t v = 0;
    if (attrInt64(*s, "t", &v)) e.t = v;
    if (attrInt64(*s, "d", &v)) e.d = v;
    if (attrInt64(*s, "r", &v)) e.r = v;
    out->push_back(e);
  }
}

void parseTemplate(const XmlNode* node, DashSegmentTemplate* t) {
  *t = DashSegmentTemplate();
  if (!node) return;
  t->present = true;
  const std::string* s = nullptr;
  if ((s = node->attr("initialization")) != nullptr) {
    t->initialization = trim(*s);
    t->setMask |= kBitInit;
  }
  if ((s = node->attr("media")) != nullptr) {
    t->media = trim(*s);
    t->setMask |= kBitMedia;
  }
  if ((s = node->attr("index")) != nullptr) {
    t->index = trim(*s);
    t->setMask |= kBitIndex;
  }
  int64_t v = 0;
  if (attrInt64(*node, "startNumber", &v)) {
    t->startNumber = v;
    t->setMask |= kBitStartNumber;
  }
  if (attrInt64(*node, "timescale", &v)) {
    t->timescale = v > 0 ? v : 1;
    t->setMask |= kBitTimescale;
  }
  if (attrInt64(*node, "duration", &v)) {
    t->duration = v;
    t->setMask |= kBitDuration;
  }
  if (attrInt64(*node, "presentationTimeOffset", &v)) {
    t->presentationTimeOffset = v;
    t->setMask |= kBitPto;
  }
  double d = 0;
  if (attrDouble(*node, "availabilityTimeOffset", &d)) {
    t->availabilityTimeOffset = d;
    t->setMask |= kBitAto;
  }
  // Initialization child element (sourceURL) is also accepted
  if (t->initialization.empty()) {
    if (const XmlNode* init = node->child("Initialization")) {
      t->initialization = attrStr(*init, "sourceURL");
      if (!t->initialization.empty()) t->setMask |= kBitInit;
    }
  }
  parseTimeline(node->child("SegmentTimeline"), &t->timeline);
}

void parseSegmentList(const XmlNode* node, const std::string& baseUrl, DashSegmentList* l) {
  *l = DashSegmentList();
  if (!node) return;
  l->present = true;
  int64_t v = 0;
  if (attrInt64(*node, "timescale", &v)) l->timescale = v > 0 ? v : 1;
  if (attrInt64(*node, "duration", &v)) l->duration = v;
  if (attrInt64(*node, "startNumber", &v)) l->startNumber = v;
  if (const XmlNode* init = node->child("Initialization")) {
    std::string src = attrStr(*init, "sourceURL");
    l->initialization = src.empty() ? baseUrl : resolveUrl(baseUrl, src);
    std::string range = attrStr(*init, "range");
    if (!range.empty()) parseRange(range, &l->initRangeStart, &l->initRangeEnd);
  }
  for (const XmlNode* u : node->childrenNamed("SegmentURL")) {
    DashSegmentUrl su;
    std::string media = attrStr(*u, "media");
    su.media = media.empty() ? baseUrl : resolveUrl(baseUrl, media);
    std::string range = attrStr(*u, "mediaRange");
    if (!range.empty()) parseRange(range, &su.rangeStart, &su.rangeEnd);
    l->urls.push_back(su);
  }
  parseTimeline(node->child("SegmentTimeline"), &l->timeline);
}

void parseSegmentBase(const XmlNode* node, DashSegmentBase* b) {
  *b = DashSegmentBase();
  if (!node) return;
  b->present = true;
  b->indexRange = attrStr(*node, "indexRange");
  int64_t v = 0;
  if (attrInt64(*node, "timescale", &v)) b->timescale = v > 0 ? v : 1;
  if (attrInt64(*node, "presentationTimeOffset", &v)) b->presentationTimeOffset = v;
  if (const XmlNode* init = node->child("Initialization")) b->initRange = attrStr(*init, "range");
}

std::string contentTypeFromMime(const std::string& mime) {
  std::string m = toLower(mime);
  if (startsWith(m, "video/")) return "video";
  if (startsWith(m, "audio/")) return "audio";
  if (startsWith(m, "text/") || m == "application/ttml+xml" || m == "application/mp4;codecs=stpp") return "text";
  if (startsWith(m, "image/")) return "image";
  return "";
}

std::string formatTemplateNumber(int64_t v, const std::string& fmt) {
  // fmt: "" or "%[0][width]d|x|X|o"
  char conv = 'd';
  int width = 0;
  bool zeroPad = false;
  if (!fmt.empty() && fmt[0] == '%') {
    size_t i = 1;
    if (i < fmt.size() && fmt[i] == '0') {
      zeroPad = true;
      ++i;
    }
    while (i < fmt.size() && std::isdigit(static_cast<unsigned char>(fmt[i]))) {
      width = width * 10 + (fmt[i] - '0');
      ++i;
    }
    if (i < fmt.size()) conv = fmt[i];
  }
  std::string digits;
  bool negative = v < 0;
  uint64_t mag = negative ? uint64_t(-(v + 1)) + 1 : uint64_t(v);
  if (conv == 'x' || conv == 'X') {
    const char* hex = conv == 'x' ? "0123456789abcdef" : "0123456789ABCDEF";
    if (mag == 0) digits = "0";
    while (mag) {
      digits.insert(digits.begin(), hex[mag & 15]);
      mag >>= 4;
    }
  } else if (conv == 'o') {
    if (mag == 0) digits = "0";
    while (mag) {
      digits.insert(digits.begin(), char('0' + (mag & 7)));
      mag >>= 3;
    }
  } else {
    digits = std::to_string(mag);
  }
  if (width > 0 && int(digits.size()) + (negative ? 1 : 0) < width) {
    size_t pad = size_t(width) - digits.size() - (negative ? 1 : 0);
    digits.insert(digits.begin(), pad, zeroPad ? '0' : ' ');
  }
  if (negative) digits.insert(digits.begin(), '-');
  return digits;
}

int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2 ? 1 : 0;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = unsigned(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + int64_t(doe) - 719468;
}

bool readDigits(const std::string& s, size_t* pos, size_t minDigits, size_t maxDigits, int64_t* out) {
  size_t start = *pos;
  int64_t v = 0;
  while (*pos < s.size() && *pos - start < maxDigits && std::isdigit(static_cast<unsigned char>(s[*pos]))) {
    v = v * 10 + (s[*pos] - '0');
    ++*pos;
  }
  if (*pos - start < minDigits) return false;
  *out = v;
  return true;
}

// Expands timeline entries into (time, duration) pairs; r=-1 bounded by `limit` entries.
std::vector<std::pair<int64_t, int64_t>> expandTimeline(const std::vector<DashTimelineEntry>& tl, size_t limit) {
  std::vector<std::pair<int64_t, int64_t>> out;
  int64_t time = 0;
  for (size_t i = 0; i < tl.size() && out.size() < limit; ++i) {
    const DashTimelineEntry& s = tl[i];
    if (s.t >= 0) time = s.t;
    if (s.d <= 0) break;
    int64_t count;
    if (s.r >= 0) count = s.r + 1;
    else if (i + 1 < tl.size() && tl[i + 1].t >= 0) count = std::max<int64_t>(0, (tl[i + 1].t - time + s.d / 2) / s.d);
    else count = int64_t(limit - out.size());
    for (int64_t k = 0; k < count && out.size() < limit; ++k) {
      out.emplace_back(time, s.d);
      time += s.d;
    }
  }
  return out;
}

}  // namespace

// ---------------------------------------------------------------- free functions

bool parseIso8601Duration(const std::string& textIn, double* seconds) {
  std::string s = trim(textIn);
  if (s.size() < 2 || (s[0] != 'P' && s[0] != 'p')) return false;
  size_t i = 1;
  bool timePart = false, any = false;
  double total = 0;
  while (i < s.size()) {
    char c = s[i];
    if (c == 'T' || c == 't') {
      if (timePart) return false;
      timePart = true;
      ++i;
      continue;
    }
    size_t start = i;
    bool dot = false;
    while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '.' || s[i] == ',')) {
      if (s[i] == '.' || s[i] == ',') {
        if (dot) return false;
        dot = true;
      }
      ++i;
    }
    if (start == i || i >= s.size()) return false;
    std::string num = s.substr(start, i - start);
    std::replace(num.begin(), num.end(), ',', '.');
    double v = std::strtod(num.c_str(), nullptr);
    char d = char(std::toupper(static_cast<unsigned char>(s[i++])));
    double mult = 0;
    if (!timePart) {
      switch (d) {
        case 'Y': mult = 365.0 * 86400.0; break;
        case 'M': mult = 30.0 * 86400.0; break;
        case 'W': mult = 7.0 * 86400.0; break;
        case 'D': mult = 86400.0; break;
        default: return false;
      }
    } else {
      switch (d) {
        case 'H': mult = 3600.0; break;
        case 'M': mult = 60.0; break;
        case 'S': mult = 1.0; break;
        default: return false;
      }
    }
    total += v * mult;
    any = true;
  }
  if (!any) return false;
  if (seconds) *seconds = total;
  return true;
}

bool parseIso8601DateTime(const std::string& textIn, int64_t* wallNs) {
  std::string s = trim(textIn);
  size_t p = 0;
  int64_t y = 0, mo = 0, d = 0, h = 0, mi = 0, sec = 0, fracNs = 0;
  if (!readDigits(s, &p, 4, 4, &y)) return false;
  if (p >= s.size() || s[p] != '-') return false;
  ++p;
  if (!readDigits(s, &p, 2, 2, &mo)) return false;
  if (p >= s.size() || s[p] != '-') return false;
  ++p;
  if (!readDigits(s, &p, 2, 2, &d)) return false;
  if (mo < 1 || mo > 12 || d < 1 || d > 31) return false;
  if (p < s.size() && (s[p] == 'T' || s[p] == 't' || s[p] == ' ')) {
    ++p;
    if (!readDigits(s, &p, 2, 2, &h)) return false;
    if (p >= s.size() || s[p] != ':') return false;
    ++p;
    if (!readDigits(s, &p, 2, 2, &mi)) return false;
    if (p < s.size() && s[p] == ':') {
      ++p;
      if (!readDigits(s, &p, 2, 2, &sec)) return false;
      if (p < s.size() && (s[p] == '.' || s[p] == ',')) {
        ++p;
        size_t start = p;
        int64_t frac = 0;
        int digits = 0;
        while (p < s.size() && std::isdigit(static_cast<unsigned char>(s[p]))) {
          if (digits < 9) {
            frac = frac * 10 + (s[p] - '0');
            ++digits;
          }
          ++p;
        }
        if (p == start) return false;
        while (digits < 9) {
          frac *= 10;
          ++digits;
        }
        fracNs = frac;
      }
    }
    if (h > 24 || mi > 59 || sec > 60) return false;
  }
  int64_t offsetSec = 0;
  if (p < s.size()) {
    char z = s[p];
    if (z == 'Z' || z == 'z') {
      ++p;
    } else if (z == '+' || z == '-') {
      ++p;
      int64_t oh = 0, om = 0;
      if (!readDigits(s, &p, 2, 2, &oh)) return false;
      if (p < s.size() && s[p] == ':') ++p;
      if (p < s.size()) {
        if (!readDigits(s, &p, 2, 2, &om)) return false;
      }
      offsetSec = (oh * 3600 + om * 60) * (z == '+' ? 1 : -1);
    } else {
      return false;
    }
  }
  if (p != s.size()) return false;
  int64_t days = daysFromCivil(y, unsigned(mo), unsigned(d));
  int64_t total = days * 86400 + h * 3600 + mi * 60 + sec - offsetSec;
  if (wallNs) *wallNs = total * 1000000000LL + fracNs;
  return true;
}

std::string expandDashTemplate(const std::string& t, const std::string& representationId, int64_t number,
                               int64_t time, int64_t bandwidth) {
  std::string out;
  out.reserve(t.size() + 16);
  size_t i = 0;
  while (i < t.size()) {
    char c = t[i];
    if (c != '$') {
      out.push_back(c);
      ++i;
      continue;
    }
    size_t end = t.find('$', i + 1);
    if (end == std::string::npos) {
      out += t.substr(i);
      break;
    }
    std::string ident = t.substr(i + 1, end - i - 1);
    if (ident.empty()) {  // "$$"
      out.push_back('$');
      i = end + 1;
      continue;
    }
    std::string fmt;
    size_t pct = ident.find('%');
    if (pct != std::string::npos) {
      fmt = ident.substr(pct);
      ident = ident.substr(0, pct);
    }
    if (ident == "RepresentationID") out += representationId;
    else if (ident == "Number") out += formatTemplateNumber(number, fmt);
    else if (ident == "Time") out += formatTemplateNumber(time, fmt);
    else if (ident == "Bandwidth") out += formatTemplateNumber(bandwidth, fmt);
    else if (ident == "SubNumber") out += formatTemplateNumber(0, fmt);
    else out += t.substr(i, end - i + 1);  // unknown identifier left as is
    i = end + 1;
  }
  return out;
}

// ---------------------------------------------------------------- structs

void DashSegmentTemplate::inherit(const DashSegmentTemplate& parent) {
  if (!parent.present) return;
  present = true;
  if (!(setMask & kBitInit) && (parent.setMask & kBitInit)) {
    initialization = parent.initialization;
    setMask |= kBitInit;
  }
  if (!(setMask & kBitMedia) && (parent.setMask & kBitMedia)) {
    media = parent.media;
    setMask |= kBitMedia;
  }
  if (!(setMask & kBitIndex) && (parent.setMask & kBitIndex)) {
    index = parent.index;
    setMask |= kBitIndex;
  }
  if (!(setMask & kBitStartNumber) && (parent.setMask & kBitStartNumber)) {
    startNumber = parent.startNumber;
    setMask |= kBitStartNumber;
  }
  if (!(setMask & kBitTimescale) && (parent.setMask & kBitTimescale)) {
    timescale = parent.timescale;
    setMask |= kBitTimescale;
  }
  if (!(setMask & kBitDuration) && (parent.setMask & kBitDuration)) {
    duration = parent.duration;
    setMask |= kBitDuration;
  }
  if (!(setMask & kBitPto) && (parent.setMask & kBitPto)) {
    presentationTimeOffset = parent.presentationTimeOffset;
    setMask |= kBitPto;
  }
  if (!(setMask & kBitAto) && (parent.setMask & kBitAto)) {
    availabilityTimeOffset = parent.availabilityTimeOffset;
    setMask |= kBitAto;
  }
  if (timeline.empty() && !parent.timeline.empty()) timeline = parent.timeline;
}

double DashRepresentation::frameRateValue() const {
  if (frameRate.empty()) return 0;
  size_t slash = frameRate.find('/');
  double num = std::strtod(frameRate.c_str(), nullptr);
  if (slash == std::string::npos) return num;
  double den = std::strtod(frameRate.c_str() + slash + 1, nullptr);
  return den > 0 ? num / den : 0;
}

bool DashAdaptationSet::isVideo() const {
  return contentType == "video" || startsWith(toLower(mimeType), "video/");
}

bool DashAdaptationSet::isAudio() const {
  return contentType == "audio" || startsWith(toLower(mimeType), "audio/");
}

bool DashAdaptationSet::isTs() const {
  std::string m = toLower(mimeType);
  if (m == "video/mp2t") return true;
  for (const DashRepresentation& r : representations)
    if (toLower(r.mimeType) == "video/mp2t") return true;
  return false;
}

int DashAdaptationSet::highestBandwidthIndex(int64_t maxBandwidth) const {
  int best = -1, lowest = -1;
  for (size_t i = 0; i < representations.size(); ++i) {
    const DashRepresentation& r = representations[i];
    if (lowest < 0 || r.bandwidth < representations[size_t(lowest)].bandwidth) lowest = int(i);
    if (maxBandwidth > 0 && r.bandwidth > maxBandwidth) continue;
    if (best < 0 || r.bandwidth > representations[size_t(best)].bandwidth) best = int(i);
  }
  return best >= 0 ? best : lowest;  // nothing fits under the cap: lowest bandwidth
}

int DashAdaptationSet::findRepresentation(const std::string& repId) const {
  for (size_t i = 0; i < representations.size(); ++i)
    if (representations[i].id == repId) return int(i);
  return -1;
}

const DashAdaptationSet* DashPeriod::firstVideo() const {
  for (const DashAdaptationSet& a : adaptationSets)
    if (a.isVideo() && !a.representations.empty()) return &a;
  return nullptr;
}

const DashAdaptationSet* DashPeriod::firstAudio() const {
  for (const DashAdaptationSet& a : adaptationSets)
    if (a.isAudio() && !a.representations.empty()) return &a;
  return nullptr;
}

// ---------------------------------------------------------------- DashMpd

bool DashMpd::parse(const std::string& text, const std::string& mpdUrl, DashMpd* out, std::string* error) {
  XmlDocument doc;
  std::string err;
  if (!doc.parse(text, &err)) {
    if (error) *error = "MPD XML parse error: " + err;
    return false;
  }
  const XmlNode& root = doc.root();
  if (root.localName() != "MPD") {
    if (error) *error = "root element is '" + root.name + "', expected MPD";
    return false;
  }
  DashMpd m;
  m.mpdUrl = mpdUrl;
  m.dynamic = toLower(attrStr(root, "type")) == "dynamic";
  m.profiles = attrStr(root, "profiles");
  std::string ast = attrStr(root, "availabilityStartTime");
  if (!ast.empty() && !parseIso8601DateTime(ast, &m.availabilityStartTimeNs)) {
    if (error) *error = "invalid availabilityStartTime '" + ast + "'";
    return false;
  }
  std::string pt = attrStr(root, "publishTime");
  if (!pt.empty()) parseIso8601DateTime(pt, &m.publishTimeNs);
  attrDurationSec(root, "minimumUpdatePeriod", &m.minimumUpdatePeriodSec);
  attrDurationSec(root, "mediaPresentationDuration", &m.mediaPresentationDurationSec);
  attrDurationSec(root, "timeShiftBufferDepth", &m.timeShiftBufferDepthSec);
  attrDurationSec(root, "suggestedPresentationDelay", &m.suggestedPresentationDelaySec);
  attrDurationSec(root, "minBufferTime", &m.minBufferTimeSec);
  attrDurationSec(root, "maxSegmentDuration", &m.maxSegmentDurationSec);
  m.baseUrl = baseUrlOf(root, mpdUrl);
  if (const XmlNode* loc = root.child("Location")) {
    std::string l = trim(loc->text);
    if (!l.empty()) m.location = resolveUrl(mpdUrl, l);
  }

  bool first = true;
  double prevStart = 0, prevDur = 0;
  for (const XmlNode* pn : root.childrenNamed("Period")) {
    DashPeriod p;
    p.id = attrStr(*pn, "id");
    if (!attrDurationSec(*pn, "start", &p.startSec)) p.startSec = first ? 0.0 : prevStart + prevDur;
    attrDurationSec(*pn, "duration", &p.durationSec);
    p.baseUrl = baseUrlOf(*pn, m.baseUrl);
    DashSegmentTemplate periodTmpl;
    parseTemplate(pn->child("SegmentTemplate"), &periodTmpl);

    for (const XmlNode* an : pn->childrenNamed("AdaptationSet")) {
      DashAdaptationSet a;
      a.id = attrStr(*an, "id");
      a.mimeType = attrStr(*an, "mimeType");
      a.codecs = attrStr(*an, "codecs");
      a.contentType = attrStr(*an, "contentType");
      a.lang = attrStr(*an, "lang");
      a.maxWidth = attrInt(*an, "maxWidth", 0);
      a.maxHeight = attrInt(*an, "maxHeight", 0);
      a.frameRate = attrStr(*an, "frameRate");
      std::string asBase = baseUrlOf(*an, p.baseUrl);
      DashSegmentTemplate asTmpl;
      parseTemplate(an->child("SegmentTemplate"), &asTmpl);
      asTmpl.inherit(periodTmpl);
      DashSegmentList asList;
      parseSegmentList(an->child("SegmentList"), asBase, &asList);
      DashSegmentBase asBaseSeg;
      parseSegmentBase(an->child("SegmentBase"), &asBaseSeg);

      for (const XmlNode* rn : an->childrenNamed("Representation")) {
        DashRepresentation r;
        r.id = attrStr(*rn, "id");
        int64_t v = 0;
        if (attrInt64(*rn, "bandwidth", &v)) r.bandwidth = v;
        r.width = attrInt(*rn, "width", 0);
        r.height = attrInt(*rn, "height", 0);
        r.frameRate = attrStr(*rn, "frameRate", a.frameRate);
        r.codecs = attrStr(*rn, "codecs", a.codecs);
        r.mimeType = attrStr(*rn, "mimeType", a.mimeType);
        r.audioSamplingRate = attrInt(*rn, "audioSamplingRate", 0);
        r.baseUrl = baseUrlOf(*rn, asBase);
        parseTemplate(rn->child("SegmentTemplate"), &r.segmentTemplate);
        r.segmentTemplate.inherit(asTmpl);
        if (const XmlNode* sl = rn->child("SegmentList")) parseSegmentList(sl, r.baseUrl, &r.segmentList);
        else if (asList.present) parseSegmentList(an->child("SegmentList"), r.baseUrl, &r.segmentList);
        if (const XmlNode* sb = rn->child("SegmentBase")) parseSegmentBase(sb, &r.segmentBase);
        else r.segmentBase = asBaseSeg;
        if (a.mimeType.empty() && !r.mimeType.empty()) a.mimeType = r.mimeType;
        a.representations.push_back(r);
      }
      if (a.contentType.empty()) a.contentType = contentTypeFromMime(a.mimeType);
      if (a.contentType.empty()) {
        for (const DashRepresentation& r : a.representations) {
          a.contentType = contentTypeFromMime(r.mimeType);
          if (!a.contentType.empty()) break;
        }
      }
      p.adaptationSets.push_back(a);
    }
    first = false;
    prevStart = p.startSec;
    prevDur = p.durationSec;
    m.periods.push_back(p);
  }
  // derive unknown period durations
  for (size_t i = 0; i < m.periods.size(); ++i) {
    DashPeriod& p = m.periods[i];
    if (p.durationSec > 0) continue;
    if (i + 1 < m.periods.size()) {
      double d = m.periods[i + 1].startSec - p.startSec;
      if (d > 0) p.durationSec = d;
    } else if (m.mediaPresentationDurationSec > 0) {
      double d = m.mediaPresentationDurationSec - p.startSec;
      if (d > 0) p.durationSec = d;
    }
  }
  *out = m;
  return true;
}

std::string DashMpd::initUrl(const DashRepresentation& rep, int64_t* rangeStart, int64_t* rangeEnd) {
  if (rangeStart) *rangeStart = -1;
  if (rangeEnd) *rangeEnd = -1;
  if (rep.segmentTemplate.present) {
    if (rep.segmentTemplate.initialization.empty()) return "";
    std::string u = expandDashTemplate(rep.segmentTemplate.initialization, rep.id, 0, 0, rep.bandwidth);
    return resolveUrl(rep.baseUrl, u);
  }
  if (rep.segmentList.present) {
    if (rep.segmentList.initialization.empty()) return "";
    if (rangeStart) *rangeStart = rep.segmentList.initRangeStart;
    if (rangeEnd) *rangeEnd = rep.segmentList.initRangeEnd;
    return rep.segmentList.initialization;
  }
  if (rep.segmentBase.present && !rep.segmentBase.initRange.empty()) {
    int64_t a = -1, b = -1;
    if (parseRange(rep.segmentBase.initRange, &a, &b)) {
      if (rangeStart) *rangeStart = a;
      if (rangeEnd) *rangeEnd = b;
    }
    return rep.baseUrl;
  }
  return "";
}

double DashMpd::segmentDurationSec(const DashRepresentation& rep) {
  const DashSegmentTemplate& t = rep.segmentTemplate;
  if (t.present) {
    int64_t ts = t.timescale > 0 ? t.timescale : 1;
    if (t.hasTimeline()) {
      int64_t total = 0, count = 0;
      for (const DashTimelineEntry& s : t.timeline) {
        if (s.d <= 0) continue;
        int64_t n = s.r >= 0 ? s.r + 1 : 1;
        total += s.d * n;
        count += n;
      }
      return count > 0 ? double(total) / double(count) / double(ts) : 0;
    }
    if (t.duration > 0) return double(t.duration) / double(ts);
    return 0;
  }
  const DashSegmentList& l = rep.segmentList;
  if (l.present) {
    int64_t ts = l.timescale > 0 ? l.timescale : 1;
    if (l.duration > 0) return double(l.duration) / double(ts);
    if (!l.timeline.empty() && l.timeline[0].d > 0) return double(l.timeline[0].d) / double(ts);
  }
  return 0;
}

std::vector<DashSegmentRef> DashMpd::segments(const DashPeriod& period, const DashRepresentation& rep, double fromSec,
                                              double toSec) {
  std::vector<DashSegmentRef> out;
  const double periodDur = period.durationSec;
  auto pastEnd = [&](double start) {
    if (toSec > 0 && start >= toSec - kEps) return true;
    if (periodDur > 0 && start >= periodDur - kEps) return true;
    return false;
  };
  auto inWindow = [&](double start) { return start >= fromSec - kEps && !pastEnd(start); };

  const DashSegmentTemplate& t = rep.segmentTemplate;
  if (t.present && !t.media.empty()) {
    const int64_t ts = t.timescale > 0 ? t.timescale : 1;
    const int64_t pto = t.presentationTimeOffset;
    if (t.hasTimeline()) {
      int64_t time = 0, index = 0;
      size_t tailAdded = 0;
      for (size_t si = 0; si < t.timeline.size() && out.size() < kMaxGeneratedSegments; ++si) {
        const DashTimelineEntry& S = t.timeline[si];
        if (S.t >= 0) time = S.t;
        if (S.d <= 0) break;
        bool openEnded = false;
        int64_t count;
        if (S.r >= 0) {
          count = S.r + 1;
        } else if (si + 1 < t.timeline.size() && t.timeline[si + 1].t >= 0) {
          int64_t span = t.timeline[si + 1].t - time;
          count = span > 0 ? (span + S.d / 2) / S.d : 0;
        } else if (periodDur > 0) {
          double endTs = periodDur * double(ts) + double(pto);
          count = int64_t(std::ceil((endTs - double(time)) / double(S.d) - kEps));
          if (count < 0) count = 0;
        } else {
          openEnded = true;
          count = INT64_MAX;
        }
        for (int64_t k = 0; k < count && out.size() < kMaxGeneratedSegments; ++k) {
          double start = double(time - pto) / double(ts);
          if (openEnded && toSec <= 0 && tailAdded >= 1) return out;  // "one segment past fromSec"
          if (pastEnd(start)) return out;
          if (inWindow(start)) {
            DashSegmentRef r;
            r.number = t.startNumber + index;
            r.time = time;
            r.startSec = start;
            r.durationSec = double(S.d) / double(ts);
            r.url = resolveUrl(rep.baseUrl, expandDashTemplate(t.media, rep.id, r.number, r.time, rep.bandwidth));
            out.push_back(r);
            if (openEnded) ++tailAdded;
          }
          time += S.d;
          ++index;
        }
      }
      return out;
    }
    if (t.duration <= 0) return out;
    const double segDur = double(t.duration) / double(ts);
    int64_t firstIdx = fromSec > 0 ? int64_t(std::ceil(fromSec / segDur - kEps)) : 0;
    if (firstIdx < 0) firstIdx = 0;
    double endSec;
    if (toSec > 0) endSec = toSec;
    else if (periodDur > 0) endSec = periodDur;
    else endSec = double(firstIdx) * segDur + segDur * 0.5;  // exactly one segment
    if (periodDur > 0 && endSec > periodDur) endSec = periodDur;
    for (int64_t i = firstIdx; out.size() < kMaxGeneratedSegments; ++i) {
      double start = double(i) * segDur;
      if (start >= endSec - kEps) break;
      DashSegmentRef r;
      r.number = t.startNumber + i;
      r.time = pto + i * t.duration;
      r.startSec = start;
      r.durationSec = segDur;
      if (periodDur > 0 && start + segDur > periodDur) r.durationSec = periodDur - start;
      r.url = resolveUrl(rep.baseUrl, expandDashTemplate(t.media, rep.id, r.number, r.time, rep.bandwidth));
      out.push_back(r);
    }
    return out;
  }

  const DashSegmentList& l = rep.segmentList;
  if (l.present) {
    const int64_t ts = l.timescale > 0 ? l.timescale : 1;
    std::vector<std::pair<int64_t, int64_t>> tl = expandTimeline(l.timeline, l.urls.size());
    for (size_t i = 0; i < l.urls.size(); ++i) {
      DashSegmentRef r;
      if (i < tl.size()) {
        r.time = tl[i].first;
        r.durationSec = double(tl[i].second) / double(ts);
      } else {
        r.time = int64_t(i) * l.duration;
        r.durationSec = double(l.duration) / double(ts);
      }
      r.startSec = double(r.time) / double(ts);
      if (!inWindow(r.startSec)) continue;
      r.number = l.startNumber + int64_t(i);
      r.url = l.urls[i].media.empty() ? rep.baseUrl : l.urls[i].media;
      r.rangeStart = l.urls[i].rangeStart;
      r.rangeEnd = l.urls[i].rangeEnd;
      out.push_back(r);
    }
    return out;
  }

  // single file (SegmentBase / plain BaseURL): progressive download of the whole resource
  if (!rep.baseUrl.empty() && inWindow(0.0)) {
    DashSegmentRef r;
    r.url = rep.baseUrl;
    r.number = 1;
    r.time = 0;
    r.startSec = 0;
    r.durationSec = periodDur;
    out.push_back(r);
  }
  return out;
}

double DashMpd::periodDurationSec(size_t periodIndex) const {
  if (periodIndex >= periods.size()) return 0;
  const DashPeriod& p = periods[periodIndex];
  if (p.durationSec > 0) return p.durationSec;
  if (periodIndex + 1 < periods.size()) {
    double d = periods[periodIndex + 1].startSec - p.startSec;
    return d > 0 ? d : 0;
  }
  if (mediaPresentationDurationSec > 0) {
    double d = mediaPresentationDurationSec - p.startSec;
    return d > 0 ? d : 0;
  }
  return 0;
}

double DashMpd::timelineEndSec(const DashRepresentation& rep) {
  const DashSegmentTemplate& t = rep.segmentTemplate;
  if (!t.present || !t.hasTimeline()) return -1.0;
  const int64_t ts = t.timescale > 0 ? t.timescale : 1;
  int64_t time = 0;
  bool any = false;
  for (size_t i = 0; i < t.timeline.size(); ++i) {
    const DashTimelineEntry& s = t.timeline[i];
    if (s.t >= 0) time = s.t;
    if (s.d <= 0) break;
    int64_t count;
    if (s.r >= 0) {
      count = s.r + 1;
    } else if (i + 1 < t.timeline.size() && t.timeline[i + 1].t >= 0) {
      int64_t span = t.timeline[i + 1].t - time;
      count = span > 0 ? (span + s.d / 2) / s.d : 0;
    } else {
      return -1.0;  // open ended
    }
    time += count * s.d;
    any = true;
  }
  if (!any) return -1.0;
  return double(time - t.presentationTimeOffset) / double(ts);
}

double DashMpd::liveEdgeSec(size_t periodIndex, const DashRepresentation& rep, int64_t nowWallNs, double delaySec) const {
  if (!dynamic || periodIndex >= periods.size()) return 0;
  double available = -1.0;
  if (availabilityStartTimeNs != 0)
    available = double(nowWallNs - availabilityStartTimeNs) / 1e9 - periods[periodIndex].startSec;
  double tlEnd = timelineEndSec(rep);
  if (tlEnd >= 0) available = available < 0 ? tlEnd : std::min(available, tlEnd);
  if (available < 0) return 0;
  double delay = delaySec;
  if (delay <= 0) delay = suggestedPresentationDelaySec > 0 ? suggestedPresentationDelaySec : 3.0 * segmentDurationSec(rep);
  double edge = available - delay;
  return edge > 0 ? edge : 0;
}

}  // namespace net
}  // namespace mats
