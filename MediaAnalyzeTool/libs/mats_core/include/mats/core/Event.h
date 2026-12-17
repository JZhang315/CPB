#pragma once
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "mats/core/Json.h"

namespace mats {

enum class Severity { Info = 0, Warning, Error, Critical };
const char* severityName(Severity s);
Severity severityFromName(const std::string& name, Severity def = Severity::Info);

// Every noteworthy occurrence detected by any analyser: ETR 290 errors, table changes, SCTE-35 events,
// QoS problems, black/freeze/silence, loudness violations, alarms etc.
struct Event {
  int64_t wallTimeNs = 0;             // host wall clock (ns since epoch) when detected
  int64_t streamTimeNs = INT64_MIN;   // stream position (ns) if known, else INT64_MIN
  int64_t byteOffset = -1;            // byte offset in input if known
  std::string source;                 // input/source name (file name, "udp://239.1.1.1:1234", mosaic tile id)
  std::string category;               // "ETR290.P1" / "ETR290.P2" / "ETR290.P3" / "PSI" / "SI" / "SCTE35" / "PES" / "QoS" / "Video" / "Audio" / "Loudness" / "QC" / "System"
  std::string code;                   // machine readable, e.g. "CC_error", "PAT_error_2", "black_frame", "service_loss"
  Severity severity = Severity::Info;
  int pid = -1;                       // -1 when not PID specific
  int serviceId = -1;                 // program number when applicable
  std::string message;                // human readable
  Json details;                       // structured extras

  Json toJson() const;
  std::string toString() const;
};

class EventSink {
 public:
  virtual ~EventSink() = default;
  virtual void onEvent(const Event& e) = 0;
};

// Thread-safe fan-out of events to listeners. Also an EventSink itself so it can be chained.
class EventBus : public EventSink {
 public:
  using Listener = std::function<void(const Event&)>;
  int addListener(Listener l);
  void removeListener(int id);
  void onEvent(const Event& e) override;
  void emit(Event e) { onEvent(e); }

 private:
  std::mutex mutex_;
  std::vector<std::pair<int, Listener>> listeners_;
  int nextId_ = 1;
};

// Collects events in memory (bounded ring) - handy for CLI and tests.
class EventRecorder : public EventSink {
 public:
  explicit EventRecorder(size_t maxEvents = 100000) : max_(maxEvents) {}
  void onEvent(const Event& e) override;
  std::vector<Event> events() const;
  size_t count() const;
  size_t countBySeverity(Severity s) const;
  size_t countByCode(const std::string& code) const;
  void clear();

 private:
  mutable std::mutex mutex_;
  std::vector<Event> events_;
  size_t max_;
  size_t dropped_ = 0;
};

// Helper to build events with a fixed source/category.
class EventEmitter {
 public:
  EventEmitter() = default;
  EventEmitter(EventSink* sink, std::string source, std::string category)
      : sink_(sink), source_(std::move(source)), category_(std::move(category)) {}
  void setSink(EventSink* sink) { sink_ = sink; }
  EventSink* sink() const { return sink_; }
  void setSource(std::string s) { source_ = std::move(s); }
  const std::string& source() const { return source_; }
  void setCategory(std::string c) { category_ = std::move(c); }
  void emit(Severity sev, const std::string& code, const std::string& message, int pid = -1,
            int64_t streamTimeNs = INT64_MIN, Json details = Json(), int serviceId = -1) const;
  void emit(Event e) const;

 private:
  EventSink* sink_ = nullptr;
  std::string source_;
  std::string category_;
};

}  // namespace mats
