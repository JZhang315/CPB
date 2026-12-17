// IP Probe engine: owns the St2110Analyzer and the packet-feeding thread (pcap reader, live UDP receiver or the
// built-in test-pattern generator). No Qt dependency; the GUI polls the analyser (thread-safe snapshots) from a timer.
//
// Threading: start*() / stop() / analyzer() are called on the GUI thread only. Packets are fed on a worker thread
// (std::thread for pcap / UDP, the GeneratorStreamer's own thread for the demo). The analyser is only replaced while
// no worker is running, so the pointer returned by analyzer() stays valid until the next start*() call.
#pragma once
#if MATS_GUI_HAVE_ST2110
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Status.h"
#include "mats/st2110/Analyzer.h"
#include "mats/st2110/Generator.h"
#include "mats/st2110/Packet.h"

namespace mats::gui::ipprobe {

enum class SourceKind { None = 0, Pcap, Udp, Demo };

struct JoinConfig {
  std::vector<st2110::Endpoint> endpoints;
  std::string interfaceIp;   // "" = OS default
  uint32_t sourceIp = 0;     // SSM source (0 = ASM)
};

struct DemoConfig {
  int width = 1920;
  int height = 1080;
  int rateNum = 25;
  int rateDen = 1;
  bool audio = true;
  bool anc = true;
  bool seamless = true;       // ST 2022-7 leg B copy of the video
  bool impairments = true;    // periodic drops (leg A and B), a short freeze every minute
};

class Engine {
 public:
  Engine();
  ~Engine();
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  void setEventSink(EventSink* sink) { sink_ = sink; }

  // SDPs registered with every analyser created for pcap / UDP sources (and with the current one immediately).
  Status addSdp(const std::string& text);
  void clearSdps() { sdps_.clear(); }
  int sdpCount() const { return int(sdps_.size()); }
  // SDPs applied to the current analyser (registered ones + the one next to the capture / the generator's).
  int activeSdpCount() const { return activeSdps_; }

  Status startPcap(const std::string& path, const std::vector<std::string>& extraSdps);
  Status startUdp(const JoinConfig& cfg);
  Status startDemo(const DemoConfig& cfg = DemoConfig());
  // Stops feeding; the analyser and its results stay available.
  void stop();
  // Drops the analyser (after stop()).
  void clear();

  bool running() const;
  SourceKind kind() const { return kind_; }
  std::string sourceLabel() const { return label_; }
  st2110::St2110Analyzer* analyzer() const { return analyzer_.get(); }
  uint64_t packetsFed() const { return fed_.load(); }
  // pcap: 0..1 read progress; < 0 for live sources.
  double progress() const;
  // Timestamp source of the most recently fed packet.
  st2110::TimestampSource timestampSource() const { return st2110::TimestampSource(tsSource_.load()); }
  // Non-fatal worker errors / notes (receive errors, skipped pcap frames ...). Thread-safe.
  std::string note() const;

 private:
  void newAnalyzer();
  void joinWorker();
  void setNote(const std::string& n);

  EventSink* sink_ = nullptr;
  std::vector<std::string> sdps_;
  std::unique_ptr<st2110::St2110Analyzer> analyzer_;
  std::unique_ptr<st2110::GeneratorStreamer> streamer_;
  std::thread worker_;
  std::atomic<bool> stop_{false};
  std::atomic<bool> workerRunning_{false};
  std::atomic<uint64_t> fed_{0};
  std::atomic<uint64_t> bytesRead_{0};
  std::atomic<uint64_t> fileSize_{0};
  std::atomic<int> tsSource_{0};
  SourceKind kind_ = SourceKind::None;
  int activeSdps_ = 0;
  std::string label_;
  mutable std::mutex noteMutex_;
  std::string note_;
};

}  // namespace mats::gui::ipprobe
#endif  // MATS_GUI_HAVE_ST2110
