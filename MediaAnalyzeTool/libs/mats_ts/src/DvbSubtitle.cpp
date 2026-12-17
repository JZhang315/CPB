#include "mats/ts/DvbSubtitle.h"

#include <algorithm>
#include <array>
#include <map>
#include <mutex>
#include <set>
#include <utility>

#include "TextInternal.h"
#include "mats/core/BitReader.h"
#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"
#include "mats/ts/Descriptor.h"
#include "mats/ts/Pes.h"

namespace mats {
namespace ts {

std::string dvbSubtitleSegmentName(uint8_t t) {
  switch (t) {
    case kDvbSubSegPageComposition: return "page_composition_segment";
    case kDvbSubSegRegionComposition: return "region_composition_segment";
    case kDvbSubSegClutDefinition: return "CLUT_definition_segment";
    case kDvbSubSegObjectData: return "object_data_segment";
    case kDvbSubSegDisplayDefinition: return "display_definition_segment";
    case kDvbSubSegDisparitySignalling: return "disparity_signalling_segment";
    case kDvbSubSegAlternativeClut: return "alternative_CLUT_segment";
    case kDvbSubSegEndOfDisplaySet: return "end_of_display_set_segment";
    case kDvbSubSegStuffing: return "stuffing";
    default: return (t >= 0x40 && t <= 0x7F) ? "reserved" : (t >= 0x81 && t <= 0xEF) ? "private_data" : "reserved";
  }
}

std::string dvbSubtitlePageStateName(int s) {
  switch (s) {
    case 0: return "normal case";
    case 1: return "acquisition point";
    case 2: return "mode change";
    default: return "reserved";
  }
}

std::vector<DvbSubtitlingEntry> parseSubtitlingDescriptor(const uint8_t* b, size_t n) {
  std::vector<DvbSubtitlingEntry> out;
  if (!b) return out;
  for (size_t i = 0; i + 8 <= n; i += 8) {
    DvbSubtitlingEntry e;
    e.language = languageCodeString(b + i);
    e.subtitlingType = b[i + 3];
    e.compositionPageId = rd16(b + i + 4);
    e.ancillaryPageId = rd16(b + i + 6);
    out.push_back(e);
  }
  return out;
}

// ============================================================================================ segment structures

namespace {

struct PcsRegion {
  int id = 0, x = 0, y = 0;
};
struct Pcs {
  int timeout = 0, version = 0, state = 0;
  std::vector<PcsRegion> regions;
};
bool parsePcs(const uint8_t* d, size_t n, Pcs* o) {
  if (n < 2) return false;
  o->timeout = d[0];
  o->version = d[1] >> 4;
  o->state = (d[1] >> 2) & 3;
  o->regions.clear();
  size_t i = 2;
  for (; i + 6 <= n; i += 6) {
    PcsRegion r;
    r.id = d[i];
    r.x = rd16(d + i + 2);
    r.y = rd16(d + i + 4);
    o->regions.push_back(r);
  }
  return i == n;
}

struct RcsObject {
  int id = 0, type = 0, provider = 0, x = 0, y = 0, fg = 0, bg = 0;
};
struct Rcs {
  int id = 0, version = 0;
  bool fill = false;
  int width = 0, height = 0, level = 0, depth = 0, clutId = 0, px8 = 0, px4 = 0, px2 = 0;
  std::vector<RcsObject> objects;
};
int depthBits(int code) { return code == 1 ? 2 : code == 2 ? 4 : code == 3 ? 8 : 0; }
bool parseRcs(const uint8_t* d, size_t n, Rcs* o) {
  if (n < 10) return false;
  o->id = d[0];
  o->version = d[1] >> 4;
  o->fill = (d[1] & 0x08) != 0;
  o->width = rd16(d + 2);
  o->height = rd16(d + 4);
  o->level = depthBits(d[6] >> 5);
  o->depth = depthBits((d[6] >> 2) & 7);
  o->clutId = d[7];
  o->px8 = d[8];
  o->px4 = d[9] >> 4;
  o->px2 = (d[9] >> 2) & 3;
  o->objects.clear();
  size_t i = 10;
  while (i + 6 <= n) {
    RcsObject ob;
    ob.id = rd16(d + i);
    ob.type = d[i + 2] >> 6;
    ob.provider = (d[i + 2] >> 4) & 3;
    ob.x = rd16(d + i + 2) & 0x0FFF;
    ob.y = rd16(d + i + 4) & 0x0FFF;
    i += 6;
    if (ob.type == 1 || ob.type == 2) {
      if (i + 2 > n) return false;
      ob.fg = d[i];
      ob.bg = d[i + 1];
      i += 2;
    }
    o->objects.push_back(ob);
  }
  return i == n && o->depth != 0;
}

struct ClutEntry {
  int id = 0;
  bool b2 = false, b4 = false, b8 = false, full = false;
  int y = 0, cr = 0, cb = 0, t = 0;
};
struct ClutSeg {
  int id = 0, version = 0;
  std::vector<ClutEntry> entries;
};
bool parseClut(const uint8_t* d, size_t n, ClutSeg* o) {
  if (n < 2) return false;
  o->id = d[0];
  o->version = d[1] >> 4;
  o->entries.clear();
  size_t i = 2;
  while (i + 2 <= n) {
    ClutEntry e;
    e.id = d[i];
    e.b2 = (d[i + 1] & 0x80) != 0;
    e.b4 = (d[i + 1] & 0x40) != 0;
    e.b8 = (d[i + 1] & 0x20) != 0;
    e.full = (d[i + 1] & 0x01) != 0;
    i += 2;
    if (e.full) {
      if (i + 4 > n) return false;
      e.y = d[i];
      e.cr = d[i + 1];
      e.cb = d[i + 2];
      e.t = d[i + 3];
      i += 4;
    } else {
      if (i + 2 > n) return false;
      e.y = d[i] & 0xFC;
      e.cr = (((d[i] & 0x03) << 2) | (d[i + 1] >> 6)) << 4;
      e.cb = ((d[i + 1] >> 2) & 0x0F) << 4;
      e.t = (d[i + 1] & 0x03) << 6;
      i += 2;
    }
    o->entries.push_back(e);
  }
  return i == n;
}

struct OdsHeader {
  int id = 0, version = 0, method = 0;
  bool nonModifying = false;
  size_t topLen = 0, bottomLen = 0;
  size_t dataOffset = 0;      // offset of the top field data / character codes
  int numberOfCodes = 0;      // method 1
};
bool parseOdsHeader(const uint8_t* d, size_t n, OdsHeader* o) {
  if (n < 3) return false;
  o->id = rd16(d);
  o->version = d[2] >> 4;
  o->method = (d[2] >> 2) & 3;
  o->nonModifying = (d[2] & 0x02) != 0;
  if (o->method == 0) {
    if (n < 7) return false;
    o->topLen = rd16(d + 3);
    o->bottomLen = rd16(d + 5);
    o->dataOffset = 7;
    return 7 + o->topLen + o->bottomLen <= n;
  }
  if (o->method == 1) {
    if (n < 4) return false;
    o->numberOfCodes = d[3];
    o->dataOffset = 4;
    return 4 + size_t(o->numberOfCodes) * 2 <= n;
  }
  o->dataOffset = 3;
  return true;
}

struct Dds {
  int version = 0;
  bool window = false;
  int width = 720, height = 576, xMin = 0, xMax = 0, yMin = 0, yMax = 0;
};
bool parseDds(const uint8_t* d, size_t n, Dds* o) {
  if (n < 5) return false;
  o->version = d[0] >> 4;
  o->window = (d[0] & 0x08) != 0;
  o->width = rd16(d + 1) + 1;
  o->height = rd16(d + 3) + 1;
  if (o->window) {
    if (n < 13) return false;
    o->xMin = rd16(d + 5);
    o->xMax = rd16(d + 7);
    o->yMin = rd16(d + 9);
    o->yMax = rd16(d + 11);
  }
  return true;
}

uint32_t ycrcbtToRgba(int y, int cr, int cb, int t) {
  if (y == 0) return 0;  // fully transparent
  const double yy = 1.164 * (y - 16), crr = cr - 128.0, cbb = cb - 128.0;
  auto clip = [](double v) { return uint32_t(v < 0 ? 0 : v > 255 ? 255 : int(v + 0.5)); };
  const uint32_t r = clip(yy + 1.596 * crr);
  const uint32_t g = clip(yy - 0.813 * crr - 0.391 * cbb);
  const uint32_t b = clip(yy + 2.018 * cbb);
  const uint32_t a = uint32_t(255 - t);
  return (r << 24) | (g << 16) | (b << 8) | a;
}

uint32_t rgba(int r, int g, int b, int a) { return (uint32_t(r) << 24) | (uint32_t(g) << 16) | (uint32_t(b) << 8) | uint32_t(a); }

struct Clut {
  int version = -1;
  std::array<uint32_t, 4> c2{};
  std::array<uint32_t, 16> c4{};
  std::array<uint32_t, 256> c8{};
};

const Clut& defaultClut() {
  static const Clut c = [] {
    Clut d;
    d.c2[0] = rgba(0, 0, 0, 0);
    d.c2[1] = rgba(255, 255, 255, 255);
    d.c2[2] = rgba(0, 0, 0, 255);
    d.c2[3] = rgba(127, 127, 127, 255);
    d.c4[0] = rgba(0, 0, 0, 0);
    for (int i = 1; i < 16; ++i) {
      const int v = i < 8 ? 255 : 127;
      d.c4[size_t(i)] = rgba((i & 1) ? v : 0, (i & 2) ? v : 0, (i & 4) ? v : 0, 255);
    }
    d.c8[0] = rgba(0, 0, 0, 0);
    for (int i = 1; i < 256; ++i) {
      int r = 0, g = 0, b = 0, a = 255;
      if (i < 8) {
        r = (i & 1) ? 255 : 0;
        g = (i & 2) ? 255 : 0;
        b = (i & 4) ? 255 : 0;
        a = 63;
      } else {
        switch (i & 0x88) {
          case 0x00:
            r = ((i & 1) ? 85 : 0) + ((i & 0x10) ? 170 : 0);
            g = ((i & 2) ? 85 : 0) + ((i & 0x20) ? 170 : 0);
            b = ((i & 4) ? 85 : 0) + ((i & 0x40) ? 170 : 0);
            a = 255;
            break;
          case 0x08:
            r = ((i & 1) ? 85 : 0) + ((i & 0x10) ? 170 : 0);
            g = ((i & 2) ? 85 : 0) + ((i & 0x20) ? 170 : 0);
            b = ((i & 4) ? 85 : 0) + ((i & 0x40) ? 170 : 0);
            a = 127;
            break;
          case 0x80:
            r = 127 + ((i & 1) ? 43 : 0) + ((i & 0x10) ? 85 : 0);
            g = 127 + ((i & 2) ? 43 : 0) + ((i & 0x20) ? 85 : 0);
            b = 127 + ((i & 4) ? 43 : 0) + ((i & 0x40) ? 85 : 0);
            a = 255;
            break;
          default:  // 0x88
            r = ((i & 1) ? 43 : 0) + ((i & 0x10) ? 85 : 0);
            g = ((i & 2) ? 43 : 0) + ((i & 0x20) ? 85 : 0);
            b = ((i & 4) ? 43 : 0) + ((i & 0x40) ? 85 : 0);
            a = 255;
            break;
        }
      }
      d.c8[size_t(i)] = rgba(r, g, b, a);
    }
    return d;
  }();
  return c;
}

// --------------------------------------------------------------------------------------- pixel data decoding
constexpr int kMaxDim = 4096;

struct ObjectStore {
  int version = -1;
  int method = 0;
  bool nonModifying = false;
  std::vector<std::vector<int16_t>> lines;  // (srcBits << 8) | code, -1 = not written
  std::string text;
  std::array<uint8_t, 4> map24{{0x0, 0x7, 0x8, 0xF}};
  std::array<uint8_t, 4> map28{{0x00, 0x77, 0x88, 0xFF}};
  std::array<uint8_t, 16> map48{{0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF}};
};

class PixelWriter {
 public:
  PixelWriter(ObjectStore& o, int line) : o_(o), line_(line) {}
  bool put(int bits, int code, int run) {
    if (run <= 0) return true;
    if (line_ >= kMaxDim || x_ + run > kMaxDim) return false;
    if (int(o_.lines.size()) <= line_) o_.lines.resize(size_t(line_ + 1));
    auto& l = o_.lines[size_t(line_)];
    if (int(l.size()) < x_ + run) l.resize(size_t(x_ + run), int16_t(-1));
    const bool skip = o_.nonModifying && code == 1;
    const int16_t v = skip ? int16_t(-1) : int16_t((bits << 8) | code);
    for (int k = 0; k < run; ++k) l[size_t(x_ + k)] = v;
    x_ += run;
    return true;
  }
  void newLine() {
    line_ += 2;
    x_ = 0;
  }

 private:
  ObjectStore& o_;
  int line_;
  int x_ = 0;
};

bool decode2bit(BitReader& br, PixelWriter& w) {
  for (;;) {
    if (br.bitsLeft() < 2) return false;
    const int code = int(br.u(2));
    if (code) {
      if (!w.put(2, code, 1)) return false;
      continue;
    }
    if (br.flag()) {
      const int run = int(br.u(3)) + 3;
      if (!w.put(2, int(br.u(2)), run)) return false;
    } else if (br.flag()) {
      if (!w.put(2, 0, 1)) return false;
    } else {
      const int sw3 = int(br.u(2));
      if (sw3 == 0) break;  // end of string
      if (sw3 == 1) {
        if (!w.put(2, 0, 2)) return false;
      } else if (sw3 == 2) {
        const int run = int(br.u(4)) + 12;
        if (!w.put(2, int(br.u(2)), run)) return false;
      } else {
        const int run = int(br.u(8)) + 29;
        if (!w.put(2, int(br.u(2)), run)) return false;
      }
    }
    if (br.overrun()) return false;
  }
  return !br.overrun();
}

bool decode4bit(BitReader& br, PixelWriter& w) {
  for (;;) {
    if (br.bitsLeft() < 4) return false;
    const int code = int(br.u(4));
    if (code) {
      if (!w.put(4, code, 1)) return false;
      continue;
    }
    if (!br.flag()) {
      const int run = int(br.u(3));
      if (run == 0) break;  // end of string
      if (!w.put(4, 0, run + 2)) return false;
    } else if (!br.flag()) {
      const int run = int(br.u(2)) + 4;
      if (!w.put(4, int(br.u(4)), run)) return false;
    } else {
      const int sw3 = int(br.u(2));
      if (sw3 == 0) {
        if (!w.put(4, 0, 1)) return false;
      } else if (sw3 == 1) {
        if (!w.put(4, 0, 2)) return false;
      } else if (sw3 == 2) {
        const int run = int(br.u(4)) + 9;
        if (!w.put(4, int(br.u(4)), run)) return false;
      } else {
        const int run = int(br.u(8)) + 25;
        if (!w.put(4, int(br.u(4)), run)) return false;
      }
    }
    if (br.overrun()) return false;
  }
  return !br.overrun();
}

bool decode8bit(BitReader& br, PixelWriter& w) {
  for (;;) {
    if (br.bitsLeft() < 8) return false;
    const int code = int(br.u(8));
    if (code) {
      if (!w.put(8, code, 1)) return false;
      continue;
    }
    if (!br.flag()) {
      const int run = int(br.u(7));
      if (run == 0) break;
      if (!w.put(8, 0, run)) return false;
    } else {
      const int run = int(br.u(7));
      if (!w.put(8, int(br.u(8)), run)) return false;
    }
    if (br.overrun()) return false;
  }
  return !br.overrun();
}

// Decodes one field's pixel-data sub-blocks. Returns false on malformed data.
bool decodeField(const uint8_t* d, size_t n, ObjectStore& o, int firstLine) {
  PixelWriter w(o, firstLine);
  size_t i = 0;
  while (i < n) {
    const uint8_t type = d[i++];
    switch (type) {
      case 0x10:
      case 0x11:
      case 0x12: {
        BitReader br(d + i, n - i);
        const bool ok = type == 0x10 ? decode2bit(br, w) : type == 0x11 ? decode4bit(br, w) : decode8bit(br, w);
        if (!ok) return false;
        i += (br.bitPos() + 7) / 8;
        break;
      }
      case 0x20:
        if (i + 2 > n) return false;
        o.map24 = {{uint8_t(d[i] >> 4), uint8_t(d[i] & 0xF), uint8_t(d[i + 1] >> 4), uint8_t(d[i + 1] & 0xF)}};
        i += 2;
        break;
      case 0x21:
        if (i + 4 > n) return false;
        for (size_t k = 0; k < 4; ++k) o.map28[k] = d[i + k];
        i += 4;
        break;
      case 0x22:
        if (i + 16 > n) return false;
        for (size_t k = 0; k < 16; ++k) o.map48[k] = d[i + k];
        i += 16;
        break;
      case 0xF0:
        w.newLine();
        break;
      default:
        return false;
    }
  }
  return true;
}

int mapPixel(const ObjectStore& o, int16_t v, int regionBits) {
  const int src = v >> 8, code = v & 0xFF;
  if (src == regionBits) return code;
  if (src == 2 && regionBits == 4) return o.map24[size_t(code & 3)];
  if (src == 2 && regionBits == 8) return o.map28[size_t(code & 3)];
  if (src == 4 && regionBits == 8) return o.map48[size_t(code & 15)];
  // higher depth object in a lower depth region: keep the most significant bits (approximation)
  return code >> (src - regionBits);
}

struct RegionState {
  Rcs rcs;
  int version = -1;
  std::vector<uint8_t> pixels;
};

enum ThrottleSlot { kSlotSyntax = 0, kSlotPixel = 1, kSlotDataId = 2 };

Json pcsJson(const Pcs& p) {
  Json f = Json::object();
  f["page_time_out"] = p.timeout;
  f["page_version_number"] = p.version;
  f["page_state"] = p.state;
  f["page_state_name"] = dvbSubtitlePageStateName(p.state);
  Json arr = Json::array();
  for (auto& r : p.regions) {
    Json e = Json::object();
    e["region_id"] = r.id;
    e["region_horizontal_address"] = r.x;
    e["region_vertical_address"] = r.y;
    arr.push_back(e);
  }
  f["regions"] = arr;
  return f;
}

Json rcsJson(const Rcs& r) {
  Json f = Json::object();
  f["region_id"] = r.id;
  f["region_version_number"] = r.version;
  f["region_fill_flag"] = r.fill;
  f["region_width"] = r.width;
  f["region_height"] = r.height;
  f["region_level_of_compatibility"] = strf("%d-bit", r.level);
  f["region_depth"] = strf("%d-bit", r.depth);
  f["CLUT_id"] = r.clutId;
  f["region_8-bit_pixel_code"] = r.px8;
  f["region_4-bit_pixel_code"] = r.px4;
  f["region_2-bit_pixel_code"] = r.px2;
  Json arr = Json::array();
  for (auto& o : r.objects) {
    Json e = Json::object();
    e["object_id"] = o.id;
    e["object_type"] = o.type;
    e["object_type_name"] = o.type == 0 ? "basic object, bitmap" : o.type == 1 ? "basic object, character" : o.type == 2 ? "composite object, string of characters" : "reserved";
    e["object_provider_flag"] = o.provider;
    e["object_horizontal_position"] = o.x;
    e["object_vertical_position"] = o.y;
    if (o.type == 1 || o.type == 2) {
      e["foreground_pixel_code"] = o.fg;
      e["background_pixel_code"] = o.bg;
    }
    arr.push_back(e);
  }
  f["objects"] = arr;
  return f;
}

}  // namespace

Status parseDvbSubtitleSegments(const uint8_t* d, size_t n, std::vector<DvbSubtitleSegmentInfo>* out) {
  if (!out) return Status::Error("null output");
  out->clear();
  if (!d || n < 2) return Status::Error("subtitle PES payload too short");
  if (d[0] != 0x20) return Status::Error(strf("data_identifier 0x%02X (expected 0x20)", d[0]));
  size_t i = 2;
  while (i < n) {
    if (d[i] == 0xFF) break;  // end_of_PES_data_field_marker
    if (d[i] != 0x0F) return Status::Error(strf("bad segment sync byte 0x%02X at offset %zu", d[i], i));
    if (i + 6 > n) return Status::Error("truncated segment header");
    DvbSubtitleSegmentInfo s;
    s.offset = i;
    s.type = d[i + 1];
    s.pageId = rd16(d + i + 2);
    s.length = rd16(d + i + 4);
    const uint8_t* p = d + i + 6;
    size_t len = s.length;
    if (i + 6 + len > n) {
      s.valid = false;
      len = n - i - 6;
    }
    Json f = Json::object();
    f["segment_type"] = strf("0x%02X", s.type);
    f["segment_name"] = dvbSubtitleSegmentName(s.type);
    f["page_id"] = int(s.pageId);
    f["segment_length"] = int(s.length);
    switch (s.type) {
      case kDvbSubSegPageComposition: {
        Pcs pcs;
        s.valid = parsePcs(p, len, &pcs) && s.valid;
        f["page_composition"] = pcsJson(pcs);
        break;
      }
      case kDvbSubSegRegionComposition: {
        Rcs r;
        s.valid = parseRcs(p, len, &r) && s.valid;
        f["region_composition"] = rcsJson(r);
        break;
      }
      case kDvbSubSegClutDefinition: {
        ClutSeg c;
        s.valid = parseClut(p, len, &c) && s.valid;
        Json cj = Json::object();
        cj["CLUT_id"] = c.id;
        cj["CLUT_version_number"] = c.version;
        Json arr = Json::array();
        for (auto& e : c.entries) {
          Json ej = Json::object();
          ej["CLUT_entry_id"] = e.id;
          std::string tables;
          if (e.b2) tables += "2";
          if (e.b4) tables += tables.empty() ? "4" : "/4";
          if (e.b8) tables += tables.empty() ? "8" : "/8";
          ej["tables"] = tables;
          ej["full_range_flag"] = e.full;
          ej["Y"] = e.y;
          ej["Cr"] = e.cr;
          ej["Cb"] = e.cb;
          ej["T"] = e.t;
          arr.push_back(ej);
        }
        cj["entries"] = arr;
        f["CLUT_definition"] = cj;
        break;
      }
      case kDvbSubSegObjectData: {
        OdsHeader h;
        s.valid = parseOdsHeader(p, len, &h) && s.valid;
        Json oj = Json::object();
        oj["object_id"] = h.id;
        oj["object_version_number"] = h.version;
        oj["object_coding_method"] = h.method;
        oj["object_coding_method_name"] = h.method == 0 ? "coding of pixels" : h.method == 1 ? "coded as a string of characters" : h.method == 2 ? "progressive coding of pixels" : "reserved";
        oj["non_modifying_colour_flag"] = h.nonModifying;
        if (h.method == 0) {
          oj["top_field_data_block_length"] = int(h.topLen);
          oj["bottom_field_data_block_length"] = int(h.bottomLen);
        } else if (h.method == 1) {
          oj["number_of_codes"] = h.numberOfCodes;
        }
        f["object_data"] = oj;
        break;
      }
      case kDvbSubSegDisplayDefinition: {
        Dds dd;
        s.valid = parseDds(p, len, &dd) && s.valid;
        Json dj = Json::object();
        dj["dds_version_number"] = dd.version;
        dj["display_window_flag"] = dd.window;
        dj["display_width"] = dd.width;
        dj["display_height"] = dd.height;
        if (dd.window) {
          dj["display_window_horizontal_position_minimum"] = dd.xMin;
          dj["display_window_horizontal_position_maximum"] = dd.xMax;
          dj["display_window_vertical_position_minimum"] = dd.yMin;
          dj["display_window_vertical_position_maximum"] = dd.yMax;
        }
        f["display_definition"] = dj;
        break;
      }
      default:
        if (len) f["data"] = toHex(p, std::min<size_t>(len, 64));
        break;
    }
    s.fields = f;
    out->push_back(std::move(s));
    i += 6 + size_t(rd16(d + i + 4));
  }
  return Status::Ok();
}

bool DvbSubtitleRegion::hasVisiblePixels() const {
  if (!texts.empty()) return true;
  for (size_t i = 3; i < rgba.size(); i += 4)
    if (rgba[i] != 0) return true;
  if (rgba.empty()) {
    for (uint8_t v : indices)
      if (v != 0) return true;
  }
  return false;
}

bool DvbSubtitlePage::empty() const {
  for (auto& r : regions)
    if (r.hasVisiblePixels()) return false;
  return true;
}

Json DvbSubtitlePage::toJson(bool withPixels) const {
  Json j = Json::object();
  j["page_id"] = int(pageId);
  j["page_version"] = version;
  j["page_state"] = dvbSubtitlePageStateName(pageState);
  j["page_time_out"] = timeoutSec;
  if (pts != kInvalidTimestamp) j["pts"] = pts;
  j["display_set"] = displaySetIndex;
  j["epoch"] = epoch;
  j["display_width"] = displayWidth;
  j["display_height"] = displayHeight;
  if (hasDisplayWindow) {
    j["window"] = Json::array({windowXMin, windowYMin, windowXMax, windowYMax});
  }
  j["empty"] = empty();
  Json arr = Json::array();
  for (auto& r : regions) {
    Json e = Json::object();
    e["region_id"] = r.id;
    e["x"] = r.x;
    e["y"] = r.y;
    e["width"] = r.width;
    e["height"] = r.height;
    e["depth"] = r.depth;
    e["clut_id"] = r.clutId;
    e["version"] = r.version;
    e["objects"] = r.objectCount;
    e["visible"] = r.hasVisiblePixels();
    if (!r.texts.empty()) {
      Json t = Json::array();
      for (auto& s : r.texts) t.push_back(s);
      e["texts"] = t;
    }
    if (withPixels) e["indices_hex"] = toHex(r.indices.data(), r.indices.size());
    arr.push_back(e);
  }
  j["regions"] = arr;
  return j;
}

Json DvbSubtitleStats::toJson() const {
  Json j = Json::object();
  j["pes_packets"] = pesPackets;
  j["invalid_data_identifier"] = invalidDataIdentifier;
  j["segments"] = segments;
  Json s = Json::object();
  s["page_composition"] = pageCompositions;
  s["region_composition"] = regionCompositions;
  s["CLUT_definition"] = clutDefinitions;
  s["object_data"] = objectData;
  s["display_definition"] = displayDefinitions;
  s["end_of_display_set"] = endOfDisplaySets;
  s["disparity_signalling"] = disparitySignalling;
  s["alternative_CLUT"] = alternativeCluts;
  s["stuffing"] = stuffing;
  s["unknown"] = unknownSegments;
  j["segment_types"] = s;
  j["other_page_segments"] = otherPageSegments;
  j["syntax_errors"] = syntaxErrors;
  j["pixel_decode_errors"] = pixelDecodeErrors;
  j["missing_objects"] = missingObjects;
  j["display_sets"] = displaySets;
  j["epochs"] = epochs;
  j["mode_changes"] = modeChanges;
  j["acquisition_points"] = acquisitionPoints;
  j["normal_cases"] = normalCases;
  j["ignored_before_acquisition"] = ignoredBeforeAcquisition;
  j["acquired"] = acquired;
  j["composition_page_id"] = compositionPageId;
  Json ids = Json::array();
  for (uint16_t p : pageIds) ids.push_back(int(p));
  j["page_ids"] = ids;
  return j;
}

// ===================================================================================================== decoder

struct DvbSubtitleDecoder::Impl {
  mutable std::mutex mtx;
  Options opt;
  PageCallback cb;
  EventEmitter em;
  int pid = -1;
  detail::EventThrottle throttle;
  DvbSubtitleStats st;
  std::set<uint16_t> pageIds;
  int lockedPage = -1;
  // epoch state
  std::map<int, RegionState> regions;
  std::map<int, Clut> cluts;
  std::map<int, ObjectStore> objects;
  Pcs pcs;
  bool inDisplaySet = false;  // a page composition was accepted and the display set not emitted yet
  bool havePcs = false;
  Dds dds;
  bool haveDds = false;
  uint64_t epoch = 0;
  DvbSubtitlePage current;
  std::vector<DvbSubtitlePage> pending;
  int64_t curPts = kInvalidTimestamp, curWall = 0, setPts = kInvalidTimestamp;

  void resetState() {
    st = DvbSubtitleStats();
    pageIds.clear();
    lockedPage = opt.compositionPageId;
    clearEpoch();
    havePcs = false;
    inDisplaySet = false;
    haveDds = false;
    dds = Dds();
    epoch = 0;
    current = DvbSubtitlePage();
    pending.clear();
    throttle.reset();
  }

  void clearEpoch() {
    regions.clear();
    cluts.clear();
    objects.clear();
  }

  void emitEvent(int slot, Severity sev, const std::string& code, const std::string& msg) {
    if (!em.sink()) return;
    const int64_t sup = slot < 0 ? 0 : throttle.check(slot, curWall);
    if (sup < 0) return;
    Json d = Json::object();
    if (sup > 0) d["suppressed_since_last"] = sup;
    em.emit(sev, code, msg, pid, kInvalidTimestamp, d);
  }

  void syntaxError(const std::string& msg) {
    ++st.syntaxErrors;
    emitEvent(kSlotSyntax, Severity::Warning, "dvbsub_syntax_error", msg);
  }

  Status feed(const uint8_t* d, size_t n) {
    ++st.pesPackets;
    if (!d || n < 2) {
      syntaxError("subtitle PES payload too short");
      return Status::Error("subtitle PES payload too short");
    }
    if (d[0] != 0x20) {
      ++st.invalidDataIdentifier;
      emitEvent(kSlotDataId, Severity::Warning, "dvbsub_invalid_data_identifier", strf("DVB subtitle PES with data_identifier 0x%02X", d[0]));
      return Status::Error(strf("invalid subtitle data_identifier 0x%02X", d[0]));
    }
    Status result;
    size_t i = 2;
    while (i < n) {
      if (d[i] == 0xFF) break;  // end_of_PES_data_field_marker
      if (d[i] != 0x0F) {
        syntaxError(strf("bad subtitle segment sync byte 0x%02X", d[i]));
        result = Status::Error("bad segment sync byte");
        break;
      }
      if (i + 6 > n) {
        syntaxError("truncated subtitle segment header");
        result = Status::Error("truncated segment header");
        break;
      }
      const uint8_t type = d[i + 1];
      const uint16_t pageId = rd16(d + i + 2);
      const size_t len = rd16(d + i + 4);
      if (i + 6 + len > n) {
        syntaxError(strf("subtitle segment 0x%02X runs past the PES end", type));
        result = Status::Error("truncated segment");
        break;
      }
      onSegment(type, pageId, d + i + 6, len);
      i += 6 + len;
    }
    if (opt.emitOnPesEnd && inDisplaySet) emitDisplaySet();
    return result;
  }

  void onSegment(uint8_t type, uint16_t pageId, const uint8_t* p, size_t len) {
    ++st.segments;
    if (type == kDvbSubSegStuffing) {
      ++st.stuffing;
      return;
    }
    if (pageIds.insert(pageId).second) st.pageIds.assign(pageIds.begin(), pageIds.end());
    // lock onto the first page carrying a display definition (sent first in a display set) or page composition
    if (lockedPage < 0 && (type == kDvbSubSegPageComposition || type == kDvbSubSegDisplayDefinition)) lockedPage = pageId;
    st.compositionPageId = lockedPage;
    const bool isComposition = int(pageId) == lockedPage;
    const bool isAncillary = opt.ancillaryPageId >= 0 && int(pageId) == opt.ancillaryPageId;
    if (!isComposition && !isAncillary) {
      ++st.otherPageSegments;
      return;
    }
    switch (type) {
      case kDvbSubSegPageComposition: {
        ++st.pageCompositions;
        if (!isComposition) return;
        onPcs(p, len);
        break;
      }
      case kDvbSubSegRegionComposition:
        ++st.regionCompositions;
        if (inDisplaySet && isComposition) onRcs(p, len);
        break;
      case kDvbSubSegClutDefinition:
        ++st.clutDefinitions;
        if (inDisplaySet) onClut(p, len);
        break;
      case kDvbSubSegObjectData:
        ++st.objectData;
        if (inDisplaySet) onObject(p, len);
        break;
      case kDvbSubSegDisplayDefinition: {
        ++st.displayDefinitions;
        Dds dd;
        if (parseDds(p, len, &dd)) {
          dds = dd;
          haveDds = true;
        } else {
          syntaxError("malformed display_definition_segment");
        }
        break;
      }
      case kDvbSubSegEndOfDisplaySet:
        ++st.endOfDisplaySets;
        if (inDisplaySet && isComposition) emitDisplaySet();
        break;
      case kDvbSubSegDisparitySignalling: ++st.disparitySignalling; break;
      case kDvbSubSegAlternativeClut: ++st.alternativeCluts; break;
      default: ++st.unknownSegments; break;
    }
  }

  void onPcs(const uint8_t* p, size_t len) {
    if (inDisplaySet) emitDisplaySet();  // previous display set without end_of_display_set
    Pcs np;
    if (!parsePcs(p, len, &np)) {
      syntaxError("malformed page_composition_segment");
      if (np.regions.empty() && len < 2) return;
    }
    if (np.state == 2) {
      ++st.modeChanges;
      startEpoch("mode change");
    } else if (np.state == 1) {
      ++st.acquisitionPoints;
      if (!st.acquired) startEpoch("acquisition point");
    } else {
      ++st.normalCases;
      if (!st.acquired) {
        ++st.ignoredBeforeAcquisition;
        return;
      }
    }
    pcs = np;
    havePcs = true;
    inDisplaySet = true;
    setPts = curPts;
  }

  void startEpoch(const char* why) {
    clearEpoch();
    st.acquired = true;
    ++st.epochs;
    ++epoch;
    Json d = Json::object();
    if (em.sink()) {
      d["reason"] = why;
      em.emit(Severity::Info, "dvbsub_epoch_start", strf("DVB subtitle epoch %llu started (%s)", static_cast<unsigned long long>(epoch), why), pid,
              kInvalidTimestamp, d);
    }
  }

  void onRcs(const uint8_t* p, size_t len) {
    Rcs r;
    if (!parseRcs(p, len, &r)) {
      syntaxError("malformed region_composition_segment");
      if (r.depth == 0) return;
    }
    if (r.width <= 0 || r.height <= 0 || r.width > kMaxDim || r.height > kMaxDim || size_t(r.width) * size_t(r.height) > size_t(3840 * 2160)) {
      syntaxError(strf("region %d with invalid size %dx%d", r.id, r.width, r.height));
      return;
    }
    RegionState& rs = regions[r.id];
    const bool realloc = rs.pixels.size() != size_t(r.width) * size_t(r.height) || rs.rcs.width != r.width || rs.rcs.depth != r.depth;
    if (realloc) rs.pixels.assign(size_t(r.width) * size_t(r.height), 0);
    if (r.fill || realloc) {
      const int bg = r.depth == 2 ? r.px2 : r.depth == 4 ? r.px4 : r.px8;
      std::fill(rs.pixels.begin(), rs.pixels.end(), uint8_t(r.fill ? bg : 0));
    }
    rs.rcs = r;
    rs.version = r.version;
  }

  void onClut(const uint8_t* p, size_t len) {
    ClutSeg c;
    if (!parseClut(p, len, &c)) syntaxError("malformed CLUT_definition_segment");
    auto it = cluts.find(c.id);
    if (it == cluts.end()) it = cluts.emplace(c.id, defaultClut()).first;
    Clut& cl = it->second;
    cl.version = c.version;
    for (auto& e : c.entries) {
      const uint32_t v = ycrcbtToRgba(e.y, e.cr, e.cb, e.t);
      if (e.b2 && e.id < 4) cl.c2[size_t(e.id)] = v;
      if (e.b4 && e.id < 16) cl.c4[size_t(e.id)] = v;
      if (e.b8) cl.c8[size_t(e.id)] = v;
    }
  }

  void onObject(const uint8_t* p, size_t len) {
    OdsHeader h;
    if (!parseOdsHeader(p, len, &h)) {
      syntaxError("malformed object_data_segment");
      return;
    }
    ObjectStore& o = objects[h.id];
    o.version = h.version;
    o.method = h.method;
    o.nonModifying = h.nonModifying;
    o.lines.clear();
    o.text.clear();
    if (h.method == 0) {
      const uint8_t* top = p + h.dataOffset;
      const uint8_t* bottom = top + h.topLen;
      bool ok = decodeField(top, h.topLen, o, 0);
      if (h.bottomLen > 0) ok = decodeField(bottom, h.bottomLen, o, 1) && ok;
      else ok = decodeField(top, h.topLen, o, 1) && ok;  // bottom field repeats the top field
      if (!ok) {
        ++st.pixelDecodeErrors;
        emitEvent(kSlotPixel, Severity::Warning, "dvbsub_pixel_error", strf("DVB subtitle object %d: malformed pixel data", h.id));
      }
    } else if (h.method == 1) {
      for (int k = 0; k < h.numberOfCodes; ++k) detail::appendUtf8Cp(o.text, rd16(p + h.dataOffset + size_t(k) * 2));
    }
  }

  void emitDisplaySet() {
    inDisplaySet = false;
    DvbSubtitlePage page;
    page.valid = true;
    page.pageId = uint16_t(lockedPage < 0 ? 0 : lockedPage);
    page.version = pcs.version;
    page.pageState = pcs.state;
    page.timeoutSec = pcs.timeout;
    page.pts = setPts;
    page.wallNs = curWall;
    page.epoch = epoch;
    page.displaySetIndex = ++st.displaySets;
    if (haveDds) {
      page.displayWidth = dds.width;
      page.displayHeight = dds.height;
      page.hasDisplayWindow = dds.window;
      page.windowXMin = dds.xMin;
      page.windowXMax = dds.xMax;
      page.windowYMin = dds.yMin;
      page.windowYMax = dds.yMax;
    }
    for (const PcsRegion& pr : pcs.regions) {
      auto it = regions.find(pr.id);
      if (it == regions.end()) continue;
      RegionState& rs = it->second;
      DvbSubtitleRegion out;
      out.id = pr.id;
      out.x = pr.x;
      out.y = pr.y;
      out.width = rs.rcs.width;
      out.height = rs.rcs.height;
      out.depth = rs.rcs.depth;
      out.clutId = rs.rcs.clutId;
      out.version = rs.version;
      out.compatibilityLevel = rs.rcs.level;
      out.objectCount = int(rs.rcs.objects.size());
      for (const RcsObject& ref : rs.rcs.objects) {
        auto oit = objects.find(ref.id);
        if (oit == objects.end()) {
          ++st.missingObjects;
          continue;
        }
        const ObjectStore& o = oit->second;
        if (o.method == 1) {
          if (!o.text.empty()) out.texts.push_back(o.text);
          continue;
        }
        for (size_t ly = 0; ly < o.lines.size(); ++ly) {
          const int y = ref.y + int(ly);
          if (y >= rs.rcs.height) break;
          const auto& line = o.lines[ly];
          for (size_t lx = 0; lx < line.size(); ++lx) {
            const int x = ref.x + int(lx);
            if (x >= rs.rcs.width) break;
            if (line[lx] < 0) continue;
            rs.pixels[size_t(y) * size_t(rs.rcs.width) + size_t(x)] = uint8_t(mapPixel(o, line[lx], rs.rcs.depth));
          }
        }
      }
      out.indices = rs.pixels;
      if (opt.renderRgba) {
        auto cit = cluts.find(rs.rcs.clutId);
        const Clut& cl = cit != cluts.end() ? cit->second : defaultClut();
        out.rgba.resize(out.indices.size() * 4);
        for (size_t k = 0; k < out.indices.size(); ++k) {
          const uint8_t idx = out.indices[k];
          const uint32_t c = rs.rcs.depth == 2 ? cl.c2[idx & 3] : rs.rcs.depth == 4 ? cl.c4[idx & 15] : cl.c8[idx];
          out.rgba[k * 4 + 0] = uint8_t(c >> 24);
          out.rgba[k * 4 + 1] = uint8_t(c >> 16);
          out.rgba[k * 4 + 2] = uint8_t(c >> 8);
          out.rgba[k * 4 + 3] = uint8_t(c);
        }
      }
      page.regions.push_back(std::move(out));
    }
    current = page;
    pending.push_back(std::move(page));
  }
};

DvbSubtitleDecoder::DvbSubtitleDecoder(const Options& options) : impl_(new Impl()) {
  impl_->opt = options;
  impl_->resetState();
}
DvbSubtitleDecoder::~DvbSubtitleDecoder() = default;

void DvbSubtitleDecoder::setOptions(const Options& options) {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  impl_->opt = options;
  impl_->resetState();
}

DvbSubtitleDecoder::Options DvbSubtitleDecoder::options() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  return impl_->opt;
}

void DvbSubtitleDecoder::setPageCallback(PageCallback cb) {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  impl_->cb = std::move(cb);
}

void DvbSubtitleDecoder::setEventSink(EventSink* sink, const std::string& source, int pid) {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  impl_->em = EventEmitter(sink, source, "Subtitle");
  impl_->pid = pid;
}

Status DvbSubtitleDecoder::feedPes(const uint8_t* payload, size_t size, int64_t pts, int64_t wallNs) {
  std::vector<DvbSubtitlePage> done;
  PageCallback cb;
  Status s;
  {
    std::lock_guard<std::mutex> lock(impl_->mtx);
    impl_->curPts = pts;
    impl_->curWall = wallNs;
    s = impl_->feed(payload, size);
    done.swap(impl_->pending);
    cb = impl_->cb;
  }
  if (cb)
    for (const auto& p : done) cb(p);
  return s;
}

Status DvbSubtitleDecoder::feedPes(const PesPacket& pkt) {
  return feedPes(pkt.payload.data(), pkt.payload.size(), pkt.pts, pkt.arrivalWallNs ? pkt.arrivalWallNs : nowWallNs());
}

void DvbSubtitleDecoder::reset() {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  impl_->resetState();
}

bool DvbSubtitleDecoder::currentPage(DvbSubtitlePage* out) const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  if (!impl_->current.valid) return false;
  if (out) *out = impl_->current;
  return true;
}

DvbSubtitleStats DvbSubtitleDecoder::stats() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  return impl_->st;
}

Json DvbSubtitleDecoder::toJson() const {
  Json j = Json::object();
  j["stats"] = stats().toJson();
  DvbSubtitlePage p;
  if (currentPage(&p)) j["current_page"] = p.toJson(false);
  return j;
}

}  // namespace ts
}  // namespace mats
