#include "mats/ts/Tables.h"

#include "mats/core/Bytes.h"
#include "mats/core/Crc32.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/ts/Psip.h"
#include "mats/ts/Scte35.h"

namespace mats {
namespace ts {

namespace {
std::string hex8(unsigned v) { return strf("0x%02X", v & 0xFF); }
std::string hex16(unsigned v) { return strf("0x%04X", v & 0xFFFF); }

bool firstSection(const std::vector<const Section*>& sections, const Section** out) {
  for (const Section* s : sections)
    if (s) {
      *out = s;
      return true;
    }
  return false;
}
}  // namespace

bool isEitTableId(uint8_t tid) { return tid >= 0x4E && tid <= 0x6F; }
bool isDvbSiPid(uint16_t pid) { return pid >= 0x10 && pid <= 0x1F; }

std::string tableIdName(uint8_t tid, uint16_t pid) {
  switch (tid) {
    case 0x00: return "PAT";
    case 0x01: return "CAT";
    case 0x02: return "PMT";
    case 0x03: return "TSDT";
    case 0x04: return "ISO 14496 scene description";
    case 0x05: return "ISO 14496 object descriptor";
    case 0x06: return "metadata section";
    case 0x07: return "IPMP control information";
    case 0x3A: return "DSM-CC multiprotocol encapsulation";
    case 0x3B: return "DSM-CC U-N messages (DII/DSI)";
    case 0x3C: return "DSM-CC download data (DDB)";
    case 0x3D: return "DSM-CC stream descriptors";
    case 0x3E: return "DSM-CC private data";
    case 0x3F: return "DSM-CC addressable section";
    case 0x40: return "NIT actual";
    case 0x41: return "NIT other";
    case 0x42: return "SDT actual";
    case 0x46: return "SDT other";
    case 0x4A: return "BAT";
    case 0x4B: return "UNT";
    case 0x4C: return "INT";
    case 0x4E: return "EIT p/f actual";
    case 0x4F: return "EIT p/f other";
    case 0x70: return "TDT";
    case 0x71: return "RST";
    case 0x72: return "ST";
    case 0x73: return "TOT";
    case 0x74: return "AIT";
    case 0x75: return "container section";
    case 0x76: return "related content section";
    case 0x77: return "content identifier section";
    case 0x78: return "MPE-FEC section";
    case 0x79: return "resolution notification section";
    case 0x7A: return "MPE-IFEC section";
    case 0x7B: return "protection message section";
    case 0x7E: return "DIT";
    case 0x7F: return pid == kPidSit ? "SIT" : "SIT / private";
    case 0xC7: return "MGT";
    case 0xC8: return "TVCT";
    case 0xC9: return "CVCT";
    case 0xCA: return "RRT";
    case 0xCB: return "EIT (ATSC)";
    case 0xCC: return "ETT";
    case 0xCD: return "STT";
    case 0xCE: return "DET";
    case 0xCF: return "DST";
    case 0xD1: return "LTST";
    case 0xD3: return "DCCT";
    case 0xD4: return "DCCSCT";
    case 0xD6: return "AEIT";
    case 0xD7: return "AETT";
    case 0xDA: return "SVCT";
    case 0xFC: return "SCTE-35 splice_info";
    case 0xFF: return "forbidden";
    default: break;
  }
  if (tid >= 0x50 && tid <= 0x5F) return "EIT schedule actual";
  if (tid >= 0x60 && tid <= 0x6F) return "EIT schedule other";
  if (tid == 0x80 || tid == 0x81) return "ECM";
  if (tid >= 0x82 && tid <= 0x8F) return "EMM / CA private";
  if (tid >= 0xC0 && tid <= 0xC6) return "ATSC / DigiCipher private";
  if (tid >= 0x08 && tid <= 0x39) return "ISO reserved";
  if (tid >= 0x43 && tid <= 0x45) return "DVB reserved";
  if (tid >= 0x47 && tid <= 0x49) return "DVB reserved";
  if (tid >= 0x4D && tid <= 0x4D) return "DVB reserved";
  if (tid >= 0x7C && tid <= 0x7D) return "DVB reserved";
  return "private";
}

TableContext tableContextFor(uint8_t tid, uint16_t pid) {
  if (tid <= 0x03) return TableContext::Mpeg;
  if (tid >= 0x40 && tid <= 0x7F) return TableContext::Dvb;
  if (tid >= 0xC7 && tid <= 0xDA) return TableContext::Atsc;
  if (tid == 0xFC) return TableContext::Scte;
  if (pid == kPidAtscBase) return TableContext::Atsc;
  return TableContext::Dvb;
}

Json sectionHeaderJson(const Section& s) {
  Json j = Json::object();
  j["table_id"] = hex8(s.tableId);
  j["table_name"] = tableIdName(s.tableId, s.pid);
  j["pid"] = hex16(s.pid);
  j["section_syntax_indicator"] = s.syntaxIndicator;
  j["section_length"] = int(s.sectionLength);
  if (s.syntaxIndicator) {
    j["table_id_extension"] = hex16(s.tableIdExtension);
    j["version"] = int(s.version);
    j["current_next_indicator"] = s.currentNext;
    j["section_number"] = int(s.sectionNumber);
    j["last_section_number"] = int(s.lastSectionNumber);
    j["crc_valid"] = s.crcValid;
  }
  return j;
}

// ------------------------------------------------------------------------------------------------- PAT

bool parsePat(const Section& s, PatTable* out) {
  std::vector<const Section*> v{&s};
  return parsePat(v, out);
}

bool parsePat(const std::vector<const Section*>& sections, PatTable* out) {
  const Section* first = nullptr;
  if (!firstSection(sections, &first)) return false;
  out->transportStreamId = first->tableIdExtension;
  out->version = first->version;
  out->programs.clear();
  for (const Section* s : sections) {
    if (!s || s->tableId != kTidPat) continue;
    ByteView p = s->payload();
    for (size_t i = 0; i + 4 <= p.size; i += 4) {
      PatProgram pr;
      pr.programNumber = rd16(p.data + i);
      pr.pid = uint16_t(rd16(p.data + i + 2) & 0x1FFF);
      out->programs.push_back(pr);
    }
  }
  return true;
}

Json PatTable::toJson() const {
  Json j = Json::object();
  j["transport_stream_id"] = int(transportStreamId);
  j["version"] = int(version);
  Json arr = Json::array();
  for (auto& p : programs) {
    Json e = Json::object();
    e["program_number"] = int(p.programNumber);
    e[p.programNumber == 0 ? "network_pid" : "pmt_pid"] = hex16(p.pid);
    arr.push_back(e);
  }
  j["programs"] = arr;
  return j;
}

// ------------------------------------------------------------------------------------------------- CAT

static void collectCa(const std::vector<Descriptor>& descs, std::vector<CaEntry>* out) {
  for (auto& d : descs) {
    if (d.tag != 0x09) continue;
    ByteView p = d.payload();
    if (p.size < 4) continue;
    CaEntry e;
    e.caSystemId = rd16(p.data);
    e.pid = uint16_t(rd16(p.data + 2) & 0x1FFF);
    if (p.size > 4) e.privateData.assign(p.data + 4, p.data + p.size);
    out->push_back(e);
  }
}

bool parseCat(const std::vector<const Section*>& sections, CatTable* out) {
  const Section* first = nullptr;
  if (!firstSection(sections, &first)) return false;
  out->version = first->version;
  out->descriptorsRaw.clear();
  out->caSystems.clear();
  for (const Section* s : sections) {
    if (!s || s->tableId != kTidCat) continue;
    ByteView p = s->payload();
    out->descriptorsRaw.insert(out->descriptorsRaw.end(), p.data, p.data + p.size);
  }
  collectCa(parseDescriptors(out->descriptorsRaw.data(), out->descriptorsRaw.size()), &out->caSystems);
  return true;
}

Json CatTable::toJson() const {
  Json j = Json::object();
  j["version"] = int(version);
  DescriptorContext ctx;
  ctx.table = TableContext::Mpeg;
  j["descriptors"] = descriptorsToJson(descriptorsRaw.data(), descriptorsRaw.size(), ctx);
  Json arr = Json::array();
  for (auto& c : caSystems) {
    Json e = Json::object();
    e["CA_system_ID"] = hex16(c.caSystemId);
    e["name"] = caSystemName(c.caSystemId);
    e["EMM_PID"] = hex16(c.pid);
    arr.push_back(e);
  }
  j["ca_systems"] = arr;
  return j;
}

// ------------------------------------------------------------------------------------------------- PMT

bool parsePmt(const Section& s, PmtTable* out) {
  if (s.tableId != kTidPmt) return false;
  ByteView p = s.payload();
  if (p.size < 4) return false;
  out->programNumber = s.tableIdExtension;
  out->version = s.version;
  out->pcrPid = uint16_t(rd16(p.data) & 0x1FFF);
  size_t pil = rd16(p.data + 2) & 0x0FFF;
  size_t i = 4;
  if (i + pil > p.size) return false;
  out->programDescriptorsRaw.assign(p.data + i, p.data + i + pil);
  out->streams.clear();
  out->ecmPids.clear();
  auto progDescs = parseDescriptors(out->programDescriptorsRaw.data(), out->programDescriptorsRaw.size());
  out->registration = registrationOf(progDescs);
  collectCa(progDescs, &out->ecmPids);
  i += pil;
  while (i + 5 <= p.size) {
    PmtStream es;
    es.streamType = p.data[i];
    es.pid = uint16_t(rd16(p.data + i + 1) & 0x1FFF);
    size_t el = rd16(p.data + i + 3) & 0x0FFF;
    i += 5;
    if (i + el > p.size) break;
    es.descriptorsRaw.assign(p.data + i, p.data + i + el);
    auto descs = parseDescriptors(es.descriptorsRaw.data(), es.descriptorsRaw.size());
    es.classification = classifyEs(es.streamType, descs, out->registration);
    collectCa(descs, &out->ecmPids);
    i += el;
    out->streams.push_back(std::move(es));
  }
  return true;
}

Json PmtTable::toJson() const {
  Json j = Json::object();
  j["program_number"] = int(programNumber);
  j["version"] = int(version);
  j["pcr_pid"] = hex16(pcrPid);
  DescriptorContext ctx;
  ctx.table = TableContext::Mpeg;
  ctx.registration = registration;
  j["program_descriptors"] = descriptorsToJson(programDescriptorsRaw.data(), programDescriptorsRaw.size(), ctx);
  Json arr = Json::array();
  for (auto& es : streams) {
    Json e = Json::object();
    e["pid"] = hex16(es.pid);
    e["stream_type"] = hex8(es.streamType);
    e["stream_type_name"] = streamTypeName(es.streamType);
    e["kind"] = pidKindName(es.classification.kind);
    e["codec"] = es.classification.codec;
    e["description"] = es.classification.description;
    if (!es.classification.language.empty()) e["language"] = es.classification.language;
    DescriptorContext ectx = ctx;
    ectx.streamType = es.streamType;
    ectx.registration = registrationOf(parseDescriptors(es.descriptorsRaw.data(), es.descriptorsRaw.size()));
    if (!ectx.registration) ectx.registration = registration;
    e["descriptors"] = descriptorsToJson(es.descriptorsRaw.data(), es.descriptorsRaw.size(), ectx);
    arr.push_back(e);
  }
  j["streams"] = arr;
  if (!ecmPids.empty()) {
    Json ca = Json::array();
    for (auto& c : ecmPids) {
      Json e = Json::object();
      e["CA_system_ID"] = hex16(c.caSystemId);
      e["name"] = caSystemName(c.caSystemId);
      e["ECM_PID"] = hex16(c.pid);
      ca.push_back(e);
    }
    j["ecm_pids"] = ca;
  }
  return j;
}

// ------------------------------------------------------------------------------------------------ TSDT

bool parseTsdt(const std::vector<const Section*>& sections, TsdtTable* out) {
  const Section* first = nullptr;
  if (!firstSection(sections, &first)) return false;
  out->version = first->version;
  out->descriptorsRaw.clear();
  for (const Section* s : sections) {
    if (!s) continue;
    ByteView p = s->payload();
    out->descriptorsRaw.insert(out->descriptorsRaw.end(), p.data, p.data + p.size);
  }
  return true;
}

Json TsdtTable::toJson() const {
  Json j = Json::object();
  j["version"] = int(version);
  DescriptorContext ctx;
  ctx.table = TableContext::Mpeg;
  j["descriptors"] = descriptorsToJson(descriptorsRaw.data(), descriptorsRaw.size(), ctx);
  return j;
}

// --------------------------------------------------------------------------------------------- NIT/BAT

static std::string deliverySummary(const std::vector<Descriptor>& descs) {
  DescriptorContext ctx;
  ctx.table = TableContext::Dvb;
  for (auto& d : descs) {
    if (d.tag == 0x43 || d.tag == 0x44 || d.tag == 0x5A || (d.tag == 0x7F && (d.extTag == 0x04 || d.extTag == 0x0D || d.extTag == 0x05 || d.extTag == 0x17))) {
      DescriptorInfo info = decodeDescriptor(d, ctx);
      std::string s = info.summary.empty() ? info.name : info.summary;
      if (d.tag == 0x5A) s = "DVB-T " + s;
      else if (d.tag == 0x44) s = "DVB-C " + s;
      else if (d.tag == 0x7F && d.extTag == 0x04) s = "DVB-T2 " + s;
      else if (d.tag == 0x7F && d.extTag == 0x0D) s = "DVB-C2 " + s;
      else if (d.tag == 0x7F && d.extTag == 0x17) s = "DVB-S2X " + s;
      return s;
    }
  }
  return std::string();
}

static bool parseNitBatCommon(const std::vector<const Section*>& sections, uint8_t expectTidLo, uint8_t expectTidHi,
                              std::vector<uint8_t>* firstLoopRaw, std::vector<NitTransport>* transports) {
  firstLoopRaw->clear();
  transports->clear();
  bool any = false;
  for (const Section* s : sections) {
    if (!s || s->tableId < expectTidLo || s->tableId > expectTidHi) continue;
    ByteView p = s->payload();
    if (p.size < 4) continue;
    size_t ndl = rd16(p.data) & 0x0FFF;
    size_t i = 2;
    if (i + ndl + 2 > p.size) continue;
    if (s->sectionNumber == 0 || firstLoopRaw->empty()) firstLoopRaw->assign(p.data + i, p.data + i + ndl);
    i += ndl;
    size_t tll = rd16(p.data + i) & 0x0FFF;
    i += 2;
    size_t end = i + tll;
    if (end > p.size) end = p.size;
    while (i + 6 <= end) {
      NitTransport t;
      t.transportStreamId = rd16(p.data + i);
      t.originalNetworkId = rd16(p.data + i + 2);
      size_t dl = rd16(p.data + i + 4) & 0x0FFF;
      i += 6;
      if (i + dl > end) break;
      t.descriptorsRaw.assign(p.data + i, p.data + i + dl);
      t.deliverySummary = deliverySummary(parseDescriptors(t.descriptorsRaw.data(), t.descriptorsRaw.size()));
      i += dl;
      transports->push_back(std::move(t));
    }
    any = true;
  }
  return any;
}

bool parseNit(const std::vector<const Section*>& sections, NitTable* out) {
  const Section* first = nullptr;
  if (!firstSection(sections, &first)) return false;
  out->tableId = first->tableId;
  out->networkId = first->tableIdExtension;
  out->version = first->version;
  if (!parseNitBatCommon(sections, kTidNitActual, kTidNitOther, &out->networkDescriptorsRaw, &out->transports)) return false;
  out->networkName.clear();
  auto descs = parseDescriptors(out->networkDescriptorsRaw.data(), out->networkDescriptorsRaw.size());
  if (const Descriptor* d = findDescriptor(descs, 0x40)) out->networkName = dvbTextToUtf8(d->payload().data, d->payload().size);
  return true;
}

static Json transportsJson(const std::vector<NitTransport>& transports) {
  DescriptorContext ctx;
  ctx.table = TableContext::Dvb;
  Json arr = Json::array();
  for (auto& t : transports) {
    Json e = Json::object();
    e["transport_stream_id"] = int(t.transportStreamId);
    e["original_network_id"] = int(t.originalNetworkId);
    if (!t.deliverySummary.empty()) e["delivery"] = t.deliverySummary;
    e["descriptors"] = descriptorsToJson(t.descriptorsRaw.data(), t.descriptorsRaw.size(), ctx);
    arr.push_back(e);
  }
  return arr;
}

Json NitTable::toJson() const {
  Json j = Json::object();
  j["table_id"] = hex8(tableId);
  j["network_id"] = int(networkId);
  j["version"] = int(version);
  j["network_name"] = networkName;
  DescriptorContext ctx;
  ctx.table = TableContext::Dvb;
  j["network_descriptors"] = descriptorsToJson(networkDescriptorsRaw.data(), networkDescriptorsRaw.size(), ctx);
  j["transport_streams"] = transportsJson(transports);
  return j;
}

bool parseBat(const std::vector<const Section*>& sections, BatTable* out) {
  const Section* first = nullptr;
  if (!firstSection(sections, &first)) return false;
  out->bouquetId = first->tableIdExtension;
  out->version = first->version;
  if (!parseNitBatCommon(sections, kTidBat, kTidBat, &out->bouquetDescriptorsRaw, &out->transports)) return false;
  out->bouquetName.clear();
  auto descs = parseDescriptors(out->bouquetDescriptorsRaw.data(), out->bouquetDescriptorsRaw.size());
  if (const Descriptor* d = findDescriptor(descs, 0x47)) out->bouquetName = dvbTextToUtf8(d->payload().data, d->payload().size);
  return true;
}

Json BatTable::toJson() const {
  Json j = Json::object();
  j["bouquet_id"] = int(bouquetId);
  j["version"] = int(version);
  j["bouquet_name"] = bouquetName;
  DescriptorContext ctx;
  ctx.table = TableContext::Dvb;
  j["bouquet_descriptors"] = descriptorsToJson(bouquetDescriptorsRaw.data(), bouquetDescriptorsRaw.size(), ctx);
  j["transport_streams"] = transportsJson(transports);
  return j;
}

// ------------------------------------------------------------------------------------------------- SDT

bool parseSdt(const std::vector<const Section*>& sections, SdtTable* out) {
  const Section* first = nullptr;
  if (!firstSection(sections, &first)) return false;
  out->tableId = first->tableId;
  out->transportStreamId = first->tableIdExtension;
  out->version = first->version;
  out->services.clear();
  bool any = false;
  for (const Section* s : sections) {
    if (!s || (s->tableId != kTidSdtActual && s->tableId != kTidSdtOther)) continue;
    ByteView p = s->payload();
    if (p.size < 3) continue;
    out->originalNetworkId = rd16(p.data);
    size_t i = 3;
    while (i + 5 <= p.size) {
      SdtService sv;
      sv.serviceId = rd16(p.data + i);
      sv.eitSchedule = (p.data[i + 2] & 0x02) != 0;
      sv.eitPresentFollowing = (p.data[i + 2] & 0x01) != 0;
      sv.runningStatus = uint8_t(p.data[i + 3] >> 5);
      sv.freeCaMode = (p.data[i + 3] & 0x10) != 0;
      size_t dl = rd16(p.data + i + 3) & 0x0FFF;
      i += 5;
      if (i + dl > p.size) break;
      sv.descriptorsRaw.assign(p.data + i, p.data + i + dl);
      auto descs = parseDescriptors(sv.descriptorsRaw.data(), sv.descriptorsRaw.size());
      if (const Descriptor* d = findDescriptor(descs, 0x48)) {
        ByteView dp = d->payload();
        if (dp.size >= 3) {
          sv.serviceType = dp[0];
          size_t pl = dp[1];
          if (2 + pl + 1 <= dp.size) {
            sv.provider = dvbTextToUtf8(dp.data + 2, pl);
            size_t nl = dp[2 + pl];
            if (3 + pl + nl <= dp.size) sv.name = dvbTextToUtf8(dp.data + 3 + pl, nl);
          }
        }
      }
      i += dl;
      out->services.push_back(std::move(sv));
    }
    any = true;
  }
  return any;
}

Json SdtTable::toJson() const {
  Json j = Json::object();
  j["table_id"] = hex8(tableId);
  j["actual"] = tableId == kTidSdtActual;
  j["transport_stream_id"] = int(transportStreamId);
  j["original_network_id"] = int(originalNetworkId);
  j["version"] = int(version);
  DescriptorContext ctx;
  ctx.table = TableContext::Dvb;
  Json arr = Json::array();
  for (auto& s : services) {
    Json e = Json::object();
    e["service_id"] = int(s.serviceId);
    e["name"] = s.name;
    e["provider"] = s.provider;
    e["service_type"] = hex8(s.serviceType);
    e["service_type_name"] = serviceTypeName(s.serviceType);
    e["EIT_schedule_flag"] = s.eitSchedule;
    e["EIT_present_following_flag"] = s.eitPresentFollowing;
    e["running_status"] = runningStatusName(s.runningStatus);
    e["free_CA_mode"] = s.freeCaMode;
    e["descriptors"] = descriptorsToJson(s.descriptorsRaw.data(), s.descriptorsRaw.size(), ctx);
    arr.push_back(e);
  }
  j["services"] = arr;
  return j;
}

// ------------------------------------------------------------------------------------------------- EIT

bool parseEit(const Section& s, EitTable* out) {
  if (!isEitTableId(s.tableId)) return false;
  ByteView p = s.payload();
  if (p.size < 6) return false;
  out->tableId = s.tableId;
  out->serviceId = s.tableIdExtension;
  out->version = s.version;
  out->sectionNumber = s.sectionNumber;
  out->lastSectionNumber = s.lastSectionNumber;
  out->transportStreamId = rd16(p.data);
  out->originalNetworkId = rd16(p.data + 2);
  out->segmentLastSectionNumber = p.data[4];
  out->lastTableId = p.data[5];
  out->events.clear();
  size_t i = 6;
  while (i + 12 <= p.size) {
    EitEvent ev;
    ev.eventId = rd16(p.data + i);
    const uint8_t* st = p.data + i + 2;
    bool undefined = st[0] == 0xFF && st[1] == 0xFF && st[2] == 0xFF && st[3] == 0xFF && st[4] == 0xFF;
    if (!undefined) {
      int64_t unixT;
      if (mjdUtcToUnix(st, &unixT)) {
        ev.startUnix = unixT;
        ev.startTimeUtc = mjdUtcToString(st);
      }
    }
    ev.durationSeconds = bcdDurationToSeconds(p.data + i + 7);
    ev.runningStatus = uint8_t(p.data[i + 10] >> 5);
    ev.freeCaMode = (p.data[i + 10] & 0x10) != 0;
    size_t dl = rd16(p.data + i + 10) & 0x0FFF;
    i += 12;
    if (i + dl > p.size) break;
    ev.descriptorsRaw.assign(p.data + i, p.data + i + dl);
    auto descs = parseDescriptors(ev.descriptorsRaw.data(), ev.descriptorsRaw.size());
    for (auto& d : descs) {
      ByteView dp = d.payload();
      if (d.tag == 0x4D && dp.size >= 5 && ev.name.empty()) {
        ev.language = languageCodeString(dp.data);
        size_t nl = dp[3];
        if (4 + nl <= dp.size) {
          ev.name = dvbTextToUtf8(dp.data + 4, nl);
          if (4 + nl < dp.size) {
            size_t tl = dp[4 + nl];
            if (5 + nl + tl <= dp.size) ev.text = dvbTextToUtf8(dp.data + 5 + nl, tl);
          }
        }
      } else if (d.tag == 0x4E && dp.size >= 5) {
        size_t il = dp[4];
        size_t ti = 5 + il;
        if (ti < dp.size) {
          size_t tl = dp[ti];
          if (ti + 1 + tl <= dp.size) ev.extendedText += dvbTextToUtf8(dp.data + ti + 1, tl);
        }
      }
    }
    i += dl;
    out->events.push_back(std::move(ev));
  }
  return true;
}

Json EitTable::toJson() const {
  Json j = Json::object();
  j["table_id"] = hex8(tableId);
  j["table_name"] = tableIdName(tableId, kPidEit);
  j["service_id"] = int(serviceId);
  j["transport_stream_id"] = int(transportStreamId);
  j["original_network_id"] = int(originalNetworkId);
  j["version"] = int(version);
  j["section_number"] = int(sectionNumber);
  j["last_section_number"] = int(lastSectionNumber);
  j["segment_last_section_number"] = int(segmentLastSectionNumber);
  j["last_table_id"] = hex8(lastTableId);
  DescriptorContext ctx;
  ctx.table = TableContext::Dvb;
  Json arr = Json::array();
  for (auto& e : events) {
    Json ej = Json::object();
    ej["event_id"] = int(e.eventId);
    ej["start_time"] = e.startTimeUtc.empty() ? Json("undefined") : Json(e.startTimeUtc);
    if (e.durationSeconds >= 0) {
      ej["duration_seconds"] = e.durationSeconds;
      ej["duration"] = formatHms(double(e.durationSeconds), false);
    }
    ej["running_status"] = runningStatusName(e.runningStatus);
    ej["free_CA_mode"] = e.freeCaMode;
    if (!e.language.empty()) ej["language"] = e.language;
    ej["name"] = e.name;
    ej["text"] = e.text;
    if (!e.extendedText.empty()) ej["extended_text"] = e.extendedText;
    ej["descriptors"] = descriptorsToJson(e.descriptorsRaw.data(), e.descriptorsRaw.size(), ctx);
    arr.push_back(ej);
  }
  j["events"] = arr;
  return j;
}

// --------------------------------------------------------------------------------------------- TDT/TOT

bool parseTdt(const Section& s, TdtTable* out) {
  if (s.tableId != kTidTdt || s.raw.size() < 8) return false;
  const uint8_t* t = s.raw.data() + 3;
  int64_t u;
  if (!mjdUtcToUnix(t, &u)) return false;
  out->unixTime = u;
  out->utc = mjdUtcToString(t);
  return true;
}

Json TdtTable::toJson() const {
  Json j = Json::object();
  j["utc_time"] = utc;
  j["unix_time"] = double(unixTime);
  return j;
}

bool parseTot(const Section& s, TotTable* out) {
  if (s.tableId != kTidTot || s.raw.size() < 3 + 5 + 2 + 4) return false;
  const uint8_t* t = s.raw.data() + 3;
  int64_t u;
  if (!mjdUtcToUnix(t, &u)) return false;
  out->unixTime = u;
  out->utc = mjdUtcToString(t);
  size_t dl = rd16(t + 5) & 0x0FFF;
  size_t start = 3 + 7;
  if (start + dl + 4 > s.raw.size()) dl = s.raw.size() - start - 4;
  out->descriptorsRaw.assign(s.raw.data() + start, s.raw.data() + start + dl);
  out->crcValid = crc32Mpeg2(s.raw.data(), s.raw.size()) == 0;
  return true;
}

Json TotTable::toJson() const {
  Json j = Json::object();
  j["utc_time"] = utc;
  j["unix_time"] = double(unixTime);
  j["crc_valid"] = crcValid;
  DescriptorContext ctx;
  ctx.table = TableContext::Dvb;
  j["descriptors"] = descriptorsToJson(descriptorsRaw.data(), descriptorsRaw.size(), ctx);
  return j;
}

// ------------------------------------------------------------------------------------------------- RST

bool parseRst(const Section& s, RstTable* out) {
  if (s.tableId != kTidRst) return false;
  ByteView p = s.payload();
  out->events.clear();
  for (size_t i = 0; i + 9 <= p.size; i += 9) {
    RstEvent e;
    e.transportStreamId = rd16(p.data + i);
    e.originalNetworkId = rd16(p.data + i + 2);
    e.serviceId = rd16(p.data + i + 4);
    e.eventId = rd16(p.data + i + 6);
    e.runningStatus = uint8_t(p.data[i + 8] & 7);
    out->events.push_back(e);
  }
  return true;
}

Json RstTable::toJson() const {
  Json j = Json::object();
  Json arr = Json::array();
  for (auto& e : events) {
    Json ej = Json::object();
    ej["transport_stream_id"] = int(e.transportStreamId);
    ej["original_network_id"] = int(e.originalNetworkId);
    ej["service_id"] = int(e.serviceId);
    ej["event_id"] = int(e.eventId);
    ej["running_status"] = runningStatusName(e.runningStatus);
    arr.push_back(ej);
  }
  j["events"] = arr;
  return j;
}

// --------------------------------------------------------------------------------------------- DIT/SIT

bool parseDit(const Section& s, DitTable* out) {
  if (s.tableId != kTidDit || s.raw.size() < 4) return false;
  out->transitionFlag = (s.raw[3] & 0x80) != 0;
  return true;
}

Json DitTable::toJson() const {
  Json j = Json::object();
  j["transition_flag"] = transitionFlag;
  return j;
}

bool parseSit(const Section& s, SitTable* out) {
  if (s.tableId != kTidSit) return false;
  ByteView p = s.payload();
  if (p.size < 2) return false;
  out->version = s.version;
  size_t til = rd16(p.data) & 0x0FFF;
  size_t i = 2;
  if (i + til > p.size) return false;
  out->transmissionInfoDescriptorsRaw.assign(p.data + i, p.data + i + til);
  i += til;
  out->services.clear();
  while (i + 4 <= p.size) {
    SitService sv;
    sv.serviceId = rd16(p.data + i);
    sv.runningStatus = uint8_t((p.data[i + 2] >> 4) & 7);
    size_t dl = rd16(p.data + i + 2) & 0x0FFF;
    i += 4;
    if (i + dl > p.size) break;
    sv.descriptorsRaw.assign(p.data + i, p.data + i + dl);
    i += dl;
    out->services.push_back(std::move(sv));
  }
  return true;
}

Json SitTable::toJson() const {
  Json j = Json::object();
  j["version"] = int(version);
  DescriptorContext ctx;
  ctx.table = TableContext::Dvb;
  j["transmission_info_descriptors"] = descriptorsToJson(transmissionInfoDescriptorsRaw.data(), transmissionInfoDescriptorsRaw.size(), ctx);
  Json arr = Json::array();
  for (auto& s : services) {
    Json e = Json::object();
    e["service_id"] = int(s.serviceId);
    e["running_status"] = runningStatusName(s.runningStatus);
    e["descriptors"] = descriptorsToJson(s.descriptorsRaw.data(), s.descriptorsRaw.size(), ctx);
    arr.push_back(e);
  }
  j["services"] = arr;
  return j;
}

// ------------------------------------------------------------------------------------------------- AIT

static const char* aitControlCodeName(uint8_t c) {
  switch (c) {
    case 0x01: return "AUTOSTART";
    case 0x02: return "PRESENT";
    case 0x03: return "DESTROY";
    case 0x04: return "KILL";
    case 0x05: return "PREFETCH";
    case 0x06: return "REMOTE";
    case 0x07: return "DISABLED";
    case 0x08: return "PLAYBACK_AUTOSTART";
    default: return "reserved";
  }
}

static const char* aitDescriptorName(uint8_t tag) {
  switch (tag) {
    case 0x00: return "application_descriptor";
    case 0x01: return "application_name_descriptor";
    case 0x02: return "transport_protocol_descriptor";
    case 0x03: return "DVB-J_application_descriptor";
    case 0x04: return "DVB-J_application_location_descriptor";
    case 0x05: return "external_application_authorization_descriptor";
    case 0x08: return "DVB-HTML_application_descriptor";
    case 0x09: return "DVB-HTML_application_location_descriptor";
    case 0x0A: return "DVB-HTML_application_boundary_descriptor";
    case 0x0B: return "application_icons_descriptor";
    case 0x0C: return "prefetch_descriptor";
    case 0x0D: return "DII_location_descriptor";
    case 0x11: return "IP_signalling_descriptor";
    case 0x14: return "graphics_constraints_descriptor";
    case 0x15: return "simple_application_location_descriptor";
    case 0x16: return "application_usage_descriptor";
    case 0x17: return "simple_application_boundary_descriptor";
    case 0x5F: return "private_data_specifier_descriptor";
    default: return "unknown";
  }
}

static Json aitDescriptorsToJson(const std::vector<uint8_t>& raw, AitApplication* app) {
  Json arr = Json::array();
  auto descs = parseDescriptors(raw.data(), raw.size());
  std::string urlBase, path;
  for (auto& d : descs) {
    Json dj = Json::object();
    dj["tag"] = hex8(d.tag);
    dj["name"] = aitDescriptorName(d.tag);
    Json f = Json::object();
    ByteView p = d.payload();
    switch (d.tag) {
      case 0x00: {  // application_descriptor
        if (p.size >= 1) {
          size_t pl = p[0];
          Json profiles = Json::array();
          for (size_t i = 1; i + 5 <= 1 + pl && i + 5 <= p.size; i += 5) {
            Json pr = Json::object();
            pr["application_profile"] = hex16(rd16(p.data + i));
            pr["version"] = strf("%d.%d.%d", p[i + 2], p[i + 3], p[i + 4]);
            profiles.push_back(pr);
          }
          f["profiles"] = profiles;
          size_t i = 1 + pl;
          if (i + 2 <= p.size) {
            f["service_bound_flag"] = (p[i] & 0x80) != 0;
            f["visibility"] = int((p[i] >> 5) & 3);
            f["application_priority"] = int(p[i + 1]);
            if (i + 2 < p.size) f["transport_protocol_labels"] = toHex(p.data + i + 2, p.size - i - 2);
          }
        }
        break;
      }
      case 0x01: {  // application_name
        Json names = Json::array();
        size_t i = 0;
        while (i + 4 <= p.size) {
          Json e = Json::object();
          e["language"] = languageCodeString(p.data + i);
          size_t l = p[i + 3];
          i += 4;
          if (i + l > p.size) break;
          std::string nm = dvbTextToUtf8(p.data + i, l);
          e["name"] = nm;
          if (app && app->name.empty()) app->name = nm;
          i += l;
          names.push_back(e);
        }
        f["names"] = names;
        break;
      }
      case 0x02: {  // transport_protocol
        if (p.size >= 3) {
          uint16_t proto = rd16(p.data);
          f["protocol_id"] = hex16(proto);
          f["protocol_name"] = proto == 0x0001 ? "object carousel" : (proto == 0x0002 ? "IP via DVB multiprotocol" : (proto == 0x0003 ? "HTTP" : "other"));
          f["transport_protocol_label"] = int(p[2]);
          if (proto == 0x0003 && p.size >= 4) {
            size_t ul = p[3];
            if (4 + ul <= p.size) {
              urlBase = std::string(reinterpret_cast<const char*>(p.data + 4), ul);
              f["URL_base"] = urlBase;
              size_t i = 4 + ul;
              if (i < p.size) {
                int cnt = p[i++];
                Json exts = Json::array();
                for (int k = 0; k < cnt && i < p.size; ++k) {
                  size_t el = p[i++];
                  if (i + el > p.size) break;
                  exts.push_back(std::string(reinterpret_cast<const char*>(p.data + i), el));
                  i += el;
                }
                f["URL_extensions"] = exts;
              }
            }
          } else if (proto == 0x0001 && p.size >= 4) {
            bool remote = (p[3] & 0x80) != 0;
            f["remote_connection"] = remote;
            size_t i = 4;
            if (remote && i + 6 <= p.size) {
              f["original_network_id"] = int(rd16(p.data + i));
              f["transport_stream_id"] = int(rd16(p.data + i + 2));
              f["service_id"] = int(rd16(p.data + i + 4));
              i += 6;
            }
            if (i < p.size) f["component_tag"] = int(p[i]);
          } else if (p.size > 3) {
            f["selector"] = toHex(p.data + 3, p.size - 3);
          }
        }
        break;
      }
      case 0x15: {  // simple_application_location
        path = std::string(reinterpret_cast<const char*>(p.data), p.size);
        f["initial_path"] = path;
        break;
      }
      case 0x16: {
        if (p.size >= 1) f["usage_type"] = hex8(p[0]);
        break;
      }
      case 0x17: {
        if (p.size >= 1) {
          int cnt = p[0];
          Json ext = Json::array();
          size_t i = 1;
          for (int k = 0; k < cnt && i < p.size; ++k) {
            size_t l = p[i++];
            if (i + l > p.size) break;
            ext.push_back(std::string(reinterpret_cast<const char*>(p.data + i), l));
            i += l;
          }
          f["boundary_extensions"] = ext;
        }
        break;
      }
      default:
        f["raw"] = toHex(p.data, p.size);
        break;
    }
    dj["fields"] = f;
    arr.push_back(dj);
  }
  if (app && !urlBase.empty()) app->url = urlBase + path;
  return arr;
}

bool parseAit(const Section& s, AitTable* out) {
  if (s.tableId != kTidAit) return false;
  ByteView p = s.payload();
  if (p.size < 4) return false;
  out->testApplicationFlag = (s.tableIdExtension & 0x8000) != 0;
  out->applicationType = uint16_t(s.tableIdExtension & 0x7FFF);
  out->version = s.version;
  size_t cdl = rd16(p.data) & 0x0FFF;
  size_t i = 2;
  if (i + cdl + 2 > p.size) return false;
  out->commonDescriptorsRaw.assign(p.data + i, p.data + i + cdl);
  i += cdl;
  size_t all = rd16(p.data + i) & 0x0FFF;
  i += 2;
  size_t end = i + all;
  if (end > p.size) end = p.size;
  out->applications.clear();
  while (i + 9 <= end) {
    AitApplication app;
    app.organisationId = rd32(p.data + i);
    app.applicationId = rd16(p.data + i + 4);
    app.controlCode = p.data[i + 6];
    app.controlCodeName = aitControlCodeName(app.controlCode);
    size_t dl = rd16(p.data + i + 7) & 0x0FFF;
    i += 9;
    if (i + dl > end) break;
    app.descriptorsRaw.assign(p.data + i, p.data + i + dl);
    aitDescriptorsToJson(app.descriptorsRaw, &app);  // fills name/url
    i += dl;
    out->applications.push_back(std::move(app));
  }
  return true;
}

Json AitTable::toJson() const {
  Json j = Json::object();
  j["application_type"] = hex16(applicationType);
  j["application_type_name"] = applicationType == 0x0010 ? "HbbTV" : (applicationType == 0x0001 ? "MHP DVB-J" : (applicationType == 0x0002 ? "MHP DVB-HTML" : "other"));
  j["test_application_flag"] = testApplicationFlag;
  j["version"] = int(version);
  j["common_descriptors"] = aitDescriptorsToJson(commonDescriptorsRaw, nullptr);
  Json arr = Json::array();
  for (auto& a : applications) {
    Json e = Json::object();
    e["organisation_id"] = strf("0x%08X", a.organisationId);
    e["application_id"] = hex16(a.applicationId);
    e["application_control_code"] = a.controlCodeName;
    e["name"] = a.name;
    e["url"] = a.url;
    AitApplication tmp;
    e["descriptors"] = aitDescriptorsToJson(a.descriptorsRaw, &tmp);
    arr.push_back(e);
  }
  j["applications"] = arr;
  return j;
}

// ---------------------------------------------------------------------------------------- generic tree

Json sectionToJson(const Section& s) {
  Json j = sectionHeaderJson(s);
  const uint8_t tid = s.tableId;
  const uint16_t pid = s.pid;
  std::vector<const Section*> one{&s};
  if (tid == kTidPat && pid == kPidPat) {
    PatTable t;
    if (parsePat(one, &t)) j["pat"] = t.toJson();
    return j;
  }
  if (tid == kTidCat && pid == kPidCat) {
    CatTable t;
    if (parseCat(one, &t)) j["cat"] = t.toJson();
    return j;
  }
  if (tid == kTidPmt) {
    PmtTable t;
    if (parsePmt(s, &t)) j["pmt"] = t.toJson();
    return j;
  }
  if (tid == kTidTsdt && pid == kPidTsdt) {
    TsdtTable t;
    if (parseTsdt(one, &t)) j["tsdt"] = t.toJson();
    return j;
  }
  if (tid == kTidScte35) {
    SpliceInfoSection sis;
    if (parseSpliceInfoSection(s, &sis)) j["scte35"] = sis.toJson();
    return j;
  }
  if (tid == kTidNitActual || tid == kTidNitOther) {
    NitTable t;
    if (parseNit(one, &t)) j["nit"] = t.toJson();
    return j;
  }
  if (tid == kTidSdtActual || tid == kTidSdtOther) {
    SdtTable t;
    if (parseSdt(one, &t)) j["sdt"] = t.toJson();
    return j;
  }
  if (tid == kTidBat) {
    BatTable t;
    if (parseBat(one, &t)) j["bat"] = t.toJson();
    return j;
  }
  if (isEitTableId(tid)) {
    EitTable t;
    if (parseEit(s, &t)) j["eit"] = t.toJson();
    return j;
  }
  if (tid == kTidTdt) {
    TdtTable t;
    if (parseTdt(s, &t)) j["tdt"] = t.toJson();
    return j;
  }
  if (tid == kTidTot) {
    TotTable t;
    if (parseTot(s, &t)) j["tot"] = t.toJson();
    return j;
  }
  if (tid == kTidRst) {
    RstTable t;
    if (parseRst(s, &t)) j["rst"] = t.toJson();
    return j;
  }
  if (tid == kTidSt) {
    j["stuffing_bytes"] = int(s.payload().size);
    return j;
  }
  if (tid == kTidDit) {
    DitTable t;
    if (parseDit(s, &t)) j["dit"] = t.toJson();
    return j;
  }
  if (tid == kTidSit) {
    SitTable t;
    if (parseSit(s, &t)) j["sit"] = t.toJson();
    return j;
  }
  if (tid == kTidAit) {
    AitTable t;
    if (parseAit(s, &t)) j["ait"] = t.toJson();
    return j;
  }
  if (tid == kTidAtscMgt) {
    MgtTable t;
    if (parseMgt(s, &t)) j["mgt"] = t.toJson();
    return j;
  }
  if (tid == kTidAtscTvct || tid == kTidAtscCvct) {
    VctTable t;
    if (parseVct(s, &t)) j["vct"] = t.toJson();
    return j;
  }
  if (tid == kTidAtscRrt) {
    RrtTable t;
    if (parseRrt(s, &t)) j["rrt"] = t.toJson();
    return j;
  }
  if (tid == kTidAtscEit) {
    AtscEitTable t;
    if (parseAtscEit(s, &t)) j["atsc_eit"] = t.toJson();
    return j;
  }
  if (tid == kTidAtscEtt) {
    EttTable t;
    if (parseEtt(s, &t)) j["ett"] = t.toJson();
    return j;
  }
  if (tid == kTidAtscStt) {
    SttTable t;
    if (parseStt(s, &t)) j["stt"] = t.toJson();
    return j;
  }
  if (tid == kTidAtscDcct) {
    j["dcct"] = dcctToJson(s);
    return j;
  }
  if (tid == kTidAtscDccsct) {
    j["dccsct"] = dccsctToJson(s);
    return j;
  }
  ByteView p = s.payload();
  j["payload_hex"] = toHex(p.data, p.size);
  return j;
}

}  // namespace ts
}  // namespace mats
