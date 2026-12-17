#include "mats/net/HlsPlaylist.h"

#include <cstdlib>

#include "mats/core/StringUtil.h"
#include "mats/net/Url.h"

namespace mats {
namespace net {

namespace {

struct TagLine {
  std::string name;   // "EXT-X-STREAM-INF" (without '#')
  std::string value;  // text after ':' (may be empty)
  bool hasValue = false;
};

TagLine splitTag(const std::string& line) {
  TagLine t;
  size_t colon = line.find(':');
  if (colon == std::string::npos) {
    t.name = line.substr(1);
  } else {
    t.name = line.substr(1, colon - 1);
    t.value = line.substr(colon + 1);
    t.hasValue = true;
  }
  return t;
}

int64_t toInt64(const std::string& s, int64_t def = 0) {
  if (s.empty()) return def;
  char* end = nullptr;
  long long v = std::strtoll(s.c_str(), &end, 10);
  return end == s.c_str() ? def : int64_t(v);
}

double toDouble(const std::string& s, double def = 0) {
  if (s.empty()) return def;
  char* end = nullptr;
  double v = std::strtod(s.c_str(), &end);
  return end == s.c_str() ? def : v;
}

bool attrBool(const std::map<std::string, std::string>& a, const char* key) {
  auto it = a.find(key);
  return it != a.end() && toUpper(it->second) == "YES";
}

std::string attr(const std::map<std::string, std::string>& a, const char* key) {
  auto it = a.find(key);
  return it == a.end() ? "" : it->second;
}

// "n[@o]"
void parseByteRange(const std::string& text, int64_t* length, int64_t* offset) {
  size_t at = text.find('@');
  *length = toInt64(trim(at == std::string::npos ? text : text.substr(0, at)), -1);
  *offset = at == std::string::npos ? -1 : toInt64(trim(text.substr(at + 1)), -1);
}

}  // namespace

std::map<std::string, std::string> HlsPlaylist::parseAttributes(const std::string& list) {
  std::map<std::string, std::string> out;
  size_t i = 0;
  const size_t n = list.size();
  while (i < n) {
    while (i < n && (list[i] == ' ' || list[i] == '\t' || list[i] == ',')) ++i;
    if (i >= n) break;
    size_t eq = list.find('=', i);
    if (eq == std::string::npos) break;
    std::string key = toUpper(trim(list.substr(i, eq - i)));
    i = eq + 1;
    std::string value;
    if (i < n && list[i] == '"') {
      size_t close = list.find('"', i + 1);
      if (close == std::string::npos) close = n;
      value = list.substr(i + 1, close - i - 1);
      i = close < n ? close + 1 : n;
      // skip to the next comma
      while (i < n && list[i] != ',') ++i;
    } else {
      size_t comma = list.find(',', i);
      if (comma == std::string::npos) comma = n;
      value = trim(list.substr(i, comma - i));
      i = comma;
    }
    if (!key.empty()) out[key] = value;
  }
  return out;
}

bool HlsPlaylist::parse(const std::string& textIn, const std::string& baseUrl, HlsPlaylist* out, std::string* error) {
  HlsPlaylist pl;
  pl.baseUrl = baseUrl;
  std::string text = textIn;
  if (text.size() >= 3 && uint8_t(text[0]) == 0xEF && uint8_t(text[1]) == 0xBB && uint8_t(text[2]) == 0xBF)
    text = text.substr(3);
  std::vector<std::string> lines = split(text, '\n', false);
  for (std::string& l : lines) l = trim(l);

  size_t first = 0;
  while (first < lines.size() && lines[first].empty()) ++first;
  if (first >= lines.size() || lines[first].compare(0, 7, "#EXTM3U") != 0) {
    if (error) *error = "not an M3U8 playlist (missing #EXTM3U)";
    return false;
  }

  // media playlist state
  HlsSegment pending;
  bool havePendingInf = false;
  HlsKey currentKey;
  bool encrypted = false;
  std::string mapUri;
  int64_t mapLen = -1, mapOff = -1;
  bool pendingDiscontinuity = false;
  std::string pendingPdt;
  bool pendingGap = false;
  int64_t pendingBitrate = 0;
  int64_t pendingRangeLen = -1, pendingRangeOff = -1;
  // master state
  HlsVariant pendingVariant;
  bool havePendingVariant = false;

  auto resolve = [&baseUrl](const std::string& u) { return baseUrl.empty() ? u : resolveUrl(baseUrl, u); };

  for (size_t li = first + 1; li < lines.size(); ++li) {
    const std::string& line = lines[li];
    if (line.empty()) continue;
    if (line[0] == '#') {
      if (line.compare(0, 4, "#EXT") != 0) continue;  // comment
      TagLine t = splitTag(line);
      const std::string& name = t.name;
      if (name == "EXT-X-VERSION") {
        pl.version = int(toInt64(t.value, 1));
      } else if (name == "EXT-X-INDEPENDENT-SEGMENTS") {
        pl.independentSegments = true;
      } else if (name == "EXT-X-STREAM-INF") {
        auto a = parseAttributes(t.value);
        HlsVariant v;
        v.bandwidth = toInt64(attr(a, "BANDWIDTH"));
        v.averageBandwidth = toInt64(attr(a, "AVERAGE-BANDWIDTH"));
        v.codecs = attr(a, "CODECS");
        std::string res = attr(a, "RESOLUTION");
        size_t x = res.find('x');
        if (x != std::string::npos) {
          v.width = int(toInt64(res.substr(0, x)));
          v.height = int(toInt64(res.substr(x + 1)));
        }
        v.frameRate = toDouble(attr(a, "FRAME-RATE"));
        v.audioGroup = attr(a, "AUDIO");
        v.subtitlesGroup = attr(a, "SUBTITLES");
        v.closedCaptions = attr(a, "CLOSED-CAPTIONS");
        v.videoRange = attr(a, "VIDEO-RANGE");
        v.hdcpLevel = attr(a, "HDCP-LEVEL");
        pendingVariant = v;
        havePendingVariant = true;
        pl.isMaster = true;
      } else if (name == "EXT-X-I-FRAME-STREAM-INF") {
        auto a = parseAttributes(t.value);
        HlsVariant v;
        v.iFrameOnly = true;
        v.bandwidth = toInt64(attr(a, "BANDWIDTH"));
        v.averageBandwidth = toInt64(attr(a, "AVERAGE-BANDWIDTH"));
        v.codecs = attr(a, "CODECS");
        std::string res = attr(a, "RESOLUTION");
        size_t x = res.find('x');
        if (x != std::string::npos) {
          v.width = int(toInt64(res.substr(0, x)));
          v.height = int(toInt64(res.substr(x + 1)));
        }
        v.videoRange = attr(a, "VIDEO-RANGE");
        v.hdcpLevel = attr(a, "HDCP-LEVEL");
        v.uri = resolve(attr(a, "URI"));
        pl.variants.push_back(v);
        pl.isMaster = true;
      } else if (name == "EXT-X-MEDIA") {
        auto a = parseAttributes(t.value);
        HlsRendition r;
        r.type = toUpper(attr(a, "TYPE"));
        r.groupId = attr(a, "GROUP-ID");
        r.name = attr(a, "NAME");
        r.language = attr(a, "LANGUAGE");
        std::string u = attr(a, "URI");
        if (!u.empty()) r.uri = resolve(u);
        r.isDefault = attrBool(a, "DEFAULT");
        r.autoselect = attrBool(a, "AUTOSELECT");
        r.forced = attrBool(a, "FORCED");
        r.characteristics = attr(a, "CHARACTERISTICS");
        r.channels = attr(a, "CHANNELS");
        r.instreamId = attr(a, "INSTREAM-ID");
        pl.renditions.push_back(r);
      } else if (name == "EXT-X-SESSION-DATA") {
        pl.sessionData.push_back(t.value);
      } else if (name == "EXT-X-SESSION-KEY") {
        auto a = parseAttributes(t.value);
        if (toUpper(attr(a, "METHOD")) != "NONE") pl.hasEncryption = true;
      } else if (name == "EXT-X-TARGETDURATION") {
        pl.targetDuration = toDouble(t.value);
      } else if (name == "EXT-X-MEDIA-SEQUENCE") {
        pl.mediaSequence = toInt64(t.value);
      } else if (name == "EXT-X-DISCONTINUITY-SEQUENCE") {
        pl.discontinuitySequence = toInt64(t.value);
      } else if (name == "EXT-X-ENDLIST") {
        pl.endList = true;
      } else if (name == "EXT-X-PLAYLIST-TYPE") {
        pl.playlistType = toUpper(trim(t.value));
      } else if (name == "EXT-X-I-FRAMES-ONLY") {
        pl.iFramesOnly = true;
      } else if (name == "EXTINF") {
        size_t comma = t.value.find(',');
        pending = HlsSegment();
        pending.duration = toDouble(trim(comma == std::string::npos ? t.value : t.value.substr(0, comma)));
        pending.title = comma == std::string::npos ? "" : trim(t.value.substr(comma + 1));
        havePendingInf = true;
      } else if (name == "EXT-X-BYTERANGE") {
        parseByteRange(t.value, &pendingRangeLen, &pendingRangeOff);
      } else if (name == "EXT-X-DISCONTINUITY") {
        pendingDiscontinuity = true;
      } else if (name == "EXT-X-MAP") {
        auto a = parseAttributes(t.value);
        mapUri = resolve(attr(a, "URI"));
        mapLen = mapOff = -1;
        std::string br = attr(a, "BYTERANGE");
        if (!br.empty()) {
          parseByteRange(br, &mapLen, &mapOff);
          if (mapOff < 0) mapOff = 0;
        }
      } else if (name == "EXT-X-KEY") {
        auto a = parseAttributes(t.value);
        HlsKey k;
        k.method = toUpper(attr(a, "METHOD"));
        std::string u = attr(a, "URI");
        k.uri = u.empty() ? "" : resolve(u);
        k.iv = attr(a, "IV");
        k.keyFormat = attr(a, "KEYFORMAT");
        k.keyFormatVersions = attr(a, "KEYFORMATVERSIONS");
        currentKey = k;
        encrypted = !k.method.empty() && k.method != "NONE";
        if (encrypted) pl.hasEncryption = true;
      } else if (name == "EXT-X-PROGRAM-DATE-TIME") {
        pendingPdt = trim(t.value);
      } else if (name == "EXT-X-GAP") {
        pendingGap = true;
      } else if (name == "EXT-X-BITRATE") {
        pendingBitrate = toInt64(t.value);
      } else if (name == "EXT-X-SERVER-CONTROL" || name == "EXT-X-PRELOAD-HINT" || name == "EXT-X-RENDITION-REPORT" ||
                 name == "EXT-X-SKIP") {
        pl.lowLatency = true;
      } else if (name == "EXT-X-PART-INF") {
        pl.lowLatency = true;
        auto a = parseAttributes(t.value);
        pl.partTargetDuration = toDouble(attr(a, "PART-TARGET"));
      } else if (name == "EXT-X-PART") {
        pl.lowLatency = true;
        ++pl.partCount;
      } else if (name == "EXT-X-START" || name == "EXT-X-DEFINE" || name == "EXT-X-DATERANGE" ||
                 name == "EXT-X-ALLOW-CACHE" || name == "EXTM3U") {
        // recognised, no effect on delivery
      } else {
        pl.unknownTags.push_back(name);
      }
      continue;
    }

    // URI line
    if (havePendingVariant) {
      pendingVariant.uri = resolve(line);
      pl.variants.push_back(pendingVariant);
      havePendingVariant = false;
      continue;
    }
    if (havePendingInf) {
      pending.uri = resolve(line);
      pending.discontinuity = pendingDiscontinuity;
      pending.programDateTime = pendingPdt;
      pending.gap = pendingGap;
      pending.bitrate = pendingBitrate;
      pending.byteRangeLength = pendingRangeLen;
      if (pendingRangeLen >= 0) {
        if (pendingRangeOff >= 0) {
          pending.byteRangeOffset = pendingRangeOff;
        } else {
          // continues after the previous sub-range of the same resource
          const HlsSegment* prev = pl.segments.empty() ? nullptr : &pl.segments.back();
          if (prev && prev->uri == pending.uri && prev->byteRangeLength >= 0 && prev->byteRangeOffset >= 0)
            pending.byteRangeOffset = prev->byteRangeOffset + prev->byteRangeLength;
          else
            pending.byteRangeOffset = 0;
        }
      }
      pending.mapUri = mapUri;
      pending.mapByteRangeLength = mapLen;
      pending.mapByteRangeOffset = mapOff;
      pending.encrypted = encrypted;
      pending.key = encrypted ? currentKey : HlsKey();
      pl.segments.push_back(pending);
      havePendingInf = false;
      pendingDiscontinuity = false;
      pendingPdt.clear();
      pendingGap = false;
      pendingBitrate = 0;
      pendingRangeLen = pendingRangeOff = -1;
      continue;
    }
    // stray URI line without EXTINF/STREAM-INF: ignore
  }

  // sequence numbering
  int64_t dseq = pl.discontinuitySequence;
  for (size_t i = 0; i < pl.segments.size(); ++i) {
    HlsSegment& s = pl.segments[i];
    s.mediaSequence = pl.mediaSequence + int64_t(i);
    if (s.discontinuity) ++dseq;
    s.discontinuitySequence = dseq;
  }
  if (!pl.isMaster && pl.segments.empty() && !pl.renditions.empty()) pl.isMaster = true;
  *out = pl;
  return true;
}

double HlsPlaylist::totalDuration() const {
  double d = 0;
  for (const HlsSegment& s : segments) d += s.duration;
  return d;
}

int64_t HlsPlaylist::lastMediaSequence() const { return segments.empty() ? -1 : segments.back().mediaSequence; }

const HlsSegment* HlsPlaylist::findBySequence(int64_t seq) const {
  if (segments.empty()) return nullptr;
  int64_t first = segments.front().mediaSequence;
  if (seq < first || seq > segments.back().mediaSequence) return nullptr;
  size_t idx = size_t(seq - first);
  if (idx < segments.size() && segments[idx].mediaSequence == seq) return &segments[idx];
  for (const HlsSegment& s : segments)
    if (s.mediaSequence == seq) return &s;
  return nullptr;
}

int HlsPlaylist::selectVariant(int64_t maxBandwidth) const {
  int best = -1, lowest = -1;
  for (size_t i = 0; i < variants.size(); ++i) {
    const HlsVariant& v = variants[i];
    if (v.iFrameOnly) continue;
    if (lowest < 0 || v.bandwidth < variants[size_t(lowest)].bandwidth) lowest = int(i);
    if (maxBandwidth > 0 && v.bandwidth > maxBandwidth) continue;
    if (best < 0 || v.bandwidth > variants[size_t(best)].bandwidth) best = int(i);
  }
  return best >= 0 ? best : lowest;
}

}  // namespace net
}  // namespace mats
