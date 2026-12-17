#include "mats/ts/Scte35.h"

#include "mats/core/BitReader.h"
#include "mats/core/Bytes.h"
#include "mats/core/Crc32.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace ts {

std::string scte35CommandName(uint8_t t) {
  switch (t) {
    case 0x00: return "splice_null";
    case 0x04: return "splice_schedule";
    case 0x05: return "splice_insert";
    case 0x06: return "time_signal";
    case 0x07: return "bandwidth_reservation";
    case 0xFF: return "private_command";
    default: return "reserved";
  }
}

std::string scte35SegmentationTypeName(uint8_t t) {
  switch (t) {
    case 0x00: return "Not Indicated";
    case 0x01: return "Content Identification";
    case 0x10: return "Program Start";
    case 0x11: return "Program End";
    case 0x12: return "Program Early Termination";
    case 0x13: return "Program Breakaway";
    case 0x14: return "Program Resumption";
    case 0x15: return "Program Runover Planned";
    case 0x16: return "Program Runover Unplanned";
    case 0x17: return "Program Overlap Start";
    case 0x18: return "Program Blackout Override";
    case 0x19: return "Program Join";
    case 0x20: return "Chapter Start";
    case 0x21: return "Chapter End";
    case 0x22: return "Break Start";
    case 0x23: return "Break End";
    case 0x24: return "Opening Credit Start";
    case 0x25: return "Opening Credit End";
    case 0x26: return "Closing Credit Start";
    case 0x27: return "Closing Credit End";
    case 0x30: return "Provider Advertisement Start";
    case 0x31: return "Provider Advertisement End";
    case 0x32: return "Distributor Advertisement Start";
    case 0x33: return "Distributor Advertisement End";
    case 0x34: return "Provider Placement Opportunity Start";
    case 0x35: return "Provider Placement Opportunity End";
    case 0x36: return "Distributor Placement Opportunity Start";
    case 0x37: return "Distributor Placement Opportunity End";
    case 0x38: return "Provider Overlay Placement Opportunity Start";
    case 0x39: return "Provider Overlay Placement Opportunity End";
    case 0x3A: return "Distributor Overlay Placement Opportunity Start";
    case 0x3B: return "Distributor Overlay Placement Opportunity End";
    case 0x3C: return "Provider Promo Start";
    case 0x3D: return "Provider Promo End";
    case 0x3E: return "Distributor Promo Start";
    case 0x3F: return "Distributor Promo End";
    case 0x40: return "Unscheduled Event Start";
    case 0x41: return "Unscheduled Event End";
    case 0x42: return "Alternate Content Opportunity Start";
    case 0x43: return "Alternate Content Opportunity End";
    case 0x44: return "Provider Ad Block Start";
    case 0x45: return "Provider Ad Block End";
    case 0x46: return "Distributor Ad Block Start";
    case 0x47: return "Distributor Ad Block End";
    case 0x50: return "Network Start";
    case 0x51: return "Network End";
    default: return "reserved";
  }
}

std::string scte35UpidTypeName(uint8_t t) {
  switch (t) {
    case 0x00: return "Not Used";
    case 0x01: return "User Defined (deprecated)";
    case 0x02: return "ISCI (deprecated)";
    case 0x03: return "Ad-ID";
    case 0x04: return "UMID";
    case 0x05: return "ISAN (deprecated)";
    case 0x06: return "ISAN";
    case 0x07: return "TID";
    case 0x08: return "AiringID (TI)";
    case 0x09: return "ADI";
    case 0x0A: return "EIDR";
    case 0x0B: return "ATSC Content Identifier";
    case 0x0C: return "MPU";
    case 0x0D: return "MID";
    case 0x0E: return "ADS Information";
    case 0x0F: return "URI";
    case 0x10: return "UUID";
    case 0x11: return "SCR";
    default: return "reserved";
  }
}

std::string scte35DeviceRestrictionsName(uint8_t v) {
  switch (v & 3) {
    case 0: return "Restrict Group 0";
    case 1: return "Restrict Group 1";
    case 2: return "Restrict Group 2";
    default: return "None";
  }
}

std::string scte35DescriptorName(uint8_t tag) {
  switch (tag) {
    case 0x00: return "avail_descriptor";
    case 0x01: return "DTMF_descriptor";
    case 0x02: return "segmentation_descriptor";
    case 0x03: return "time_descriptor";
    case 0x04: return "audio_descriptor";
    default: return tag >= 0xC0 ? "user_private" : "reserved";
  }
}

std::vector<uint8_t> base64Decode(const std::string& in) {
  std::vector<uint8_t> out;
  uint32_t val = 0;  // only the low bits are ever consumed; masked below to avoid overflow
  int bits = -8;
  for (char ch : in) {
    int c;
    if (ch >= 'A' && ch <= 'Z') c = ch - 'A';
    else if (ch >= 'a' && ch <= 'z') c = ch - 'a' + 26;
    else if (ch >= '0' && ch <= '9') c = ch - '0' + 52;
    else if (ch == '+' || ch == '-') c = 62;
    else if (ch == '/' || ch == '_') c = 63;
    else if (ch == '=') break;
    else continue;
    val = ((val << 6) | uint32_t(c)) & 0xFFFFFFu;
    bits += 6;
    if (bits >= 0) {
      out.push_back(uint8_t((val >> bits) & 0xFF));
      bits -= 8;
    }
  }
  return out;
}

bool SpliceInfoSection::hasSpliceTime() const {
  if (spliceCommandType == 0x05) return !spliceInsert.cancel && !spliceInsert.spliceImmediate && spliceInsert.spliceTime.timeSpecified;
  if (spliceCommandType == 0x06) return timeSignal.timeSpecified;
  return false;
}

int64_t SpliceInfoSection::effectiveSplicePts() const {
  if (!hasSpliceTime()) return kInvalidTimestamp;
  int64_t t = spliceCommandType == 0x05 ? spliceInsert.spliceTime.pts : timeSignal.pts;
  return (t + ptsAdjustment) & (kPtsWrap - 1);
}

static bool readSpliceTime(BitReader& br, Scte35SpliceTime* st) {
  st->timeSpecified = br.flag();
  if (st->timeSpecified) {
    br.skip(6);
    st->pts = int64_t(br.u64(33));
  } else {
    br.skip(7);
    st->pts = kInvalidTimestamp;
  }
  return !br.overrun();
}

static void readBreakDuration(BitReader& br, Scte35BreakDuration* bd) {
  bd->present = true;
  bd->autoReturn = br.flag();
  br.skip(6);
  bd->duration = int64_t(br.u64(33));
}

static std::string upidToText(uint8_t type, const std::vector<uint8_t>& u) {
  bool printable = !u.empty();
  for (uint8_t c : u)
    if (c < 0x20 || c > 0x7E) {
      printable = false;
      break;
    }
  if (type == 0x0F || type == 0x03 || type == 0x02 || type == 0x01 || type == 0x09 || type == 0x0E || type == 0x07) {
    if (printable) return std::string(u.begin(), u.end());
  }
  if (type == 0x08 && u.size() == 8) return strf("0x%016llX", static_cast<unsigned long long>(rd64(u.data())));
  if (type == 0x0A && u.size() == 12) {
    // EIDR: 2 byte prefix + 8 byte suffix (compact binary) -> "10.5240/XXXX-XXXX-XXXX-XXXX-XXXX-C"
    std::string s = strf("10.%d/", rd16(u.data()));
    for (int i = 0; i < 4; ++i) {
      if (i) s += "-";
      s += strf("%02X%02X", u[2 + i * 2], u[3 + i * 2]);
    }
    s += strf("-%02X", u[10]);  // simplification: check digit byte not computed
    return s;
  }
  if (type == 0x10 && u.size() == 16) {
    return strf("%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
  }
  if (printable) return std::string(u.begin(), u.end());
  return "0x" + toHex(u);
}

static Json upidJson(uint8_t type, const std::vector<uint8_t>& u) {
  Json j = Json::object();
  j["type"] = strf("0x%02X", type);
  j["type_name"] = scte35UpidTypeName(type);
  j["length"] = int(u.size());
  j["value"] = upidToText(type, u);
  if (type == 0x0D) {  // MID: nested UPIDs
    Json subs = Json::array();
    size_t i = 0;
    while (i + 2 <= u.size()) {
      uint8_t st = u[i];
      size_t sl = u[i + 1];
      if (i + 2 + sl > u.size()) break;
      std::vector<uint8_t> sub(u.begin() + std::ptrdiff_t(i + 2), u.begin() + std::ptrdiff_t(i + 2 + sl));
      subs.push_back(upidJson(st, sub));
      i += 2 + sl;
    }
    j["sub_upids"] = subs;
  }
  if (type == 0x0C && u.size() >= 4) {
    j["format_identifier"] = fourcc(rd32(u.data()));
    if (u.size() > 4) j["private_data"] = toHex(u.data() + 4, u.size() - 4);
  }
  return j;
}

static bool parseSegmentation(const uint8_t* b, size_t n, Scte35Segmentation* s, Json& f) {
  // b points after identifier (CUEI)
  BitReader br(b, n);
  if (n < 5) return false;
  s->eventId = br.u(32);
  s->cancel = br.flag();
  s->eventIdCompliance = br.flag();
  br.skip(6);
  f["segmentation_event_id"] = strf("0x%08X", s->eventId);
  f["segmentation_event_cancel_indicator"] = s->cancel;
  f["segmentation_event_id_compliance_indicator"] = s->eventIdCompliance;
  if (s->cancel) return true;
  if (br.bitsLeft() < 8) return false;
  s->programSegmentation = br.flag();
  s->durationFlag = br.flag();
  s->deliveryNotRestricted = br.flag();
  f["program_segmentation_flag"] = s->programSegmentation;
  f["segmentation_duration_flag"] = s->durationFlag;
  f["delivery_not_restricted_flag"] = s->deliveryNotRestricted;
  if (!s->deliveryNotRestricted) {
    s->webDeliveryAllowed = br.flag();
    s->noRegionalBlackout = br.flag();
    s->archiveAllowed = br.flag();
    s->deviceRestrictions = uint8_t(br.u(2));
    f["web_delivery_allowed_flag"] = s->webDeliveryAllowed;
    f["no_regional_blackout_flag"] = s->noRegionalBlackout;
    f["archive_allowed_flag"] = s->archiveAllowed;
    f["device_restrictions"] = scte35DeviceRestrictionsName(s->deviceRestrictions);
  } else {
    br.skip(5);
  }
  if (!s->programSegmentation) {
    int cc = int(br.u(8));
    Json comps = Json::array();
    for (int i = 0; i < cc && br.bitsLeft() >= 48; ++i) {
      Scte35Segmentation::Comp c;
      c.componentTag = uint8_t(br.u(8));
      br.skip(7);
      c.ptsOffset = int64_t(br.u64(33));
      s->components.push_back(c);
      Json cj = Json::object();
      cj["component_tag"] = int(c.componentTag);
      cj["pts_offset"] = double(c.ptsOffset);
      comps.push_back(cj);
    }
    f["components"] = comps;
  }
  if (s->durationFlag) {
    if (br.bitsLeft() < 40) return false;
    s->duration = int64_t(br.u64(40));
    f["segmentation_duration"] = double(s->duration);
    f["segmentation_duration_seconds"] = double(s->duration) / 90000.0;
  }
  if (br.bitsLeft() < 16) return false;
  s->upidType = uint8_t(br.u(8));
  size_t ul = br.u(8);
  s->upidTypeName = scte35UpidTypeName(s->upidType);
  if (br.bitsLeft() < ul * 8) return false;
  s->upid.resize(ul);
  for (size_t i = 0; i < ul; ++i) s->upid[i] = uint8_t(br.u(8));
  s->upidText = upidToText(s->upidType, s->upid);
  s->upidDecoded = upidJson(s->upidType, s->upid);
  f["segmentation_upid"] = s->upidDecoded;
  if (br.bitsLeft() < 24) return false;
  s->typeId = uint8_t(br.u(8));
  s->typeName = scte35SegmentationTypeName(s->typeId);
  s->segmentNum = uint8_t(br.u(8));
  s->segmentsExpected = uint8_t(br.u(8));
  f["segmentation_type_id"] = strf("0x%02X", s->typeId);
  f["segmentation_type"] = s->typeName;
  f["segment_num"] = int(s->segmentNum);
  f["segments_expected"] = int(s->segmentsExpected);
  if ((s->typeId == 0x34 || s->typeId == 0x36 || s->typeId == 0x38 || s->typeId == 0x3A) && br.bitsLeft() >= 16) {
    s->hasSubSegments = true;
    s->subSegmentNum = uint8_t(br.u(8));
    s->subSegmentsExpected = uint8_t(br.u(8));
    f["sub_segment_num"] = int(s->subSegmentNum);
    f["sub_segments_expected"] = int(s->subSegmentsExpected);
  }
  return !br.overrun();
}

static void parseDescriptors(const uint8_t* d, size_t n, SpliceInfoSection* out) {
  size_t i = 0;
  while (i + 2 <= n) {
    Scte35Descriptor desc;
    desc.tag = d[i];
    size_t len = d[i + 1];
    if (i + 2 + len > n) break;
    desc.raw.assign(d + i, d + i + 2 + len);
    desc.name = scte35DescriptorName(desc.tag);
    desc.fields = Json::object();
    const uint8_t* b = d + i + 2;
    if (len >= 4) {
      desc.identifier = rd32(b);
      desc.fields["identifier"] = fourcc(desc.identifier);
    }
    const uint8_t* body = b + 4;
    size_t bn = len >= 4 ? len - 4 : 0;
    switch (desc.tag) {
      case 0x00:  // avail
        if (bn >= 4) desc.fields["provider_avail_id"] = strf("0x%08X", rd32(body));
        break;
      case 0x01:  // DTMF
        if (bn >= 2) {
          desc.fields["preroll"] = double(body[0]) / 10.0;
          int cnt = body[1] >> 5;
          std::string chars;
          for (int k = 0; k < cnt && 2 + size_t(k) < bn; ++k) chars.push_back(char(body[2 + k]));
          desc.fields["dtmf_chars"] = chars;
        }
        break;
      case 0x02: {  // segmentation
        Scte35Segmentation seg;
        bool ok = parseSegmentation(body, bn, &seg, desc.fields);
        if (!ok) desc.fields["truncated"] = true;
        out->segmentations.push_back(seg);
        break;
      }
      case 0x03:  // time
        if (bn >= 16) {
          uint64_t tai = (uint64_t(rd16(body)) << 32) | rd32(body + 2);
          desc.fields["TAI_seconds"] = double(tai);
          desc.fields["TAI_ns"] = double(rd32(body + 6));
          desc.fields["UTC_offset"] = int(rd16(body + 10));
        }
        break;
      case 0x04: {  // audio
        if (bn >= 1) {
          int cnt = body[0] >> 4;
          Json comps = Json::array();
          for (int k = 0; k < cnt && 1 + size_t(k) * 5 + 5 <= bn; ++k) {
            const uint8_t* c = body + 1 + size_t(k) * 5;
            Json cj = Json::object();
            cj["component_tag"] = int(c[0]);
            cj["ISO_code"] = std::string(reinterpret_cast<const char*>(c + 1), 3);
            cj["Bit_Stream_Mode"] = int(c[4] >> 5);
            cj["Num_Channels"] = int((c[4] >> 1) & 0x0F);
            cj["Full_Srvc_Audio"] = (c[4] & 1) != 0;
            comps.push_back(cj);
          }
          desc.fields["components"] = comps;
        }
        break;
      }
      default:
        desc.fields["private_bytes"] = toHex(body, bn);
        break;
    }
    out->descriptors.push_back(std::move(desc));
    i += 2 + len;
  }
}

bool parseSpliceInfoSection(const uint8_t* d, size_t n, SpliceInfoSection* out) {
  *out = SpliceInfoSection();
  if (n < 14 + 4) return false;
  if (d[0] != 0xFC) return false;
  out->tableId = d[0];
  out->sectionSyntaxIndicator = (d[1] & 0x80) != 0;
  out->privateIndicator = (d[1] & 0x40) != 0;
  out->sapType = uint8_t((d[1] >> 4) & 3);
  out->sectionLength = uint16_t(((d[1] & 0x0F) << 8) | d[2]);
  size_t total = 3 + size_t(out->sectionLength);
  if (total > n) return false;
  n = total;
  out->crc32 = rd32(d + n - 4);
  out->crcValid = crc32Mpeg2(d, n) == 0;
  BitReader br(d + 3, n - 3 - 4);
  out->protocolVersion = uint8_t(br.u(8));
  out->encrypted = br.flag();
  out->encryptionAlgorithm = uint8_t(br.u(6));
  out->ptsAdjustment = int64_t(br.u64(33));
  out->cwIndex = uint8_t(br.u(8));
  out->tier = uint16_t(br.u(12));
  out->spliceCommandLength = uint16_t(br.u(12));
  out->spliceCommandType = uint8_t(br.u(8));
  out->commandName = scte35CommandName(out->spliceCommandType);
  if (br.overrun()) return false;
  if (out->encrypted) {
    out->parsedCommand = false;
    return true;  // cannot parse further
  }
  size_t cmdStart = br.bytePos();
  size_t cmdLen = out->spliceCommandLength;
  // 0xFFF means "not specified" in older versions: derive from the rest
  size_t afterCmdAvailable = br.sizeBytes() - cmdStart;
  if (cmdLen == 0xFFF || cmdLen > afterCmdAvailable) cmdLen = afterCmdAvailable;  // fallback: parse by structure
  switch (out->spliceCommandType) {
    case 0x00: break;  // splice_null
    case 0x04: {       // splice_schedule
      int cnt = int(br.u(8));
      for (int i = 0; i < cnt && !br.overrun(); ++i) {
        Scte35ScheduleEvent ev;
        ev.spliceEventId = br.u(32);
        ev.cancel = br.flag();
        br.skip(7);
        if (!ev.cancel) {
          ev.outOfNetwork = br.flag();
          ev.programSplice = br.flag();
          ev.durationFlag = br.flag();
          br.skip(5);
          if (ev.programSplice) {
            ev.utcSpliceTime = br.u(32);
          } else {
            int cc = int(br.u(8));
            for (int k = 0; k < cc && !br.overrun(); ++k) {
              Scte35Component c;
              c.componentTag = uint8_t(br.u(8));
              c.utcSpliceTime = br.u(32);
              ev.components.push_back(c);
            }
          }
          if (ev.durationFlag) readBreakDuration(br, &ev.breakDuration);
          ev.uniqueProgramId = uint16_t(br.u(16));
          ev.availNum = uint8_t(br.u(8));
          ev.availsExpected = uint8_t(br.u(8));
        }
        out->schedule.events.push_back(ev);
      }
      break;
    }
    case 0x05: {  // splice_insert
      Scte35SpliceInsert& si = out->spliceInsert;
      si.spliceEventId = br.u(32);
      si.cancel = br.flag();
      br.skip(7);
      if (!si.cancel) {
        si.outOfNetwork = br.flag();
        si.programSplice = br.flag();
        si.durationFlag = br.flag();
        si.spliceImmediate = br.flag();
        si.eventIdCompliance = br.flag();
        br.skip(3);
        if (si.programSplice && !si.spliceImmediate) readSpliceTime(br, &si.spliceTime);
        if (!si.programSplice) {
          int cc = int(br.u(8));
          for (int k = 0; k < cc && !br.overrun(); ++k) {
            Scte35Component c;
            c.componentTag = uint8_t(br.u(8));
            if (!si.spliceImmediate) readSpliceTime(br, &c.spliceTime);
            si.components.push_back(c);
          }
        }
        if (si.durationFlag) readBreakDuration(br, &si.breakDuration);
        si.uniqueProgramId = uint16_t(br.u(16));
        si.availNum = uint8_t(br.u(8));
        si.availsExpected = uint8_t(br.u(8));
      }
      break;
    }
    case 0x06:  // time_signal
      readSpliceTime(br, &out->timeSignal);
      break;
    case 0x07: break;  // bandwidth_reservation
    case 0xFF: {       // private_command
      out->privateCommand.identifier = br.u(32);
      size_t rem = cmdLen > 4 ? cmdLen - 4 : 0;
      for (size_t i = 0; i < rem && br.bitsLeft() >= 8; ++i) out->privateCommand.data.push_back(uint8_t(br.u(8)));
      break;
    }
    default:
      br.skipBytes(cmdLen);
      break;
  }
  if (br.overrun()) {
    out->parsedCommand = false;
    return true;
  }
  br.byteAlign();
  // honour declared command length when plausible
  if (out->spliceCommandLength != 0xFFF && cmdStart + out->spliceCommandLength <= br.sizeBytes() &&
      cmdStart + out->spliceCommandLength >= br.bytePos())
    br.seekByte(cmdStart + out->spliceCommandLength);
  if (br.bitsLeft() < 16) return true;
  size_t dll = br.u(16);
  size_t dstart = br.bytePos();
  if (dstart + dll > br.sizeBytes()) dll = br.sizeBytes() - dstart;
  parseDescriptors(d + 3 + dstart, dll, out);
  return true;
}

bool parseSpliceInfoSection(const Section& s, SpliceInfoSection* out) {
  return parseSpliceInfoSection(s.raw.data(), s.raw.size(), out);
}

static Json spliceTimeJson(const Scte35SpliceTime& t) {
  Json j = Json::object();
  j["time_specified_flag"] = t.timeSpecified;
  if (t.timeSpecified) {
    j["pts_time"] = double(t.pts);
    j["pts_time_hms"] = ptsToString(t.pts);
  }
  return j;
}

static Json breakDurationJson(const Scte35BreakDuration& b) {
  Json j = Json::object();
  j["auto_return"] = b.autoReturn;
  j["duration"] = double(b.duration);
  j["duration_seconds"] = double(b.duration) / 90000.0;
  return j;
}

Json SpliceInfoSection::toJson() const {
  Json j = Json::object();
  j["table_id"] = strf("0x%02X", tableId);
  j["section_syntax_indicator"] = sectionSyntaxIndicator;
  j["private_indicator"] = privateIndicator;
  j["sap_type"] = int(sapType);
  j["section_length"] = int(sectionLength);
  j["protocol_version"] = int(protocolVersion);
  j["encrypted_packet"] = encrypted;
  if (encrypted) j["encryption_algorithm"] = int(encryptionAlgorithm);
  j["pts_adjustment"] = double(ptsAdjustment);
  j["cw_index"] = int(cwIndex);
  j["tier"] = strf("0x%03X", tier);
  j["splice_command_length"] = int(spliceCommandLength);
  j["splice_command_type"] = strf("0x%02X", spliceCommandType);
  j["splice_command"] = commandName;
  if (!parsedCommand) j["command_parsed"] = false;
  switch (spliceCommandType) {
    case 0x05: {
      Json si = Json::object();
      si["splice_event_id"] = strf("0x%08X", spliceInsert.spliceEventId);
      si["splice_event_cancel_indicator"] = spliceInsert.cancel;
      if (!spliceInsert.cancel) {
        si["out_of_network_indicator"] = spliceInsert.outOfNetwork;
        si["program_splice_flag"] = spliceInsert.programSplice;
        si["duration_flag"] = spliceInsert.durationFlag;
        si["splice_immediate_flag"] = spliceInsert.spliceImmediate;
        si["event_id_compliance_flag"] = spliceInsert.eventIdCompliance;
        if (spliceInsert.programSplice && !spliceInsert.spliceImmediate) si["splice_time"] = spliceTimeJson(spliceInsert.spliceTime);
        if (!spliceInsert.components.empty()) {
          Json comps = Json::array();
          for (auto& c : spliceInsert.components) {
            Json cj = Json::object();
            cj["component_tag"] = int(c.componentTag);
            if (!spliceInsert.spliceImmediate) cj["splice_time"] = spliceTimeJson(c.spliceTime);
            comps.push_back(cj);
          }
          si["components"] = comps;
        }
        if (spliceInsert.durationFlag) si["break_duration"] = breakDurationJson(spliceInsert.breakDuration);
        si["unique_program_id"] = int(spliceInsert.uniqueProgramId);
        si["avail_num"] = int(spliceInsert.availNum);
        si["avails_expected"] = int(spliceInsert.availsExpected);
      }
      j["splice_insert"] = si;
      break;
    }
    case 0x04: {
      Json evs = Json::array();
      for (auto& ev : schedule.events) {
        Json e = Json::object();
        e["splice_event_id"] = strf("0x%08X", ev.spliceEventId);
        e["splice_event_cancel_indicator"] = ev.cancel;
        if (!ev.cancel) {
          e["out_of_network_indicator"] = ev.outOfNetwork;
          e["program_splice_flag"] = ev.programSplice;
          e["duration_flag"] = ev.durationFlag;
          if (ev.programSplice) e["utc_splice_time"] = double(ev.utcSpliceTime);
          Json comps = Json::array();
          for (auto& c : ev.components) {
            Json cj = Json::object();
            cj["component_tag"] = int(c.componentTag);
            cj["utc_splice_time"] = double(c.utcSpliceTime);
            comps.push_back(cj);
          }
          if (!ev.components.empty()) e["components"] = comps;
          if (ev.durationFlag) e["break_duration"] = breakDurationJson(ev.breakDuration);
          e["unique_program_id"] = int(ev.uniqueProgramId);
          e["avail_num"] = int(ev.availNum);
          e["avails_expected"] = int(ev.availsExpected);
        }
        evs.push_back(e);
      }
      j["splice_schedule"] = evs;
      break;
    }
    case 0x06:
      j["time_signal"] = spliceTimeJson(timeSignal);
      break;
    case 0xFF: {
      Json pc = Json::object();
      pc["identifier"] = fourcc(privateCommand.identifier);
      pc["private_bytes"] = toHex(privateCommand.data);
      j["private_command"] = pc;
      break;
    }
    default: break;
  }
  int64_t eff = effectiveSplicePts();
  if (eff != kInvalidTimestamp) {
    j["effective_splice_pts"] = double(eff);
    j["effective_splice_time"] = ptsToString(eff);
  }
  Json descs = Json::array();
  for (auto& d : descriptors) {
    Json dj = Json::object();
    dj["tag"] = strf("0x%02X", d.tag);
    dj["name"] = d.name;
    dj["fields"] = d.fields;
    descs.push_back(dj);
  }
  j["descriptors"] = descs;
  j["crc32"] = strf("0x%08X", crc32);
  j["crc_valid"] = crcValid;
  return j;
}

}  // namespace ts
}  // namespace mats
