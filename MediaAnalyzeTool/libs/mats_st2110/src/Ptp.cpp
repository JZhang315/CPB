#include "mats/st2110/Ptp.h"

#include <algorithm>
#include <cmath>

#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace st2110 {

const char* ptpMessageTypeName(int t) {
  switch (t) {
    case 0x0: return "Sync";
    case 0x1: return "Delay_Req";
    case 0x2: return "Pdelay_Req";
    case 0x3: return "Pdelay_Resp";
    case 0x8: return "Follow_Up";
    case 0x9: return "Delay_Resp";
    case 0xA: return "Pdelay_Resp_Follow_Up";
    case 0xB: return "Announce";
    case 0xC: return "Signaling";
    case 0xD: return "Management";
    default: break;
  }
  return "Reserved";
}

const char* ptpClockAccuracyName(int a) {
  switch (a) {
    case 0x20: return "25 ns";
    case 0x21: return "100 ns";
    case 0x22: return "250 ns";
    case 0x23: return "1 us";
    case 0x24: return "2.5 us";
    case 0x25: return "10 us";
    case 0x26: return "25 us";
    case 0x27: return "100 us";
    case 0x28: return "250 us";
    case 0x29: return "1 ms";
    case 0x2A: return "2.5 ms";
    case 0x2B: return "10 ms";
    case 0x2C: return "25 ms";
    case 0x2D: return "100 ms";
    case 0x2E: return "250 ms";
    case 0x2F: return "1 s";
    case 0x30: return "10 s";
    case 0x31: return "> 10 s";
    case 0xFE: return "unknown";
    default: break;
  }
  return "reserved";
}

const char* ptpTimeSourceName(int s) {
  switch (s) {
    case 0x10: return "ATOMIC_CLOCK";
    case 0x20: return "GPS";
    case 0x30: return "TERRESTRIAL_RADIO";
    case 0x40: return "PTP";
    case 0x50: return "NTP";
    case 0x60: return "HAND_SET";
    case 0x90: return "OTHER";
    case 0xA0: return "INTERNAL_OSCILLATOR";
    default: break;
  }
  return "reserved";
}

std::string ptpClockIdentityToString(uint64_t id) {
  return strf("%02X-%02X-%02X-%02X-%02X-%02X-%02X-%02X", unsigned(id >> 56) & 0xFF, unsigned(id >> 48) & 0xFF,
              unsigned(id >> 40) & 0xFF, unsigned(id >> 32) & 0xFF, unsigned(id >> 24) & 0xFF,
              unsigned(id >> 16) & 0xFF, unsigned(id >> 8) & 0xFF, unsigned(id) & 0xFF);
}

std::string PtpPortIdentity::toString() const {
  return ptpClockIdentityToString(clockIdentity) + "/" + std::to_string(portNumber);
}

namespace {
PtpTimestamp readTs(const uint8_t* p) {
  PtpTimestamp t;
  t.seconds = (uint64_t(rd16(p)) << 32) | rd32(p + 2);
  t.nanoseconds = rd32(p + 6);
  return t;
}
PtpPortIdentity readPort(const uint8_t* p) {
  PtpPortIdentity id;
  id.clockIdentity = rd64(p);
  id.portNumber = rd16(p + 8);
  return id;
}
}  // namespace

bool parsePtp(const uint8_t* d, size_t size, PtpMessage* out) {
  if (size < 34) return false;
  PtpMessage m;
  PtpHeader& h = m.header;
  h.transportSpecific = d[0] >> 4;
  h.messageType = d[0] & 0x0F;
  h.version = d[1] & 0x0F;
  h.minorVersion = d[1] >> 4;
  if (h.version != 2) return false;
  h.messageLength = rd16(d + 2);
  h.domain = d[4];
  h.flags = rd16(d + 6);
  h.correctionRaw = int64_t(rd64(d + 8));
  h.source = readPort(d + 20);
  h.sequenceId = rd16(d + 30);
  h.control = d[32];
  h.logMessageInterval = int(int8_t(d[33]));
  switch (h.messageType) {
    case 0x0: case 0x1: case 0x8: case 0x2:
      if (size < 44) return false;
      m.timestamp = readTs(d + 34);
      break;
    case 0x9: case 0x3: case 0xA:
      if (size < 54) return false;
      m.timestamp = readTs(d + 34);
      m.requestingPort = readPort(d + 44);
      break;
    case 0xB: {
      if (size < 64) return false;
      PtpAnnounce& a = m.announce;
      a.originTimestamp = readTs(d + 34);
      a.currentUtcOffset = int(int16_t(rd16(d + 44)));
      a.priority1 = d[47];
      a.clockClass = d[48];
      a.clockAccuracy = d[49];
      a.offsetScaledLogVariance = rd16(d + 50);
      a.priority2 = d[52];
      a.grandmasterIdentity = rd64(d + 53);
      a.stepsRemoved = rd16(d + 61);
      a.timeSource = d[63];
      m.timestamp = a.originTimestamp;
      break;
    }
    case 0xC:
      if (size < 44) return false;
      m.targetPort = readPort(d + 34);
      if (size >= 46) m.tlvType = rd16(d + 44);
      break;
    case 0xD:
      if (size < 48) return false;
      m.targetPort = readPort(d + 34);
      m.actionField = d[46] & 0x0F;
      if (size >= 54) {
        m.tlvType = rd16(d + 48);
        m.managementId = rd16(d + 52);
      }
      break;
    default:
      break;
  }
  *out = m;
  return true;
}

int ptpCompareAnnounce(const PtpAnnounce& a, const PtpAnnounce& b) {
  if (a.grandmasterIdentity == b.grandmasterIdentity) return a.stepsRemoved - b.stepsRemoved;
  if (a.priority1 != b.priority1) return a.priority1 - b.priority1;
  if (a.clockClass != b.clockClass) return a.clockClass - b.clockClass;
  if (a.clockAccuracy != b.clockAccuracy) return a.clockAccuracy - b.clockAccuracy;
  if (a.offsetScaledLogVariance != b.offsetScaledLogVariance)
    return a.offsetScaledLogVariance - b.offsetScaledLogVariance;
  if (a.priority2 != b.priority2) return a.priority2 - b.priority2;
  return a.grandmasterIdentity < b.grandmasterIdentity ? -1 : 1;
}

double PtpTypeCounter::ratePerSec() const {
  if (count < 2 || lastNs <= firstNs) return 0.0;
  return double(count - 1) * 1e9 / double(lastNs - firstNs);
}

namespace {
Json announceJson(const PtpAnnounce& a) {
  Json j = Json::object();
  j["grandmasterIdentity"] = ptpClockIdentityToString(a.grandmasterIdentity);
  j["priority1"] = a.priority1;
  j["clockClass"] = a.clockClass;
  j["clockAccuracy"] = strf("0x%02X", a.clockAccuracy);
  j["clockAccuracyName"] = ptpClockAccuracyName(a.clockAccuracy);
  j["offsetScaledLogVariance"] = strf("0x%04X", a.offsetScaledLogVariance);
  j["priority2"] = a.priority2;
  j["stepsRemoved"] = a.stepsRemoved;
  j["timeSource"] = ptpTimeSourceName(a.timeSource);
  j["currentUtcOffset"] = a.currentUtcOffset;
  return j;
}
}  // namespace

Json PtpDomainStats::toJson() const {
  Json j = Json::object();
  j["domain"] = domain;
  j["messages"] = messages;
  Json t = Json::object();
  for (int i = 0; i < 16; ++i) {
    const PtpTypeCounter& c = types[size_t(i)];
    if (!c.count) continue;
    Json x = Json::object();
    x["count"] = c.count;
    x["ratePerSec"] = c.ratePerSec();
    x["logMessageInterval"] = c.logInterval;
    x["sequenceErrors"] = c.sequenceErrors;
    t[ptpMessageTypeName(i)] = x;
  }
  j["messageTypes"] = t;
  if (hasGrandmaster) {
    Json g = announceJson(grandmaster.announce);
    g["port"] = grandmaster.port.toString();
    j["grandmaster"] = g;
  }
  j["grandmasterChanges"] = grandmasterChanges;
  Json ms = Json::array();
  for (const auto& m : masters) {
    Json x = announceJson(m.announce);
    x["port"] = m.port.toString();
    x["announces"] = m.announces;
    x["best"] = m.best;
    ms.push_back(x);
  }
  j["announcers"] = ms;
  j["twoStep"] = twoStep;
  j["ptpTimescale"] = ptpTimescale;
  j["utcOffsetValid"] = utcOffsetValid;
  j["currentUtcOffset"] = currentUtcOffset;
  j["slaves"] = int(slaves.size());
  Json e = Json::object();
  e["valid"] = estimateValid;
  e["estimated"] = true;
  e["offsetNs"] = offsetNs;
  e["meanPathDelayNs"] = meanPathDelayNs;
  e["offsetMinNs"] = offsetStats.min();
  e["offsetMaxNs"] = offsetStats.max();
  e["delayMinNs"] = delayStats.min();
  e["delayMaxNs"] = delayStats.max();
  e["note"] = estimateNote;
  j["estimate"] = e;
  return j;
}

Json PtpStats::toJson() const {
  Json j = Json::object();
  j["packets"] = packets;
  j["parseErrors"] = parseErrors;
  Json d = Json::array();
  for (const auto& x : domains) d.push_back(x.toJson());
  j["domains"] = d;
  return j;
}

PtpDomainStats& PtpAnalyzer::domain(int d) {
  for (auto& x : st_.domains)
    if (x.domain == d) return x;
  PtpDomainStats s;
  s.domain = d;
  st_.domains.push_back(s);
  return st_.domains.back();
}

void PtpAnalyzer::resetCounters() {
  PtpStats fresh;
  for (const auto& d : st_.domains) {
    PtpDomainStats x;
    x.domain = d.domain;
    x.masters = d.masters;
    for (auto& m : x.masters) m.announces = 0;
    x.hasGrandmaster = d.hasGrandmaster;
    x.grandmaster = d.grandmaster;
    fresh.domains.push_back(x);
  }
  st_ = fresh;
  lastSeq_.clear();
}

void PtpAnalyzer::updateBest(PtpDomainStats& d, int64_t t) {
  int best = -1;
  for (size_t i = 0; i < d.masters.size(); ++i) {
    d.masters[i].best = false;
    // announcers silent for more than 8 s (> 3 announce intervals at the slowest common rates) are not qualified
    if (t - d.masters[i].lastSeenNs > 8000000000LL) continue;
    if (best < 0 || ptpCompareAnnounce(d.masters[i].announce, d.masters[size_t(best)].announce) < 0) best = int(i);
  }
  if (best < 0) return;
  PtpMasterInfo& b = d.masters[size_t(best)];
  b.best = true;
  if (d.hasGrandmaster && d.grandmaster.announce.grandmasterIdentity != b.announce.grandmasterIdentity) {
    ++d.grandmasterChanges;
    if (events_)
      events_->emitAlways(Severity::Warning, "ptp_gm_change",
                          strf("domain %d: grandmaster changed %s -> %s", d.domain,
                               ptpClockIdentityToString(d.grandmaster.announce.grandmasterIdentity).c_str(),
                               ptpClockIdentityToString(b.announce.grandmasterIdentity).c_str()),
                          t);
  }
  d.grandmaster = b;
  d.hasGrandmaster = true;
}

void PtpAnalyzer::addEstimate(PtpDomainStats& d, double ms, double sm) {
  d.meanPathDelayNs = (ms + sm) / 2.0;
  d.offsetNs = (ms - sm) / 2.0;
  d.offsetStats.add(d.offsetNs);
  d.delayStats.add(d.meanPathDelayNs);
  d.estimateValid = true;
  double tai = double(kTaiUtcOffsetSec) * 1e9;
  if (std::fabs(d.offsetNs + tai) < 1e9)
    d.estimateNote = "estimate; capture timestamps look like UTC (offset ~ -37 s TAI-UTC)";
  else
    d.estimateNote = "estimate: capture point used as a virtual slave; accuracy limited by capture timestamps";
}

void PtpAnalyzer::onPacket(const PacketView& p) {
  ++st_.packets;
  PtpMessage m;
  if (!parsePtp(p.payload, p.payloadSize, &m)) {
    ++st_.parseErrors;
    return;
  }
  int64_t t = p.timestampNs;
  const PtpHeader& h = m.header;
  PtpDomainStats& d = domain(h.domain);
  ++d.messages;
  PtpTypeCounter& c = d.types[size_t(h.messageType & 0xF)];
  if (c.count == 0) c.firstNs = t;
  ++c.count;
  c.lastNs = t;
  c.logInterval = h.logMessageInterval;

  // sequence continuity per source port and message type (requests from many slaves are tracked separately)
  auto key = std::make_pair(h.source, h.messageType);
  auto it = lastSeq_.find(key);
  if (it != lastSeq_.end()) {
    uint16_t expected = uint16_t(it->second + 1);
    if (h.sequenceId != expected && h.messageType != 0x9 && h.messageType != 0x3 && h.messageType != 0xA) {
      ++c.sequenceErrors;
      if (events_)
        events_->emit(Severity::Warning, "ptp_seq_gap",
                      strf("domain %d %s from %s: sequence %u, expected %u", h.domain,
                           ptpMessageTypeName(h.messageType), h.source.toString().c_str(), unsigned(h.sequenceId),
                           unsigned(expected)),
                      t);
    }
  }
  lastSeq_[key] = h.sequenceId;

  auto mkey = std::make_pair(h.domain, h.source);
  switch (h.messageType) {
    case 0xB: {  // Announce
      PtpMasterInfo* mi = nullptr;
      for (auto& x : d.masters)
        if (x.port == h.source) mi = &x;
      if (!mi) {
        d.masters.push_back(PtpMasterInfo());
        mi = &d.masters.back();
        mi->port = h.source;
      }
      mi->announce = m.announce;
      ++mi->announces;
      mi->lastSeenNs = t;
      d.ptpTimescale = h.ptpTimescale();
      d.utcOffsetValid = h.utcOffsetValid();
      d.currentUtcOffset = m.announce.currentUtcOffset;
      updateBest(d, t);
      break;
    }
    case 0x0: {  // Sync
      d.twoStep = h.twoStep();
      if (h.twoStep()) {
        SyncPending& sp = pendingSync_[mkey];
        sp.seq = h.sequenceId;
        sp.t2 = t;
        sp.correctionNs = h.correctionNs();
        sp.valid = true;
      } else {
        SyncPair sp;
        sp.t1 = m.timestamp.toNs();
        sp.t1Corr = h.correctionNs();
        sp.t2 = t;
        lastSync_[mkey] = sp;
      }
      break;
    }
    case 0x8: {  // Follow_Up
      auto ps = pendingSync_.find(mkey);
      if (ps != pendingSync_.end() && ps->second.valid && ps->second.seq == h.sequenceId) {
        SyncPair sp;
        sp.t1 = m.timestamp.toNs();
        sp.t1Corr = h.correctionNs() + ps->second.correctionNs;
        sp.t2 = ps->second.t2;
        lastSync_[mkey] = sp;
        ps->second.valid = false;
      }
      break;
    }
    case 0x1: {  // Delay_Req
      if (std::find(d.slaves.begin(), d.slaves.end(), h.source) == d.slaves.end()) d.slaves.push_back(h.source);
      delayReq_[std::make_pair(h.source, int(h.sequenceId))] = {h.sequenceId, t};
      if (delayReq_.size() > 4096) delayReq_.erase(delayReq_.begin());
      break;
    }
    case 0x9: {  // Delay_Resp
      auto rq = delayReq_.find(std::make_pair(m.requestingPort, int(h.sequenceId)));
      if (rq == delayReq_.end()) break;
      // pick the latest sync from the master that answered
      auto ls = lastSync_.find(mkey);
      if (ls == lastSync_.end()) {
        for (auto& x : lastSync_)
          if (x.first.first == h.domain) ls = lastSync_.find(x.first);
      }
      if (ls == lastSync_.end()) break;
      // t2 - t1 (master -> capture) and t4 - t3 (capture -> master), corrections applied per IEEE 1588 11.3
      const SyncPair& sp = ls->second;
      double ms = double(sp.t2 - sp.t1) - sp.t1Corr;
      double sm = double(m.timestamp.toNs() - rq->second.second) - h.correctionNs();
      addEstimate(d, ms, sm);
      delayReq_.erase(rq);
      break;
    }
    default:
      break;
  }
}

}  // namespace st2110
}  // namespace mats
