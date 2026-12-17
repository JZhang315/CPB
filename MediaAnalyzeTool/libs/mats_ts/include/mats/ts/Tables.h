#pragma once
// Typed PSI/SI tables (ISO/IEC 13818-1, EN 300 468, TS 102 809 AIT) with Json trees for display.
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/ts/Descriptor.h"
#include "mats/ts/Section.h"
#include "mats/ts/StreamTypes.h"

namespace mats {
namespace ts {

// table_id values
constexpr uint8_t kTidPat = 0x00;
constexpr uint8_t kTidCat = 0x01;
constexpr uint8_t kTidPmt = 0x02;
constexpr uint8_t kTidTsdt = 0x03;
constexpr uint8_t kTidNitActual = 0x40;
constexpr uint8_t kTidNitOther = 0x41;
constexpr uint8_t kTidSdtActual = 0x42;
constexpr uint8_t kTidSdtOther = 0x46;
constexpr uint8_t kTidBat = 0x4A;
constexpr uint8_t kTidEitPfActual = 0x4E;
constexpr uint8_t kTidEitPfOther = 0x4F;
constexpr uint8_t kTidEitSchedActualFirst = 0x50;
constexpr uint8_t kTidEitSchedActualLast = 0x5F;
constexpr uint8_t kTidEitSchedOtherFirst = 0x60;
constexpr uint8_t kTidEitSchedOtherLast = 0x6F;
constexpr uint8_t kTidTdt = 0x70;
constexpr uint8_t kTidRst = 0x71;
constexpr uint8_t kTidSt = 0x72;
constexpr uint8_t kTidTot = 0x73;
constexpr uint8_t kTidAit = 0x74;
constexpr uint8_t kTidDit = 0x7E;
constexpr uint8_t kTidSit = 0x7F;
constexpr uint8_t kTidScte35 = 0xFC;
constexpr uint8_t kTidAtscMgt = 0xC7;
constexpr uint8_t kTidAtscTvct = 0xC8;
constexpr uint8_t kTidAtscCvct = 0xC9;
constexpr uint8_t kTidAtscRrt = 0xCA;
constexpr uint8_t kTidAtscEit = 0xCB;
constexpr uint8_t kTidAtscEtt = 0xCC;
constexpr uint8_t kTidAtscStt = 0xCD;
constexpr uint8_t kTidAtscDcct = 0xD3;
constexpr uint8_t kTidAtscDccsct = 0xD4;

// Human name of a table_id given the PID it was found on (PID disambiguates e.g. 0x7F SIT vs user tables).
std::string tableIdName(uint8_t tableId, uint16_t pid = 0xFFFF);
// Table family of a (pid, table_id) pair for descriptor decoding.
TableContext tableContextFor(uint8_t tableId, uint16_t pid);
bool isEitTableId(uint8_t tid);
bool isDvbSiPid(uint16_t pid);  // 0x10..0x1F

struct PatProgram {
  uint16_t programNumber = 0;
  uint16_t pid = 0;  // PMT PID, or network PID when programNumber == 0
};
struct PatTable {
  uint16_t transportStreamId = 0;
  uint8_t version = 0;
  std::vector<PatProgram> programs;
  Json toJson() const;
  int networkPid() const {
    for (auto& p : programs)
      if (p.programNumber == 0) return p.pid;
    return -1;
  }
};
// All functions accept the sections of one table version (any order). Return false when nothing could be parsed.
bool parsePat(const std::vector<const Section*>& sections, PatTable* out);
bool parsePat(const Section& s, PatTable* out);

struct CaEntry {
  uint16_t caSystemId = 0;
  uint16_t pid = 0;  // EMM PID (CAT) / ECM PID (PMT)
  std::vector<uint8_t> privateData;
};
struct CatTable {
  uint8_t version = 0;
  std::vector<uint8_t> descriptorsRaw;
  std::vector<CaEntry> caSystems;
  Json toJson() const;
};
bool parseCat(const std::vector<const Section*>& sections, CatTable* out);

struct PmtStream {
  uint8_t streamType = 0;
  uint16_t pid = 0;
  std::vector<uint8_t> descriptorsRaw;
  EsClassification classification;  // kind/codec/description/language
  std::vector<Descriptor> descriptors() const { return parseDescriptors(descriptorsRaw.data(), descriptorsRaw.size()); }
};
struct PmtTable {
  uint16_t programNumber = 0;
  uint8_t version = 0;
  uint16_t pcrPid = 0x1FFF;
  std::vector<uint8_t> programDescriptorsRaw;
  std::vector<PmtStream> streams;
  std::vector<CaEntry> ecmPids;  // CA descriptors found at program and ES level
  uint32_t registration = 0;     // program level registration (e.g. "HDMV", "CUEI")
  Json toJson() const;
};
bool parsePmt(const Section& s, PmtTable* out);

struct TsdtTable {
  uint8_t version = 0;
  std::vector<uint8_t> descriptorsRaw;
  Json toJson() const;
};
bool parseTsdt(const std::vector<const Section*>& sections, TsdtTable* out);

struct NitTransport {
  uint16_t transportStreamId = 0;
  uint16_t originalNetworkId = 0;
  std::vector<uint8_t> descriptorsRaw;
  std::string deliverySummary;  // e.g. "11.75000 GHz H 27.500 Msym/s DVB-S2"
};
struct NitTable {
  uint8_t tableId = kTidNitActual;  // 0x40 actual / 0x41 other
  uint16_t networkId = 0;
  uint8_t version = 0;
  std::string networkName;
  std::vector<uint8_t> networkDescriptorsRaw;
  std::vector<NitTransport> transports;
  Json toJson() const;
};
bool parseNit(const std::vector<const Section*>& sections, NitTable* out);

struct BatTable {
  uint16_t bouquetId = 0;
  uint8_t version = 0;
  std::string bouquetName;
  std::vector<uint8_t> bouquetDescriptorsRaw;
  std::vector<NitTransport> transports;
  Json toJson() const;
};
bool parseBat(const std::vector<const Section*>& sections, BatTable* out);

struct SdtService {
  uint16_t serviceId = 0;
  bool eitSchedule = false;
  bool eitPresentFollowing = false;
  uint8_t runningStatus = 0;
  bool freeCaMode = false;
  uint8_t serviceType = 0;
  std::string name;
  std::string provider;
  std::vector<uint8_t> descriptorsRaw;
};
struct SdtTable {
  uint8_t tableId = kTidSdtActual;  // 0x42 actual / 0x46 other
  uint16_t transportStreamId = 0;
  uint16_t originalNetworkId = 0;
  uint8_t version = 0;
  std::vector<SdtService> services;
  Json toJson() const;
};
bool parseSdt(const std::vector<const Section*>& sections, SdtTable* out);

struct EitEvent {
  uint16_t eventId = 0;
  std::string startTimeUtc;  // "YYYY-MM-DD HH:MM:SS" or "" when undefined (0xFFFFFFFFFF in NVOD)
  int64_t startUnix = -1;
  int durationSeconds = -1;
  uint8_t runningStatus = 0;
  bool freeCaMode = false;
  std::string language;
  std::string name;  // short_event_descriptor event name (UTF-8)
  std::string text;  // short event text
  std::string extendedText;  // concatenated extended_event text
  std::vector<uint8_t> descriptorsRaw;
};
// EIT is handled per section (schedule tables are large and segmented).
struct EitTable {
  uint8_t tableId = kTidEitPfActual;
  uint16_t serviceId = 0;
  uint16_t transportStreamId = 0;
  uint16_t originalNetworkId = 0;
  uint8_t version = 0;
  uint8_t sectionNumber = 0;
  uint8_t lastSectionNumber = 0;
  uint8_t segmentLastSectionNumber = 0;
  uint8_t lastTableId = 0;
  std::vector<EitEvent> events;
  bool isPresentFollowing() const { return tableId == kTidEitPfActual || tableId == kTidEitPfOther; }
  bool isActual() const { return tableId == kTidEitPfActual || (tableId >= kTidEitSchedActualFirst && tableId <= kTidEitSchedActualLast); }
  Json toJson() const;
};
bool parseEit(const Section& s, EitTable* out);

struct TdtTable {
  std::string utc;
  int64_t unixTime = -1;
  Json toJson() const;
};
bool parseTdt(const Section& s, TdtTable* out);

struct TotTable {
  std::string utc;
  int64_t unixTime = -1;
  std::vector<uint8_t> descriptorsRaw;  // local_time_offset descriptors
  bool crcValid = true;
  Json toJson() const;
};
bool parseTot(const Section& s, TotTable* out);

struct RstEvent {
  uint16_t transportStreamId = 0, originalNetworkId = 0, serviceId = 0, eventId = 0;
  uint8_t runningStatus = 0;
};
struct RstTable {
  std::vector<RstEvent> events;
  Json toJson() const;
};
bool parseRst(const Section& s, RstTable* out);

struct DitTable {
  bool transitionFlag = false;
  Json toJson() const;
};
bool parseDit(const Section& s, DitTable* out);

struct SitService {
  uint16_t serviceId = 0;
  uint8_t runningStatus = 0;
  std::vector<uint8_t> descriptorsRaw;
};
struct SitTable {
  uint8_t version = 0;
  std::vector<uint8_t> transmissionInfoDescriptorsRaw;
  std::vector<SitService> services;
  Json toJson() const;
};
bool parseSit(const Section& s, SitTable* out);

// AIT (TS 102 809) - basic application list.
struct AitApplication {
  uint32_t organisationId = 0;
  uint16_t applicationId = 0;
  uint8_t controlCode = 0;
  std::string controlCodeName;
  std::string name;  // application_name_descriptor
  std::string url;   // transport_protocol (HTTP) base URL + simple_application_location
  std::vector<uint8_t> descriptorsRaw;
};
struct AitTable {
  uint16_t applicationType = 0;
  uint8_t version = 0;
  bool testApplicationFlag = false;
  std::vector<uint8_t> commonDescriptorsRaw;
  std::vector<AitApplication> applications;
  Json toJson() const;
};
bool parseAit(const Section& s, AitTable* out);

// Generic decoder: builds the display tree for any known table (PSI/SI/PSIP/SCTE-35) or a generic header + hex dump.
Json sectionToJson(const Section& s);
// Common header part of the tree ({table_id, name, pid, section_syntax, length, ...}).
Json sectionHeaderJson(const Section& s);

}  // namespace ts
}  // namespace mats
