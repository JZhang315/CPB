#include "mats/monitor/SnmpAgent.h"

#include <algorithm>
#include <cstring>

#include "mats/core/Log.h"

namespace mats {
namespace monitor {

SnmpAgent::SnmpAgent() { platformNetworkInit(); }

SnmpAgent::~SnmpAgent() { stop(); }

Status SnmpAgent::start(const Options& opt) {
  if (running_.load()) return Status::Error("agent already running");
  opt_ = opt;
  SocketHandle s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == kInvalidSocket) return Status::Error("socket: " + socketErrorString());
  sockaddr_in addr;
  std::memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(opt.port);
  if (opt.bindAddress.empty() || opt.bindAddress == "0.0.0.0") addr.sin_addr.s_addr = htonl(INADDR_ANY);
  else if (inet_pton(AF_INET, opt.bindAddress.c_str(), &addr.sin_addr) != 1) {
    closeSocket(s);
    return Status::Error("invalid bind address " + opt.bindAddress);
  }
  if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    const std::string err = socketErrorString();
    closeSocket(s);
    return Status::Error("bind " + opt.bindAddress + ":" + std::to_string(opt.port) + ": " + err);
  }
  sockaddr_in bound;
  std::memset(&bound, 0, sizeof(bound));
  socklen_t blen = sizeof(bound);
  if (getsockname(s, reinterpret_cast<sockaddr*>(&bound), &blen) == 0) port_ = ntohs(bound.sin_port);
  else port_ = opt.port;
  sock_ = s;
  running_.store(true);
  thread_ = std::thread([this] { threadMain(); });
  return Status::Ok();
}

void SnmpAgent::stop() {
  if (!running_.exchange(false)) {
    if (thread_.joinable()) thread_.join();
    return;
  }
  if (thread_.joinable()) thread_.join();
  if (sock_ != kInvalidSocket) {
    closeSocket(sock_);
    sock_ = kInvalidSocket;
  }
}

void SnmpAgent::threadMain() {
  uint8_t buf[65536];
  while (running_.load()) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(sock_, &rfds);
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 200000;
    const int r = select(int(sock_ + 1), &rfds, nullptr, nullptr, &tv);
    if (r <= 0) continue;
    sockaddr_storage from;
    socklen_t fromLen = sizeof(from);
#if MATS_PLATFORM_WINDOWS
    const int n = recvfrom(sock_, reinterpret_cast<char*>(buf), int(sizeof(buf)), 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
#else
    const ssize_t n = recvfrom(sock_, buf, sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
#endif
    if (n <= 0) continue;
    std::vector<uint8_t> resp;
    if (handle(buf, size_t(n), &resp) && !resp.empty()) {
#if MATS_PLATFORM_WINDOWS
      sendto(sock_, reinterpret_cast<const char*>(resp.data()), int(resp.size()), 0, reinterpret_cast<sockaddr*>(&from), int(fromLen));
#else
      sendto(sock_, resp.data(), resp.size(), 0, reinterpret_cast<sockaddr*>(&from), fromLen);
#endif
    }
  }
}

void SnmpAgent::setValue(const Oid& oid, const ber::Value& value) {
  std::lock_guard<std::mutex> lock(mutex_);
  values_[oid] = value;
}

void SnmpAgent::setValue(const std::string& oid, const ber::Value& value) {
  Oid o;
  if (Oid::parse(oid, &o)) setValue(o, value);
}

bool SnmpAgent::value(const Oid& oid, ber::Value* out) const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = values_.find(oid);
  if (it == values_.end()) return false;
  if (out) *out = it->second;
  return true;
}

void SnmpAgent::removeValue(const Oid& oid) {
  std::lock_guard<std::mutex> lock(mutex_);
  values_.erase(oid);
}

size_t SnmpAgent::valueCount() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return values_.size();
}

SnmpAgent::Stats SnmpAgent::stats() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return stats_;
}

bool SnmpAgent::handle(const uint8_t* data, size_t len, std::vector<uint8_t>* response) {
  using namespace ber;
  SnmpMessage req;
  std::string err;
  std::lock_guard<std::mutex> lock(mutex_);
  ++stats_.requests;
  if (!SnmpMessage::decode(data, len, &req, &err)) {
    ++stats_.malformed;
    return false;
  }
  if (req.community != opt_.community) {
    ++stats_.badCommunity;
    return false;  // RFC: silently drop
  }
  if (req.pduType != kGetRequest && req.pduType != kGetNextRequest && req.pduType != kGetBulkRequest) return false;
  const bool v1 = req.version == 0;
  if (v1 && req.pduType == kGetBulkRequest) {  // GetBulk does not exist in SNMPv1
    ++stats_.malformed;
    return false;
  }
  SnmpMessage resp;
  resp.version = req.version;
  resp.community = req.community;
  resp.pduType = kGetResponse;
  resp.requestId = req.requestId;

  auto nextOf = [&](const Oid& o) -> std::map<Oid, Value>::const_iterator { return values_.upper_bound(o); };

  if (req.pduType == kGetRequest) {
    for (size_t i = 0; i < req.varbinds.size(); ++i) {
      auto it = values_.find(req.varbinds[i].oid);
      if (it != values_.end()) {
        resp.varbinds.emplace_back(it->first, it->second);
      } else if (v1) {
        resp.varbinds = req.varbinds;
        resp.errorStatus = 2;  // noSuchName
        resp.errorIndex = int(i + 1);
        break;
      } else {
        resp.varbinds.emplace_back(req.varbinds[i].oid, Value::exception(kNoSuchObject));
      }
    }
  } else if (req.pduType == kGetNextRequest) {
    for (size_t i = 0; i < req.varbinds.size(); ++i) {
      auto it = nextOf(req.varbinds[i].oid);
      if (it != values_.end()) {
        resp.varbinds.emplace_back(it->first, it->second);
      } else if (v1) {
        resp.varbinds = req.varbinds;
        resp.errorStatus = 2;
        resp.errorIndex = int(i + 1);
        break;
      } else {
        resp.varbinds.emplace_back(req.varbinds[i].oid, Value::exception(kEndOfMibView));
      }
    }
  } else {  // GetBulk (v2c only)
    const int nonRepeaters = std::max(0, req.errorStatus);
    const int maxRep = std::max(0, std::min(req.errorIndex, 64));
    for (size_t i = 0; i < req.varbinds.size(); ++i) {
      if (int(i) < nonRepeaters) {
        auto it = nextOf(req.varbinds[i].oid);
        if (it != values_.end()) resp.varbinds.emplace_back(it->first, it->second);
        else resp.varbinds.emplace_back(req.varbinds[i].oid, Value::exception(kEndOfMibView));
      } else {
        Oid cur = req.varbinds[i].oid;
        for (int r = 0; r < maxRep; ++r) {
          auto it = nextOf(cur);
          if (it == values_.end()) {
            resp.varbinds.emplace_back(cur, Value::exception(kEndOfMibView));
            break;
          }
          resp.varbinds.emplace_back(it->first, it->second);
          cur = it->first;
        }
      }
    }
  }
  *response = resp.encode();
  ++stats_.responses;
  return true;
}

}  // namespace monitor
}  // namespace mats
