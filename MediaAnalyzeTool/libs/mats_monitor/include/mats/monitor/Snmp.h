#pragma once
#include <cstdint>
#include <initializer_list>
#include <mutex>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/core/Status.h"
#include "mats/monitor/AlarmManager.h"

namespace mats {
namespace monitor {

// ---------------------------------------------------------------- OID
struct Oid {
  std::vector<uint32_t> arcs;
  Oid() = default;
  Oid(std::initializer_list<uint32_t> a) : arcs(a) {}
  explicit Oid(const std::string& dotted);  // invalid text yields an empty OID
  static bool parse(const std::string& dotted, Oid* out);
  std::string toString() const;
  bool empty() const { return arcs.empty(); }
  size_t size() const { return arcs.size(); }
  Oid child(uint32_t arc) const;
  Oid append(const Oid& suffix) const;
  bool startsWith(const Oid& prefix) const;
  int compare(const Oid& o) const;  // lexicographic
  bool operator==(const Oid& o) const { return arcs == o.arcs; }
  bool operator!=(const Oid& o) const { return arcs != o.arcs; }
  bool operator<(const Oid& o) const { return compare(o) < 0; }
};

// ---------------------------------------------------------------- BER (X.690 subset used by SNMP)
namespace ber {

enum Tag : uint8_t {
  kInteger = 0x02,
  kOctetString = 0x04,
  kNull = 0x05,
  kOid = 0x06,
  kSequence = 0x30,
  kIpAddress = 0x40,
  kCounter32 = 0x41,
  kGauge32 = 0x42,
  kTimeTicks = 0x43,
  kOpaque = 0x44,
  kCounter64 = 0x46,
  kNoSuchObject = 0x80,
  kNoSuchInstance = 0x81,
  kEndOfMibView = 0x82,
  kGetRequest = 0xA0,
  kGetNextRequest = 0xA1,
  kGetResponse = 0xA2,
  kSetRequest = 0xA3,
  kTrapV1 = 0xA4,
  kGetBulkRequest = 0xA5,
  kInformRequest = 0xA6,
  kTrapV2 = 0xA7,
  kReport = 0xA8,
};

struct Value {
  uint8_t tag = kNull;
  int64_t intValue = 0;      // Integer
  uint64_t uintValue = 0;    // Counter32/Gauge32/TimeTicks/Counter64
  std::string bytes;         // OctetString / Opaque / IpAddress (4 raw bytes)
  Oid oid;                   // Oid
  std::vector<Value> children;  // constructed types (Sequence, PDUs)

  static Value integer(int64_t v);
  static Value octetString(const std::string& s);
  static Value null();
  static Value oidValue(const Oid& o);
  static Value ipAddress(const std::string& dotted);  // "192.0.2.1"
  static Value counter32(uint32_t v);
  static Value gauge32(uint32_t v);
  static Value timeTicks(uint32_t v);
  static Value counter64(uint64_t v);
  static Value exception(uint8_t tag);  // noSuchObject / noSuchInstance / endOfMibView
  static Value sequence(std::vector<Value> items, uint8_t tag = kSequence);

  bool isConstructed() const { return (tag & 0x20) != 0; }
  std::string ipAddressString() const;
  std::string toString() const;
  Json toJson() const;
};

std::vector<uint8_t> encode(const Value& v);
void encodeTo(std::vector<uint8_t>& out, const Value& v);
// Decodes one TLV. Returns false on malformed input (`err` explains); `consumed` receives the TLV size.
bool decode(const uint8_t* data, size_t len, Value* out, size_t* consumed = nullptr, std::string* err = nullptr);
void encodeLength(std::vector<uint8_t>& out, size_t len);
bool decodeLength(const uint8_t* data, size_t len, size_t* value, size_t* headerBytes);

}  // namespace ber

// ---------------------------------------------------------------- SNMP messages
struct VarBind {
  Oid oid;
  ber::Value value;
  VarBind() = default;
  VarBind(const Oid& o, const ber::Value& v) : oid(o), value(v) {}
  Json toJson() const;
};

struct SnmpMessage {
  int version = 1;  // 0 = SNMPv1, 1 = SNMPv2c
  std::string community = "public";
  uint8_t pduType = ber::kTrapV2;
  int32_t requestId = 0;
  int errorStatus = 0;  // also non-repeaters for GetBulk
  int errorIndex = 0;   // also max-repetitions for GetBulk
  std::vector<VarBind> varbinds;
  // SNMPv1 trap PDU fields
  Oid enterprise;
  std::string agentAddr = std::string("\0\0\0\0", 4);
  int genericTrap = 6;  // enterpriseSpecific
  int specificTrap = 0;
  uint32_t timeStamp = 0;

  std::vector<uint8_t> encode() const;
  static bool decode(const uint8_t* data, size_t len, SnmpMessage* out, std::string* err = nullptr);
  const VarBind* find(const Oid& oid) const;
  Json toJson() const;
};

// Well known OIDs
namespace oids {
extern const char* const kSysUpTime;          // 1.3.6.1.2.1.1.3.0
extern const char* const kSnmpTrapOid;        // 1.3.6.1.6.3.1.1.4.1.0
extern const char* const kSnmpTrapEnterprise; // 1.3.6.1.6.3.1.1.4.3.0
extern const char* const kDefaultEnterprise;  // 1.3.6.1.4.1.53535.1 (PLACEHOLDER PEN - replace with your own)
}  // namespace oids

// OID layout of docs/MATS-MIB.txt relative to a configurable enterprise base.
struct MatsMib {
  explicit MatsMib(const Oid& enterprise = Oid(oids::kDefaultEnterprise));
  Oid enterprise;
  // matsObjects (E.1) / matsStatus (E.1.1) scalars (instance .0 appended by the agent)
  Oid systemStatus() const { return enterprise.append({1, 1, 1}); }     // INTEGER green(1) yellow(2) red(3) unknown(4)
  Oid activeAlarmCount() const { return enterprise.append({1, 1, 2}); } // Gauge32
  Oid uptime() const { return enterprise.append({1, 1, 3}); }           // TimeTicks
  Oid version() const { return enterprise.append({1, 1, 4}); }          // OctetString
  Oid inputBitrate() const { return enterprise.append({1, 1, 5}); }     // Gauge32 kbit/s (placeholder, set via SnmpAgent::setValue)
  Oid sourceCount() const { return enterprise.append({1, 1, 6}); }      // Gauge32
  Oid name() const { return enterprise.append({1, 1, 7}); }             // OctetString
  // matsAlarmObjects (E.1.2) - trap payload
  Oid alarmId() const { return enterprise.append({1, 2, 1}); }
  Oid alarmCode() const { return enterprise.append({1, 2, 2}); }
  Oid alarmSeverity() const { return enterprise.append({1, 2, 3}); }    // info(1) warning(2) error(3) critical(4) cleared(5)
  Oid alarmSource() const { return enterprise.append({1, 2, 4}); }
  Oid alarmMessage() const { return enterprise.append({1, 2, 5}); }
  Oid alarmTimestamp() const { return enterprise.append({1, 2, 6}); }   // ISO 8601
  Oid alarmPid() const { return enterprise.append({1, 2, 7}); }
  Oid alarmService() const { return enterprise.append({1, 2, 8}); }
  Oid alarmCount() const { return enterprise.append({1, 2, 9}); }
  Oid alarmState() const { return enterprise.append({1, 2, 10}); }      // active(1) cleared(2)
  // matsNotifications (E.2.0.x)
  Oid alarmRaised() const { return enterprise.append({2, 0, 1}); }
  Oid alarmCleared() const { return enterprise.append({2, 0, 2}); }
  Oid heartbeat() const { return enterprise.append({2, 0, 3}); }
  Oid alarmAcknowledged() const { return enterprise.append({2, 0, 4}); }
};

struct SnmpTarget {
  std::string host = "127.0.0.1";
  uint16_t port = 162;
  std::string community = "public";
  int version = 2;          // 1 = SNMPv1 trap, 2 = SNMPv2c
  bool inform = false;      // SNMPv2c InformRequest (acknowledged) instead of Trap
  int informRetries = 2;
  double informTimeoutSec = 2.0;
  Json toJson() const;
  static SnmpTarget fromJson(const Json& j);
};

// Sends SNMPv2c TRAP / INFORM (and SNMPv1 TRAP) PDUs over UDP to one or more targets.
class SnmpTrapSender {
 public:
  struct Stats {
    int64_t sent = 0;
    int64_t failed = 0;
    int64_t informsAcked = 0;
    int64_t informsTimedOut = 0;
  };

  SnmpTrapSender();
  ~SnmpTrapSender();

  bool setEnterpriseOid(const std::string& dotted);
  const Oid& enterpriseOid() const { return mib_.enterprise; }
  const MatsMib& mib() const { return mib_; }
  void addTarget(const SnmpTarget& t);
  void setTargets(const std::vector<SnmpTarget>& t);
  void clearTargets();
  std::vector<SnmpTarget> targets() const;
  void setAgentAddress(const std::string& dotted);  // SNMPv1 agent-addr (default 0.0.0.0)
  void setSysUpTimeBase(int64_t monotonicNs);       // default: construction time
  uint32_t sysUpTimeTicks() const;                  // hundredths of seconds

  Status sendAlarm(const Alarm& alarm, AlarmChange change);
  Status sendHeartbeat(int activeAlarms, int systemStatus, const std::string& name);
  // Generic notification: sysUpTime.0 and snmpTrapOID.0 are prepended automatically.
  Status sendTrap(const Oid& trapOid, const std::vector<VarBind>& varbinds);
  Status sendTo(const SnmpTarget& target, const Oid& trapOid, const std::vector<VarBind>& varbinds);
  std::vector<VarBind> alarmVarbinds(const Alarm& alarm, AlarmChange change) const;

  Stats stats() const;
  static int severityCode(Severity s);  // info 1, warning 2, error 3, critical 4

 private:
  Status sendMessage(const SnmpTarget& target, const SnmpMessage& msg, bool expectResponse);
  mutable std::mutex mutex_;
  MatsMib mib_;
  std::vector<SnmpTarget> targets_;
  std::string agentAddr_ = "0.0.0.0";
  int64_t upBase_;
  int32_t requestId_;
  Stats stats_;
};

}  // namespace monitor
}  // namespace mats
