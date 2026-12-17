// mats-st2110: ST 2110 / ST 2022-6/-7 / PTP analysis of pcap/pcapng captures or live UDP multicast, and a test
// pattern generator (pcap + SDP, optional UDP output).
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "common/CliArgs.h"
#include "common/CliCommon.h"
#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/st2110/Analyzer.h"
#include "mats/st2110/Generator.h"
#include "mats/st2110/PcapIo.h"
#include "mats/st2110/UdpIo.h"

using namespace mats;
using namespace mats::st2110;

namespace {

const char* kProgram = "mats-st2110";

std::string us(double ns) { return strf("%.3f us", ns / 1000.0); }

std::vector<int64_t> parseList(const std::string& s) {
  std::vector<int64_t> out;
  for (const auto& p : split(s, ','))
    if (!trim(p).empty()) out.push_back(std::atoll(trim(p).c_str()));
  return out;
}

bool parseRate(const std::string& s, int* num, int* den) {
  size_t slash = s.find('/');
  if (slash != std::string::npos) {
    *num = std::atoi(s.substr(0, slash).c_str());
    *den = std::atoi(s.substr(slash + 1).c_str());
  } else if (s.find('.') != std::string::npos) {
    return nearestStandardRate(std::atof(s.c_str()), num, den);
  } else {
    *num = std::atoi(s.c_str());
    *den = 1;
  }
  return *num > 0 && *den > 0;
}

void printReport(const St2110Analyzer& a) {
  Summary s = a.summary();
  std::printf("Summary\n");
  std::printf("  Active flows   %d\n  Total flows    %d\n  Total bitrate  %s\n  Networks       %d\n  Alerts         %d\n",
              s.activeFlows, s.totalFlows, humanBitrate(s.totalBitrate).c_str(), s.networks, s.alerts);
  std::printf("  Status        ");
  for (int i = 0; i < kFlowStatusCount; ++i) std::printf(" %s=%d", flowStatusName(FlowStatus(i)), s.statusCounts[size_t(i)]);
  std::printf("\n  Protocols     ");
  for (int i = 0; i < kProtocolCount; ++i)
    if (s.protocolCounts[size_t(i)]) std::printf(" %s=%d", protocolName(FlowProtocol(i)), s.protocolCounts[size_t(i)]);
  std::printf("\n  Timestamps     %s\n\n", s.timestampsPrecise ? "precise (ns capture / hardware)" : "software / us - timing values are estimates");

  for (const FlowInfo& fi : a.flows()) {
    FlowSnapshot f;
    if (!a.flow(fi.id, &f)) continue;
    const FlowInfo& i = f.info;
    std::printf("[%d] %-9s %s  %s -> %s  ssrc 0x%08X\n", i.id, protocolName(i.protocol), i.displayName().c_str(),
                i.key.src.toString().c_str(), i.key.dst.toString().c_str(), i.key.ssrc);
    std::printf("     status %s%s  packets %llu  bitrate %s  PIT min/avg/max %s / %s / %s\n", flowStatusName(i.status),
                i.statusReasons.empty() ? "" : (" (" + join(i.statusReasons, ", ") + ")").c_str(),
                (unsigned long long)i.packets, humanBitrate(i.wireBitrate).c_str(), us(i.pitNs.min()).c_str(),
                us(i.pitNs.mean()).c_str(), us(i.pitNs.max()).c_str());
    if (i.isRtp)
      std::printf("     RTP seq: lost %llu, gaps %llu, duplicates %llu, reordered %llu, last %lld\n",
                  (unsigned long long)i.rtpSeq.lost, (unsigned long long)i.rtpSeq.gapEvents,
                  (unsigned long long)i.rtpSeq.duplicates, (unsigned long long)i.rtpSeq.reordered,
                  (long long)i.rtpSeq.lastSeq);
    if (f.video) {
      const VideoStats& v = *f.video;
      uint64_t tot = v.srdCountHist[1] + v.srdCountHist[2] + v.srdCountHist[3] + v.srdCountHist[4];
      std::printf("     video %s (%s), pgroup %d bytes / %d pixels, packing %s\n", v.format.describe().c_str(),
                  v.format.source.c_str(), v.pgroup.bytes, v.pgroup.pixels, packingName(v.packingDetected));
      std::printf("     packets/frame %d cur / %d min / %d max, SRD length %d / %d bytes\n", v.packetsPerFrameCur,
                  v.packetsPerFrameMin, v.packetsPerFrameMax, v.srdLengthMin, v.srdLengthMax);
      for (int k = 1; k <= 3; ++k)
        std::printf("     %d SRD %llu (%.1f%%)\n", k, (unsigned long long)v.srdCountHist[size_t(k)],
                    tot ? 100.0 * double(v.srdCountHist[size_t(k)]) / double(tot) : 0.0);
      std::printf("     frames %llu: complete %llu, incomplete %llu, missing lines %llu, out of order %llu\n",
                  (unsigned long long)v.integrity.totalFrames, (unsigned long long)v.integrity.completeFrames,
                  (unsigned long long)v.integrity.incompleteFrames, (unsigned long long)v.integrity.missingLines,
                  (unsigned long long)v.integrity.outOfOrderFrames);
      std::printf("     ext seq: lost %llu, duplicates %llu, last %u (0x%08X)\n", (unsigned long long)v.extSeq.lost,
                  (unsigned long long)v.extSeq.duplicates, v.lastExtSeq, v.lastExtSeq);
      std::printf("     picture: frozen %llu, black %llu, no-signal episodes %llu\n",
                  (unsigned long long)v.picture.frozenFrames, (unsigned long long)v.picture.blackFrames,
                  (unsigned long long)v.picture.noSignalEpisodes);
    }
    if (f.timing && f.timing->valid) {
      const TimingStats& t = *f.timing;
      std::printf("     ST 2110-21 %s%s: TRO avg %s (default %s), VRX peak %d / %d (%.1f%%), CINST peak %d / %d, "
                  "sender %s (detected %s) -> %s\n",
                  t.clockMode.c_str(), t.estimated ? ", ESTIMATED" : "", us(t.troNs.mean()).c_str(),
                  us(t.troDefaultNs).c_str(), t.vrxPeak, t.vrxLimit, t.vrxFillPercent, t.cinstPeak, t.cmax,
                  senderTypeName(t.evaluated), senderTypeName(t.detected), t.compliant ? "PASS" : "FAIL");
    }
    if (f.audio) {
      const AudioStats& au = *f.audio;
      std::printf("     audio %s %d Hz %d ch, ptime %.3f ms, ts discontinuities %llu\n", au.format.encoding.c_str(),
                  au.format.sampleRate, au.format.channels, au.measuredPtimeMs,
                  (unsigned long long)au.tsDiscontinuities);
      for (size_t c = 0; c < au.levels.size(); ++c)
        std::printf("       ch%zu peak %.2f dBFS  rms %.2f dBFS\n", c + 1, au.levels[c].peakDbfs, au.levels[c].rmsDbfs);
    }
    if (f.anc) {
      std::printf("     ANC packets %llu, checksum errors %llu%s%s\n", (unsigned long long)f.anc->ancPackets,
                  (unsigned long long)f.anc->checksumErrors, f.anc->hasTimecode ? ", timecode " : "",
                  f.anc->hasTimecode ? f.anc->lastTimecode.toString().c_str() : "");
      for (const auto& t : f.anc->types)
        std::printf("       0x%02X/0x%02X %-32s %llu\n", t.did, t.sdid, t.name.c_str(), (unsigned long long)t.count);
    }
    if (f.jxs)
      std::printf("     JPEG XS frames %llu, %s mode, codestream %s\n", (unsigned long long)f.jxs->frames,
                  f.jxs->last.k ? "slice" : "codestream", humanBitrate(f.jxs->codestreamBitrate).c_str());
    if (f.hbrmt)
      std::printf("     HBRMT frames %llu, %s @ %s, %s (partial)\n", (unsigned long long)f.hbrmt->frames,
                  hbrmtFrameName(f.hbrmt->last.frame).c_str(), hbrmtFrateName(f.hbrmt->last.frate).c_str(),
                  hbrmtSampleName(f.hbrmt->last.sample).c_str());
    if (f.ts) std::printf("     MPEG-TS %s, %d program(s) (reported only)\n", f.ts->mpts() ? "MPTS" : "SPTS", f.ts->programs);
  }
  PtpStats p = a.ptp();
  for (const auto& d : p.domains) {
    std::printf("\nPTP domain %d: %llu messages", d.domain, (unsigned long long)d.messages);
    if (d.hasGrandmaster)
      std::printf(", grandmaster %s class %d accuracy %s priority1 %d", ptpClockIdentityToString(d.grandmaster.announce.grandmasterIdentity).c_str(),
                  d.grandmaster.announce.clockClass, ptpClockAccuracyName(d.grandmaster.announce.clockAccuracy),
                  d.grandmaster.announce.priority1);
    std::printf("\n");
    for (int t = 0; t < 16; ++t)
      if (d.types[size_t(t)].count)
        std::printf("  %-22s %8llu  %.2f/s  seq errors %llu\n", ptpMessageTypeName(t),
                    (unsigned long long)d.types[size_t(t)].count, d.types[size_t(t)].ratePerSec(),
                    (unsigned long long)d.types[size_t(t)].sequenceErrors);
    if (d.estimateValid)
      std::printf("  offset %.1f ns, mean path delay %.1f ns (%s)\n", d.offsetNs, d.meanPathDelayNs, d.estimateNote.c_str());
  }
  for (const auto& g : a.seamless())
    std::printf("\nST 2022-7 %s: expected %llu, merged lost %llu, leg A lost %llu, leg B lost %llu, skew avg %s max |%s| %s\n",
                g.name.c_str(), (unsigned long long)g.expected, (unsigned long long)g.mergedLost,
                (unsigned long long)g.legs[0].lost, (unsigned long long)g.legs[1].lost, us(g.skewNs.mean()).c_str(),
                us(g.maxAbsSkewNs).c_str(), g.skewClass.c_str());
}

int runAnalyze(int argc, char** argv) {
  cli::Args args(std::string(kProgram) + " analyze", "analyse a pcap/pcapng capture or live UDP multicast");
  args.positional("input", "capture file, or udp://group:port[,group:port...] for live input");
  args.option("sdp", 's', "file", "SDP file(s), comma separated");
  args.option("json", 'j', "file", "write the JSON report to a file ('-' = stdout)");
  args.option("duration", 'd', "sec", "live capture duration", "10");
  args.option("interface", 'i', "ip", "local interface address for multicast joins");
  args.option("source", 0, "ip", "SSM source address");
  args.option("clock", 0, "mode", "receive clock: auto|tai|utc|relative", "auto");
  args.option("dup7", 0, "a,b", "pair two destinations as ST 2022-7 legs (group:port,group:port)");
  args.flag("assume-precise", 0, "treat pcap timestamps as hardware timestamps (also for microsecond files)");
  args.flag("no-reconstruct", 0, "disable video frame reconstruction and picture checks");
  args.flag("recent", 0, "include the last 100 packets per flow in the JSON report");
  args.flag("quiet", 'q', "no text report");
  if (!args.parse(argc, argv)) return cli::kExitError;

  AnalyzerConfig cfg;
  std::string clock = toLower(args.get("clock"));
  cfg.clockMode = clock == "tai" ? ClockMode::Tai : clock == "utc" ? ClockMode::Utc
                : clock == "relative" ? ClockMode::Relative : ClockMode::Auto;
  if (args.getFlag("no-reconstruct")) {
    cfg.video.reconstruct = false;
    cfg.video.picture.enabled = false;
  }
  St2110Analyzer a(cfg);
  EventRecorder events;
  a.setEventSink(&events);
  if (args.has("sdp")) {
    for (const auto& path : split(args.get("sdp"), ',')) {
      std::string text;
      Status st = readTextFile(path, &text);
      if (!st.ok()) return cli::fail(kProgram, st.message());
      st = a.addSdp(text);
      if (!st.ok()) return cli::fail(kProgram, path + ": " + st.message());
    }
  }
  if (args.has("dup7")) {
    std::vector<std::string> legs = split(args.get("dup7"), ',');
    Endpoint la, lb;
    if (legs.size() != 2 || !parseEndpoint(legs[0], &la) || !parseEndpoint(legs[1], &lb))
      return cli::fail(kProgram, "--dup7 expects group:port,group:port");
    a.addSeamlessPair(la, lb);
  }

  std::string input = args.positional(0);
  if (startsWith(input, "udp://") || startsWith(input, "rtp://")) {
    UdpReceiverConfig rc;
    for (const auto& e : split(input.substr(6), ',')) {
      Endpoint ep;
      if (!parseEndpoint(e, &ep)) return cli::fail(kProgram, "bad endpoint " + e);
      rc.endpoints.push_back(ep);
    }
    rc.interfaceIp = args.get("interface");
    if (args.has("source") && !parseIpv4(args.get("source"), &rc.sourceIp)) return cli::fail(kProgram, "bad --source");
    UdpReceiver rx;
    Status st = rx.open(rc);
    if (!st.ok()) return cli::fail(kProgram, st.message());
    double dur = args.getDouble("duration", 10.0);
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(int64_t(dur * 1000));
    Packet p;
    int64_t lastTick = 0;
    while (std::chrono::steady_clock::now() < end) {
      int r = rx.receive(&p, 20);
      if (r < 0) return cli::fail(kProgram, "receive failed: " + socketErrorString());
      if (r == 1) a.onPacket(p.view());
      int64_t now = rx.nowNs();
      if (now - lastTick > 100000000LL) {
        a.tick(now);
        lastTick = now;
      }
    }
    std::fprintf(stderr, "%s: received %llu packets (%s timestamps, no NIC hardware timestamps)\n", kProgram,
                 (unsigned long long)rx.packetsReceived(), timestampSourceName(rx.timestampSource()));
  } else {
    PcapReader r;
    Status st = r.open(input);
    if (!st.ok()) return cli::fail(kProgram, st.message());
    if (args.getFlag("assume-precise")) r.setAssumePrecise(1);
    PacketView v;
    while (r.next(&v)) a.onPacket(v);
    if (!r.status().ok()) cli::warn(kProgram, r.status().message());
    const PcapStats& ps = r.stats();
    if (ps.ipv6Skipped || ps.fragmentsSkipped || ps.truncated)
      cli::warn(kProgram, strf("skipped: %llu IPv6, %llu IP fragments, %llu truncated frames",
                               (unsigned long long)ps.ipv6Skipped, (unsigned long long)ps.fragmentsSkipped,
                               (unsigned long long)ps.truncated));
  }
  a.finish();
  if (!args.getFlag("quiet")) printReport(a);
  if (args.has("json")) {
    Json j = a.toJson(args.getFlag("recent"));
    Json ev = Json::array();
    for (const auto& e : events.events())
      if (e.severity != Severity::Info) ev.push_back(e.toJson());
    j["events"] = ev;
    if (!cli::writeTextOutput(args.get("json"), j.dump(2) + "\n")) return cli::fail(kProgram, "cannot write JSON");
  }
  return cli::kExitOk;
}

int runGenerate(int argc, char** argv) {
  cli::Args args(std::string(kProgram) + " generate", "write an ST 2110 test-pattern pcap (+ SDP) or stream it via UDP");
  args.positional("output", "output pcap file ('-' with --send: no file)");
  args.option("sdp", 's', "file", "write the SDP to this file");
  args.option("size", 0, "WxH", "raster", "1920x1080");
  args.option("rate", 'r', "fps", "frame rate (30, 30000/1001, 25 ...)", "30");
  args.option("frames", 'n', "count", "number of frames", "30");
  args.option("depth", 0, "bits", "bit depth (8/10/12)", "10");
  args.option("sampling", 0, "name", "YCbCr-4:2:2 | YCbCr-4:4:4 | RGB", "YCbCr-4:2:2");
  args.option("sender", 0, "type", "N | NL | W", "NL");
  args.option("dst", 0, "ip:port", "video destination", "239.255.72.33:16400");
  args.option("drop", 0, "list", "drop video packets (global indices)");
  args.option("dup", 0, "list", "duplicate video packets");
  args.option("reorder", 0, "list", "send packet i after i+1");
  args.option("burst", 0, "list", "send these frames as a burst (VRX violation)");
  args.option("jitter", 0, "ns", "uniform +- jitter on video packets", "0");
  args.option("freeze", 0, "frame:count", "repeat the content of frame-1 for count frames");
  args.option("send", 0, "ip", "stream via UDP instead of / in addition to the pcap (interface address or 'default')");
  args.option("ttl", 0, "n", "multicast TTL for --send", "1");
  args.flag("audio", 0, "add ST 2110-30 audio (2 ch L24 1 kHz -20 dBFS)");
  args.flag("anc", 0, "add ST 2110-40 ANC (ST 12-2 timecode + AFD)");
  args.flag("dup7", 0, "add an ST 2022-7 leg B copy of the video");
  args.flag("multi-srd", 0, "let packets span lines (2-3 SRDs per packet)");
  if (!args.parse(argc, argv)) return cli::kExitError;

  StreamGenSpec spec;
  if (!cli::parseSize(args.get("size"), &spec.video.width, &spec.video.height)) return cli::fail(kProgram, "bad --size");
  if (!parseRate(args.get("rate"), &spec.video.rateNum, &spec.video.rateDen)) return cli::fail(kProgram, "bad --rate");
  spec.frames = args.getInt("frames", 30);
  spec.video.depth = args.getInt("depth", 10);
  spec.video.sampling = samplingFromName(args.get("sampling"));
  if (spec.video.sampling == Sampling::Unknown) return cli::fail(kProgram, "bad --sampling");
  std::string sender = toUpper(args.get("sender"));
  spec.video.senderType = sender == "N" ? SenderType::N : sender == "W" ? SenderType::W : SenderType::NL;
  if (!parseEndpoint(args.get("dst"), &spec.video.dst)) return cli::fail(kProgram, "bad --dst");
  spec.video.allowMultiSrd = args.getFlag("multi-srd");
  spec.includeAudio = args.getFlag("audio");
  spec.includeAnc = args.getFlag("anc");
  spec.anc.rateNum = spec.video.rateNum;
  spec.anc.rateDen = spec.video.rateDen;
  spec.seamlessLegB = args.getFlag("dup7");
  spec.impairments.dropPackets = parseList(args.get("drop"));
  spec.impairments.duplicatePackets = parseList(args.get("dup"));
  spec.impairments.reorderPackets = parseList(args.get("reorder"));
  spec.impairments.burstFrames = parseList(args.get("burst"));
  spec.impairments.jitterNs = args.getDouble("jitter", 0.0);
  if (args.has("freeze")) {
    std::vector<std::string> f = split(args.get("freeze"), ':');
    if (f.size() != 2) return cli::fail(kProgram, "--freeze expects frame:count");
    spec.impairments.freezes.push_back({std::atoll(f[0].c_str()), std::atoi(f[1].c_str())});
  }

  std::string out = args.positional(0);
  if (args.has("send")) {
    StreamerConfig sc;
    sc.spec = spec;
    sc.sendUdp = true;
    sc.interfaceIp = args.get("send") == "default" ? "" : args.get("send");
    sc.ttl = args.getInt("ttl", 1);
    GeneratorStreamer streamer;
    Status st = streamer.start(sc);
    if (!st.ok()) return cli::fail(kProgram, st.message());
    if (args.has("sdp") && !writeTextFile(args.get("sdp"), streamer.sdp()).ok())
      return cli::fail(kProgram, "cannot write SDP");
    while (streamer.running()) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (!streamer.status().ok()) return cli::fail(kProgram, streamer.status().message());
    std::fprintf(stderr, "%s: sent %llu packets\n", kProgram, (unsigned long long)streamer.packetsSent());
    if (out == "-") return cli::kExitOk;
  }
  GenerateResult res;
  Status st = generatePcap(out, spec, &res, args.get("sdp"));
  if (!st.ok()) return cli::fail(kProgram, st.message());
  std::fprintf(stderr, "%s: wrote %s: %llu packets (%d per frame, %llu video, %llu audio, %llu ANC, %llu leg B)\n",
               kProgram, out.c_str(), (unsigned long long)res.totalPackets, res.packetsPerFrame,
               (unsigned long long)res.videoPackets, (unsigned long long)res.audioPackets,
               (unsigned long long)res.ancPackets, (unsigned long long)res.legBPackets);
  return cli::kExitOk;
}

void usage() {
  std::fprintf(stderr,
               "%s - SMPTE ST 2110 / ST 2022 IP flow analyser\n\n"
               "Usage:\n"
               "  %s analyze <capture.pcap|udp://group:port[,...]> [--sdp file] [--json out] [options]\n"
               "  %s generate <out.pcap> [--sdp out.sdp] [--size WxH] [--rate fps] [--frames n] [options]\n\n"
               "Run '%s <command> --help' for the options of a command.\n",
               kProgram, kProgram, kProgram, kProgram);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    usage();
    return cli::kExitError;
  }
  std::string cmd = argv[1];
  if (cmd == "analyze" || cmd == "analyse") return runAnalyze(argc - 1, argv + 1);
  if (cmd == "generate") return runGenerate(argc - 1, argv + 1);
  if (cmd == "-h" || cmd == "--help") {
    usage();
    return cli::kExitOk;
  }
  // default: treat the first argument as an input to analyse
  return runAnalyze(argc, argv);
}
