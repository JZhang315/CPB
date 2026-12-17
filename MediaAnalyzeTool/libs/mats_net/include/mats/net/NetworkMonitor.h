// Network-wide stream monitoring backbone: runs many InputSources concurrently (one reader thread each),
// fans chunks out to subscribers, tracks per-source state/QoS, forwards Events with Event.source = id and
// reconnects network sources with exponential backoff. Thread-safe.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Json.h"
#include "mats/core/Status.h"
#include "mats/net/InputSource.h"

namespace mats {
namespace net {

enum class SourceState { Stopped = 0, Connecting, Receiving, NoData, Error, Ended };
const char* sourceStateName(SourceState s);

struct SourceStatus {
  std::string id;
  std::string url;
  std::string description;
  SourceState state = SourceState::Stopped;
  InputStats input;
  QosStats qos;
  bool hasQos = false;
  std::string lastError;
  int64_t sinceWallNs = 0;      // when the current state was entered
  int64_t lastDataWallNs = 0;
  int reconnectAttempts = 0;
  Json toJson() const;
};

class NetworkMonitor {
 public:
  using ChunkCallback = std::function<void(const std::string& sourceId, const DataChunk& chunk)>;
  using StateCallback = std::function<void(const std::string& sourceId, SourceState oldState, SourceState newState)>;

  NetworkMonitor();
  ~NetworkMonitor();  // stops all threads
  NetworkMonitor(const NetworkMonitor&) = delete;
  NetworkMonitor& operator=(const NetworkMonitor&) = delete;

  // Events of all sources are forwarded here with Event.source = id (also System events about state changes).
  void setEventSink(EventSink* sink);
  void setStateCallback(StateCallback cb);
  // Receiving -> NoData after this many ms without a chunk (default 2000).
  void setNoDataTimeoutMs(int ms);
  // Reconnect policy for network sources (default on, 1 s .. 30 s exponential backoff).
  void setReconnect(bool enabled, int initialDelayMs = 1000, int maxDelayMs = 30000);
  // Per-read timeout of the reader threads (default 200 ms; shorter = faster stop).
  void setReadTimeoutMs(int ms);

  // Adds a source (created through SourceFactory). Starts immediately when the monitor is running.
  Status addSource(const std::string& id, const std::string& url, const SourceOptions& options = SourceOptions());
  // Adds an already constructed source (ownership transferred).
  Status addSource(const std::string& id, std::unique_ptr<InputSource> source);
  bool removeSource(const std::string& id);  // stops its thread, drops subscriptions
  bool hasSource(const std::string& id) const;
  std::vector<std::string> sourceIds() const;
  size_t sourceCount() const;

  // Subscribe to chunks of one source (id) or of all sources (id == ""). Returns a subscription id.
  int subscribe(const std::string& id, ChunkCallback cb);
  void unsubscribe(int subscriptionId);

  Status start();   // starts reader threads for all sources
  void stop();      // stops all threads, closes sources
  bool running() const;
  Status startSource(const std::string& id);
  void stopSource(const std::string& id);
  Status restartSource(const std::string& id);

  bool sourceStatus(const std::string& id, SourceStatus* out) const;
  std::vector<SourceStatus> allStatus() const;
  Json allStatusJson() const;  // {"running":bool,"sources":[SourceStatus...]}
  // Direct access to the source object (valid while the source is registered; do not call read() on it).
  InputSource* source(const std::string& id) const;

 private:
  struct Entry;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace net
}  // namespace mats
