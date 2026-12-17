#include "mats/st2110/FlowEvents.h"

#include <utility>

#include "mats/core/Time.h"

namespace mats {
namespace st2110 {

void FlowEventEmitter::configure(EventSink* target, std::string source, std::string category, int64_t minIntervalNs) {
  sink_ = target;
  source_ = std::move(source);
  category_ = std::move(category);
  minIntervalNs_ = minIntervalNs;
}

void FlowEventEmitter::emit(Severity sev, const std::string& code, const std::string& message, int64_t streamTimeNs,
                            Json details) {
  if (!sink_) return;
  Slot& s = slots_[code];
  if (s.last != INT64_MIN && streamTimeNs - s.last < minIntervalNs_ && streamTimeNs >= s.last) {
    ++s.pending;
    ++suppressed_;
    return;
  }
  if (s.pending) {
    if (!details.isObject()) details = Json::object();
    details["suppressed"] = s.pending;
  }
  s.pending = 0;
  s.last = streamTimeNs;
  emitAlways(sev, code, message, streamTimeNs, std::move(details));
}

void FlowEventEmitter::emitAlways(Severity sev, const std::string& code, const std::string& message,
                                  int64_t streamTimeNs, Json details) {
  if (!sink_) return;
  Event e;
  e.wallTimeNs = nowWallNs();
  e.streamTimeNs = streamTimeNs;
  e.source = source_;
  e.category = category_;
  e.code = code;
  e.severity = sev;
  e.message = message;
  e.details = std::move(details);
  ++emitted_;
  sink_->onEvent(e);
}

}  // namespace st2110
}  // namespace mats
