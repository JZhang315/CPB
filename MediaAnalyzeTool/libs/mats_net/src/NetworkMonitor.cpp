#include "mats/net/NetworkMonitor.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <thread>

#include "mats/core/Log.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

namespace mats {
namespace net {

const char* sourceStateName(SourceState s) {
  switch (s) {
    case SourceState::Stopped: return "stopped";
    case SourceState::Connecting: return "connecting";
    case SourceState::Receiving: return "receiving";
    case SourceState::NoData: return "no_data";
    case SourceState::Error: return "error";
    case SourceState::Ended: return "ended";
  }
  return "?";
}

Json SourceStatus::toJson() const {
  Json j = Json::object();
  j["id"] = id;
  j["url"] = url;
  j["description"] = description;
  j["state"] = sourceStateName(state);
  j["input"] = input.toJson();
  if (hasQos) j["qos"] = qos.toJson();
  if (!lastError.empty()) j["lastError"] = lastError;
  if (sinceWallNs) j["since"] = formatIso8601(sinceWallNs);
  if (lastDataWallNs) j["lastData"] = formatIso8601(lastDataWallNs);
  j["reconnectAttempts"] = reconnectAttempts;
  return j;
}

// Forwards source events with Event.source = id.
namespace {
class Forwarder : public EventSink {
 public:
  Forwarder(std::function<void(const Event&)> fn, std::string id) : fn_(std::move(fn)), id_(std::move(id)) {}
  void onEvent(const Event& e) override {
    Event c = e;
    c.source = id_;
    fn_(c);
  }

 private:
  std::function<void(const Event&)> fn_;
  std::string id_;
};
}  // namespace

struct NetworkMonitor::Entry {
  std::string id;
  std::string url;
  std::unique_ptr<InputSource> source;
  std::unique_ptr<Forwarder> forwarder;
  std::thread thread;
  std::atomic<bool> stop{false};
  std::atomic<bool> threadRunning{false};
  // state (guarded by Impl::mutex)
  SourceState state = SourceState::Stopped;
  int64_t sinceWallNs = 0;
  int64_t lastDataWallNs = 0;
  std::string lastError;
  int reconnectAttempts = 0;
};

struct NetworkMonitor::Impl {
  mutable std::mutex mutex;
  std::map<std::string, std::shared_ptr<Entry>> entries;
  struct Subscription {
    int id;
    std::string sourceId;  // "" = all
    ChunkCallback cb;
  };
  std::vector<Subscription> subs;
  int nextSub = 1;
  EventSink* sink = nullptr;
  StateCallback stateCb;
  int noDataTimeoutMs = 2000;
  bool reconnect = true;
  int reconnectInitialMs = 1000;
  int reconnectMaxMs = 30000;
  int readTimeoutMs = 200;
  bool running = false;

  void forward(const Event& e) {
    EventSink* s = nullptr;
    {
      std::lock_guard<std::mutex> lock(mutex);
      s = sink;
    }
    if (s) s->onEvent(e);
  }

  void systemEvent(const std::string& id, Severity sev, const std::string& code, const std::string& msg, Json details) {
    Event e;
    e.wallTimeNs = nowWallNs();
    e.source = id;
    e.category = "System";
    e.code = code;
    e.severity = sev;
    e.message = msg;
    e.details = std::move(details);
    forward(e);
  }

  void setState(const std::shared_ptr<Entry>& e, SourceState st, const std::string& error = "") {
    SourceState old;
    StateCallback cb;
    {
      std::lock_guard<std::mutex> lock(mutex);
      old = e->state;
      if (old == st && error.empty()) return;
      e->state = st;
      e->sinceWallNs = nowWallNs();
      if (!error.empty()) e->lastError = error;
      cb = stateCb;
    }
    const char* code = "input_state";
    Severity sev = Severity::Info;
    switch (st) {
      case SourceState::Connecting: code = "input_connecting"; break;
      case SourceState::NoData: code = old == SourceState::Receiving ? "input_no_data" : "input_connected";
        sev = old == SourceState::Receiving ? Severity::Warning : Severity::Info; break;
      case SourceState::Receiving: code = "input_receiving"; break;
      case SourceState::Error: code = "input_error"; sev = Severity::Error; break;
      case SourceState::Ended: code = "input_ended"; break;
      case SourceState::Stopped: code = "input_stopped"; break;
    }
    Json d = Json::object();
    d["from"] = sourceStateName(old);
    d["to"] = sourceStateName(st);
    if (!error.empty()) d["error"] = error;
    std::string msg = std::string("input ") + sourceStateName(st);
    if (!error.empty()) msg += ": " + error;
    systemEvent(e->id, sev, code, msg, d);
    if (cb) cb(e->id, old, st);
  }

  void dispatch(const std::string& id, const DataChunk& c) {
    std::vector<ChunkCallback> cbs;
    {
      std::lock_guard<std::mutex> lock(mutex);
      for (const Subscription& s : subs)
        if (s.sourceId.empty() || s.sourceId == id) cbs.push_back(s.cb);
    }
    for (const ChunkCallback& cb : cbs) cb(id, c);
  }

  // sleeps in slices while checking the stop flag; returns false when stopped
  static bool sleepSlices(Entry& e, int ms) {
    int64_t deadline = nowMonotonicNs() + int64_t(ms) * 1000000LL;
    while (!e.stop.load()) {
      int64_t now = nowMonotonicNs();
      if (now >= deadline) return true;
      int64_t rem = (deadline - now) / 1000000LL;
      std::this_thread::sleep_for(std::chrono::milliseconds(rem > 50 ? 50 : (rem < 1 ? 1 : rem)));
    }
    return false;
  }

  void run(std::shared_ptr<Entry> e) {
    InputSource* src = e->source.get();
    int delay;
    bool reconnectEnabled;
    int readTimeout;
    {
      std::lock_guard<std::mutex> lock(mutex);
      delay = reconnectInitialMs;
      reconnectEnabled = reconnect;
      readTimeout = readTimeoutMs;
    }
    while (!e->stop.load()) {
      setState(e, SourceState::Connecting);
      Status s = src->open();
      if (!s.ok()) {
        setState(e, SourceState::Error, s.message());
        if (!reconnectEnabled || !src->isNetwork()) break;
        {
          std::lock_guard<std::mutex> lock(mutex);
          ++e->reconnectAttempts;
        }
        Json d = Json::object();
        d["delayMs"] = delay;
        d["attempt"] = e->reconnectAttempts;
        systemEvent(e->id, Severity::Warning, "input_reconnect", strf("reconnecting in %d ms", delay), d);
        if (!sleepSlices(*e, delay)) break;
        delay = std::min(delay * 2, reconnectMaxMs);
        continue;
      }
      setState(e, SourceState::NoData);
      int64_t lastDataMono = nowMonotonicNs();
      bool receivedAny = false;
      bool ended = false;
      bool errored = false;
      DataChunk c;
      while (!e->stop.load()) {
        Status r = src->read(&c, readTimeout);
        int64_t now = nowMonotonicNs();
        if (!r.ok()) {
          setState(e, SourceState::Error, r.message());
          errored = true;
          break;
        }
        if (!c.data.empty()) {
          lastDataMono = now;
          receivedAny = true;
          {
            std::lock_guard<std::mutex> lock(mutex);
            e->lastDataWallNs = c.arrivalWallNs ? c.arrivalWallNs : nowWallNs();
          }
          if (e->state != SourceState::Receiving) setState(e, SourceState::Receiving);
          delay = reconnectInitialMs;
          dispatch(e->id, c);
          continue;
        }
        if (src->eof()) {
          ended = true;
          break;
        }
        int noData;
        {
          std::lock_guard<std::mutex> lock(mutex);
          noData = noDataTimeoutMs;
        }
        if (e->state == SourceState::Receiving && noData > 0 && (now - lastDataMono) / 1000000LL > noData)
          setState(e, SourceState::NoData);
      }
      src->close();
      if (ended) {
        setState(e, SourceState::Ended);
        break;
      }
      if (e->stop.load()) break;
      if (!reconnectEnabled || !src->isNetwork()) {
        if (!errored) setState(e, SourceState::Stopped);
        break;
      }
      {
        std::lock_guard<std::mutex> lock(mutex);
        ++e->reconnectAttempts;
      }
      Json d = Json::object();
      d["delayMs"] = delay;
      d["attempt"] = e->reconnectAttempts;
      d["hadData"] = receivedAny;
      systemEvent(e->id, Severity::Warning, "input_reconnect", strf("connection lost, reconnecting in %d ms", delay), d);
      if (!sleepSlices(*e, delay)) break;
      delay = std::min(delay * 2, reconnectMaxMs);
    }
    if (src->isOpen()) src->close();
    if (e->stop.load() && e->state != SourceState::Ended && e->state != SourceState::Error)
      setState(e, SourceState::Stopped);
    e->threadRunning = false;
  }

  void startEntry(const std::shared_ptr<Entry>& e) {
    if (e->threadRunning.load()) return;
    if (e->thread.joinable()) e->thread.join();
    e->stop = false;
    e->threadRunning = true;
    e->thread = std::thread([this, e] { run(e); });
  }

  static void stopEntry(const std::shared_ptr<Entry>& e) {
    e->stop = true;
    if (e->source) e->source->interrupt();  // makes a blocking open()/read() return promptly
    if (e->thread.joinable()) e->thread.join();
  }

  std::shared_ptr<Entry> find(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = entries.find(id);
    return it == entries.end() ? nullptr : it->second;
  }

  SourceStatus statusOf(const Entry& e) const {
    SourceStatus st;
    st.id = e.id;
    st.url = e.url;
    st.description = e.source->description();
    st.input = e.source->stats();
    st.hasQos = e.source->qos() != nullptr;
    if (st.hasQos) st.qos = e.source->qosSnapshot();
    {
      std::lock_guard<std::mutex> lock(mutex);
      st.state = e.state;
      st.lastError = e.lastError.empty() ? st.input.lastError : e.lastError;
      st.sinceWallNs = e.sinceWallNs;
      st.lastDataWallNs = e.lastDataWallNs;
      st.reconnectAttempts = e.reconnectAttempts;
    }
    return st;
  }
};

// ---------------------------------------------------------------- NetworkMonitor

NetworkMonitor::NetworkMonitor() : impl_(new Impl) {}

NetworkMonitor::~NetworkMonitor() {
  stop();
  std::map<std::string, std::shared_ptr<Entry>> entries;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    entries.swap(impl_->entries);
  }
  for (auto& kv : entries) Impl::stopEntry(kv.second);
}

void NetworkMonitor::setEventSink(EventSink* sink) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->sink = sink;
}

void NetworkMonitor::setStateCallback(StateCallback cb) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->stateCb = std::move(cb);
}

void NetworkMonitor::setNoDataTimeoutMs(int ms) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->noDataTimeoutMs = ms;
}

void NetworkMonitor::setReconnect(bool enabled, int initialDelayMs, int maxDelayMs) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->reconnect = enabled;
  impl_->reconnectInitialMs = initialDelayMs < 10 ? 10 : initialDelayMs;
  impl_->reconnectMaxMs = maxDelayMs < impl_->reconnectInitialMs ? impl_->reconnectInitialMs : maxDelayMs;
}

void NetworkMonitor::setReadTimeoutMs(int ms) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->readTimeoutMs = ms < 10 ? 10 : ms;
}

Status NetworkMonitor::addSource(const std::string& id, const std::string& url, const SourceOptions& options) {
  Status st;
  std::unique_ptr<InputSource> src = SourceFactory::create(url, options, &st);
  if (!src) return st.ok() ? Status::Error("cannot create source for " + url) : st;
  return addSource(id, std::move(src));
}

Status NetworkMonitor::addSource(const std::string& id, std::unique_ptr<InputSource> source) {
  if (id.empty()) return Status::Error("source id must not be empty");
  if (!source) return Status::Error("null source");
  auto e = std::make_shared<Entry>();
  e->id = id;
  e->url = source->url();
  Impl* impl = impl_.get();
  e->forwarder.reset(new Forwarder([impl](const Event& ev) { impl->forward(ev); }, id));
  source->setEventSink(e->forwarder.get());
  source->setSourceName(id);
  e->source = std::move(source);
  bool startNow;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->entries.count(id)) return Status::Error("source id '" + id + "' already exists");
    impl_->entries[id] = e;
    startNow = impl_->running;
  }
  if (startNow) impl_->startEntry(e);
  return Status::Ok();
}

bool NetworkMonitor::removeSource(const std::string& id) {
  std::shared_ptr<Entry> e;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->entries.find(id);
    if (it == impl_->entries.end()) return false;
    e = it->second;
    impl_->entries.erase(it);
    impl_->subs.erase(std::remove_if(impl_->subs.begin(), impl_->subs.end(),
                                     [&](const Impl::Subscription& s) { return s.sourceId == id; }),
                      impl_->subs.end());
  }
  Impl::stopEntry(e);
  return true;
}

bool NetworkMonitor::hasSource(const std::string& id) const { return impl_->find(id) != nullptr; }

std::vector<std::string> NetworkMonitor::sourceIds() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  std::vector<std::string> ids;
  for (const auto& kv : impl_->entries) ids.push_back(kv.first);
  return ids;
}

size_t NetworkMonitor::sourceCount() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->entries.size();
}

int NetworkMonitor::subscribe(const std::string& id, ChunkCallback cb) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  int sid = impl_->nextSub++;
  impl_->subs.push_back(Impl::Subscription{sid, id, std::move(cb)});
  return sid;
}

void NetworkMonitor::unsubscribe(int subscriptionId) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->subs.erase(std::remove_if(impl_->subs.begin(), impl_->subs.end(),
                                   [&](const Impl::Subscription& s) { return s.id == subscriptionId; }),
                    impl_->subs.end());
}

Status NetworkMonitor::start() {
  std::vector<std::shared_ptr<Entry>> list;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->running = true;
    for (auto& kv : impl_->entries) list.push_back(kv.second);
  }
  for (auto& e : list) impl_->startEntry(e);
  return Status::Ok();
}

void NetworkMonitor::stop() {
  std::vector<std::shared_ptr<Entry>> list;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->running = false;
    for (auto& kv : impl_->entries) list.push_back(kv.second);
  }
  for (auto& e : list) Impl::stopEntry(e);
}

bool NetworkMonitor::running() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->running;
}

Status NetworkMonitor::startSource(const std::string& id) {
  std::shared_ptr<Entry> e = impl_->find(id);
  if (!e) return Status::Error("unknown source '" + id + "'");
  impl_->startEntry(e);
  return Status::Ok();
}

void NetworkMonitor::stopSource(const std::string& id) {
  std::shared_ptr<Entry> e = impl_->find(id);
  if (e) Impl::stopEntry(e);
}

Status NetworkMonitor::restartSource(const std::string& id) {
  std::shared_ptr<Entry> e = impl_->find(id);
  if (!e) return Status::Error("unknown source '" + id + "'");
  Impl::stopEntry(e);
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    e->reconnectAttempts = 0;
    e->lastError.clear();
  }
  impl_->startEntry(e);
  return Status::Ok();
}

bool NetworkMonitor::sourceStatus(const std::string& id, SourceStatus* out) const {
  std::shared_ptr<Entry> e = impl_->find(id);
  if (!e) return false;
  if (out) *out = impl_->statusOf(*e);
  return true;
}

std::vector<SourceStatus> NetworkMonitor::allStatus() const {
  std::vector<std::shared_ptr<Entry>> list;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    for (const auto& kv : impl_->entries) list.push_back(kv.second);
  }
  std::vector<SourceStatus> out;
  for (const auto& e : list) out.push_back(impl_->statusOf(*e));
  return out;
}

Json NetworkMonitor::allStatusJson() const {
  Json j = Json::object();
  j["running"] = running();
  Json arr = Json::array();
  for (const SourceStatus& s : allStatus()) arr.push_back(s.toJson());
  j["sources"] = arr;
  return j;
}

InputSource* NetworkMonitor::source(const std::string& id) const {
  std::shared_ptr<Entry> e = impl_->find(id);
  return e ? e->source.get() : nullptr;
}

}  // namespace net
}  // namespace mats
