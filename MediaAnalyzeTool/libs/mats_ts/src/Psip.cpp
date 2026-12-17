#include "mats/ts/Psip.h"

#include <ctime>

#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/ts/Descriptor.h"
#include "mats/ts/Tables.h"

namespace mats {
namespace ts {

namespace {
std::string hex8(unsigned v) { return strf("0x%02X", v & 0xFF); }
std::string hex16(unsigned v) { return strf("0x%04X", v & 0xFFFF); }

void appendUtf8(std::string& out, uint32_t cp) {
  if (cp < 0x80) out.push_back(char(cp));
  else if (cp < 0x800) {
    out.push_back(char(0xC0 | (cp >> 6)));
    out.push_back(char(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(char(0xE0 | (cp >> 12)));
    out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(char(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(char(0xF0 | (cp >> 18)));
    out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(char(0x80 | (cp & 0x3F)));
  }
}

std::string utf16ToUtf8(const uint8_t* p, size_t n) {
  std::string s;
  for (size_t i = 0; i + 1 < n; i += 2) {
    uint32_t cp = (uint32_t(p[i]) << 8) | p[i + 1];
    if (cp == 0) break;
    if (cp >= 0xD800 && cp <= 0xDBFF && i + 3 < n) {
      uint32_t lo = (uint32_t(p[i + 2]) << 8) | p[i + 3];
      cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
      i += 2;
    }
    appendUtf8(s, cp);
  }
  return s;
}

Json descJson(const std::vector<uint8_t>& raw) {
  DescriptorContext ctx;
  ctx.table = TableContext::Atsc;
  return descriptorsToJson(raw.data(), raw.size(), ctx);
}
}  // namespace

std::string atscMultipleString(const uint8_t* d, size_t n, size_t* consumed, Json* detail) {
  std::string first;
  if (detail) *detail = Json::array();
  if (!d || n < 1) {
    if (consumed) *consumed = 0;
    return first;
  }
  int numStrings = d[0];
  size_t i = 1;
  for (int s = 0; s < numStrings && i + 4 <= n; ++s) {
    std::string lang(reinterpret_cast<const char*>(d + i), 3);
    int numSeg = d[i + 3];
    i += 4;
    std::string text;
    for (int g = 0; g < numSeg && i + 3 <= n; ++g) {
      uint8_t comp = d[i], mode = d[i + 1];
      size_t nb = d[i + 2];
      i += 3;
      if (i + nb > n) {
        nb = n - i;
      }
      if (comp != 0) {
        text += "<compressed>";
      } else if (mode == 0x00) {
        for (size_t k = 0; k < nb; ++k) appendUtf8(text, d[i + k]);
      } else if (mode == 0x3F) {
        text += utf16ToUtf8(d + i, nb);
      } else if (mode <= 0x33) {
        for (size_t k = 0; k < nb; ++k) appendUtf8(text, (uint32_t(mode) << 8) | d[i + k]);
      } else if (mode == 0x3E) {
        text += "<SCSU>";
      } else {
        text += "<mode " + hex8(mode) + ">";
      }
      i += nb;
    }
    if (s == 0) first = text;
    if (detail) {
      Json e = Json::object();
      e["language"] = lang;
      e["text"] = text;
      detail->push_back(e);
    }
  }
  if (consumed) *consumed = i;
  return first;
}

std::string atscTableIdName(uint8_t tid) { return tableIdName(tid, kPidAtscBase); }

std::string atscServiceTypeName(uint8_t t) {
  switch (t) {
    case 0x01: return "analog television";
    case 0x02: return "ATSC digital television";
    case 0x03: return "ATSC audio";
    case 0x04: return "ATSC data only service";
    case 0x05: return "ATSC software download";
    case 0x06: return "unassociated/small screen service";
    case 0x07: return "parameterized service";
    case 0x08: return "ATSC NRT service";
    case 0x09: return "extended parameterized service";
    default: return "reserved";
  }
}

std::string atscModulationModeName(uint8_t m) {
  switch (m) {
    case 0x01: return "analog";
    case 0x02: return "SCTE mode 1 (64-QAM)";
    case 0x03: return "SCTE mode 2 (256-QAM)";
    case 0x04: return "ATSC 8-VSB";
    case 0x05: return "ATSC 16-VSB";
    default: return m >= 0x80 ? "private" : "reserved";
  }
}

std::string atscTableTypeName(uint16_t t) {
  switch (t) {
    case 0x0000: return "TVCT current";
    case 0x0001: return "TVCT next";
    case 0x0002: return "CVCT current";
    case 0x0003: return "CVCT next";
    case 0x0004: return "channel ETT";
    case 0x0005: return "DCCSCT";
    default: break;
  }
  if (t >= 0x0100 && t <= 0x017F) return strf("EIT-%d", t - 0x0100);
  if (t >= 0x0200 && t <= 0x027F) return strf("ETT-%d", t - 0x0200);
  if (t >= 0x0301 && t <= 0x03FF) return strf("RRT region %d", t - 0x0300);
  if (t >= 0x1400 && t <= 0x14FF) return strf("DCCT dcc_id %d", t - 0x1400);
  return "reserved/private";
}

int64_t gpsSecondsToUnix(uint32_t gps, int offset) { return 315964800LL + int64_t(gps) - offset; }

std::string gpsSecondsToString(uint32_t gps, int offset) {
  return formatUtcSeconds(gpsSecondsToUnix(gps, offset));
}

// ------------------------------------------------------------------------------------------------- MGT

bool parseMgt(const Section& s, MgtTable* out) {
  if (s.tableId != kTidAtscMgt) return false;
  ByteView p = s.payload();
  if (p.size < 3) return false;
  out->version = s.version;
  out->protocolVersion = p[0];
  int n = rd16(p.data + 1);
  size_t i = 3;
  out->tables.clear();
  for (int k = 0; k < n && i + 11 <= p.size; ++k) {
    MgtEntry e;
    e.tableType = rd16(p.data + i);
    e.pid = uint16_t(rd16(p.data + i + 2) & 0x1FFF);
    e.version = uint8_t(p[i + 4] & 0x1F);
    e.numberBytes = rd32(p.data + i + 5);
    size_t dl = rd16(p.data + i + 9) & 0x0FFF;
    i += 11;
    if (i + dl > p.size) break;
    e.descriptorsRaw.assign(p.data + i, p.data + i + dl);
    i += dl;
    out->tables.push_back(std::move(e));
  }
  out->descriptorsRaw.clear();
  if (i + 2 <= p.size) {
    size_t dl = rd16(p.data + i) & 0x0FFF;
    i += 2;
    if (i + dl <= p.size) out->descriptorsRaw.assign(p.data + i, p.data + i + dl);
  }
  return true;
}

Json MgtTable::toJson() const {
  Json j = Json::object();
  j["version"] = int(version);
  j["protocol_version"] = int(protocolVersion);
  Json arr = Json::array();
  for (auto& t : tables) {
    Json e = Json::object();
    e["table_type"] = hex16(t.tableType);
    e["table_type_name"] = atscTableTypeName(t.tableType);
    e["pid"] = hex16(t.pid);
    e["version"] = int(t.version);
    e["number_bytes"] = double(t.numberBytes);
    e["descriptors"] = descJson(t.descriptorsRaw);
    arr.push_back(e);
  }
  j["tables"] = arr;
  j["descriptors"] = descJson(descriptorsRaw);
  return j;
}

// ------------------------------------------------------------------------------------------------- VCT

bool parseVct(const Section& s, VctTable* out) {
  if (s.tableId != kTidAtscTvct && s.tableId != kTidAtscCvct) return false;
  ByteView p = s.payload();
  if (p.size < 2) return false;
  out->tableId = s.tableId;
  out->transportStreamId = s.tableIdExtension;
  out->version = s.version;
  out->protocolVersion = p[0];
  int n = p[1];
  size_t i = 2;
  out->channels.clear();
  for (int k = 0; k < n && i + 32 <= p.size; ++k) {
    VctChannel c;
    c.shortName = utf16ToUtf8(p.data + i, 14);
    uint32_t mm = rd24(p.data + i + 14);
    c.majorChannel = uint16_t((mm >> 10) & 0x3FF);
    c.minorChannel = uint16_t(mm & 0x3FF);
    c.modulationMode = p[i + 17];
    c.carrierFrequency = rd32(p.data + i + 18);
    c.channelTsid = rd16(p.data + i + 22);
    c.programNumber = rd16(p.data + i + 24);
    uint16_t fl = rd16(p.data + i + 26);
    c.etmLocation = uint8_t((fl >> 14) & 3);
    c.accessControlled = (fl & 0x2000) != 0;
    c.hidden = (fl & 0x1000) != 0;
    c.pathSelect = (fl & 0x0800) != 0;
    c.outOfBand = (fl & 0x0400) != 0;
    c.hideGuide = (fl & 0x0200) != 0;
    c.serviceType = uint8_t(fl & 0x3F);
    c.sourceId = rd16(p.data + i + 28);
    size_t dl = rd16(p.data + i + 30) & 0x03FF;
    i += 32;
    if (i + dl > p.size) break;
    c.descriptorsRaw.assign(p.data + i, p.data + i + dl);
    i += dl;
    out->channels.push_back(std::move(c));
  }
  out->descriptorsRaw.clear();
  if (i + 2 <= p.size) {
    size_t dl = rd16(p.data + i) & 0x03FF;
    i += 2;
    if (i + dl <= p.size) out->descriptorsRaw.assign(p.data + i, p.data + i + dl);
  }
  return true;
}

Json VctTable::toJson() const {
  Json j = Json::object();
  j["table_id"] = hex8(tableId);
  j["table_name"] = tableId == kTidAtscTvct ? "TVCT" : "CVCT";
  j["transport_stream_id"] = int(transportStreamId);
  j["version"] = int(version);
  j["protocol_version"] = int(protocolVersion);
  Json arr = Json::array();
  for (auto& c : channels) {
    Json e = Json::object();
    e["short_name"] = c.shortName;
    e["channel"] = strf("%d.%d", c.majorChannel, c.minorChannel);
    e["major_channel_number"] = int(c.majorChannel);
    e["minor_channel_number"] = int(c.minorChannel);
    e["modulation_mode"] = atscModulationModeName(c.modulationMode);
    e["carrier_frequency"] = double(c.carrierFrequency);
    e["channel_TSID"] = int(c.channelTsid);
    e["program_number"] = int(c.programNumber);
    e["ETM_location"] = int(c.etmLocation);
    e["access_controlled"] = c.accessControlled;
    e["hidden"] = c.hidden;
    if (tableId == kTidAtscCvct) {
      e["path_select"] = c.pathSelect;
      e["out_of_band"] = c.outOfBand;
    }
    e["hide_guide"] = c.hideGuide;
    e["service_type"] = hex8(c.serviceType);
    e["service_type_name"] = atscServiceTypeName(c.serviceType);
    e["source_id"] = int(c.sourceId);
    e["descriptors"] = descJson(c.descriptorsRaw);
    arr.push_back(e);
  }
  j["channels"] = arr;
  j["descriptors"] = descJson(descriptorsRaw);
  return j;
}

// ------------------------------------------------------------------------------------------------- RRT

bool parseRrt(const Section& s, RrtTable* out) {
  if (s.tableId != kTidAtscRrt) return false;
  ByteView p = s.payload();
  if (p.size < 2) return false;
  out->version = s.version;
  out->ratingRegion = uint8_t(s.tableIdExtension & 0xFF);
  size_t i = 1;
  size_t nl = p[i++];
  if (i + nl > p.size) return false;
  out->ratingRegionName = atscMultipleString(p.data + i, nl);
  i += nl;
  if (i >= p.size) return false;
  int nd = p[i++];
  out->dimensions.clear();
  for (int k = 0; k < nd && i < p.size; ++k) {
    RrtDimension d;
    size_t dnl = p[i++];
    if (i + dnl + 1 > p.size) break;
    d.name = atscMultipleString(p.data + i, dnl);
    i += dnl;
    d.graduatedScale = (p[i] & 0x10) != 0;
    int nv = p[i] & 0x0F;
    i += 1;
    for (int v = 0; v < nv && i < p.size; ++v) {
      RrtValue rv;
      size_t al = p[i++];
      if (i + al > p.size) break;
      rv.abbrev = atscMultipleString(p.data + i, al);
      i += al;
      if (i >= p.size) break;
      size_t tl = p[i++];
      if (i + tl > p.size) break;
      rv.text = atscMultipleString(p.data + i, tl);
      i += tl;
      d.values.push_back(rv);
    }
    out->dimensions.push_back(std::move(d));
  }
  out->descriptorsRaw.clear();
  if (i + 2 <= p.size) {
    size_t dl = rd16(p.data + i) & 0x03FF;
    i += 2;
    if (i + dl <= p.size) out->descriptorsRaw.assign(p.data + i, p.data + i + dl);
  }
  return true;
}

Json RrtTable::toJson() const {
  Json j = Json::object();
  j["version"] = int(version);
  j["rating_region"] = int(ratingRegion);
  j["rating_region_name"] = ratingRegionName;
  Json dims = Json::array();
  for (auto& d : dimensions) {
    Json dj = Json::object();
    dj["name"] = d.name;
    dj["graduated_scale"] = d.graduatedScale;
    Json vals = Json::array();
    for (auto& v : d.values) {
      Json vj = Json::object();
      vj["abbrev"] = v.abbrev;
      vj["text"] = v.text;
      vals.push_back(vj);
    }
    dj["values"] = vals;
    dims.push_back(dj);
  }
  j["dimensions"] = dims;
  j["descriptors"] = descJson(descriptorsRaw);
  return j;
}

// ------------------------------------------------------------------------------------------------- EIT

bool parseAtscEit(const Section& s, AtscEitTable* out, int gpsUtcOffset) {
  if (s.tableId != kTidAtscEit) return false;
  ByteView p = s.payload();
  if (p.size < 2) return false;
  out->sourceId = s.tableIdExtension;
  out->version = s.version;
  out->protocolVersion = p[0];
  int n = p[1];
  size_t i = 2;
  out->events.clear();
  for (int k = 0; k < n && i + 10 <= p.size; ++k) {
    AtscEvent e;
    e.eventId = uint16_t(rd16(p.data + i) & 0x3FFF);
    e.startTimeGps = rd32(p.data + i + 2);
    e.startTimeUtc = gpsSecondsToString(e.startTimeGps, gpsUtcOffset);
    uint32_t v = rd24(p.data + i + 6);
    e.etmLocation = uint8_t((v >> 20) & 3);
    e.lengthSeconds = v & 0xFFFFF;
    size_t tl = p[i + 9];
    i += 10;
    if (i + tl > p.size) break;
    e.title = atscMultipleString(p.data + i, tl);
    i += tl;
    if (i + 2 > p.size) break;
    size_t dl = rd16(p.data + i) & 0x0FFF;
    i += 2;
    if (i + dl > p.size) break;
    e.descriptorsRaw.assign(p.data + i, p.data + i + dl);
    i += dl;
    out->events.push_back(std::move(e));
  }
  return true;
}

Json AtscEitTable::toJson() const {
  Json j = Json::object();
  j["source_id"] = int(sourceId);
  j["version"] = int(version);
  j["protocol_version"] = int(protocolVersion);
  Json arr = Json::array();
  for (auto& e : events) {
    Json ej = Json::object();
    ej["event_id"] = int(e.eventId);
    ej["start_time_gps"] = double(e.startTimeGps);
    ej["start_time"] = e.startTimeUtc;
    ej["ETM_location"] = int(e.etmLocation);
    ej["length_in_seconds"] = double(e.lengthSeconds);
    ej["title"] = e.title;
    ej["descriptors"] = descJson(e.descriptorsRaw);
    arr.push_back(ej);
  }
  j["events"] = arr;
  return j;
}

// ------------------------------------------------------------------------------------------------- ETT

bool parseEtt(const Section& s, EttTable* out) {
  if (s.tableId != kTidAtscEtt) return false;
  ByteView p = s.payload();
  if (p.size < 5) return false;
  out->ettTableIdExtension = s.tableIdExtension;
  out->version = s.version;
  out->protocolVersion = p[0];
  out->etmId = rd32(p.data + 1);
  out->sourceId = uint16_t(out->etmId >> 16);
  uint16_t lo = uint16_t(out->etmId & 0xFFFF);
  if ((lo & 3) == 2) {
    out->isChannelEtm = false;
    out->eventId = uint16_t(lo >> 2);
  } else {
    out->isChannelEtm = true;
    out->eventId = 0;
  }
  out->text = atscMultipleString(p.data + 5, p.size - 5);
  return true;
}

Json EttTable::toJson() const {
  Json j = Json::object();
  j["ETT_table_id_extension"] = hex16(ettTableIdExtension);
  j["version"] = int(version);
  j["protocol_version"] = int(protocolVersion);
  j["ETM_id"] = strf("0x%08X", etmId);
  j["source_id"] = int(sourceId);
  j["type"] = isChannelEtm ? "channel ETM" : "event ETM";
  if (!isChannelEtm) j["event_id"] = int(eventId);
  j["text"] = text;
  return j;
}

// ------------------------------------------------------------------------------------------------- STT

bool parseStt(const Section& s, SttTable* out) {
  if (s.tableId != kTidAtscStt) return false;
  ByteView p = s.payload();
  if (p.size < 8) return false;
  out->protocolVersion = p[0];
  out->systemTimeGps = rd32(p.data + 1);
  out->gpsUtcOffset = p[5];
  out->daylightSaving = rd16(p.data + 6);
  out->unixTime = gpsSecondsToUnix(out->systemTimeGps, out->gpsUtcOffset);
  out->utc = gpsSecondsToString(out->systemTimeGps, out->gpsUtcOffset);
  out->descriptorsRaw.assign(p.data + 8, p.data + p.size);
  return true;
}

Json SttTable::toJson() const {
  Json j = Json::object();
  j["protocol_version"] = int(protocolVersion);
  j["system_time_gps"] = double(systemTimeGps);
  j["GPS_UTC_offset"] = int(gpsUtcOffset);
  j["utc_time"] = utc;
  j["unix_time"] = double(unixTime);
  j["DS_status"] = (daylightSaving & 0x8000) != 0;
  j["DS_day_of_month"] = int((daylightSaving >> 8) & 0x1F);
  j["DS_hour"] = int(daylightSaving & 0xFF);
  j["descriptors"] = descJson(descriptorsRaw);
  return j;
}

// ------------------------------------------------------------------------------------------ DCCT/DCCSCT

Json dcctToJson(const Section& s) {
  Json j = Json::object();
  ByteView p = s.payload();
  j["dcc_subtype"] = int(s.tableIdExtension >> 8);
  j["dcc_id"] = int(s.tableIdExtension & 0xFF);
  if (p.size >= 2) {
    j["protocol_version"] = int(p[0]);
    j["dcc_test_count"] = int(p[1]);
    j["payload_hex"] = toHex(p.data + 2, p.size - 2);
  }
  return j;
}

Json dccsctToJson(const Section& s) {
  Json j = Json::object();
  ByteView p = s.payload();
  j["dccsct_type"] = int(s.tableIdExtension);
  if (p.size >= 2) {
    j["protocol_version"] = int(p[0]);
    j["updates_defined"] = int(p[1]);
    j["payload_hex"] = toHex(p.data + 2, p.size - 2);
  }
  return j;
}

}  // namespace ts
}  // namespace mats
