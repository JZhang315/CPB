// mats-monitor: headless 24/7 transport stream monitoring daemon.
//
// Every configured input is opened through mats::net (NetworkMonitor: one reader thread per input, state tracking,
// reconnection with backoff) and analysed by its own mats::ts::TsAnalyzer in live mode (arrival clock, PCR jitter,
// ETR 290 timers ticked every 100 ms so a dead input raises PAT/PMT/PID errors). Analyzer events (ETR 290, PSI/SI,
// SCTE-35, ...) and input events (QoS, input loss, state changes) go into mats::monitor::MonitorEngine (alarm rules,
// SNMP traps, heartbeats, status file / CSV log, HTTP status API). An optional mats::monitor::WebDashboard shows the
// inputs, services, ETR 290 counters and alarms; with mats_media (+ mats_qc) it also shows loudness (--decode-audio)
// and key-frame thumbnails (--thumbnails).
//
// Configuration: JSON file, see apps/cli/monitor/example_config.json and --help-config.
// Exit codes: 0 = clean shutdown (Ctrl+C / SIGTERM / --duration elapsed; --self-test passed),
//             1 = configuration / startup error or failed --self-test.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "common/CliArgs.h"
#include "common/CliCommon.h"
#include "common/CliInterrupt.h"
#include "mats/core/FileUtil.h"
#include "mats/core/Json.h"
#include "mats/core/Platform.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/monitor/MonitorEngine.h"
#include "mats/monitor/WebDashboard.h"
#include "mats/net/FileSource.h"
#include "mats/net/InputSource.h"
#include "mats/net/NetworkMonitor.h"
#include "mats/net/UdpSource.h"
#include "mats/net/Url.h"
#include "mats/ts/Etr290.h"
#include "mats/ts/StreamTypes.h"
#include "mats/ts/TsAnalyzer.h"

#if defined(MATS_CLI_HAVE_MEDIA)
#include "mats/media/AudioDecoder.h"
#include "mats/media/FfmpegLog.h"
#include "mats/media/ImageWriter.h"
#include "mats/media/Scaler.h"
#include "mats/media/VideoDecoder.h"
#endif
#if defined(MATS_CLI_HAVE_MEDIA) && defined(MATS_CLI_HAVE_QC)
#include "mats/qc/LoudnessMeter.h"
#define MATS_MONITOR_LOUDNESS 1
#endif

namespace {

using mats::Json;
using mats::Status;
using mats::strf;
namespace fs = std::filesystem;
namespace mon = mats::monitor;
namespace net = mats::net;

const char* const kProg = "mats-monitor";

const char* const kConfigHelp = R"(Configuration file (JSON). All MonitorEngine keys are accepted at the top level:
{
  "name": "Headend A",                       // site / engine name
  "inputs": [                                // required, one entry per monitored input
    { "id": "mcast1",                        // unique id (Event.source, alarm source, dashboard input id)
      "name": "Studio feed",                 // display name
      "url": "udp://239.1.1.1:1234?ifaddr=192.168.1.10",   // any mats_net URL or a file path
      "tuning": "239.1.1.1:1234",            // dashboard label (frequency, multicast group, ...)
      "type": "UDP",                         // dashboard type label
      "enabled": true,
      "heartbeatSec": 5,                     // automatic input heartbeat (alarm "input_loss"), 0 = off
      "options": { "loop": true, "pcr": true, "pace": 0, "ifaddr": "", "timeout": 1000, "buffer": 4194304,
                   "fifo": 0, "latency": 120, "passphrase": "", "mode": "caller", "streamid": "" } } ],
  "analysis": { "disable": ["Unreferenced_PID"],          // ETR 290 checks (codes or P1/P2/P3)
                "thresholds": { "pcrMaxIntervalMs": 40 }, // Etr290Thresholds JSON
                "requireDvbSi": false },
  "network": { "noDataTimeoutMs": 2000, "reconnect": true, "reconnectDelayMs": 1000, "reconnectMaxDelayMs": 30000 },
  "rules": "default",                        // MonitorEngine alarm rules ("default" | "none" | {"rules": [...]})
  "alarmDefinitions": [ ... ],
  "snmp": { "enabled": true, "targets": [ { "host": "10.0.0.5", "port": 162, "community": "public" } ] },
  "heartbeats": [ { "key": "mcast1:101", "timeoutSec": 5, "alarmCode": "service_loss" } ],
  "reports": { "statusFile": "", "intervalSec": 5, "eventLogCsv": "events.csv" },
  "http": { "enabled": true, "port": 8080, "bindAddress": "0.0.0.0" },     // MonitorEngine status API
  "dashboard": { "enabled": true, "bindAddress": "0.0.0.0", "port": 1570, "siteName": "Headend A",
                 "loudnessTarget": -23.0, "pollIntervalMs": 1500 }
}
File inputs default to "loop": true and PCR pacing ("pcr": true) so they behave like a live feed; relative paths are
resolved against the directory of the configuration file. FileSource restarts the file as is: each loop wrap shows up
as one Continuity_count_error per PID plus a PCR discontinuity (PCR_error) unless the file is loop-clean. Heartbeat keys fed by mats-monitor: "<input id>" (every
received chunk) and "<input id>:<program_number>" (service components carried data during the last 2 s).
)";

// ------------------------------------------------------------------------------------------ small helpers
std::string hostOfUrl(const std::string& url) {
  net::ParsedUrl p;
  return net::parseUrl(url, &p) ? p.host : std::string();
}

bool isLoopbackHost(const std::string& h) { return h == "localhost" || h == "::1" || mats::startsWith(h, "127."); }

std::string bitrateShort(double bps) {
  if (bps <= 0) return "0";
  if (bps >= 1e6) return strf("%.2fM", bps / 1e6);
  return strf("%.0fk", bps / 1e3);
}

// Writes a text file atomically (temporary file + rename).
bool writeFileAtomic(const std::string& path, const std::string& text) {
  const std::string tmp = path + ".tmp";
  if (!mats::writeTextFile(tmp, text).ok()) return false;
  std::error_code ec;
  fs::rename(fs::u8path(tmp), fs::u8path(path), ec);
  if (ec) {
    fs::remove(fs::u8path(tmp), ec);
    return mats::writeTextFile(path, text).ok();
  }
  return true;
}

// Minimal blocking HTTP/1.1 GET over loopback (self-test). Returns the status code (0 on connection failure).
int httpGet(const std::string& host, uint16_t port, const std::string& path, std::string* body) {
  mats::platformNetworkInit();
  mats::SocketHandle s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == mats::kInvalidSocket) return 0;
#if defined(MATS_PLATFORM_WINDOWS)
  DWORD tv = 3000;
  ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
#else
  timeval tv{};
  tv.tv_sec = 3;
  ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) addr.sin_addr.s_addr = htonl(0x7F000001);
  if (::connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
    mats::closeSocket(s);
    return 0;
  }
  const std::string req = "GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\nConnection: close\r\n\r\n";
  if (::send(s, req.data(), int(req.size()), 0) != int(req.size())) {
    mats::closeSocket(s);
    return 0;
  }
  std::string resp;
  char buf[8192];
  for (;;) {
    const int n = int(::recv(s, buf, int(sizeof(buf)), 0));
    if (n <= 0) break;
    resp.append(buf, size_t(n));
  }
  mats::closeSocket(s);
  int code = 0;
  if (resp.size() > 12 && mats::startsWith(resp, "HTTP/1.")) code = std::atoi(resp.c_str() + 9);
  const size_t hdrEnd = resp.find("\r\n\r\n");
  if (body) *body = hdrEnd == std::string::npos ? std::string() : resp.substr(hdrEnd + 4);
  return code;
}

// ------------------------------------------------------------------------------------------ configuration
struct InputDef {
  std::string id, name, url, tuning, type;
  bool enabled = true;
  double heartbeatSec = 5.0;
  bool isFile = false;
  net::SourceOptions options;
};

// Applies the "options" object of an input to SourceOptions (URL query parameters still override these).
void applyInputOptions(const Json& o, net::SourceOptions* so) {
  if (!o.isObject()) return;
  so->loop = o.get("loop", so->loop);
  so->paceFromPcr = o.get("pcr", so->paceFromPcr);
  so->paceBitrate = o.get("pace", so->paceBitrate);
  so->chunkSize = size_t(std::max(1024, o.get("chunk", int(so->chunkSize))));
  so->ifaddr = o.get("ifaddr", so->ifaddr);
  so->inputLossTimeoutMs = o.get("timeout", so->inputLossTimeoutMs);
  so->recvBufferBytes = o.get("buffer", so->recvBufferBytes);
  so->fifoDatagrams = o.get("fifo", so->fifoDatagrams);
  so->mdi = o.get("mdi", so->mdi);
  so->srtLatencyMs = o.get("latency", so->srtLatencyMs);
  so->srtPassphrase = o.get("passphrase", so->srtPassphrase);
  so->srtMode = o.get("mode", so->srtMode);
  so->srtStreamId = o.get("streamid", so->srtStreamId);
  so->autoReconnect = o.get("reconnect", so->autoReconnect);
  const std::string rtp = mats::toLower(o.get("rtp", ""));
  if (rtp == "0" || rtp == "off" || rtp == "false") so->rtpMode = net::RtpMode::Off;
  else if (rtp == "1" || rtp == "on" || rtp == "true" || rtp == "force") so->rtpMode = net::RtpMode::Force;
  else if (rtp == "auto") so->rtpMode = net::RtpMode::Auto;
}

Status parseInputs(const Json& cfg, const std::string& configDir, std::vector<InputDef>* out) {
  const Json* arr = cfg.find("inputs");
  if (!arr || !arr->isArray() || arr->empty()) return Status::Error("config: \"inputs\" must be a non-empty array");
  std::set<std::string> ids;
  for (const Json& j : arr->asArray()) {
    if (!j.isObject()) return Status::Error("config: each input must be an object");
    InputDef d;
    d.url = j.get("url", "");
    if (d.url.empty()) return Status::Error("config: input without \"url\"");
    d.id = j.get("id", "");
    d.name = j.get("name", "");
    if (d.id.empty()) d.id = !d.name.empty() ? d.name : strf("in%zu", out->size() + 1);
    if (d.name.empty()) d.name = d.id;
    if (!ids.insert(d.id).second) return Status::Error("config: duplicate input id '" + d.id + "'");
    d.enabled = j.get("enabled", true);
    d.heartbeatSec = j.get("heartbeatSec", 5.0);
    d.isFile = net::SourceFactory::schemeOf(d.url) == "file";
    if (d.isFile && !mats::isUrl(d.url)) {
      fs::path p = fs::u8path(d.url);
      if (p.is_relative() && !configDir.empty()) d.url = (fs::u8path(configDir) / p).lexically_normal().u8string();
    }
    if (!net::SourceFactory::supportsScheme(net::SourceFactory::schemeOf(d.url)))
      return Status::Error("config: input '" + d.id + "': unsupported URL '" + d.url + "'");
    d.type = j.get("type", d.isFile ? std::string("File") : mats::toUpper(net::SourceFactory::schemeOf(d.url)));
    d.tuning = j.get("tuning", "");
    if (d.tuning.empty()) {
      net::ParsedUrl pu;
      if (!d.isFile && net::parseUrl(d.url, &pu)) d.tuning = pu.host + (pu.port >= 0 ? strf(":%d", pu.port) : std::string());
      else d.tuning = mats::fileName(d.url);
    }
    d.options.sourceName = d.id;
    if (d.isFile) {  // behave like a live feed by default
      d.options.loop = true;
      d.options.paceFromPcr = true;
    }
    if (const Json* o = j.find("options")) applyInputOptions(*o, &d.options);
    out->push_back(d);
  }
  return Status::Ok();
}

// Engine config = configuration without the mats-monitor specific sections, plus "sources" from the inputs.
Json engineConfigFrom(const Json& cfg, const std::vector<InputDef>& inputs) {
  Json e = cfg;
  e.erase("inputs");
  e.erase("dashboard");
  e.erase("analysis");
  e.erase("network");
  if (!e.contains("sources")) {
    Json src = Json::array();
    for (const auto& in : inputs) {
      Json s = Json::object();
      s["id"] = in.id;
      s["name"] = in.name;
      s["url"] = in.url;
      s["enabled"] = in.enabled;
      Json extra = Json::object();
      extra["tuning"] = in.tuning;
      extra["type"] = in.type;
      s["extra"] = extra;
      src.push_back(s);
    }
    e["sources"] = src;
  }
  return e;
}

Status applyAnalysisConfig(const Json& a, mats::ts::TsAnalyzerOptions* opt) {
  if (a.isNull()) return Status::Ok();
  if (!a.isObject()) return Status::Error("config: \"analysis\" must be an object");
  if (const Json* t = a.find("thresholds")) opt->etr290 = mats::ts::Etr290Thresholds::fromJson(*t);
  opt->etr290.requireDvbSiTables = a.get("requireDvbSi", opt->etr290.requireDvbSiTables);
  if (const Json* d = a.find("disable")) {
    std::vector<std::string> list;
    if (d->isString()) list = mats::split(d->asString(), ',');
    else if (d->isArray())
      for (const Json& x : d->asArray()) list.push_back(x.asString(""));
    for (const std::string& raw : list) {
      const std::string tok = mats::toLower(mats::trim(raw));
      if (tok.empty()) continue;
      bool matched = false;
      for (int i = 0; i < mats::ts::kEtr290CheckCount; ++i) {
        const auto c = mats::ts::Etr290Check(i);
        const bool prio = (tok == "p1" || tok == "p2" || tok == "p3") && mats::ts::etr290CheckPriority(c) == tok[1] - '0';
        if (prio || tok == mats::toLower(mats::ts::etr290CheckCode(c))) {
          opt->etr290.enabled[i] = false;
          matched = true;
        }
      }
      if (!matched) return Status::Error("config: analysis.disable: unknown ETR 290 check '" + raw + "'");
    }
  }
  opt->maxEventsPerSecond = a.get("maxEventsPerSecond", opt->maxEventsPerSecond);
  return Status::Ok();
}

// ------------------------------------------------------------------------------------------ per input pipeline
struct DecodeSettings {
  bool audio = false;
  bool thumbnails = false;
  double thumbIntervalSec = 10.0;
  int thumbWidth = 320;
};

class Pipeline {
 public:
  Pipeline(const InputDef& def, const mats::ts::TsAnalyzerOptions& base, mon::MonitorEngine* engine, mon::WebDashboard* dash,
           const DecodeSettings& dec)
      : def_(def), engine_(engine), dash_(dash), dec_(dec) {
    mats::ts::TsAnalyzerOptions o = base;
    o.source = def.id;
    o.liveMode = true;
    o.buildTableTrees = false;
    o.collectOffsetSeries = false;
    o.packetRingSize = 0;
    o.parseEitSchedule = false;
    o.seriesMaxSamples = 3600;
    o.seriesMaxSpanSec = 3600;
    o.maxEtr290Occurrences = 10000;
    analyzer_.reset(new mats::ts::TsAnalyzer(o));
    analyzer_->setEventSink(engine);
  }
  ~Pipeline() { analyzer_->setPesCallback(nullptr); }

  const InputDef& def() const { return def_; }
  mats::ts::TsAnalyzer& analyzer() { return *analyzer_; }

  // Reader thread of this input (NetworkMonitor).
  void onChunk(const net::DataChunk& c) {
    if (c.data.empty()) return;
    if (c.hint == net::ContentHint::FMP4) {
      if (!warnedFmp4_.exchange(true))
        mats::cli::warn(kProg, "input " + def_.id + " delivers fragmented MP4 - only MPEG-TS is analysed");
      return;
    }
    const int64_t wall = c.arrivalWallNs ? c.arrivalWallNs : mats::nowWallNs();
    analyzer_->feed(c.data.data(), c.data.size(), wall);
    bytes_ += c.data.size();
    lastDataWallNs_ = wall;
    engine_->noteActivity(def_.id, wall);
  }

  uint64_t bytes() const { return bytes_.load(); }
  int64_t lastDataWallNs() const { return lastDataWallNs_.load(); }

  // Main thread, ~1/s: services -> dashboard, service heartbeats, decode plan.
  void refresh(int64_t nowWall) {
    snap_ = analyzer_->snapshot(false, false);
    std::set<std::string> keys;
    for (const auto& sv : snap_.services) {
      const std::string key = def_.id + ":" + std::to_string(sv.programNumber);
      keys.insert(key);
      bool active = false;
      for (const auto& c : sv.components) {
        const mats::ts::PidInfo* pi = snap_.findPid(c.pid);
        if (pi && pi->lastSeenWallNs > 0 && nowWall - pi->lastSeenWallNs < 2000000000LL) active = true;
      }
      if (active) engine_->noteActivity(key, nowWall);
      if (!dash_) continue;
      mon::DashboardService ds;
      ds.key = key;
      ds.inputId = def_.id;
      ds.serviceId = sv.programNumber;
      ds.name = sv.name.empty() ? strf("Service %u", unsigned(sv.programNumber)) : sv.name;
      ds.provider = sv.provider;
      bool video = false, audio = false;
      for (const auto& c : sv.components) {
        mon::DashboardPid dp;
        dp.pid = c.pid;
        dp.type = (c.description.empty() ? mats::ts::streamTypeName(c.streamType) : c.description) + (c.language.empty() ? "" : " " + c.language);
        ds.pids.push_back(dp);
        if (c.kind == mats::ts::PidKind::Video && !video) {
          video = true;
          ds.videoCodec = mats::ts::codecDisplayName(c.codec);
        }
        if (c.kind == mats::ts::PidKind::Audio) audio = true;
      }
      ds.type = video ? "tv" : (audio ? "radio" : "data");
      ds.bitrateBps = sv.bitrateBps;
      {
        std::lock_guard<std::mutex> lock(decMutex_);
        auto it = videoSize_.find(key);
        if (it != videoSize_.end()) {
          ds.width = it->second.first;
          ds.height = it->second.second;
        }
      }
      dash_->setService(ds);
    }
    if (dash_)
      for (const auto& k : serviceKeys_)
        if (!keys.count(k)) dash_->removeService(k);
    serviceKeys_ = keys;
    updateDecodePlan();
  }

  const mats::ts::TsSnapshot& lastSnapshot() const { return snap_; }

 private:
#if defined(MATS_CLI_HAVE_MEDIA)
  struct AudioTrack {
    std::string serviceKey, label, codec;
    uint16_t pid = 0;
    mats::media::AudioDecoder decoder;
    bool opened = false, failed = false;
#if defined(MATS_MONITOR_LOUDNESS)
    mats::qc::LoudnessMeter meter;
    int rate = 0, channels = 0;
#endif
    int64_t lastPushNs = 0;
  };
  struct VideoTrack {
    std::string serviceKey, codec;
    uint16_t pid = 0;
    mats::media::VideoDecoder decoder;
    mats::media::Scaler scaler;
    bool opened = false, failed = false;
    int64_t lastThumbNs = 0;
  };

  static std::string ffAudioCodec(const std::string& c) {
    if (c == "latm") return "aac_latm";
    if (c == "aac" || c == "ac3" || c == "eac3" || c == "mp2" || c == "mp3" || c == "mp1") return c;
    return std::string();
  }
  static std::string ffVideoCodec(const std::string& c) {
    if (c == "h264" || c == "hevc" || c == "mpeg2video" || c == "mpeg1video" || c == "mpeg4video" || c == "av1" || c == "vvc")
      return c == "mpeg4video" ? std::string("mpeg4") : c;
    return std::string();
  }
#endif

  void updateDecodePlan() {
#if defined(MATS_CLI_HAVE_MEDIA)
    if (!dec_.audio && !dec_.thumbnails) return;
    std::vector<uint16_t> pids;
    {
      std::lock_guard<std::mutex> lock(decMutex_);
      for (const auto& sv : snap_.services) {
        const std::string key = def_.id + ":" + std::to_string(sv.programNumber);
        bool haveVideo = false;
        for (const auto& c : sv.components) {
#if defined(MATS_MONITOR_LOUDNESS)
          if (dec_.audio && c.kind == mats::ts::PidKind::Audio && !ffAudioCodec(c.codec).empty() && !audio_.count(c.pid)) {
            std::unique_ptr<AudioTrack> t(new AudioTrack());
            t->serviceKey = key;
            t->pid = c.pid;
            t->codec = ffAudioCodec(c.codec);
            t->label = mats::ts::codecDisplayName(c.codec) + (c.language.empty() ? "" : " " + c.language);
            audio_[c.pid] = std::move(t);
          }
#endif
          if (dec_.thumbnails && !haveVideo && c.kind == mats::ts::PidKind::Video && !ffVideoCodec(c.codec).empty()) {
            haveVideo = true;
            if (!video_.count(c.pid)) {
              std::unique_ptr<VideoTrack> t(new VideoTrack());
              t->serviceKey = key;
              t->pid = c.pid;
              t->codec = ffVideoCodec(c.codec);
              video_[c.pid] = std::move(t);
            }
          }
        }
      }
      for (const auto& a : audio_) pids.push_back(a.first);
      for (const auto& v : video_) pids.push_back(v.first);
    }
    std::sort(pids.begin(), pids.end());
    if (pids != pesPids_) {
      pesPids_ = pids;
      analyzer_->setPesCallback([this](const mats::ts::PesPacket& p) { onPes(p); }, pids);
    }
#endif
  }

#if defined(MATS_CLI_HAVE_MEDIA)
  // Reader thread (inside TsAnalyzer::feed).
  void onPes(const mats::ts::PesPacket& p) {
    if (p.payload.empty()) return;
    std::lock_guard<std::mutex> lock(decMutex_);
    const int64_t now = mats::nowWallNs();
#if defined(MATS_MONITOR_LOUDNESS)
    auto ai = audio_.find(p.pid);
    if (ai != audio_.end()) {
      AudioTrack& t = *ai->second;
      if (t.failed) return;
      if (!t.opened) {
        Status s = t.decoder.openRaw(t.codec);
        if (!s.ok()) {
          t.failed = true;
          mats::cli::warn(kProg, strf("%s PID 0x%04X: loudness disabled: %s", def_.id.c_str(), unsigned(p.pid), s.message().c_str()));
          return;
        }
        t.opened = true;
      }
      t.decoder.sendRaw(p.payload.data(), p.payload.size(), p.pts);
      mats::AudioFrame f;
      while (t.decoder.receive(&f) == mats::media::DecodeResult::Frame) {
        if (f.sampleRate != t.rate || f.channels != t.channels) {
          t.meter.reset();
          t.rate = f.sampleRate;
          t.channels = f.channels;
        }
        t.meter.process(f);
      }
      if (dash_ && t.rate > 0 && now - t.lastPushNs >= 1000000000LL) {
        t.lastPushNs = now;
        mon::LoudnessReading r;
        r.serviceKey = t.serviceKey;
        r.pid = t.pid;
        r.label = t.label;
        auto finite = [](double v) { return std::isfinite(v) ? v : -70.0; };
        r.momentary = finite(t.meter.momentary());
        r.shortTerm = finite(t.meter.shortTerm());
        r.integrated = finite(t.meter.integrated());
        r.lra = std::isfinite(t.meter.loudnessRange()) ? t.meter.loudnessRange() : 0.0;
        r.truePeak = finite(t.meter.truePeak());
        r.timeNs = now;
        dash_->pushLoudness(r);
      }
      return;
    }
#endif
    auto vi = video_.find(p.pid);
    if (vi == video_.end()) return;
    VideoTrack& t = *vi->second;
    if (t.failed) return;
    if (!t.opened) {
      mats::media::VideoDecoderOptions vo;
      vo.threads = 1;
      vo.skipFrame = mats::media::SkipFrameMode::NonKey;  // key frames only: thumbnails are cheap
      Status s = t.decoder.openRaw(t.codec, vo);
      if (!s.ok()) {
        t.failed = true;
        mats::cli::warn(kProg, strf("%s PID 0x%04X: thumbnails disabled: %s", def_.id.c_str(), unsigned(p.pid), s.message().c_str()));
        return;
      }
      t.opened = true;
    }
    t.decoder.sendRaw(p.payload.data(), p.payload.size(), p.pts);
    mats::VideoFrame f;
    while (t.decoder.receive(&f) == mats::media::DecodeResult::Frame) {
      if (!f.valid()) continue;
      videoSize_[t.serviceKey] = std::make_pair(f.width, f.height);
      if (!dash_ || now - t.lastThumbNs < int64_t(dec_.thumbIntervalSec * 1e9)) continue;
      t.lastThumbNs = now;
      const int w = std::min(dec_.thumbWidth, f.width);
      int h = int(std::lround(double(f.height) * double(w) / double(f.width) * double(f.sarDen > 0 ? f.sarDen : 1) /
                              double(f.sarNum > 0 ? f.sarNum : 1)));
      h = std::max(2, h & ~1);
      mats::VideoFrame small;
      std::vector<uint8_t> jpeg;
      if (t.scaler.convert(f, mats::PixelFormat::YUV420P, w & ~1, h, &small, mats::media::ScaleAlgo::Bilinear).ok() &&
          mats::media::encodeJpeg(small, &jpeg, 75).ok())
        dash_->setThumbnail(t.serviceKey, std::string(jpeg.begin(), jpeg.end()), now);
    }
  }
  std::map<uint16_t, std::unique_ptr<AudioTrack>> audio_;
  std::map<uint16_t, std::unique_ptr<VideoTrack>> video_;
  std::vector<uint16_t> pesPids_;
#endif

  InputDef def_;
  mon::MonitorEngine* engine_;
  mon::WebDashboard* dash_;
  DecodeSettings dec_;
  std::unique_ptr<mats::ts::TsAnalyzer> analyzer_;
  std::atomic<uint64_t> bytes_{0};
  std::atomic<int64_t> lastDataWallNs_{0};
  std::atomic<bool> warnedFmp4_{false};
  std::mutex decMutex_;
  std::map<std::string, std::pair<int, int>> videoSize_;
  std::set<std::string> serviceKeys_;
  mats::ts::TsSnapshot snap_;
};

// ------------------------------------------------------------------------------------------ self-test sender
// Sends a TS file in a loop as 7-packet datagrams to the (ephemeral) port of a loopback UdpSource, paced at the
// file's PCR rate.
class LoopbackSender {
 public:
  LoopbackSender(std::vector<uint8_t> data, double rateBps, std::function<int()> port)
      : data_(std::move(data)), rate_(rateBps), port_(std::move(port)) {
    thread_ = std::thread([this] { run(); });
  }
  ~LoopbackSender() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
  }
  uint64_t sentBytes() const { return sent_.load(); }

  // Mux rate from the first and last PCR of the first PCR PID (0 when not determinable).
  static double pcrRate(const std::vector<uint8_t>& d) {
    int pcrPid = -1;
    int64_t first = -1, last = -1;
    size_t firstOff = 0, lastOff = 0;
    for (size_t off = 0; off + 188 <= d.size(); off += 188) {
      int pid = -1;
      int64_t pcr = 0;
      if (!net::FileSource::extractPcr(d.data() + off, 188, &pid, &pcr)) continue;
      if (pcrPid < 0) pcrPid = pid;
      if (pid != pcrPid) continue;
      if (first < 0) {
        first = pcr;
        firstOff = off;
      }
      last = pcr;
      lastOff = off;
    }
    if (first < 0 || last <= first) return 0;
    return double(lastOff - firstOff) * 8.0 * 27e6 / double(last - first);
  }

 private:
  void run() {
    mats::platformNetworkInit();
    mats::SocketHandle s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == mats::kInvalidSocket) return;
    const size_t kDatagram = 7 * 188;
    const int64_t start = mats::nowMonotonicNs();
    size_t pos = 0;
    uint64_t sent = 0;
    while (!stop_) {
      const int port = port_();
      if (port <= 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        continue;
      }
      sockaddr_in to{};
      to.sin_family = AF_INET;
      to.sin_port = htons(uint16_t(port));
      to.sin_addr.s_addr = htonl(0x7F000001);
      for (int burst = 0; burst < 64 && !stop_; ++burst) {
        if (pos + kDatagram > data_.size()) pos = 0;
        ::sendto(s, reinterpret_cast<const char*>(data_.data() + pos), int(kDatagram), 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
        pos += kDatagram;
        sent += kDatagram;
        sent_ = sent;
        const double dueSec = double(sent) * 8.0 / rate_;
        const double ahead = dueSec - double(mats::nowMonotonicNs() - start) / 1e9;
        if (ahead > 0.0005) std::this_thread::sleep_for(std::chrono::microseconds(int64_t(ahead * 1e6)));
      }
    }
    mats::closeSocket(s);
  }
  std::vector<uint8_t> data_;
  double rate_;
  std::function<int()> port_;
  std::atomic<bool> stop_{false};
  std::atomic<uint64_t> sent_{0};
  std::thread thread_;
};

// ------------------------------------------------------------------------------------------ status
struct InputStatusView {
  std::string state = "stopped";
  double bitrate = 0;
  uint64_t p[3] = {0, 0, 0};
  size_t services = 0;
  uint64_t cc = 0;
};

InputStatusView inputView(const net::NetworkMonitor& nm, Pipeline& pl) {
  InputStatusView v;
  net::SourceStatus st;
  if (nm.sourceStatus(pl.def().id, &st)) {
    v.state = net::sourceStateName(st.state);
    v.bitrate = st.input.bitrateBps;
  }
  const mats::ts::TsSnapshot& s = pl.lastSnapshot();
  const auto tot = mats::ts::etr290PriorityTotals(s.etr290);
  for (int i = 0; i < 3; ++i) v.p[i] = tot.count[i];
  v.services = s.services.size();
  v.cc = s.ccErrors;
  return v;
}

Json statusJson(const mon::MonitorEngine& engine, const net::NetworkMonitor& nm, std::vector<std::unique_ptr<Pipeline>>& pipes) {
  Json j = Json::object();
  j["tool"] = kProg;
  j["time"] = mats::formatIso8601(mats::nowWallNs());
  Json inputs = Json::array();
  for (auto& pl : pipes) {
    const InputStatusView v = inputView(nm, *pl);
    const mats::ts::TsSnapshot& s = pl->lastSnapshot();
    Json in = Json::object();
    in["id"] = pl->def().id;
    in["name"] = pl->def().name;
    in["url"] = pl->def().url;
    in["tuning"] = pl->def().tuning;
    in["state"] = v.state;
    in["health"] = mon::healthName(engine.sourceHealth(pl->def().id));
    in["bitrateBps"] = v.bitrate;
    in["bytes"] = double(pl->bytes());
    in["muxRateBps"] = s.muxRateBps;
    in["ccErrors"] = double(s.ccErrors);
    Json e = Json::object();
    e["p1"] = double(v.p[0]);
    e["p2"] = double(v.p[1]);
    e["p3"] = double(v.p[2]);
    in["etr290"] = e;
    Json svcs = Json::array();
    for (const auto& sv : s.services) {
      Json js = Json::object();
      js["programNumber"] = int(sv.programNumber);
      js["name"] = sv.name;
      js["provider"] = sv.provider;
      js["bitrateBps"] = sv.bitrateBps;
      svcs.push_back(js);
    }
    in["services"] = svcs;
    net::SourceStatus st;
    if (nm.sourceStatus(pl->def().id, &st)) {
      in["input"] = st.input.toJson();
      if (st.hasQos) in["qos"] = st.qos.toJson();
      if (!st.lastError.empty()) in["lastError"] = st.lastError;
    }
    inputs.push_back(in);
  }
  j["inputs"] = inputs;
  j["engine"] = engine.status();
  return j;
}

std::string statusLine(const mon::MonitorEngine& engine, const net::NetworkMonitor& nm, std::vector<std::unique_ptr<Pipeline>>& pipes) {
  std::string line = mats::formatLocalTime(mats::nowWallNs());
  for (auto& pl : pipes) {
    const InputStatusView v = inputView(nm, *pl);
    line += strf(" | %s %s %sb/s svc %zu P1/P2/P3 %llu/%llu/%llu", pl->def().id.c_str(), v.state.c_str(), bitrateShort(v.bitrate).c_str(), v.services,
                 static_cast<unsigned long long>(v.p[0]), static_cast<unsigned long long>(v.p[1]), static_cast<unsigned long long>(v.p[2]));
  }
  line += strf(" | alarms %zu, health %s", engine.alarms().activeCount(), mon::healthName(engine.overallHealth()));
  return line;
}

}  // namespace

int main(int argc, char** argv) {
  mats::cli::Args args(kProg,
                       "24/7 headless transport stream monitor: mats_net inputs -> TsAnalyzer (live, ETR 290) -> MonitorEngine\n"
                       "(alarms, SNMP traps, heartbeats, status API) + web dashboard. Stop with Ctrl+C / SIGTERM.\n"
                       "Exit codes: 0 = clean shutdown (or --self-test passed), 1 = configuration/startup error or self-test failure");
  args.option("config", 'c', "file", "configuration file (JSON; see --help-config and apps/cli/monitor/example_config.json)");
  args.flag("help-config", 0, "describe the configuration file format and exit");
  args.flag("check-config", 0, "validate the configuration and exit");
  args.option("duration", 'd', "sec", "stop after N seconds (default: run until Ctrl+C / SIGTERM)");
  args.option("status-file", 0, "path", "write a JSON status (inputs, services, ETR 290, QoS, engine status) every status interval");
  args.option("status-interval", 0, "sec", "console status line / status file period", "10");
  args.flag("decode-audio", 0, "decode audio PIDs and push EBU R128 loudness to the dashboard (needs FFmpeg)");
  args.flag("thumbnails", 0, "decode key frames of the first video PID per service for dashboard thumbnails (needs FFmpeg)");
  args.option("thumbnail-interval", 0, "sec", "minimum period between thumbnails of a service", "10");
  args.option("thumbnail-width", 0, "px", "thumbnail width", "320");
  args.option("self-test", 0, "tsfile", "feed this TS file to every loopback udp:// input, then verify data, services and /api/status");
  args.flag("verbose", 'v', "verbose diagnostics");
  args.flag("quiet", 'q', "no periodic status line");
  bool wantHelp = false;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "-h" || a == "--help") wantHelp = true;
    if (a == "--help-config") {
      std::printf("%s", kConfigHelp);
      return mats::cli::kExitOk;
    }
  }
  if (!args.parse(argc, argv)) return wantHelp ? mats::cli::kExitOk : mats::cli::kExitError;
  const bool quiet = args.getFlag("quiet");
  const bool verbose = args.getFlag("verbose");
  mats::cli::setupLogging(verbose, false);
  if (!args.has("config")) {
    args.usage();
    return mats::cli::fail(kProg, "--config is required");
  }
#if defined(MATS_CLI_HAVE_MEDIA)
  // Decoding starts mid-stream (missing parameter sets until the next key frame): FFmpeg messages only with --verbose.
  mats::media::installFfmpegLogRouting(verbose ? mats::LogLevel::Warning : mats::LogLevel::Off);
#endif

  // ---- configuration
  const std::string configPath = args.get("config");
  Json cfg;
  std::string perr;
  if (!Json::parseFile(configPath, &cfg, &perr)) return mats::cli::fail(kProg, "cannot read " + configPath + ": " + perr);
  if (!cfg.isObject()) return mats::cli::fail(kProg, configPath + ": configuration must be a JSON object");
  std::vector<InputDef> inputs;
  Status st = parseInputs(cfg, mats::parentPath(configPath), &inputs);
  if (!st.ok()) return mats::cli::fail(kProg, st.message());
  mats::ts::TsAnalyzerOptions baseOpt;
  st = applyAnalysisConfig(cfg["analysis"], &baseOpt);
  if (!st.ok()) return mats::cli::fail(kProg, st.message());
  const Json& dashCfg = cfg["dashboard"];
  if (!dashCfg.isNull() && !dashCfg.isObject()) return mats::cli::fail(kProg, "config: \"dashboard\" must be an object");
  const Json& netCfg = cfg["network"];

  mon::MonitorEngine engine;
  st = engine.configure(engineConfigFrom(cfg, inputs));
  if (!st.ok()) return mats::cli::fail(kProg, "config: " + st.message());

  DecodeSettings dec;
  dec.audio = args.getFlag("decode-audio");
  dec.thumbnails = args.getFlag("thumbnails");
  dec.thumbIntervalSec = std::max(0.5, args.getDouble("thumbnail-interval", 10.0));
  dec.thumbWidth = std::max(16, std::min(1920, args.getInt("thumbnail-width", 320)));
#if !defined(MATS_CLI_HAVE_MEDIA)
  if (dec.audio || dec.thumbnails) mats::cli::warn(kProg, "built without mats_media (FFmpeg): --decode-audio / --thumbnails ignored");
  dec.audio = dec.thumbnails = false;
#elif !defined(MATS_MONITOR_LOUDNESS)
  if (dec.audio) mats::cli::warn(kProg, "built without mats_qc: --decode-audio ignored");
  dec.audio = false;
#endif
  const bool dashEnabled = dashCfg.get("enabled", !dashCfg.isNull());
  if (dec.thumbnails && !dashEnabled) mats::cli::warn(kProg, "--thumbnails / --decode-audio only feed the web dashboard (dashboard disabled)");

  if (args.getFlag("check-config")) {
    std::printf("%s: configuration OK: %zu input(s), dashboard %s, engine http %s\n", kProg, inputs.size(), dashEnabled ? "on" : "off",
                cfg["http"].get("enabled", false) ? "on" : "off");
    for (const auto& in : inputs) std::printf("  %-12s %-24s %s%s\n", in.id.c_str(), in.name.c_str(), in.url.c_str(), in.enabled ? "" : " (disabled)");
    return mats::cli::kExitOk;
  }

  double duration = 0;
  if (args.has("duration")) {
    duration = args.getDouble("duration", 0.0);
    if (duration < 0) return mats::cli::fail(kProg, "invalid --duration value");
  }
  const double statusInterval = std::max(0.5, args.getDouble("status-interval", 10.0));
  const std::string statusFile = args.get("status-file", "");
  std::vector<uint8_t> selfTestData;
  double selfTestRate = 0;
  if (args.has("self-test")) {
    const std::string f = args.get("self-test");
    if (!mats::readFile(f, &selfTestData).ok() || selfTestData.size() < 188 * 100) return mats::cli::fail(kProg, "--self-test: cannot read TS file " + f);
    selfTestData.resize(selfTestData.size() / 188 * 188);
    selfTestRate = LoopbackSender::pcrRate(selfTestData);
    if (selfTestRate <= 0) selfTestRate = 4e6;
    if (duration <= 0) duration = 5;
  }

  mats::cli::installStopHandler();

  // ---- engine + dashboard
  st = engine.start();
  if (!st.ok()) return mats::cli::fail(kProg, "cannot start the monitor engine: " + st.message());
  for (const auto& in : inputs) {
    if (!in.enabled || in.heartbeatSec <= 0 || engine.heartbeats().state(in.id, nullptr)) continue;
    engine.heartbeats().expect(in.id, in.heartbeatSec, "input_loss", in.id, "no data from input " + in.name);
  }
  std::unique_ptr<mon::WebDashboard> dash;
  if (dashEnabled) {
    dash.reset(new mon::WebDashboard(&engine));
    mon::WebDashboard::Options o;
    o.bindAddress = dashCfg.get("bindAddress", o.bindAddress);
    const int port = dashCfg.get("port", int(o.port));
    if (port < 0 || port > 65535) return mats::cli::fail(kProg, "config: dashboard.port: invalid port");
    o.port = uint16_t(port);
    o.siteName = dashCfg.get("siteName", cfg.get("name", o.siteName));
    o.pollIntervalMs = dashCfg.get("pollIntervalMs", o.pollIntervalMs);
    o.loudnessTarget = dashCfg.get("loudnessTarget", o.loudnessTarget);
    o.loudnessTolerance = dashCfg.get("loudnessTolerance", o.loudnessTolerance);
    o.truePeakMax = dashCfg.get("truePeakMax", o.truePeakMax);
    o.allowSetupPost = dashCfg.get("allowSetupPost", false);
    o.setupToken = dashCfg.get("setupToken", "");
    st = dash->start(o);
    if (!st.ok()) {
      engine.stop();
      return mats::cli::fail(kProg, "cannot start the web dashboard: " + st.message());
    }
    for (const auto& in : inputs) dash->setInput({in.id, in.name, in.tuning, in.type});
  }
  if (!quiet) {
    if (engine.http()) std::fprintf(stderr, "%s: status API on http://%s:%u/api/status\n", kProg, cfg["http"].get("bindAddress", "0.0.0.0").c_str(),
                                    unsigned(engine.http()->port()));
    if (dash) std::fprintf(stderr, "%s: web dashboard on http://%s:%u/\n", kProg, dash->options().bindAddress.c_str(), unsigned(dash->port()));
  }

  // ---- inputs
  std::vector<std::unique_ptr<Pipeline>> pipes;
  net::NetworkMonitor nm;
  nm.setEventSink(&engine);
  nm.setNoDataTimeoutMs(netCfg.get("noDataTimeoutMs", 2000));
  nm.setReconnect(netCfg.get("reconnect", true), netCfg.get("reconnectDelayMs", 1000), netCfg.get("reconnectMaxDelayMs", 30000));
  nm.setReadTimeoutMs(100);
  for (const auto& in : inputs) {
    if (!in.enabled) continue;
    pipes.emplace_back(new Pipeline(in, baseOpt, &engine, dash.get(), dec));
    Pipeline* pl = pipes.back().get();
    st = nm.addSource(in.id, in.url, in.options);
    if (!st.ok()) {
      nm.stop();
      if (dash) dash->stop();
      engine.stop();
      return mats::cli::fail(kProg, "input '" + in.id + "': " + st.message());
    }
    nm.subscribe(in.id, [pl](const std::string&, const net::DataChunk& c) { pl->onChunk(c); });
  }
  st = nm.start();
  if (!st.ok()) {
    if (dash) dash->stop();
    engine.stop();
    return mats::cli::fail(kProg, "cannot start the inputs: " + st.message());
  }
  if (!quiet) std::fprintf(stderr, "%s: monitoring %zu input(s)%s\n", kProg, pipes.size(), duration > 0 ? strf(" for %.0f s", duration).c_str() : " (Ctrl+C to stop)");

  // ---- self-test senders
  std::vector<std::unique_ptr<LoopbackSender>> senders;
  std::set<std::string> fedInputs;
  if (!selfTestData.empty()) {
    for (auto& pl : pipes) {
      const std::string& url = pl->def().url;
      if (net::SourceFactory::schemeOf(url) != "udp" || !isLoopbackHost(hostOfUrl(url))) continue;
      const std::string id = pl->def().id;
      net::NetworkMonitor* nmp = &nm;
      senders.emplace_back(new LoopbackSender(selfTestData, selfTestRate, [nmp, id]() {
        auto* udp = dynamic_cast<net::UdpSource*>(nmp->source(id));
        return udp && udp->isOpen() ? udp->localPort() : 0;
      }));
      fedInputs.insert(id);
      if (!quiet) std::fprintf(stderr, "%s: self-test: sending the test file to input %s at %s\n", kProg, id.c_str(), mats::humanBitrate(selfTestRate).c_str());
    }
  }

  // ---- main loop
  const int64_t startMono = mats::nowMonotonicNs();
  int64_t lastTick = 0, lastRefresh = 0, lastStatus = startMono;
  while (!mats::cli::stopRequested()) {
    const int64_t mono = mats::nowMonotonicNs();
    if (duration > 0 && double(mono - startMono) / 1e9 >= duration) break;
    const int64_t wall = mats::nowWallNs();
    if (mono - lastTick >= 100000000LL) {
      lastTick = mono;
      for (auto& pl : pipes) pl->analyzer().tick(wall);
    }
    if (mono - lastRefresh >= 1000000000LL) {
      lastRefresh = mono;
      for (auto& pl : pipes) pl->refresh(wall);
    }
    if (double(mono - lastStatus) / 1e9 >= statusInterval) {
      lastStatus = mono;
      if (!quiet) std::fprintf(stderr, "%s\n", statusLine(engine, nm, pipes).c_str());
      if (!statusFile.empty() && !writeFileAtomic(statusFile, statusJson(engine, nm, pipes).dump(2)))
        mats::cli::warn(kProg, "cannot write status file " + statusFile);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  if (!quiet) std::fprintf(stderr, "%s: stopping%s\n", kProg, mats::cli::stopRequested() ? " (signal)" : "");

  // ---- self-test verification (before shutdown: the HTTP servers are still running)
  int exitCode = mats::cli::kExitOk;
  if (!selfTestData.empty()) {
    for (auto& pl : pipes) pl->refresh(mats::nowWallNs());
    bool pass = true;
    auto check = [&](bool ok, const std::string& what) {
      std::printf("self-test: %-4s %s\n", ok ? "ok" : "FAIL", what.c_str());
      pass = pass && ok;
    };
    for (auto& pl : pipes) {
      const bool expectData = pl->def().isFile || fedInputs.count(pl->def().id);
      if (!expectData) continue;
      const auto& s = pl->lastSnapshot();
      check(pl->bytes() > 0, strf("input %s received %llu bytes", pl->def().id.c_str(), static_cast<unsigned long long>(pl->bytes())));
      std::vector<std::string> names;
      for (const auto& sv : s.services) names.push_back(sv.name.empty() ? std::to_string(sv.programNumber) : sv.name);
      check(!s.services.empty(), strf("input %s services: %s", pl->def().id.c_str(), names.empty() ? "none" : mats::join(names, ", ").c_str()));
    }
    auto probe = [&](const char* what, const std::string& bind, uint16_t port, const std::string& path) {
      std::string body;
      const std::string host = (bind.empty() || bind == "0.0.0.0" || bind == "::") ? std::string("127.0.0.1") : bind;
      const int code = httpGet(host, port, path, &body);
      std::string err;
      const Json j = Json::parse(body, &err);
      check(code == 200 && err.empty() && (j.isObject() || j.isArray()), strf("%s GET http://%s:%u%s -> %d (%zu bytes JSON)", what, host.c_str(), unsigned(port), path.c_str(),
                                                             code, body.size()));
      return j;
    };
    bool anyHttp = false;
    if (engine.http() && engine.http()->running()) {
      anyHttp = true;
      const Json j = probe("engine", cfg["http"].get("bindAddress", "0.0.0.0"), engine.http()->port(), "/api/status");
      check(j["sources"].size() == inputs.size(), strf("engine /api/status lists %zu source(s)", j["sources"].size()));
    }
    if (dash) {
      anyHttp = true;
      probe("dashboard", dash->options().bindAddress, dash->port(), "/api/status");
      const Json in = probe("dashboard", dash->options().bindAddress, dash->port(), "/api/inputs");
      const Json& list = in.isArray() ? in : in["inputs"];
      check(list.size() == pipes.size(), strf("dashboard /api/inputs lists %zu input(s)", list.size()));
    }
    check(anyHttp, "an HTTP status server (\"http\" or \"dashboard\") is enabled");
    std::printf("self-test: %s\n", pass ? "PASS" : "FAILED");
    if (!pass) exitCode = mats::cli::kExitError;
  }

  // ---- shutdown (order: senders, inputs, analyzers, dashboard, engine)
  senders.clear();
  nm.stop();
  for (auto& pl : pipes) pl->analyzer().flush();
  if (!statusFile.empty()) {
    for (auto& pl : pipes) pl->refresh(mats::nowWallNs());
    writeFileAtomic(statusFile, statusJson(engine, nm, pipes).dump(2));
  }
  if (!quiet) std::fprintf(stderr, "%s\n", statusLine(engine, nm, pipes).c_str());
  pipes.clear();
  if (dash) dash->stop();
  dash.reset();
  engine.stop();
  mats::cli::markShutdownComplete();
  return exitCode;
}
