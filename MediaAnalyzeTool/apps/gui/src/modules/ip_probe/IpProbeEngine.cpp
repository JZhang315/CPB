#include "modules/ip_probe/IpProbeEngine.h"

#if MATS_GUI_HAVE_ST2110
#include <algorithm>
#include <cstdio>

#include "mats/core/Platform.h"
#include "mats/st2110/PcapIo.h"
#include "mats/st2110/UdpIo.h"

namespace mats::gui::ipprobe {

using namespace mats::st2110;

Engine::Engine() = default;

Engine::~Engine() { stop(); }

void Engine::newAnalyzer() {
  AnalyzerConfig cfg;
  analyzer_ = std::make_unique<St2110Analyzer>(cfg);
  analyzer_->setEventSink(sink_);
  fed_ = 0;
  bytesRead_ = 0;
  fileSize_ = 0;
  tsSource_ = int(TimestampSource::Unknown);
  setNote(std::string());
}

Status Engine::addSdp(const std::string& text) {
  // Validate first so a broken file does not end up in the list applied to later sources.
  St2110Analyzer scratch;
  Status st = scratch.addSdp(text);
  if (!st.ok()) return st;
  sdps_.push_back(text);
  if (analyzer_ && kind_ != SourceKind::Demo) {
    st = analyzer_->addSdp(text);
    if (st.ok()) ++activeSdps_;
    return st;
  }
  return Status::Ok();
}

void Engine::joinWorker() {
  stop_ = true;
  if (worker_.joinable()) worker_.join();
  workerRunning_ = false;
}

void Engine::stop() {
  if (streamer_) {
    streamer_->stop();
    streamer_.reset();
  }
  joinWorker();
}

void Engine::clear() {
  stop();
  analyzer_.reset();
  kind_ = SourceKind::None;
  label_.clear();
}

bool Engine::running() const {
  if (streamer_ && streamer_->running()) return true;
  return workerRunning_.load();
}

double Engine::progress() const {
  if (kind_ != SourceKind::Pcap) return -1.0;
  const uint64_t size = fileSize_.load();
  if (!size) return workerRunning_ ? 0.0 : 1.0;
  if (!workerRunning_) return 1.0;
  return double(bytesRead_.load()) / double(size);
}

void Engine::setNote(const std::string& n) {
  std::lock_guard<std::mutex> lock(noteMutex_);
  note_ = n;
}

std::string Engine::note() const {
  std::lock_guard<std::mutex> lock(noteMutex_);
  return note_;
}

Status Engine::startPcap(const std::string& path, const std::vector<std::string>& extraSdps) {
  stop();
  auto reader = std::make_unique<PcapReader>();
  Status st = reader->open(path);
  if (!st.ok()) return st;
  newAnalyzer();
  activeSdps_ = 0;
  for (const std::string& s : sdps_)
    if (analyzer_->addSdp(s).ok()) ++activeSdps_;
  for (const std::string& s : extraSdps) {
    Status sst = analyzer_->addSdp(s);
    if (!sst.ok())
      setNote("SDP next to the capture ignored: " + sst.message());
    else
      ++activeSdps_;
  }
  kind_ = SourceKind::Pcap;
  label_ = path;
  fileSize_ = reader->fileSize();
  stop_ = false;
  workerRunning_ = true;
  St2110Analyzer* a = analyzer_.get();
  worker_ = std::thread([this, a, r = std::move(reader)]() {
    PacketView v;
    uint64_t n = 0;
    while (!stop_.load(std::memory_order_relaxed) && r->next(&v)) {
      a->onPacket(v);
      if ((++n & 1023u) == 0) {
        fed_ = n;
        bytesRead_ = r->bytesRead();
        tsSource_ = int(r->timestampSource());
      }
    }
    fed_ = n;
    bytesRead_ = r->bytesRead();
    tsSource_ = int(r->timestampSource());
    a->finish();
    std::string note;
    if (!r->status().ok()) note = r->status().message();
    const PcapStats& ps = r->stats();
    if (ps.ipv6Skipped || ps.fragmentsSkipped || ps.truncated || ps.unsupportedLink) {
      char buf[256];
      std::snprintf(buf, sizeof(buf), "skipped %llu IPv6, %llu IP fragments, %llu truncated, %llu unsupported-link frames",
                    (unsigned long long)ps.ipv6Skipped, (unsigned long long)ps.fragmentsSkipped,
                    (unsigned long long)ps.truncated, (unsigned long long)ps.unsupportedLink);
      note += (note.empty() ? "" : "; ") + std::string(buf);
    }
    if (stop_) note += (note.empty() ? "" : "; ") + std::string("stopped before the end of the file");
    if (!note.empty()) setNote(note);
    workerRunning_ = false;
  });
  return Status::Ok();
}

Status Engine::startUdp(const JoinConfig& cfg) {
  stop();
  if (cfg.endpoints.empty()) return Status::Error("no multicast group / port given");
  UdpReceiverConfig rc;
  rc.endpoints = cfg.endpoints;
  rc.interfaceIp = cfg.interfaceIp;
  rc.sourceIp = cfg.sourceIp;
  auto rx = std::make_unique<UdpReceiver>();
  Status st = rx->open(rc);
  if (!st.ok()) return st;
  newAnalyzer();
  activeSdps_ = 0;
  for (const std::string& s : sdps_)
    if (analyzer_->addSdp(s).ok()) ++activeSdps_;
  kind_ = SourceKind::Udp;
  label_.clear();
  for (const Endpoint& e : cfg.endpoints) label_ += (label_.empty() ? "udp://" : ",") + e.toString();
  if (!cfg.interfaceIp.empty()) label_ += " @ " + cfg.interfaceIp;
  stop_ = false;
  workerRunning_ = true;
  St2110Analyzer* a = analyzer_.get();
  worker_ = std::thread([this, a, r = std::move(rx)]() {
    Packet p;
    int64_t lastTick = 0;
    uint64_t n = 0;
    while (!stop_.load(std::memory_order_relaxed)) {
      const int res = r->receive(&p, 20);
      if (res < 0) {
        setNote("receive failed: " + socketErrorString());
        break;
      }
      if (res == 1) {
        a->onPacket(p.view());
        fed_ = ++n;
        tsSource_ = int(r->timestampSource());
      }
      const int64_t now = r->nowNs();
      if (now - lastTick > 100000000LL) {  // live input: timeouts / status evaluation from the receive clock
        a->tick(now);
        lastTick = now;
      }
    }
    r->close();
    workerRunning_ = false;
  });
  return Status::Ok();
}

Status Engine::startDemo(const DemoConfig& dc) {
  stop();
  newAnalyzer();
  StreamerConfig sc;
  StreamGenSpec& spec = sc.spec;
  spec.frames = -1;
  spec.video.width = dc.width;
  spec.video.height = dc.height;
  spec.video.rateNum = dc.rateNum;
  spec.video.rateDen = dc.rateDen;
  spec.video.label = "MATS demo video";
  spec.includeAudio = dc.audio;
  spec.audio.label = "MATS demo audio";
  spec.includeAnc = dc.anc;
  spec.anc.rateNum = dc.rateNum;
  spec.anc.rateDen = dc.rateDen;
  spec.anc.label = "MATS demo ANC";
  spec.seamlessLegB = dc.seamless;
  spec.legBDelayNs = 150000;  // 150 us path differential delay
  if (dc.impairments) {
    // Periodic impairments over the first hour: a dropped packet on leg A every 20 s (recovered by 2022-7),
    // a dropped packet on leg B every 20 s (offset 10 s), a duplicate / reorder every 30 s, a 2 s freeze per minute.
    const int64_t ppf = VideoGenerator(spec.video).packetsPerFrame();
    const int64_t fps = dc.rateDen > 0 ? std::max<int64_t>(1, dc.rateNum / dc.rateDen) : 25;
    const int64_t pps = ppf * fps;
    Impairments& im = spec.impairments;
    for (int64_t k = 0; k < 180; ++k) {
      im.dropPackets.push_back(pps * (5 + 20 * k) + 1234);
      if (dc.seamless) im.dropPacketsLegB.push_back(pps * (15 + 20 * k) + 777);
    }
    for (int64_t k = 0; k < 120; ++k) {
      im.duplicatePackets.push_back(pps * (8 + 30 * k) + 99);
      im.reorderPackets.push_back(pps * (23 + 30 * k) + 321);
    }
    for (int64_t k = 0; k < 60; ++k) im.freezes.emplace_back(fps * (40 + 60 * k), int(2 * fps));
  }
  const std::string sdp = generateSdp(spec).toString();
  activeSdps_ = analyzer_->addSdp(sdp).ok() ? 1 : 0;
  St2110Analyzer* a = analyzer_.get();
  sc.realtime = true;
  sc.callback = [this, a](const PacketView& v) {
    a->onPacket(v);
    fed_.fetch_add(1, std::memory_order_relaxed);
    tsSource_.store(int(v.tsSource), std::memory_order_relaxed);
  };
  streamer_ = std::make_unique<GeneratorStreamer>();
  Status st = streamer_->start(sc);
  if (!st.ok()) {
    streamer_.reset();
    return st;
  }
  kind_ = SourceKind::Demo;
  char buf[160];
  std::snprintf(buf, sizeof(buf), "Demo source: %dx%dp%g test pattern%s%s%s%s", dc.width, dc.height,
                dc.rateDen > 0 ? double(dc.rateNum) / dc.rateDen : 0.0, dc.audio ? " + audio" : "", dc.anc ? " + ANC" : "",
                dc.seamless ? " + 2022-7 leg B" : "", dc.impairments ? " (periodic impairments)" : "");
  label_ = buf;
  return Status::Ok();
}

}  // namespace mats::gui::ipprobe
#endif  // MATS_GUI_HAVE_ST2110
