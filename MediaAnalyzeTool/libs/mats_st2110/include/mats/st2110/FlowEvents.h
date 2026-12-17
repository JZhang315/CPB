// Rate-limited mats::Event emission for per-flow analysers.
#pragma once
#include <cstdint>
#include <map>
#include <string>

#include "mats/core/Event.h"

namespace mats {
namespace st2110 {

class FlowEventEmitter {
 public:
  FlowEventEmitter() = default;
  void configure(EventSink* target, std::string source, std::string category, int64_t minIntervalNs = 1000000000LL);
  void setSink(EventSink* target) { sink_ = target; }
  EventSink* sink() const { return sink_; }
  // Emits at most one event per code and minIntervalNs of stream time; suppressed occurrences are reported in the
  // "suppressed" detail of the next emitted event of that code.
  void emit(Severity sev, const std::string& code, const std::string& message, int64_t streamTimeNs,
            Json details = Json());
  // Never rate-limited (state transitions such as start/end of an episode).
  void emitAlways(Severity sev, const std::string& code, const std::string& message, int64_t streamTimeNs,
                  Json details = Json());
  uint64_t emitted() const { return emitted_; }
  uint64_t suppressed() const { return suppressed_; }

 private:
  struct Slot {
    int64_t last = INT64_MIN;
    uint64_t pending = 0;
  };
  EventSink* sink_ = nullptr;
  std::string source_;
  std::string category_;
  int64_t minIntervalNs_ = 1000000000LL;
  std::map<std::string, Slot> slots_;
  uint64_t emitted_ = 0;
  uint64_t suppressed_ = 0;
};

}  // namespace st2110
}  // namespace mats
