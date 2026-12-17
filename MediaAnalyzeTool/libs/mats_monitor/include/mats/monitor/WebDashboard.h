#pragma once
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Json.h"
#include "mats/core/Status.h"
#include "mats/monitor/AlarmManager.h"
#include "mats/monitor/HttpStatusServer.h"

namespace mats {
namespace monitor {

class MonitorEngine;
struct MonitorSource;

// One monitored input (tuner, IP stream, file...). Shown as a dashboard card "name (tuning)".
struct DashboardInput {
  std::string id;      // matches MonitorEngine source ids / Event::source
  std::string name;    // "ABC-DVBC"
  std::string tuning;  // "304MHz", "DVB-S", "UDP 239.1.1.1:1234"
  std::string type;    // free text: "DVB-C", "DVB-S2", "UDP", "SRT", ...
  Json toJson() const;
};

struct DashboardPid {
  int pid = -1;
  std::string type;  // "Video MPEG-2", "Audio AAC eng", ...
};

// A program/service inside an input.
struct DashboardService {
  std::string key;       // unique id used in URLs (/api/vq/<key>, /api/thumb/<key>.jpg), e.g. "in1:8101"
  std::string inputId;
  int serviceId = -1;    // program_number
  std::string name;
  std::string provider;
  std::string type = "tv";  // "tv" | "radio" | "data"
  std::vector<DashboardPid> pids;
  int width = 0, height = 0;  // current video resolution (0 = unknown)
  std::string videoCodec;
  double bitrateBps = 0.0;
  Json toJson() const;
};

struct VideoQualitySample {
  int64_t timeNs = 0;     // wall clock
  double blocking = 0.0;  // no-reference artefact scores in percent (0..100)
  double blurring = 0.0;
  double ringing = 0.0;
  double bitrateBps = 0.0;
};

struct LoudnessReading {
  std::string serviceKey;
  int pid = -1;
  std::string label;  // "MPEG-1 L2 eng", "AC-3 5.1"...
  double momentary = -70.0;   // LUFS
  double shortTerm = -70.0;   // LUFS
  double integrated = -70.0;  // LUFS
  double lra = 0.0;           // LU
  double truePeak = -70.0;    // dBTP
  int64_t timeNs = 0;
};

// Embedded single-page web dashboard for remote 24/7 monitoring ("MATS Monitor"): input cards with service
// lists, live alarm log, thumbnails, per-service video quality charts/gauges, loudness table, ETR 290 overview
// and a setup page. Self contained (HTML/CSS/JS embedded, no external libraries, no internet).
//
// Producers push data from any thread (setInput/setService/setThumbnail/pushVideoQuality/pushLoudness, ETR 290
// counters via onEvent); the HTTP worker threads read it. With an attached MonitorEngine the dashboard
// subscribes to its EventBus (the engine must outlive the dashboard), takes alarms/health/config from it, lists
// the engine's sources as inputs and forwards unknown /api/* routes (/api/events, /metrics...) to
// MonitorEngine::handleHttp.
//
// REST API (JSON unless noted):
//   GET /                         app shell (hash routes #/Dashboard #/Services #/Thumbs #/Videoquality[/<key>]
//                                 #/Loudness #/Etr290 #/Alarms #/Setup #/Help), /app.css, /app.js
//   GET /api/status               engine status + site/dashboard info
//   GET /api/inputs               inputs with health, tuning and their services (state ok/warning/alarm)
//   GET /api/services             all services (resolution, bitrate, PIDs, state, hasThumb)
//   GET /api/alarms?since=&limit= alarm log (newest first); since = ms since epoch (last change >= since)
//   GET /api/etr290               ETR 290 overview of all inputs;  GET /api/etr290/<input>  one input
//   GET /api/vq/<service>?since=  video quality samples [tMs, blocking, blurring, ringing, bitrateBps] + actual/min/max
//   GET /api/loudness             loudness rows with per-value ok flags against the configured target
//   GET /api/thumb/<service>.jpg  latest JPEG pushed through setThumbnail() (image/jpeg, 404 if none)
//   GET /api/setup                configuration (engine config, SNMP targets, thresholds), editable flag
//   POST /api/setup               {"config": {...engine config...}} -> MonitorEngine::configure(); only when
//                                 Options::allowSetupPost; token via "X-MATS-Token" header or ?token= when
//                                 Options::setupToken is set.
class WebDashboard : public EventSink {
 public:
  struct Options {
    std::string bindAddress = "0.0.0.0";
    uint16_t port = 1570;              // 0 = ephemeral (tests)
    std::string siteName = "MATS";     // header: "MATS Monitor / <siteName>"
    int pollIntervalMs = 1500;         // client polling period
    size_t vqCapacity = 3600;          // samples kept per service
    double etrRecentSec = 10.0;        // ETR 290 LED red while the last error is younger than this
    double loudnessTarget = -23.0;     // LUFS (EBU R128)
    double loudnessTolerance = 1.0;    // LU around the target for M/S/I cells
    double truePeakMax = -1.0;         // dBTP
    double lraMax = 20.0;              // LU
    size_t maxThumbnailBytes = 2 * 1024 * 1024;
    bool allowSetupPost = false;
    std::string setupToken;            // required for POST when not empty
    int workerThreads = 4;
    Json toJson() const;               // without the token
  };

  explicit WebDashboard(MonitorEngine* engine = nullptr);
  ~WebDashboard() override;
  WebDashboard(const WebDashboard&) = delete;
  WebDashboard& operator=(const WebDashboard&) = delete;

  void setOptions(const Options& o);  // HTTP bind settings take effect on the next start()
  Options options() const;
  Status start();
  Status start(const Options& o);
  void stop();
  bool running() const;
  uint16_t port() const;

  // ---- producers (thread-safe)
  void setInput(const DashboardInput& in);
  void removeInput(const std::string& id);
  void setService(const DashboardService& s);  // insert or replace (keeps samples/thumbnail)
  void removeService(const std::string& key);
  void setServiceVideo(const std::string& key, int width, int height, const std::string& codec, double bitrateBps);
  void setThumbnail(const std::string& serviceKey, std::string jpegBytes, int64_t timeNs = 0);
  void pushVideoQuality(const std::string& serviceKey, const VideoQualitySample& s);
  void pushVideoQuality(const std::string& serviceKey, int64_t timeNs, double blocking, double blurring, double ringing,
                        double bitrateBps);
  void pushLoudness(const LoudnessReading& r);
  // ETR 290 counters (category "ETR290.P1/P2/P3"); fed automatically from the attached engine's EventBus.
  void onEvent(const Event& e) override;

  // ---- read side (what the REST API returns)
  Json statusJson() const;
  Json inputsJson() const;
  Json servicesJson() const;
  Json alarmsJson(int64_t sinceMs = 0, size_t limit = 500) const;
  Json etr290Json(const std::string& inputId) const;  // empty id -> all inputs (array)
  Json vqJson(const std::string& serviceKey, int64_t sinceMs = 0) const;
  Json loudnessJson() const;
  Json setupJson() const;
  bool thumbnail(const std::string& serviceKey, std::string* jpeg) const;

  bool handleHttp(const HttpStatusServer::Request& req, HttpStatusServer::Response* resp);

  // Embedded assets.
  static std::string indexHtml();
  static std::string appCss();
  static std::string appJs();
  static std::vector<size_t> assetChunkSizes();  // for tests (MSVC string literal limit)
  static const std::vector<std::pair<std::string, int>>& etr290Checks();  // code, priority

 private:
  struct EtrCounter {
    int priority = 1;
    int64_t count = 0;
    int64_t lastNs = 0;
    std::string lastMessage;
  };
  struct VqState {
    std::deque<VideoQualitySample> samples;
  };
  struct Thumb {
    std::shared_ptr<const std::string> jpeg;
    int64_t timeNs = 0;
  };
  std::string inputName(const std::string& id) const;  // caller holds mutex_
  // registered inputs + engine sources + inputs referenced by services; caller holds mutex_
  std::vector<DashboardInput> allInputsLocked(const std::vector<MonitorSource>& engineSources) const;
  std::string serviceStateLocked(const DashboardService& s, const std::vector<Alarm>& active) const;

  MonitorEngine* engine_ = nullptr;
  int busListener_ = 0;
  std::unique_ptr<HttpStatusServer> http_;
  mutable std::mutex mutex_;
  Options opt_;
  std::vector<DashboardInput> inputs_;
  std::map<std::string, DashboardService> services_;
  std::vector<std::string> serviceOrder_;
  std::map<std::string, Thumb> thumbs_;
  std::map<std::string, VqState> vq_;
  std::map<std::string, LoudnessReading> loudness_;  // key: serviceKey|pid
  std::map<std::string, std::map<std::string, EtrCounter>> etr_;  // input -> code -> counter
};

}  // namespace monitor
}  // namespace mats
