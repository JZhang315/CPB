#include "mats/monitor/Snmp.h"

#include <algorithm>
#include <cstring>

#include "mats/core/Platform.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

namespace mats {
namespace monitor {

namespace oids {
const char* const kSysUpTime = "1.3.6.1.2.1.1.3.0";
const char* const kSnmpTrapOid = "1.3.6.1.6.3.1.1.4.1.0";
const char* const kSnmpTrapEnterprise = "1.3.6.1.6.3.1.1.4.3.0";
const char* const kDefaultEnterprise = "1.3.6.1.4.1.53535.1";
}  // namespace oids

MatsMib::MatsMib(const Oid& e) : enterprise(e) {}

// ---------------------------------------------------------------- VarBind / message
Json VarBind::toJson() const {
  Json j = Json::object();
  j["oid"] = oid.toString();
  j["value"] = value.toJson();
  return j;
}

std::vector<uint8_t> SnmpMessage::encode() const {
  using namespace ber;
  std::vector<Value> vbl;
  for (const auto& vb : varbinds) vbl.push_back(Value::sequence({Value::oidValue(vb.oid), vb.value}));
  Value pdu;
  if (pduType == kTrapV1) {
    pdu = Value::sequence({Value::oidValue(enterprise), Value(), Value::integer(genericTrap), Value::integer(specificTrap), Value::timeTicks(timeStamp),
                           Value::sequence(vbl)},
                          kTrapV1);
    pdu.children[1].tag = kIpAddress;
    pdu.children[1].bytes = agentAddr.size() == 4 ? agentAddr : std::string("\0\0\0\0", 4);
  } else {
    pdu = Value::sequence({Value::integer(requestId), Value::integer(errorStatus), Value::integer(errorIndex), Value::sequence(vbl)}, pduType);
  }
  Value msg = Value::sequence({Value::integer(version), Value::octetString(community), pdu});
  return ber::encode(msg);
}

bool SnmpMessage::decode(const uint8_t* data, size_t len, SnmpMessage* out, std::string* err) {
  using namespace ber;
  auto fail = [&](const char* m) {
    if (err) *err = m;
    return false;
  };
  Value msg;
  if (!ber::decode(data, len, &msg, nullptr, err)) return false;
  if (msg.tag != kSequence || msg.children.size() != 3) return fail("message is not SEQUENCE{version, community, pdu}");
  if (msg.children[0].tag != kInteger || msg.children[1].tag != kOctetString) return fail("bad version/community");
  SnmpMessage m;
  m.version = int(msg.children[0].intValue);
  m.community = msg.children[1].bytes;
  const Value& pdu = msg.children[2];
  m.pduType = pdu.tag;
  const Value* vbl = nullptr;
  if (pdu.tag == kTrapV1) {
    if (pdu.children.size() != 6) return fail("bad v1 trap PDU");
    m.enterprise = pdu.children[0].oid;
    m.agentAddr = pdu.children[1].bytes;
    m.genericTrap = int(pdu.children[2].intValue);
    m.specificTrap = int(pdu.children[3].intValue);
    m.timeStamp = uint32_t(pdu.children[4].uintValue);
    vbl = &pdu.children[5];
  } else if ((pdu.tag & 0xE0) == 0xA0) {
    if (pdu.children.size() != 4) return fail("bad PDU structure");
    m.requestId = int32_t(pdu.children[0].intValue);
    m.errorStatus = int(pdu.children[1].intValue);
    m.errorIndex = int(pdu.children[2].intValue);
    vbl = &pdu.children[3];
  } else {
    return fail("unknown PDU tag");
  }
  if (vbl->tag != kSequence) return fail("varbind list is not a SEQUENCE");
  for (const auto& vb : vbl->children) {
    if (vb.tag != kSequence || vb.children.size() != 2 || vb.children[0].tag != kOid) return fail("bad varbind");
    m.varbinds.emplace_back(vb.children[0].oid, vb.children[1]);
  }
  *out = std::move(m);
  return true;
}

const VarBind* SnmpMessage::find(const Oid& oid) const {
  for (const auto& vb : varbinds)
    if (vb.oid == oid) return &vb;
  return nullptr;
}

Json SnmpMessage::toJson() const {
  Json j = Json::object();
  j["version"] = version;
  j["community"] = community;
  j["pduType"] = int(pduType);
  j["requestId"] = requestId;
  Json a = Json::array();
  for (const auto& vb : varbinds) a.push_back(vb.toJson());
  j["varbinds"] = a;
  return j;
}

// ---------------------------------------------------------------- target
Json SnmpTarget::toJson() const {
  Json j = Json::object();
  j["host"] = host;
  j["port"] = int(port);
  j["community"] = community;
  j["version"] = version;
  j["inform"] = inform;
  j["informRetries"] = informRetries;
  j["informTimeoutSec"] = informTimeoutSec;
  return j;
}

SnmpTarget SnmpTarget::fromJson(const Json& j) {
  SnmpTarget t;
  t.host = j.get("host", "127.0.0.1");
  t.port = uint16_t(j.get("port", 162));
  t.community = j.get("community", "public");
  const Json* v = j.find("version");
  if (v && v->isString()) {
    const std::string s = toLower(v->asString());
    t.version = (s == "1" || s == "v1" || s == "1c") ? 1 : 2;
  } else {
    t.version = j.get("version", 2) == 1 ? 1 : 2;
  }
  t.inform = j.get("inform", false);
  t.informRetries = j.get("informRetries", 2);
  t.informTimeoutSec = j.get("informTimeoutSec", 2.0);
  return t;
}

// ---------------------------------------------------------------- sender
SnmpTrapSender::SnmpTrapSender() : mib_(Oid(oids::kDefaultEnterprise)), upBase_(nowMonotonicNs()), requestId_(int32_t(nowWallNs() & 0x3FFFFFFF)) {
  platformNetworkInit();
}

SnmpTrapSender::~SnmpTrapSender() = default;

bool SnmpTrapSender::setEnterpriseOid(const std::string& dotted) {
  Oid o;
  if (!Oid::parse(dotted, &o) || o.size() < 2) return false;
  std::lock_guard<std::mutex> lock(mutex_);
  mib_ = MatsMib(o);
  return true;
}

void SnmpTrapSender::addTarget(const SnmpTarget& t) {
  std::lock_guard<std::mutex> lock(mutex_);
  targets_.push_back(t);
}
void SnmpTrapSender::setTargets(const std::vector<SnmpTarget>& t) {
  std::lock_guard<std::mutex> lock(mutex_);
  targets_ = t;
}
void SnmpTrapSender::clearTargets() {
  std::lock_guard<std::mutex> lock(mutex_);
  targets_.clear();
}
std::vector<SnmpTarget> SnmpTrapSender::targets() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return targets_;
}
void SnmpTrapSender::setAgentAddress(const std::string& dotted) {
  std::lock_guard<std::mutex> lock(mutex_);
  agentAddr_ = dotted;
}
void SnmpTrapSender::setSysUpTimeBase(int64_t monotonicNs) {
  std::lock_guard<std::mutex> lock(mutex_);
  upBase_ = monotonicNs;
}
uint32_t SnmpTrapSender::sysUpTimeTicks() const {
  std::lock_guard<std::mutex> lock(mutex_);
  const int64_t ns = nowMonotonicNs() - upBase_;
  return uint32_t((ns / 10000000) & 0xFFFFFFFF);
}

SnmpTrapSender::Stats SnmpTrapSender::stats() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return stats_;
}

int SnmpTrapSender::severityCode(Severity s) {
  switch (s) {
    case Severity::Info: return 1;
    case Severity::Warning: return 2;
    case Severity::Error: return 3;
    case Severity::Critical: return 4;
  }
  return 1;
}

std::vector<VarBind> SnmpTrapSender::alarmVarbinds(const Alarm& a, AlarmChange change) const {
  using ber::Value;
  MatsMib mib;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    mib = mib_;
  }
  // Integer32 objects in MATS-MIB: clamp 64-bit counters into range
  auto i32 = [](int64_t x) { return Value::integer(std::max<int64_t>(INT32_MIN, std::min<int64_t>(INT32_MAX, x))); };
  const bool cleared = change == AlarmChange::Cleared || a.state == AlarmState::Cleared;
  std::vector<VarBind> v;
  v.emplace_back(mib.alarmId().child(0), i32(a.id));
  v.emplace_back(mib.alarmCode().child(0), Value::octetString(a.code));
  v.emplace_back(mib.alarmSeverity().child(0), Value::integer(cleared ? 5 : severityCode(a.severity)));
  v.emplace_back(mib.alarmSource().child(0), Value::octetString(a.source));
  v.emplace_back(mib.alarmMessage().child(0), Value::octetString(a.message));
  v.emplace_back(mib.alarmTimestamp().child(0), Value::octetString(formatIso8601(cleared ? a.clearedAt : (a.raisedAt ? a.raisedAt : a.lastSeenAt), true, true)));
  v.emplace_back(mib.alarmPid().child(0), Value::integer(a.pid));
  v.emplace_back(mib.alarmService().child(0), Value::integer(a.serviceId));
  v.emplace_back(mib.alarmCount().child(0), i32(a.count));
  v.emplace_back(mib.alarmState().child(0), Value::integer(cleared ? 2 : 1));
  return v;
}

Status SnmpTrapSender::sendAlarm(const Alarm& alarm, AlarmChange change) {
  MatsMib mib;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    mib = mib_;
  }
  Oid trap;
  switch (change) {
    case AlarmChange::Raised:
    case AlarmChange::Updated: trap = mib.alarmRaised(); break;
    case AlarmChange::Cleared: trap = mib.alarmCleared(); break;
    case AlarmChange::Acknowledged: trap = mib.alarmAcknowledged(); break;
  }
  return sendTrap(trap, alarmVarbinds(alarm, change));
}

Status SnmpTrapSender::sendHeartbeat(int activeAlarms, int systemStatus, const std::string& name) {
  using ber::Value;
  MatsMib mib;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    mib = mib_;
  }
  std::vector<VarBind> v;
  v.emplace_back(mib.systemStatus().child(0), Value::integer(systemStatus));
  v.emplace_back(mib.activeAlarmCount().child(0), Value::gauge32(uint32_t(activeAlarms < 0 ? 0 : activeAlarms)));
  v.emplace_back(mib.name().child(0), Value::octetString(name));
  return sendTrap(mib.heartbeat(), v);
}

Status SnmpTrapSender::sendTrap(const Oid& trapOid, const std::vector<VarBind>& varbinds) {
  std::vector<SnmpTarget> targets;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    targets = targets_;
  }
  if (targets.empty()) return Status::Ok();
  std::string errors;
  for (const auto& t : targets) {
    Status st = sendTo(t, trapOid, varbinds);
    if (!st.ok()) errors += (errors.empty() ? "" : "; ") + t.host + ": " + st.message();
  }
  return errors.empty() ? Status::Ok() : Status::Error(errors);
}

Status SnmpTrapSender::sendTo(const SnmpTarget& target, const Oid& trapOid, const std::vector<VarBind>& varbinds) {
  using ber::Value;
  SnmpMessage msg;
  msg.community = target.community;
  const uint32_t up = sysUpTimeTicks();
  if (target.version == 1) {
    msg.version = 0;
    msg.pduType = ber::kTrapV1;
    // enterprise = trap OID without the last two arcs (".0.N" notification prefix), specific = last arc
    msg.enterprise = trapOid;
    msg.specificTrap = 0;
    if (msg.enterprise.size() >= 2) {
      msg.specificTrap = int(msg.enterprise.arcs.back());
      msg.enterprise.arcs.pop_back();
      if (!msg.enterprise.arcs.empty() && msg.enterprise.arcs.back() == 0) msg.enterprise.arcs.pop_back();
    }
    msg.genericTrap = 6;
    msg.timeStamp = up;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      msg.agentAddr = Value::ipAddress(agentAddr_).bytes;
    }
    msg.varbinds = varbinds;
    return sendMessage(target, msg, false);
  }
  msg.version = 1;
  msg.pduType = target.inform ? ber::kInformRequest : ber::kTrapV2;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    msg.requestId = requestId_++;
    if (requestId_ < 0) requestId_ = 1;
  }
  msg.varbinds.emplace_back(Oid(oids::kSysUpTime), Value::timeTicks(up));
  msg.varbinds.emplace_back(Oid(oids::kSnmpTrapOid), Value::oidValue(trapOid));
  msg.varbinds.insert(msg.varbinds.end(), varbinds.begin(), varbinds.end());
  return sendMessage(target, msg, target.inform);
}

Status SnmpTrapSender::sendMessage(const SnmpTarget& target, const SnmpMessage& msg, bool expectResponse) {
  const std::vector<uint8_t> bytes = msg.encode();
  struct addrinfo hints;
  std::memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_DGRAM;
  struct addrinfo* res = nullptr;
  const std::string portStr = std::to_string(target.port);
  if (getaddrinfo(target.host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) {
    std::lock_guard<std::mutex> lock(mutex_);
    ++stats_.failed;
    return Status::Error("cannot resolve " + target.host);
  }
  SocketHandle s = socket(res->ai_family, SOCK_DGRAM, IPPROTO_UDP);
  if (s == kInvalidSocket) {
    freeaddrinfo(res);
    std::lock_guard<std::mutex> lock(mutex_);
    ++stats_.failed;
    return Status::Error("socket: " + socketErrorString());
  }
  Status result = Status::Ok();
  const int attempts = expectResponse ? std::max(1, target.informRetries + 1) : 1;
  bool acked = false;
  for (int attempt = 0; attempt < attempts && !acked; ++attempt) {
#if MATS_PLATFORM_WINDOWS
    const int sent = sendto(s, reinterpret_cast<const char*>(bytes.data()), int(bytes.size()), 0, res->ai_addr, int(res->ai_addrlen));
#else
    const ssize_t sent = sendto(s, bytes.data(), bytes.size(), 0, res->ai_addr, socklen_t(res->ai_addrlen));
#endif
    if (sent < 0) {
      result = Status::Error("sendto: " + socketErrorString());
      break;
    }
    if (!expectResponse) break;
    // wait for GetResponse with our request id
    const int64_t deadline = nowMonotonicNs() + int64_t(target.informTimeoutSec * 1e9);
    while (!acked) {
      const int64_t remain = deadline - nowMonotonicNs();
      if (remain <= 0) break;
      fd_set rfds;
      FD_ZERO(&rfds);
      FD_SET(s, &rfds);
      struct timeval tv;
      tv.tv_sec = long(remain / 1000000000LL);
      tv.tv_usec = long((remain % 1000000000LL) / 1000);
      const int r = select(int(s + 1), &rfds, nullptr, nullptr, &tv);
      if (r <= 0) break;
      uint8_t buf[4096];
#if MATS_PLATFORM_WINDOWS
      const int n = recv(s, reinterpret_cast<char*>(buf), int(sizeof(buf)), 0);
#else
      const ssize_t n = recv(s, buf, sizeof(buf), 0);
#endif
      if (n <= 0) break;
      SnmpMessage resp;
      if (SnmpMessage::decode(buf, size_t(n), &resp) && resp.pduType == ber::kGetResponse && resp.requestId == msg.requestId) acked = true;
    }
  }
  freeaddrinfo(res);
  closeSocket(s);
  std::lock_guard<std::mutex> lock(mutex_);
  if (!result.ok()) {
    ++stats_.failed;
    return result;
  }
  ++stats_.sent;
  if (expectResponse) {
    if (acked) ++stats_.informsAcked;
    else {
      ++stats_.informsTimedOut;
      return Status::Error("inform not acknowledged by " + target.host);
    }
  }
  return Status::Ok();
}

}  // namespace monitor
}  // namespace mats
