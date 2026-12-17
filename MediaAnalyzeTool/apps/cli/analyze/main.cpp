// mats-analyze: MPEG transport / program stream analyzer (stream analyzer CLI) built on mats::ts::TsAnalyzer and
// mats::ts::PsAnalyzer. Inputs: TS files (188/192/204-byte packets, auto-detected), MPEG program streams (.mpg/.vob),
// and live inputs through mats::net::SourceFactory (udp://, rtp://, srt://, http(s):// HLS, rtmp://, dvb://, ...).
//
// Output: a text report (summary, PIDs, services, tables, ETR 290 summary, PCR, SCTE-35, T2-MI), the full snapshot as
// JSON (--json), the ETR 290 occurrence list, decoded table trees, timing series (CSV), the syntax index (TS/PSI/PES
// item list with offsets) and field trees of single index items.
//
// Exit codes: 0 = analysis completed without ETR 290 priority 1 errors,
//             2 = analysis completed and priority 1 errors were found,
//             1 = usage / I/O / input error.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "common/CliArgs.h"
#include "common/CliCommon.h"
#include "common/CliInterrupt.h"
#include "mats/core/Csv.h"
#include "mats/core/Event.h"
#include "mats/core/FileUtil.h"
#include "mats/core/Json.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/net/InputSource.h"
#include "mats/ts/Etr290.h"
#include "mats/ts/Model.h"
#include "mats/ts/Ps.h"
#include "mats/ts/StreamFormat.h"
#include "mats/ts/StreamIndex.h"
#include "mats/ts/TimingSeries.h"
#include "mats/ts/TsAnalyzer.h"

namespace {

using mats::Event;
using mats::Json;
using mats::Status;
using mats::strf;
using mats::ts::Etr290Check;
using mats::ts::OffsetSeriesType;
using mats::ts::TsAnalyzer;
using mats::ts::TsSnapshot;

const char* const kProg = "mats-analyze";
constexpr int kExitP1 = 2;
constexpr int64_t kInvalidTs = mats::kInvalidTimestamp;

namespace fs = std::filesystem;

// ------------------------------------------------------------------------------------------ helpers
std::string hexPid(int pid) { return pid < 0 ? std::string("-") : strf("0x%04X", unsigned(pid)); }

std::string nsToHms(int64_t ns) { return ns == kInvalidTs ? std::string("-") : mats::formatHms(double(ns) / 1e9); }

std::string ellipsize(const std::string& s, size_t max) { return s.size() <= max ? s : s.substr(0, max - 3) + "..."; }

std::string rtrim(const std::string& s) {
  const size_t e = s.find_last_not_of(' ');
  return e == std::string::npos ? std::string() : s.substr(0, e + 1);
}

std::string bitrateText(double bps) { return bps > 0 ? mats::humanBitrate(bps) : std::string("-"); }

// Thread-safe bounded event collector (analyzer and input source events).
class EventCollector : public mats::EventSink {
 public:
  explicit EventCollector(size_t maxEvents) : max_(maxEvents) {}
  void onEvent(const Event& e) override {
    std::lock_guard<std::mutex> lock(mutex_);
    ++total_;
    ++bySeverity_[std::min(3, std::max(0, int(e.severity)))];
    if (events_.size() < max_) events_.push_back(e);
    else ++dropped_;
  }
  std::vector<Event> events() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return events_;
  }
  uint64_t total() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return total_;
  }
  uint64_t dropped() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return dropped_;
  }
  uint64_t bySeverity(mats::Severity s) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return bySeverity_[int(s)];
  }

 private:
  mutable std::mutex mutex_;
  std::vector<Event> events_;
  size_t max_;
  uint64_t total_ = 0;
  uint64_t dropped_ = 0;
  uint64_t bySeverity_[4] = {0, 0, 0, 0};
};

// "pcr", "pts-pcr", ... -> series type
struct SeriesName {
  const char* name;
  OffsetSeriesType type;
  const char* unit;
};
const SeriesName kSeries[] = {
    {"pcr", OffsetSeriesType::Pcr, "27MHz"},
    {"pcr-accuracy", OffsetSeriesType::PcrAccuracy, "ns"},
    {"pcr-interval", OffsetSeriesType::PcrInterval, "ms"},
    {"pts", OffsetSeriesType::Pts, "90kHz"},
    {"dts", OffsetSeriesType::Dts, "90kHz"},
    {"pts-pcr", OffsetSeriesType::PtsMinusPcr, "ms"},
    {"dts-pcr", OffsetSeriesType::DtsMinusPcr, "ms"},
    {"pts-delta", OffsetSeriesType::PtsDelta, "ms"},
    {"dts-delta", OffsetSeriesType::DtsDelta, "ms"},
    {"bitrate", OffsetSeriesType::Bitrate, "bit/s"},
};
const SeriesName* findSeries(const std::string& n) {
  const std::string l = mats::toLower(n);
  for (const auto& s : kSeries)
    if (l == s.name) return &s;
  return nullptr;
}
std::string seriesNames() {
  std::vector<std::string> v;
  for (const auto& s : kSeries) v.push_back(s.name);
  return mats::join(v, ", ");
}

// "PAT_error,CC,p3" -> disables checks. Accepts exact codes (case-insensitive), "CC" / "Continuity_count_error",
// and "P1" / "P2" / "P3" for a whole priority.
bool applyDisabledChecks(const std::string& list, mats::ts::Etr290Thresholds* thr, std::string* err) {
  for (const std::string& raw : mats::split(list, ',')) {
    const std::string tok = mats::toLower(mats::trim(raw));
    if (tok.empty()) continue;
    bool matched = false;
    for (int i = 0; i < mats::ts::kEtr290CheckCount; ++i) {
      const Etr290Check c = Etr290Check(i);
      const std::string code = mats::toLower(mats::ts::etr290CheckCode(c));
      const bool prio = (tok == "p1" || tok == "p2" || tok == "p3") && mats::ts::etr290CheckPriority(c) == tok[1] - '0';
      if (code == tok || prio || (tok == "cc" && c == Etr290Check::Continuity_count_error)) {
        thr->enabled[i] = false;
        matched = true;
      }
    }
    if (!matched) {
      *err = "unknown ETR 290 check '" + mats::trim(raw) + "' (use --list-checks)";
      return false;
    }
  }
  return true;
}

void listChecks() {
  std::printf("%-3s %-36s %-4s %s\n", "PRI", "CHECK", "IMPL", "DESCRIPTION");
  for (int i = 0; i < mats::ts::kEtr290CheckCount; ++i) {
    const Etr290Check c = Etr290Check(i);
    std::printf("P%d  %-36s %-4s %s\n", mats::ts::etr290CheckPriority(c), mats::ts::etr290CheckCode(c),
                mats::ts::etr290CheckImplemented(c) ? "yes" : "no", mats::ts::etr290CheckDescription(c));
  }
}

// ------------------------------------------------------------------------------------------ analysis runs
struct RunResult {
  std::string input;
  std::string format;     // streamFormatName() or "live"
  bool live = false;
  uint64_t fileSize = 0;
  double elapsedSec = 0;
  bool interrupted = false;
  bool stoppedEarly = false;  // index-only run stopped once the requested items were available
  // live input info
  bool hasInput = false;
  std::string inputDescription;
  mats::net::InputStats inputStats;
  bool hasQos = false;
  mats::net::QosStats qos;
};

struct IndexRequest {
  bool enabled = false;
  int64_t from = 0;
  size_t count = 50;
  bool details = false;
  int64_t detailsOffset = -1;
};

// Reads a TS file in 1 MB chunks. Stops on Ctrl+C or (index-only runs) once enough index items exist.
Status runTsFile(const std::string& path, TsAnalyzer& analyzer, const IndexRequest& ix, bool indexOnly, bool progress,
                 RunResult* rr) {
  std::ifstream in(fs::u8path(path), std::ios::binary);
  if (!in) return Status::Error("cannot open " + path);
  mats::cli::ProgressBar bar(progress);
  std::vector<uint8_t> buf(size_t(1) << 20);
  uint64_t done = 0;
  mats::Stopwatch sw;
  // index-only: the items around the requested offsets are final once the parser is a few MB past them
  const int64_t kSettleBytes = 4 * 1024 * 1024;
  const int64_t needOffset = std::max(ix.from, ix.detailsOffset);
  for (;;) {
    if (mats::cli::stopRequested()) {
      rr->interrupted = true;
      break;
    }
    in.read(reinterpret_cast<char*>(buf.data()), std::streamsize(buf.size()));
    const std::streamsize n = in.gcount();
    if (n <= 0) break;
    analyzer.feed(buf.data(), size_t(n), mats::nowWallNs());
    done += uint64_t(n);
    if (rr->fileSize > 0) bar.update(double(done) / double(rr->fileSize), mats::humanBytes(done));
    if (indexOnly && analyzer.index() && int64_t(done) > needOffset + kSettleBytes) {
      auto idx = analyzer.index();
      if (idx->size() - idx->lowerBound(ix.from) >= ix.count) {
        rr->stoppedEarly = true;
        break;
      }
    }
  }
  bar.finish();
  if (!rr->stoppedEarly && !rr->interrupted) analyzer.flush();
  rr->elapsedSec = sw.elapsedSec();
  return Status::Ok();
}

// Live input through mats_net. Runs until durationSec (0 = unlimited), end of input or Ctrl+C.
Status runLive(const std::string& url, TsAnalyzer& analyzer, EventCollector* events, double durationSec, bool quiet,
               RunResult* rr) {
  mats::net::SourceOptions so;
  so.eventSink = events;
  so.sourceName = url;
  Status st;
  std::unique_ptr<mats::net::InputSource> src = mats::net::SourceFactory::create(url, so, &st);
  if (!src) return Status::Error("cannot create input for " + url + ": " + st.message());
  mats::net::InputSource* srcPtr = src.get();
  mats::cli::StopWatcher watcher([srcPtr] { srcPtr->interrupt(); });

  const int64_t startMono = mats::nowMonotonicNs();
  auto elapsed = [&] { return double(mats::nowMonotonicNs() - startMono) / 1e9; };
  auto timeUp = [&] { return durationSec > 0 && elapsed() >= durationSec; };

  if (!quiet) std::fprintf(stderr, "%s: opening %s\n", kProg, url.c_str());
  st = src->open();
  while (!st.ok()) {
    if (mats::cli::stopRequested()) {
      rr->interrupted = true;
      break;
    }
    if (!src->isNetwork() || timeUp()) return Status::Error("cannot open " + url + ": " + st.message());
    mats::cli::warn(kProg, "cannot open " + url + ": " + st.message() + " - retrying");
    for (int i = 0; i < 10 && !mats::cli::stopRequested() && !timeUp(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    src->close();
    st = src->open();
  }
  rr->hasInput = true;
  rr->inputDescription = src->description();
  if (!quiet && st.ok()) std::fprintf(stderr, "%s: receiving %s%s\n", kProg, rr->inputDescription.c_str(),
                                      durationSec > 0 ? strf(" for %.1f s", durationSec).c_str() : " (Ctrl+C to stop)");

  int64_t lastTickMono = 0, lastStatusMono = startMono;
  bool warnedFmp4 = false;
  while (st.ok() && !timeUp()) {
    if (mats::cli::stopRequested()) {
      rr->interrupted = true;
      break;
    }
    mats::net::DataChunk chunk;
    Status rs = src->read(&chunk, 100);
    if (!rs.ok()) {
      if (!src->isNetwork()) return Status::Error("read error: " + rs.message());
      mats::cli::warn(kProg, "input error: " + rs.message() + " - reconnecting");
      src->close();
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      Status os = src->open();
      if (!os.ok()) mats::cli::warn(kProg, "reconnect failed: " + os.message());
      continue;
    }
    if (!chunk.data.empty()) {
      if (chunk.hint == mats::net::ContentHint::FMP4) {
        if (!warnedFmp4) mats::cli::warn(kProg, "input delivers fragmented MP4 segments - only MPEG-TS can be analysed, skipping");
        warnedFmp4 = true;
      } else {
        analyzer.feed(chunk.data.data(), chunk.data.size(), chunk.arrivalWallNs ? chunk.arrivalWallNs : mats::nowWallNs());
      }
    }
    if (src->eof()) break;
    const int64_t mono = mats::nowMonotonicNs();
    if (mono - lastTickMono >= 100000000) {
      analyzer.tick(mats::nowWallNs());
      lastTickMono = mono;
    }
    if (!quiet && mono - lastStatusMono >= 2000000000) {
      lastStatusMono = mono;
      const mats::net::InputStats is = src->stats();
      std::fprintf(stderr, "\r%s  %s  %llu TS packets  %llu events     ", mats::formatHms(elapsed(), false).c_str(),
                   bitrateText(is.bitrateBps).c_str(), static_cast<unsigned long long>(analyzer.packetCount()),
                   static_cast<unsigned long long>(events->total()));
      std::fflush(stderr);
    }
  }
  if (!quiet) std::fprintf(stderr, "\n");
  rr->elapsedSec = elapsed();
  rr->inputStats = src->stats();
  if (src->qos()) {
    rr->hasQos = true;
    rr->qos = src->qosSnapshot();
  }
  src->close();
  analyzer.flush();
  return Status::Ok();
}

// ------------------------------------------------------------------------------------------ text report sections
void printSummary(const TsSnapshot& s, const RunResult& rr, const EventCollector& ev) {
  std::printf("== Stream summary\n");
  std::printf("  Input          : %s\n", rr.input.c_str());
  if (rr.live) std::printf("  Source         : %s (live, %.1f s)\n", rr.inputDescription.c_str(), rr.elapsedSec);
  else std::printf("  Format         : %s, %s (analysis %.2f s)\n", rr.format.c_str(), mats::humanBytes(rr.fileSize).c_str(), rr.elapsedSec);
  if (rr.interrupted) std::printf("  Note           : interrupted - partial results\n");
  if (rr.stoppedEarly) std::printf("  Note           : stopped after the requested index range - partial results\n");
  std::printf("  Packet size    : %d%s\n", s.packetSize, s.synced ? "" : " (not synchronised)");
  std::printf("  Packets        : %llu (%s), null %llu (%.2f %%)\n", static_cast<unsigned long long>(s.packets),
              mats::humanBytes(s.bytes).c_str(), static_cast<unsigned long long>(s.nullPackets), s.nullSharePercent);
  std::printf("  Duration       : %s (clock: %s)\n", nsToHms(s.durationNs).c_str(), s.timing.clockSource.c_str());
  std::printf("  Bitrate        : %s (PCR window %s)\n", bitrateText(s.timing.muxRateAvgBps > 0 ? s.timing.muxRateAvgBps : s.muxRateBps).c_str(),
              bitrateText(s.timing.muxRateBps).c_str());
  std::printf("  TS id / ONID   : %s / %s", s.transportStreamId >= 0 ? std::to_string(s.transportStreamId).c_str() : "-",
              s.originalNetworkId >= 0 ? std::to_string(s.originalNetworkId).c_str() : "-");
  if (s.networkId >= 0) std::printf("   network %d%s", s.networkId, s.networkName.empty() ? "" : (" \"" + s.networkName + "\"").c_str());
  std::printf("\n");
  if (!s.utcTime.empty()) std::printf("  UTC time (TDT) : %s%s\n", s.utcTime.c_str(), s.localTimeOffset.empty() ? "" : (" (" + s.localTimeOffset + ")").c_str());
  std::printf("  Errors         : CC %llu, TEI %llu, CRC %llu, sync losses %llu, sync byte %llu, scrambled packets %llu\n",
              static_cast<unsigned long long>(s.ccErrors), static_cast<unsigned long long>(s.teiPackets),
              static_cast<unsigned long long>(s.crcErrors), static_cast<unsigned long long>(s.syncLosses),
              static_cast<unsigned long long>(s.syncByteErrors), static_cast<unsigned long long>(s.scrambledPackets));
  std::printf("  Events         : %llu (critical %llu, error %llu, warning %llu, info %llu)\n", static_cast<unsigned long long>(ev.total()),
              static_cast<unsigned long long>(ev.bySeverity(mats::Severity::Critical)),
              static_cast<unsigned long long>(ev.bySeverity(mats::Severity::Error)),
              static_cast<unsigned long long>(ev.bySeverity(mats::Severity::Warning)),
              static_cast<unsigned long long>(ev.bySeverity(mats::Severity::Info)));
  std::printf("\n");
}

void printQos(const RunResult& rr) {
  if (!rr.hasQos) return;
  const auto& q = rr.qos;
  std::printf("== Input QoS\n");
  std::printf("  Bitrate        : %s (avg %s), datagrams %llu, input losses %llu\n", bitrateText(q.bitrateBps).c_str(),
              bitrateText(q.bitrateAvgBps).c_str(), static_cast<unsigned long long>(q.datagrams),
              static_cast<unsigned long long>(q.inputLossCount));
  if (q.iat.count > 0)
    std::printf("  IAT            : min %.3f / avg %.3f / max %.3f ms, jitter %.3f ms\n", q.iat.minMs, q.iat.meanMs, q.iat.maxMs, q.iat.jitterMs);
  if (q.rtp.active)
    std::printf("  RTP            : PT %d SSRC 0x%08X, packets %llu, lost %llu, reordered %llu, duplicates %llu, jitter %.3f ms\n",
                q.rtp.payloadType, q.rtp.ssrc, static_cast<unsigned long long>(q.rtp.packets), static_cast<unsigned long long>(q.rtp.lost),
                static_cast<unsigned long long>(q.rtp.reordered), static_cast<unsigned long long>(q.rtp.duplicates), q.rtp.jitterMs);
  if (q.mdi.active)
    std::printf("  MDI (RFC 4445) : DF %.2f ms (max %.2f), MLR %.2f (max %.2f), lost TS packets %llu\n", q.mdi.dfMs, q.mdi.dfMaxMs, q.mdi.mlr,
                q.mdi.mlrMax, static_cast<unsigned long long>(q.mdi.lostPacketsTotal));
  if (q.srt.connected || q.srt.pktReceived > 0)
    std::printf("  SRT            : RTT %.1f ms, latency %d ms, received %lld, lost %lld, retransmitted %lld, dropped %lld\n", q.srt.rttMs,
                q.srt.latencyMs, static_cast<long long>(q.srt.pktReceived), static_cast<long long>(q.srt.pktLost),
                static_cast<long long>(q.srt.pktRetransmitted), static_cast<long long>(q.srt.pktDropped));
  std::printf("\n");
}

std::string pidServices(const mats::ts::PidInfo& p) {
  std::vector<std::string> v;
  for (uint16_t s : p.serviceIds) v.push_back(std::to_string(s));
  return v.empty() ? std::string("-") : mats::join(v, ",");
}

void printPids(const TsSnapshot& s) {
  std::printf("== PIDs (%zu)\n", s.pids.size());
  std::printf("  %-6s %-9s %-34s %-9s %12s %7s %11s %7s %5s %s\n", "PID", "KIND", "TYPE", "SERVICES", "BITRATE", "%", "PACKETS", "CC ERR",
              "SCR", "FLAGS");
  for (const auto& p : s.pids) {
    std::string type = p.description.empty() ? p.codec : p.description;
    if (!p.language.empty()) type += " [" + p.language + "]";
    std::string flags;
    if (p.hasPcr) flags += "PCR ";
    if (p.teiPackets) flags += strf("TEI:%llu ", static_cast<unsigned long long>(p.teiPackets));
    if (p.crcErrors) flags += strf("CRC:%llu ", static_cast<unsigned long long>(p.crcErrors));
    if (!p.referenced && p.pid != 0x1FFF) flags += "unreferenced ";
    std::string line = strf("  %-6s %-9s %-34s %-9s %12s %7.2f %11llu %7llu %5s %s", hexPid(p.pid).c_str(), mats::ts::pidKindName(p.kind),
                ellipsize(type, 34).c_str(), ellipsize(pidServices(p), 9).c_str(), bitrateText(p.bitrate.avgBps).c_str(),
                p.bitrate.sharePercent, static_cast<unsigned long long>(p.packets), static_cast<unsigned long long>(p.ccErrors),
                p.scrambledPackets ? (p.scrambled ? "yes" : "part") : "no", mats::trim(flags).c_str());
    std::printf("%s\n", rtrim(line).c_str());
  }
  std::printf("\n");
}

void printServices(const TsSnapshot& s) {
  std::printf("== Services (%zu)\n", s.services.size());
  for (const auto& sv : s.services) {
    std::printf("  Service %u  \"%s\"  provider \"%s\"  type %s  PMT %s v%d  PCR %s  %s%s\n", unsigned(sv.programNumber), sv.name.c_str(),
                sv.provider.c_str(), sv.serviceTypeName.empty() ? "-" : sv.serviceTypeName.c_str(), hexPid(sv.pmtPid).c_str(), sv.pmtVersion,
                hexPid(sv.pcrPid).c_str(), bitrateText(sv.bitrateBps).c_str(),
                sv.scrambled ? "  SCRAMBLED" : (sv.freeCaMode ? "  (free_CA_mode)" : ""));
    if (!sv.pmtReceived) std::printf("    (PMT not received)\n");
    for (const auto& c : sv.components) {
      std::string d = c.description.empty() ? mats::ts::streamTypeName(c.streamType) : c.description;
      std::printf("    %-6s %-9s stream_type 0x%02X  %s%s\n", hexPid(c.pid).c_str(), mats::ts::pidKindName(c.kind), unsigned(c.streamType), d.c_str(),
                  c.language.empty() ? "" : (" [" + c.language + "]").c_str());
    }
    for (const auto& e : sv.ecmPids) std::printf("    ECM    %s  CA system 0x%04X\n", hexPid(e.pid).c_str(), unsigned(e.caSystemId));
    if (!sv.presentEventName.empty())
      std::printf("    Now  : %s  %s (%d s)\n", sv.presentEventName.c_str(), sv.presentEventStart.c_str(), sv.presentEventDuration);
    if (!sv.followingEventName.empty())
      std::printf("    Next : %s  %s (%d s)\n", sv.followingEventName.c_str(), sv.followingEventStart.c_str(), sv.followingEventDuration);
  }
  std::printf("\n");
}

void printFieldNode(const mats::ts::FieldNode& n, int depth) {
  const std::string pad(size_t(depth) * 2, ' ');
  if (n.value.empty()) std::printf("%s%s\n", pad.c_str(), n.name.c_str());
  else std::printf("%s%s = %s\n", pad.c_str(), n.name.c_str(), n.value.c_str());
  for (const auto& c : n.children) printFieldNode(c, depth + 1);
}

void printTables(const TsSnapshot& s, bool trees) {
  std::printf("== Tables (%zu sub-tables)\n", s.tables.size());
  std::printf("  %-6s %-10s %-6s %-7s %-8s %9s %9s %24s %s\n", "PID", "TABLE", "TID", "EXT", "VERSION", "SECTIONS", "VER.CHG", "REPETITION min/avg/max ms",
              "CRC");
  for (const auto& t : s.tables) {
    std::printf("  %-6s %-10s 0x%02X   0x%04X  %-8s %9llu %9llu %24s %llu%s\n", hexPid(t.pid).c_str(), ellipsize(t.name, 10).c_str(),
                unsigned(t.tableId), unsigned(t.tableIdExtension), t.version >= 0 ? std::to_string(t.version).c_str() : "-",
                static_cast<unsigned long long>(t.sectionCount), static_cast<unsigned long long>(t.versionChanges),
                t.repetition.count ? strf("%.0f/%.0f/%.0f", t.repetition.minMs, t.repetition.avgMs, t.repetition.maxMs).c_str() : "-",
                static_cast<unsigned long long>(t.crcErrors), t.complete ? "" : "  (incomplete)");
  }
  std::printf("\n");
  if (!trees) return;
  std::printf("== Table trees\n");
  for (const auto& t : s.tables) {
    std::printf("-- %s  PID %s  table_id 0x%02X  ext 0x%04X  version %d\n", t.name.c_str(), hexPid(t.pid).c_str(), unsigned(t.tableId),
                unsigned(t.tableIdExtension), t.version);
    if (t.tree.isNull() || t.tree.empty()) {
      std::printf("  (no decoded tree)\n");
      continue;
    }
    printFieldNode(mats::ts::FieldNode::fromJson(t.name, t.tree), 1);
  }
  std::printf("\n");
}

void printEtr290Summary(const TsSnapshot& s) {
  const mats::ts::Etr290PriorityTotals tot = mats::ts::etr290PriorityTotals(s.etr290);
  std::printf("== ETR 290 (TR 101 290) summary: P1 %llu, P2 %llu, P3 %llu\n", static_cast<unsigned long long>(tot.count[0]),
              static_cast<unsigned long long>(tot.count[1]), static_cast<unsigned long long>(tot.count[2]));
  for (int prio = 1; prio <= 3; ++prio) {
    std::printf("  Priority %d\n", prio);
    for (const auto& st : s.etr290) {
      if (st.priority != prio) continue;
      std::string state = !st.implemented ? "n/a" : (!st.enabled ? "off" : (st.count ? "ERROR" : "ok"));
      std::string line = strf("    %-36s %-5s %8llu", st.id.c_str(), state.c_str(), static_cast<unsigned long long>(st.count));
      if (st.count) line += "  " + ellipsize(st.lastMessage, 90);
      std::printf("%s\n", line.c_str());
    }
  }
  std::printf("\n");
}

double noNegZero(double v) { return std::fabs(v) < 0.05 ? 0.0 : v; }

void printPcr(const TsSnapshot& s, bool live, double accuracyThresholdNs) {
  std::printf("== PCR (%zu PCR PIDs, reference %s)\n", s.timing.pcrPids.size(), hexPid(s.timing.referencePcrPid).c_str());
  for (const auto& p : s.timing.pcrPids) {
    std::printf("  PID %s: %llu PCRs, interval min/avg/max %.2f/%.2f/%.2f ms, repetition errors %llu\n", hexPid(p.pid).c_str(),
                static_cast<unsigned long long>(p.count), p.interval.minMs, p.interval.avgMs, p.interval.maxMs,
                static_cast<unsigned long long>(p.repetitionErrors));
    std::printf("      accuracy min/avg/max %.1f/%.1f/%.1f ns, errors (>%.0f ns) %llu, discontinuities %llu (signalled %llu), mux rate %s\n",
                noNegZero(p.accuracyMinNs), noNegZero(p.accuracyAvgNs), noNegZero(p.accuracyMaxNs), accuracyThresholdNs,
                static_cast<unsigned long long>(p.accuracyErrors),
                static_cast<unsigned long long>(p.discontinuities), static_cast<unsigned long long>(p.signalledDiscontinuities),
                bitrateText(p.muxRateBps).c_str());
    if (live) {
      if (p.clockMeasurementsValid)
        std::printf("      jitter PCR_OJ last %.1f ns, max %.1f ns, PCR_FO %.3f ppm, PCR_DR %.3f ppm/h\n", p.jitterLastNs, p.jitterMaxNs,
                    p.frequencyOffsetPpm, p.driftRatePpmPerHour);
      else std::printf("      jitter: not enough PCRs yet (needs 5 s of arrival-timed PCRs)\n");
    }
  }
  if (!live) std::printf("  (PCR jitter / frequency offset are measured against the arrival clock - live inputs only)\n");
  std::printf("\n");
}

void printScte35(const TsSnapshot& s) {
  std::printf("== SCTE-35 cues (%zu)\n", s.scte35.size());
  for (const auto& c : s.scte35) {
    std::string line = strf("  %s PID %s svc %u  %s", nsToHms(c.streamTimeNs).c_str(), hexPid(c.pid).c_str(), unsigned(c.serviceId), c.command.c_str());
    if (c.commandType == 0x05) {
      line += strf(" event 0x%08X%s%s%s", c.eventId, c.cancel ? " CANCEL" : "", c.outOfNetwork ? " OUT" : " IN", c.immediate ? " immediate" : "");
      if (c.splicePts != kInvalidTs) line += " pts " + mats::ptsToString(c.splicePts);
      if (c.duration90k >= 0) line += strf(" duration %.3f s%s", double(c.duration90k) / 90000.0, c.autoReturn ? " (auto return)" : "");
      if (c.preRollValid) line += strf(" pre-roll %.0f ms", c.preRollMs);
    }
    if (!c.segmentationTypes.empty()) line += " seg: " + mats::join(c.segmentationTypes, "; ");
    if (!c.upids.empty()) line += " upid: " + mats::join(c.upids, "; ");
    if (!c.crcValid) line += " CRC ERROR";
    std::printf("%s\n", line.c_str());
  }
  std::printf("\n");
}

void printT2mi(const TsSnapshot& s) {
  const auto& t = s.t2mi;
  if (!t.detected) return;
  std::printf("== T2-MI (PID %s, stream id %u)\n", hexPid(t.pid).c_str(), unsigned(t.t2miStreamId));
  std::printf("  packets %llu, CRC errors %llu, packet count errors %llu, superframe errors %llu, frame index errors %llu, L1 changes %llu\n",
              static_cast<unsigned long long>(t.packets), static_cast<unsigned long long>(t.crcErrors),
              static_cast<unsigned long long>(t.packetCountErrors), static_cast<unsigned long long>(t.superframeErrors),
              static_cast<unsigned long long>(t.frameIndexErrors), static_cast<unsigned long long>(t.l1Changes));
  if (!t.lastTimestamp.empty()) std::printf("  last T2 timestamp: %s\n", t.lastTimestamp.c_str());
  for (const auto& p : t.plps)
    std::printf("  PLP %u: %llu BB frames, %s, CRC-8 errors %llu, TS packets out %llu, sync errors %llu%s%s\n", unsigned(p.plpId),
                static_cast<unsigned long long>(p.bbFrames), bitrateText(p.bitrateBps).c_str(), static_cast<unsigned long long>(p.crc8Errors),
                static_cast<unsigned long long>(p.tsPacketsOut), static_cast<unsigned long long>(p.syncErrors), p.highEfficiencyMode ? ", HEM" : "",
                int(p.plpId) == t.extractedPlp ? "  (extracted)" : "");
  if (s.t2miInner)
    std::printf("  inner TS: %llu packets, %zu services, %zu PIDs, CC errors %llu\n", static_cast<unsigned long long>(s.t2miInner->packets),
                s.t2miInner->services.size(), s.t2miInner->pids.size(), static_cast<unsigned long long>(s.t2miInner->ccErrors));
  std::printf("\n");
}

void printOccurrences(const std::vector<mats::ts::Etr290Occurrence>& occ, uint64_t dropped) {
  std::printf("== ETR 290 occurrences (%zu%s)\n", occ.size(), dropped ? strf(", %llu not listed", static_cast<unsigned long long>(dropped)).c_str() : "");
  std::printf("  %-12s %-10s %-13s %-3s %-6s %-36s %-14s %s\n", "OFFSET", "PACKET", "TIME", "PRI", "PID", "CHECK", "VALUE", "MESSAGE");
  for (const auto& o : occ) {
    std::string value = o.hasValue ? strf("%.3f %s", o.value, o.unit.c_str()) : std::string("-");
    std::printf("  %-12lld %-10lld %-13s P%d  %-6s %-36s %-14s %s\n", static_cast<long long>(o.byteOffset), static_cast<long long>(o.packetIndex),
                nsToHms(o.streamTimeNs).c_str(), o.priority, hexPid(o.pid).c_str(), o.code(), value.c_str(), o.message.c_str());
  }
  std::printf("\n");
}

void printEvents(const EventCollector& ev) {
  const std::vector<Event> events = ev.events();
  std::printf("== Events (%zu%s)\n", events.size(), ev.dropped() ? strf(", %llu not kept", static_cast<unsigned long long>(ev.dropped())).c_str() : "");
  for (const auto& e : events) {
    std::string line = "[" + std::string(mats::severityName(e.severity)) + "] " + e.category + "/" + e.code;
    if (e.pid >= 0) line += " PID " + hexPid(e.pid);
    if (e.serviceId >= 0) line += strf(" svc %d", e.serviceId);
    if (e.streamTimeNs != INT64_MIN) line += " @" + nsToHms(e.streamTimeNs);
    if (e.byteOffset >= 0) line += strf(" offset %lld", static_cast<long long>(e.byteOffset));
    std::printf("  %s: %s\n", line.c_str(), e.message.c_str());
  }
  std::printf("\n");
}

// ------------------------------------------------------------------------------------------ index
const char* layerShort(mats::ts::IndexLayer l) { return mats::ts::indexLayerName(l); }

Json indexItemJson(const mats::ts::StreamIndex& idx, const mats::ts::IndexItem& it) {
  Json j = Json::object();
  j["offset"] = double(it.offset);
  j["packet"] = double(it.packetIndex);
  j["pid"] = int(it.pid);
  j["layer"] = mats::ts::indexLayerName(it.layer);
  j["kind"] = mats::ts::indexKindName(it.kind);
  j["description"] = idx.describe(it);
  return j;
}

void printIndex(const mats::ts::StreamIndex& idx, const IndexRequest& ix, bool partial) {
  const size_t pos = idx.lowerBound(ix.from);
  const std::vector<mats::ts::IndexItem> items = idx.items(pos, ix.count);
  std::printf("== Syntax index (%zu items %s, showing %zu from offset %lld)\n", idx.size(),
              partial ? "indexed before the analysis stopped" : "total", items.size(), static_cast<long long>(ix.from));
  std::printf("  %-12s %-10s %-6s %-4s %s\n", "OFFSET", "PACKET", "PID", "LAYER", "DESCRIPTION");
  for (const auto& it : items)
    std::printf("  %-12lld %-10lld %-6s %-4s %s\n", static_cast<long long>(it.offset), static_cast<long long>(it.packetIndex),
                hexPid(it.pid).c_str(), layerShort(it.layer), idx.describe(it).c_str());
  if (idx.droppedItems()) std::printf("  (%llu items dropped: index capacity reached)\n", static_cast<unsigned long long>(idx.droppedItems()));
  std::printf("\n");
}

// Items at exactly `offset`; when none, the TS packet at that offset.
std::vector<mats::ts::IndexItem> itemsAt(const mats::ts::StreamIndex& idx, int64_t offset) {
  std::vector<mats::ts::IndexItem> v;
  for (size_t pos = idx.lowerBound(offset); pos < idx.size(); ++pos) {
    mats::ts::IndexItem it = idx.item(pos);
    if (it.offset != offset) break;
    v.push_back(it);
  }
  if (v.empty()) {
    mats::ts::IndexItem it;
    it.offset = offset;
    it.packetIndex = idx.packetIndexOf(offset);
    it.layer = mats::ts::IndexLayer::TS;
    it.kind = mats::ts::IndexKind::TsPacket;
    v.push_back(it);
  }
  return v;
}

void printHex(const std::vector<uint8_t>& raw, int64_t baseOffset, size_t maxBytes) {
  const size_t n = std::min(raw.size(), maxBytes);
  for (size_t i = 0; i < n; i += 16) {
    std::string line = baseOffset >= 0 ? strf("  %010llx  ", static_cast<unsigned long long>(baseOffset + int64_t(i))) : strf("  %06zx  ", i);
    std::string ascii;
    for (size_t k = 0; k < 16; ++k) {
      if (i + k < n) {
        line += strf("%02x ", raw[i + k]);
        ascii += (raw[i + k] >= 0x20 && raw[i + k] < 0x7F) ? char(raw[i + k]) : '.';
      } else {
        line += "   ";
      }
    }
    std::printf("%s %s\n", line.c_str(), ascii.c_str());
  }
  if (raw.size() > n) std::printf("  ... %zu more bytes\n", raw.size() - n);
}

// ------------------------------------------------------------------------------------------ CSV / series
bool writeCsvFile(const std::string& path, const std::function<void(mats::CsvWriter&)>& fill) {
  std::ostringstream ss;
  mats::CsvWriter w(ss);
  fill(w);
  return mats::cli::writeTextOutput(path, ss.str());
}

void fillPidCsv(mats::CsvWriter& w, const TsSnapshot& s) {
  w.row({"pid", "pid_hex", "kind", "stream_type", "codec", "description", "language", "services", "packets", "bitrate_bps", "share_percent",
         "cc_errors", "tei_packets", "scrambled", "scrambled_packets", "pcr", "pes_count", "crc_errors", "referenced"});
  for (const auto& p : s.pids) {
    w.row({std::to_string(p.pid), hexPid(p.pid), mats::ts::pidKindName(p.kind), strf("0x%02X", unsigned(p.streamType)), p.codec, p.description,
           p.language, pidServices(p), std::to_string(p.packets), strf("%.0f", p.bitrate.avgBps), strf("%.3f", p.bitrate.sharePercent),
           std::to_string(p.ccErrors), std::to_string(p.teiPackets), p.scrambled ? "1" : "0", std::to_string(p.scrambledPackets),
           p.hasPcr ? "1" : "0", std::to_string(p.pesCount), std::to_string(p.crcErrors), p.referenced ? "1" : "0"});
  }
}

void fillEtr290Csv(mats::CsvWriter& w, const std::vector<mats::ts::Etr290Occurrence>& occ) {
  w.row({"offset", "packet", "stream_time_s", "priority", "pid", "check", "value", "unit", "message"});
  for (const auto& o : occ) {
    w.row({std::to_string(o.byteOffset), std::to_string(o.packetIndex),
           o.streamTimeNs == kInvalidTs ? std::string() : strf("%.6f", double(o.streamTimeNs) / 1e9), std::to_string(o.priority),
           o.pid >= 0 ? std::to_string(o.pid) : std::string(), o.code(), o.hasValue ? strf("%.6f", o.value) : std::string(), o.unit, o.message});
  }
}

// Default PID for a series: the reference PCR PID (PCR series), the first PID with samples, -1 (bitrate = mux).
int defaultSeriesPid(const TsAnalyzer& a, const TsSnapshot& s, OffsetSeriesType t) {
  if (t == OffsetSeriesType::Bitrate) return -1;
  if ((t == OffsetSeriesType::Pcr || t == OffsetSeriesType::PcrAccuracy || t == OffsetSeriesType::PcrInterval) && s.timing.referencePcrPid >= 0)
    return s.timing.referencePcrPid;
  OffsetSeriesType probe = t;
  if (t == OffsetSeriesType::PtsDelta) probe = OffsetSeriesType::Pts;
  if (t == OffsetSeriesType::DtsDelta) probe = OffsetSeriesType::Dts;
  std::vector<int> pids = a.offsetSeriesPids(probe);
  // prefer a video PID
  for (int p : pids) {
    const mats::ts::PidInfo* pi = s.findPid(uint16_t(p));
    if (pi && pi->kind == mats::ts::PidKind::Video) return p;
  }
  return pids.empty() ? -2 : pids.front();
}

// ------------------------------------------------------------------------------------------ program streams
int analyzeProgramStream(const std::string& path, const mats::cli::Args& args, bool quiet) {
  EventCollector events(size_t(std::max(1, args.getInt("max-events", 100000))));
  mats::ts::PsAnalyzer::Options po;
  po.source = mats::fileName(path);
  po.collectPesPayload = false;
  mats::ts::PsSnapshot snap;
  mats::cli::ProgressBar bar(!quiet);
  mats::Stopwatch sw;
  Status s = mats::ts::analyzePsFile(path, po, &snap, &events, [&](uint64_t done, uint64_t total) {
    if (total > 0) bar.update(double(done) / double(total), mats::humanBytes(done));
    return !mats::cli::stopRequested();
  });
  bar.finish();
  if (!s.ok() && !mats::cli::stopRequested()) return mats::cli::fail(kProg, path + ": " + s.message());
  const double elapsed = sw.elapsedSec();

  if (args.getFlag("json")) {
    Json j = Json::object();
    j["tool"] = kProg;
    j["input"] = path;
    j["format"] = "PS";
    j["file_size"] = double(mats::fileSize(path));
    j["analysis_time_s"] = elapsed;
    j["interrupted"] = mats::cli::stopRequested();
    j["ps"] = snap.toJson();
    Json ev = Json::array();
    for (const auto& e : events.events()) ev.push_back(e.toJson());
    j["events"] = ev;
    std::printf("%s\n", j.dump(2).c_str());
    return mats::cli::kExitOk;
  }
  std::printf("== Program stream summary\n");
  std::printf("  Input          : %s\n", path.c_str());
  std::printf("  Format         : %s program stream, %s (analysis %.2f s)\n", snap.mpeg1 ? "MPEG-1 system" : "MPEG-2",
              mats::humanBytes(snap.bytes).c_str(), elapsed);
  std::printf("  Packs          : %llu, PES packets %llu, end code %s\n", static_cast<unsigned long long>(snap.packs),
              static_cast<unsigned long long>(snap.pesPackets), snap.endCodeSeen ? "yes" : "no");
  std::printf("  Duration       : %s (SCR)\n", nsToHms(snap.durationNs).c_str());
  std::printf("  Bitrate        : %s measured, program_mux_rate %s\n", bitrateText(snap.measuredBitrateBps).c_str(), bitrateText(snap.muxRateBps).c_str());
  std::printf("  Errors         : %llu, SCR discontinuities %llu, skipped bytes %llu\n", static_cast<unsigned long long>(snap.errors),
              static_cast<unsigned long long>(snap.scrDiscontinuities), static_cast<unsigned long long>(snap.skippedBytes));
  if (snap.hasSystemHeader)
    std::printf("  System header  : rate bound %s, audio bound %u, video bound %u\n", bitrateText(snap.systemHeader.rateBoundBps).c_str(),
                unsigned(snap.systemHeader.audioBound), unsigned(snap.systemHeader.videoBound));
  std::printf("  PSM            : %s\n", snap.hasPsm ? strf("version %u, %zu streams", unsigned(snap.psm.version), snap.psm.streams.size()).c_str() : "none");
  std::printf("\n== Streams (%zu)\n", snap.streams.size());
  std::printf("  %-10s %-9s %-30s %12s %10s %13s %13s\n", "STREAM ID", "KIND", "TYPE", "BITRATE", "PACKETS", "FIRST PTS", "LAST PTS");
  for (const auto& st : snap.streams) {
    std::string id = st.subStreamId ? strf("0x%02X/0x%02X", unsigned(st.streamId), unsigned(st.subStreamId)) : strf("0x%02X", unsigned(st.streamId));
    std::printf("  %-10s %-9s %-30s %12s %10llu %13s %13s\n", id.c_str(), mats::ts::pidKindName(st.kind),
                ellipsize(st.description.empty() ? st.codec : st.description, 30).c_str(), bitrateText(st.bitrateBps).c_str(),
                static_cast<unsigned long long>(st.packets), st.firstPts == kInvalidTs ? "-" : mats::ptsToString(st.firstPts).c_str(),
                st.lastPts == kInvalidTs ? "-" : mats::ptsToString(st.lastPts).c_str());
  }
  std::printf("\n");
  if (args.getFlag("events")) printEvents(events);
  return mats::cli::kExitOk;
}

}  // namespace

int main(int argc, char** argv) {
  mats::cli::Args args(kProg,
                       "MPEG-TS / PS stream analyzer (PSI/SI, ETR 290, PCR/PTS timing, SCTE-35, T2-MI, syntax index).\n"
                       "Input: TS file (188/192/204-byte packets), MPEG program stream (.mpg), or a live URL\n"
                       "(udp://, rtp://, srt://, http(s)://...m3u8, rtmp://, dvb://, ...).\n"
                       "Exit codes: 0 = no ETR 290 priority 1 errors, 2 = priority 1 errors found, 1 = error");
  args.positional("input", "file path or URL");
  args.flag("json", 'j', "print the full analysis (snapshot, events, ...) as JSON instead of the text report");
  args.flag("pids", 0, "print the PID table");
  args.flag("services", 0, "print the services");
  args.flag("tables", 0, "print the table list and the decoded PSI/SI table trees");
  args.flag("etr290", 0, "print the ETR 290 occurrence list (offset, packet, pid, check, value, message)");
  args.flag("pcr", 0, "print the PCR statistics");
  args.flag("scte35", 0, "print the SCTE-35 cues");
  args.flag("events", 0, "print all events");
  args.option("csv-pids", 0, "file", "write the PID table as CSV ('-' = stdout)");
  args.option("csv-etr290", 0, "file", "write the ETR 290 occurrence list as CSV ('-' = stdout)");
  args.option("series", 0, "type", "export a timing series: " + seriesNames());
  args.option("pid", 0, "pid", "PID for --series (decimal or 0x hex; default: reference PCR PID / first video PID / total mux)");
  args.option("csv", 0, "file", "output file of --series (default: stdout)");
  args.flag("index", 0, "print the syntax index (TS/PSI/PES items with offsets and descriptions)");
  args.option("from", 0, "offset", "first byte offset for --index", "0");
  args.option("count", 0, "n", "number of items for --index", "50");
  args.flag("all-packets", 0, "index every TS packet (default: PCR / flagged packets only; uses ~40 bytes per packet)");
  args.option("details", 0, "offset", "print the field tree (and hex) of the index item(s) at this byte offset");
  args.option("disable", 0, "checks", "disable ETR 290 checks: comma separated codes (e.g. PID_error,CRC_error) or P1/P2/P3");
  args.flag("list-checks", 0, "list the ETR 290 check codes and exit");
  args.option("thresholds", 0, "json", "ETR 290 thresholds file (Etr290Thresholds JSON, e.g. {\"pcrMaxIntervalMs\": 100})");
  args.flag("require-si", 0, "report missing DVB SI tables (NIT/SDT/EIT/TDT) even when they never appeared");
  args.option("packet-size", 0, "n", "force the TS packet size (188, 192, 204; default: auto)");
  args.option("duration", 'd', "sec", "live inputs: stop after N seconds (default: until Ctrl+C or end of input)");
  args.option("max-events", 0, "n", "events kept in memory", "100000");
  args.flag("verbose", 'v', "verbose diagnostics");
  args.flag("quiet", 'q', "no progress output on stderr");
  bool wantHelp = false;
  for (int i = 1; i < argc; ++i)
    if (std::string(argv[i]) == "-h" || std::string(argv[i]) == "--help") wantHelp = true;
  for (int i = 1; i < argc; ++i)
    if (std::string(argv[i]) == "--list-checks") {
      listChecks();
      return mats::cli::kExitOk;
    }
  if (!args.parse(argc, argv)) return wantHelp ? mats::cli::kExitOk : mats::cli::kExitError;
  const bool quiet = args.getFlag("quiet");
  const bool verbose = args.getFlag("verbose");
  const bool json = args.getFlag("json");
  mats::cli::setupLogging(verbose, quiet);
  mats::cli::installStopHandler();

  const std::string input = args.positional(0);
  std::string scheme = mats::isUrl(input) ? mats::urlScheme(input) : std::string("file");
  std::string path = input;
  if (scheme == "file" && mats::startsWith(input, "file://")) {
    path = input.substr(7);
    if (path.find('?') != std::string::npos) path = path.substr(0, path.find('?'));
  }
  const bool live = scheme != "file";

  // ---- options
  TsAnalyzer::Options opt;
  opt.source = live ? input : mats::fileName(path);
  opt.liveMode = live;
  opt.packetRingSize = 0;
  opt.buildTableTrees = true;
  if (args.has("packet-size")) {
    const int ps = args.getInt("packet-size");
    if (ps != 188 && ps != 192 && ps != 204) return mats::cli::fail(kProg, "--packet-size must be 188, 192 or 204");
    opt.packetSize = ps;
  }
  if (args.has("thresholds")) {
    Json tj;
    std::string err;
    if (!Json::parseFile(args.get("thresholds"), &tj, &err)) return mats::cli::fail(kProg, "--thresholds: " + err);
    opt.etr290 = mats::ts::Etr290Thresholds::fromJson(tj);
  }
  if (args.getFlag("require-si")) opt.etr290.requireDvbSiTables = true;
  if (args.has("disable")) {
    std::string err;
    if (!applyDisabledChecks(args.get("disable"), &opt.etr290, &err)) return mats::cli::fail(kProg, err);
  }

  IndexRequest ix;
  ix.enabled = args.getFlag("index");
  ix.details = args.has("details");
  {
    long long v = 0;
    if (!mats::cli::parseNonNegative(args.get("from", "0"), &v)) return mats::cli::fail(kProg, "invalid --from value");
    ix.from = v;
    if (!mats::cli::parseNonNegative(args.get("count", "50"), &v) || v == 0) return mats::cli::fail(kProg, "invalid --count value");
    ix.count = size_t(v);
    if (ix.details) {
      if (!mats::cli::parseNonNegative(args.get("details"), &v)) return mats::cli::fail(kProg, "invalid --details offset");
      ix.detailsOffset = v;
    }
  }
  if (ix.enabled || ix.details) {
    opt.buildIndex = true;
    opt.index.allTsPackets = args.getFlag("all-packets");
  }
  if (ix.details && live) return mats::cli::fail(kProg, "--details needs a file input (items are decoded by re-reading the file)");

  const SeriesName* series = nullptr;
  int seriesPid = -2;  // -2 = default
  if (args.has("series")) {
    series = findSeries(args.get("series"));
    if (!series) return mats::cli::fail(kProg, "unknown --series type '" + args.get("series") + "' (" + seriesNames() + ")");
    if (args.has("pid")) {
      const std::string p = args.get("pid");
      char* end = nullptr;
      const long v = std::strtol(p.c_str(), &end, 0);
      if (p.empty() || *end != '\0' || v < -1 || v > 0x1FFF) return mats::cli::fail(kProg, "invalid --pid value '" + p + "'");
      seriesPid = int(v);
    }
  } else if (args.has("pid")) {
    mats::cli::warn(kProg, "--pid is only used with --series");
  }
  const double duration = args.getDouble("duration", 0.0);
  if (duration < 0) return mats::cli::fail(kProg, "invalid --duration value");

  // ---- input routing
  RunResult rr;
  rr.input = input;
  rr.live = live;
  if (!live) {
    if (!mats::fileExists(path)) return mats::cli::fail(kProg, "input not found: " + path);
    rr.fileSize = mats::fileSize(path);
    const mats::ts::StreamFormat f = mats::ts::detectStreamFormatFile(path);
    rr.format = mats::ts::streamFormatName(f);
    if (f == mats::ts::StreamFormat::PS && opt.packetSize == 0) {
      if (ix.enabled || ix.details || series || args.has("csv-etr290") || args.has("csv-pids"))
        mats::cli::warn(kProg, "program stream input: TS specific options (--index/--details/--series/--csv-*) are ignored");
      return analyzeProgramStream(path, args, quiet);
    }
    if (!mats::ts::streamFormatIsTs(f) && opt.packetSize == 0)
      return mats::cli::fail(kProg, "not an MPEG transport or program stream (detected: " + rr.format + "): " + path);
    if (opt.packetSize == 0) opt.packetSize = mats::ts::tsPacketSizeFor(f);
  } else {
    rr.format = "live";
    if (!mats::net::SourceFactory::supportsScheme(scheme)) return mats::cli::fail(kProg, "unsupported URL scheme '" + scheme + "': " + input);
  }

  // ---- analysis
  EventCollector events(size_t(std::max(1, args.getInt("max-events", 100000))));
  TsAnalyzer analyzer(opt);
  analyzer.setEventSink(&events);

  const bool reportSections = args.getFlag("pids") || args.getFlag("services") || args.getFlag("tables") || args.getFlag("etr290") ||
                              args.getFlag("pcr") || args.getFlag("scte35") || args.getFlag("events");
  const bool indexOnly = (ix.enabled || ix.details) && !reportSections && !json && !series && !args.has("csv-pids") && !args.has("csv-etr290");
  Status st = live ? runLive(input, analyzer, &events, duration, quiet, &rr)
                   : runTsFile(path, analyzer, ix, indexOnly, !quiet && !json, &rr);
  if (!st.ok()) return mats::cli::fail(kProg, st.message());

  const TsSnapshot snap = analyzer.snapshot(false, args.getFlag("tables") || json);
  const std::vector<mats::ts::Etr290Occurrence> occ =
      (args.getFlag("etr290") || args.has("csv-etr290")) ? analyzer.etr290Occurrences() : std::vector<mats::ts::Etr290Occurrence>();
  const mats::ts::Etr290PriorityTotals totals = mats::ts::etr290PriorityTotals(snap.etr290);
  const int exitCode = totals.count[0] > 0 ? kExitP1 : mats::cli::kExitOk;

  // ---- files
  if (args.has("csv-pids") && !writeCsvFile(args.get("csv-pids"), [&](mats::CsvWriter& w) { fillPidCsv(w, snap); }))
    return mats::cli::fail(kProg, "cannot write " + args.get("csv-pids"));
  if (args.has("csv-etr290") && !writeCsvFile(args.get("csv-etr290"), [&](mats::CsvWriter& w) { fillEtr290Csv(w, occ); }))
    return mats::cli::fail(kProg, "cannot write " + args.get("csv-etr290"));
  if (series) {
    if (seriesPid == -2) seriesPid = defaultSeriesPid(analyzer, snap, series->type);
    if (seriesPid == -2) {
      return mats::cli::fail(kProg, std::string("no samples for series '") + series->name + "'");
    }
    const std::vector<mats::ts::OffsetSample> samples = analyzer.offsetSeries(series->type, seriesPid);
    if (samples.empty()) {
      std::vector<std::string> avail;
      for (int p : analyzer.offsetSeriesPids(series->type)) avail.push_back(hexPid(p));
      return mats::cli::fail(kProg, strf("series '%s' has no samples for PID %s (PIDs with samples: %s)", series->name, hexPid(seriesPid).c_str(),
                                         avail.empty() ? "none" : mats::join(avail, ", ").c_str()));
    }
    const std::string csvPath = args.get("csv", "-");
    if (!writeCsvFile(csvPath, [&](mats::CsvWriter& w) {
          w.row({"offset", "packet", std::string(series->name) + "_" + series->unit});
          for (const auto& sm : samples)
            w.row({std::to_string(sm.offset), std::to_string(sm.packetIndex),
                   std::floor(sm.value) == sm.value ? strf("%.0f", sm.value) : strf("%.6f", sm.value)});
        }))
      return mats::cli::fail(kProg, "cannot write " + csvPath);
    if (csvPath != "-")
      std::fprintf(stderr, "%s: series %s PID %s: %zu samples written to %s\n", kProg, series->name, hexPid(seriesPid).c_str(), samples.size(),
                   csvPath.c_str());
    if (!json && !reportSections && !ix.enabled && !ix.details) return exitCode;  // series only
  }

  std::shared_ptr<mats::ts::StreamIndex> idx = analyzer.index();
  mats::ts::FileByteSource bytes;
  if (ix.details) {
    Status os = bytes.open(path);
    if (!os.ok()) return mats::cli::fail(kProg, "cannot re-open " + path + ": " + os.message());
  }

  // ---- JSON
  if (json) {
    Json j = Json::object();
    j["tool"] = kProg;
    j["input"] = input;
    j["format"] = rr.format;
    j["live"] = live;
    if (!live) j["file_size"] = double(rr.fileSize);
    j["analysis_time_s"] = rr.elapsedSec;
    j["interrupted"] = rr.interrupted;
    Json sum = Json::object();
    sum["packets"] = double(snap.packets);
    sum["duration_s"] = double(snap.durationNs) / 1e9;
    sum["mux_rate_bps"] = snap.timing.muxRateAvgBps > 0 ? snap.timing.muxRateAvgBps : snap.muxRateBps;
    sum["services"] = int(snap.services.size());
    sum["pids"] = int(snap.pids.size());
    sum["tables"] = int(snap.tables.size());
    sum["cc_errors"] = double(snap.ccErrors);
    sum["crc_errors"] = double(snap.crcErrors);
    Json e290 = Json::object();
    e290["priority1"] = double(totals.count[0]);
    e290["priority2"] = double(totals.count[1]);
    e290["priority3"] = double(totals.count[2]);
    sum["etr290"] = e290;
    sum["events"] = double(events.total());
    sum["scte35_events"] = int(snap.scte35.size());
    j["summary"] = sum;
    j["snapshot"] = snap.toJson(false, true);
    Json ev = Json::array();
    for (const auto& e : events.events()) ev.push_back(e.toJson());
    j["events"] = ev;
    if (rr.hasInput) {
      j["input_description"] = rr.inputDescription;
      j["input_stats"] = rr.inputStats.toJson();
    }
    if (rr.hasQos) j["qos"] = rr.qos.toJson();
    if (args.getFlag("etr290")) {
      Json a = Json::array();
      for (const auto& o : occ) a.push_back(o.toJson());
      j["etr290_occurrences"] = a;
    }
    if (ix.enabled && idx) {
      Json a = Json::array();
      for (const auto& it : idx->items(idx->lowerBound(ix.from), ix.count)) a.push_back(indexItemJson(*idx, it));
      j["index"] = a;
    }
    if (ix.details && idx) {
      Json a = Json::array();
      for (const auto& it : itemsAt(*idx, ix.detailsOffset)) a.push_back(idx->details(it, bytes).toJson());
      j["details"] = a;
    }
    std::printf("%s\n", j.dump(2).c_str());
    mats::cli::markShutdownComplete();
    return exitCode;
  }

  // ---- text
  if (!indexOnly) printSummary(snap, rr, events);
  if (!reportSections && !indexOnly) {
    printQos(rr);
    printPids(snap);
    printServices(snap);
    printTables(snap, false);
    printEtr290Summary(snap);
    printPcr(snap, live, opt.etr290.pcrAccuracyNs);
    if (!snap.scte35.empty()) printScte35(snap);
    printT2mi(snap);
  } else {
    if (args.getFlag("pids")) printPids(snap);
    if (args.getFlag("services")) printServices(snap);
    if (args.getFlag("tables")) printTables(snap, true);
    if (args.getFlag("pcr")) printPcr(snap, live, opt.etr290.pcrAccuracyNs);
    if (args.getFlag("scte35")) printScte35(snap);
    if (args.getFlag("etr290")) {
      printEtr290Summary(snap);
      printOccurrences(occ, analyzer.etr290DroppedOccurrences());
    }
    if (args.getFlag("events")) printEvents(events);
  }
  if (ix.enabled && idx) printIndex(*idx, ix, rr.stoppedEarly || rr.interrupted);
  if (ix.details && idx) {
    for (const auto& it : itemsAt(*idx, ix.detailsOffset)) {
      mats::ts::IndexItemDetails d = idx->details(it, bytes);
      std::printf("== Details at offset %lld: %s\n", static_cast<long long>(it.offset), d.title.empty() ? "TS packet" : d.title.c_str());
      if (!d.ok) {
        std::printf("  error: %s\n\n", d.error.c_str());
        continue;
      }
      printFieldNode(d.tree, 1);
      std::printf("  -- raw (%zu bytes)\n", d.raw.size());
      printHex(d.raw, d.rawOffset, 512);
      std::printf("\n");
    }
  }
  if (!indexOnly)
    std::printf("Result: ETR 290 P1 %llu, P2 %llu, P3 %llu -> %s\n", static_cast<unsigned long long>(totals.count[0]),
                static_cast<unsigned long long>(totals.count[1]), static_cast<unsigned long long>(totals.count[2]),
                exitCode == kExitP1 ? "PRIORITY 1 ERRORS (exit 2)" : "no priority 1 errors");
  mats::cli::markShutdownComplete();
  return exitCode;
}
