// IEEE 1588-2008 (PTPv2) over UDP/IPv4 (ports 319/320): message parsing and passive monitoring per domain
// (grandmaster, BMCA data sets, message rates, sequence gaps). The analyser is a passive observer: offset and
// mean path delay are ESTIMATES that treat the capture point as a virtual two-step slave and are only as accurate as
// the capture timestamps.
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "mats/core/Json.h"
#include "mats/core/Stats.h"
#include "mats/st2110/FlowEvents.h"
#include "mats/st2110/Packet.h"

namespace mats {
namespace st2110 {

constexpr uint16_t kPtpEventPort = 319;
constexpr uint16_t kPtpGeneralPort = 320;

enum class PtpMessageType : uint8_t {
  Sync = 0x0,
  DelayReq = 0x1,
  PdelayReq = 0x2,
  PdelayResp = 0x3,
  FollowUp = 0x8,
  DelayResp = 0x9,
  PdelayRespFollowUp = 0xA,
  Announce = 0xB,
  Signaling = 0xC,
  Management = 0xD,
};
const char* ptpMessageTypeName(int type);
const char* ptpClockAccuracyName(int accuracy);
const char* ptpTimeSourceName(int source);
std::string ptpClockIdentityToString(uint64_t id);   // "08-00-11-FF-FE-21-E1-B0"

struct PtpTimestamp {
  uint64_t seconds = 0;      // 48 bits
  uint32_t nanoseconds = 0;
  int64_t toNs() const { return int64_t(seconds) * 1000000000LL + int64_t(nanoseconds); }
  bool isZero() const { return seconds == 0 && nanoseconds == 0; }
};

struct PtpPortIdentity {
  uint64_t clockIdentity = 0;
  uint16_t portNumber = 0;
  std::string toString() const;
  bool operator==(const PtpPortIdentity& o) const {
    return clockIdentity == o.clockIdentity && portNumber == o.portNumber;
  }
  bool operator!=(const PtpPortIdentity& o) const { return !(*this == o); }
  bool operator<(const PtpPortIdentity& o) const {
    return clockIdentity != o.clockIdentity ? clockIdentity < o.clockIdentity : portNumber < o.portNumber;
  }
};

struct PtpHeader {
  int transportSpecific = 0;
  int messageType = 0;
  int version = 0;
  int minorVersion = 0;
  uint16_t messageLength = 0;
  int domain = 0;
  uint16_t flags = 0;
  int64_t correctionRaw = 0;   // ns * 2^16
  PtpPortIdentity source;
  uint16_t sequenceId = 0;
  int control = 0;
  int logMessageInterval = 0;
  double correctionNs() const { return double(correctionRaw) / 65536.0; }
  bool twoStep() const { return (flags & 0x0200) != 0; }
  bool unicast() const { return (flags & 0x0400) != 0; }
  bool leap61() const { return (flags & 0x0001) != 0; }
  bool leap59() const { return (flags & 0x0002) != 0; }
  bool utcOffsetValid() const { return (flags & 0x0004) != 0; }
  bool ptpTimescale() const { return (flags & 0x0008) != 0; }
  bool timeTraceable() const { return (flags & 0x0010) != 0; }
  bool frequencyTraceable() const { return (flags & 0x0020) != 0; }
};

struct PtpAnnounce {
  PtpTimestamp originTimestamp;
  int currentUtcOffset = 0;
  int priority1 = 0;
  int clockClass = 0;
  int clockAccuracy = 0;
  int offsetScaledLogVariance = 0;
  int priority2 = 0;
  uint64_t grandmasterIdentity = 0;
  int stepsRemoved = 0;
  int timeSource = 0;
};

struct PtpMessage {
  PtpHeader header;
  PtpTimestamp timestamp;          // origin / precise origin / receive timestamp depending on the type
  PtpPortIdentity requestingPort;  // Delay_Resp, Pdelay_Resp(_Follow_Up)
  PtpAnnounce announce;            // Announce only
  PtpPortIdentity targetPort;      // Management / Signaling
  int actionField = -1;            // Management
  int managementId = -1;           // Management (first TLV)
  int tlvType = -1;
};

// Parses a PTPv2 message (UDP payload). Returns false for truncated or non-v2 messages.
bool parsePtp(const uint8_t* data, size_t size, PtpMessage* out);

// Compares two Announce data sets (IEEE 1588-2008 data set comparison without the topology part):
// returns < 0 when a is better than b.
int ptpCompareAnnounce(const PtpAnnounce& a, const PtpAnnounce& b);

struct PtpTypeCounter {
  uint64_t count = 0;
  int64_t firstNs = 0;
  int64_t lastNs = 0;
  int logInterval = 0;
  uint64_t sequenceErrors = 0;
  double ratePerSec() const;
};

struct PtpMasterInfo {
  PtpPortIdentity port;            // announcing port
  PtpAnnounce announce;            // latest data set
  uint64_t announces = 0;
  int64_t lastSeenNs = 0;
  bool best = false;               // winner of the BMCA comparison among observed announcers
};

struct PtpDomainStats {
  int domain = 0;
  uint64_t messages = 0;
  std::array<PtpTypeCounter, 16> types{};
  std::vector<PtpMasterInfo> masters;
  bool hasGrandmaster = false;
  PtpMasterInfo grandmaster;       // best announcer
  uint64_t grandmasterChanges = 0;
  bool twoStep = false;
  bool ptpTimescale = false;
  bool utcOffsetValid = false;
  int currentUtcOffset = 0;
  std::vector<PtpPortIdentity> slaves;   // Delay_Req senders
  // passive estimates (capture point as a virtual slave)
  bool estimateValid = false;
  double offsetNs = 0;             // capture clock - master
  double meanPathDelayNs = 0;
  RunningStats offsetStats;
  RunningStats delayStats;
  std::string estimateNote;
  Json toJson() const;
};

struct PtpStats {
  uint64_t packets = 0;
  uint64_t parseErrors = 0;
  std::vector<PtpDomainStats> domains;
  bool estimated = true;
  Json toJson() const;
};

class PtpAnalyzer {
 public:
  void setEvents(FlowEventEmitter* ev) { events_ = ev; }
  void onPacket(const PacketView& p);
  void resetCounters();
  const PtpStats& stats() const { return st_; }

 private:
  struct SyncPending {
    uint16_t seq = 0;
    int64_t t2 = 0;
    double correctionNs = 0;
    bool valid = false;
  };
  struct SyncPair {
    int64_t t1 = 0;       // master origin time (ns, without correction)
    double t1Corr = 0;    // correction field(s) in ns
    int64_t t2 = 0;       // capture time of the Sync
  };
  PtpDomainStats& domain(int d);
  void updateBest(PtpDomainStats& d, int64_t t);
  void addEstimate(PtpDomainStats& d, double masterToSlave, double slaveToMaster);

  PtpStats st_;
  FlowEventEmitter* events_ = nullptr;
  std::map<std::pair<int, PtpPortIdentity>, SyncPending> pendingSync_;            // (domain, master)
  std::map<std::pair<int, PtpPortIdentity>, SyncPair> lastSync_;                  // (domain, master)
  std::map<std::pair<PtpPortIdentity, int>, std::pair<uint16_t, int64_t>> delayReq_;  // (slave, seq) -> (seq, t3)
  std::map<std::pair<PtpPortIdentity, int>, uint16_t> lastSeq_;                  // (source, type)
};

}  // namespace st2110
}  // namespace mats
