#pragma once
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "mats/core/Platform.h"
#include "mats/core/Status.h"
#include "mats/monitor/Snmp.h"

namespace mats {
namespace monitor {

// Minimal SNMPv1/v2c agent: answers GET / GETNEXT / GETBULK for registered scalar values
// (no SET, no tables). Values are set by the application via setValue().
class SnmpAgent {
 public:
  struct Options {
    std::string bindAddress = "0.0.0.0";
    uint16_t port = 161;  // 0 = ephemeral (tests)
    std::string community = "public";
  };
  struct Stats {
    int64_t requests = 0;
    int64_t responses = 0;
    int64_t badCommunity = 0;
    int64_t malformed = 0;
  };

  SnmpAgent();
  ~SnmpAgent();
  SnmpAgent(const SnmpAgent&) = delete;
  SnmpAgent& operator=(const SnmpAgent&) = delete;

  Status start(const Options& opt);
  void stop();
  bool running() const { return running_.load(); }
  uint16_t port() const { return port_; }

  // Full instance OIDs (e.g. "...1.1.2.0").
  void setValue(const Oid& oid, const ber::Value& value);
  void setValue(const std::string& oid, const ber::Value& value);
  bool value(const Oid& oid, ber::Value* out) const;
  void removeValue(const Oid& oid);
  size_t valueCount() const;
  Stats stats() const;

  // Builds the response for a request (exposed for tests).
  bool handle(const uint8_t* data, size_t len, std::vector<uint8_t>* response);

 private:
  void threadMain();
  Options opt_;
  SocketHandle sock_ = kInvalidSocket;
  uint16_t port_ = 0;
  std::thread thread_;
  std::atomic<bool> running_{false};
  mutable std::mutex mutex_;
  std::map<Oid, ber::Value> values_;
  Stats stats_;
};

}  // namespace monitor
}  // namespace mats
