// cpbcli - command line front end of the CPB analyzer core (used for batch runs and testing).
#include "../core/Analysis.h"
#include "../core/Session.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <string>
#include <thread>

using namespace cpb;

static void usage() {
    std::printf(
        "usage: cpbcli [options] <file|url>\n"
        "  --vcl                 use VCL HRD instead of NAL HRD\n"
        "  --sched N             SchedSelIdx (default 0)\n"
        "  --dts                 derive removal times from container DTS instead of SEI\n"
        "  --rate BPS --cpb BITS [--cbr] [--init SEC]   override HRD parameters\n"
        "  --seconds N           stop after N seconds of media (live sources)\n"
        "  --csv FILE            write per-AU timing table\n"
        "  --sdp ADDR:PORT:PT:CODEC   build an SDP for raw RTP (CODEC = h264|h265|h266) and use it as input\n"
        "  --live                print a real-time status line every second (network sources)\n"
        "  --measured            CPB fed by measured network arrival times instead of the HRD schedule\n"
        "  --window N            live retention window in seconds (default 300)\n"
        "  --no-reconnect        do not reopen the input after loss / timeout\n"
        "  --no-decode           parse only (no libavcodec picture decoding)\n"
        "  --info                print the media info report (container, programs, streams, tags)\n");
}

static const char* statusName(CheckStatus s) {
    switch (s) {
    case CheckStatus::Pass: return "PASS";
    case CheckStatus::Warn: return "WARN";
    case CheckStatus::Fail: return "FAIL";
    default: return "INFO";
    }
}

int main(int argc, char** argv) {
    CpbConfig cfg;
    SourceOptions src;
    std::string csv;
    bool live = false;
    bool info = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) {
                usage();
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--vcl") cfg.useNal = false;
        else if (a == "--sched") cfg.schedSelIdx = std::atoi(next().c_str());
        else if (a == "--dts") cfg.timing = TimingSource::Dts;
        else if (a == "--rate") { cfg.overrideParams = true; cfg.bitRate = std::atof(next().c_str()); }
        else if (a == "--cpb") { cfg.overrideParams = true; cfg.cpbSize = std::atof(next().c_str()); }
        else if (a == "--cbr") cfg.cbr = true;
        else if (a == "--init") cfg.initialDelay = std::atof(next().c_str());
        else if (a == "--seconds") src.maxDurationSec = std::atof(next().c_str());
        else if (a == "--csv") csv = next();
        else if (a == "--live") live = true;
        else if (a == "--measured") cfg.measuredArrival = true;
        else if (a == "--window") src.liveWindowSec = std::atof(next().c_str());
        else if (a == "--no-reconnect") src.reconnect = false;
        else if (a == "--no-decode") src.decode = false;
        else if (a == "--info") info = true;
        else if (a == "--sdp") {
            std::string s = next();
            char addr[128] = {0}, codec[16] = {0};
            int port = 0, pt = 0;
            if (std::sscanf(s.c_str(), "%127[^:]:%d:%d:%15s", addr, &port, &pt, codec) != 4) { usage(); return 2; }
            Codec c = std::strcmp(codec, "h265") == 0 ? Codec::H265 : (std::strcmp(codec, "h266") == 0 ? Codec::H266 : Codec::H264);
            src.url = AnalysisSession::makeSdp(addr, port, pt, c);
        } else if (a == "-h" || a == "--help") { usage(); return 0; }
        else src.url = a;
    }
    if (src.url.empty()) { usage(); return 2; }

    AnalysisSession session;
    if (live) {
        // real-time monitor: analysis thread + one status line per second
        std::thread worker([&]() { session.run(src); });
        int lastEvent = -1;
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            StreamModel lm = session.snapshot();
            for (const auto& e : lm.events)
                if (e.id > lastEvent) {
                    std::printf("  [%8.2f s] %s %s\n", e.wall, e.severity == 2 ? "ERROR" : e.severity == 1 ? "WARN " : "INFO ",
                                e.text.c_str());
                    lastEvent = e.id;
                }
            if (!lm.aus.empty()) {
                CpbResult c = simulateCpb(lm, cfg);
                LiveStats ls = computeLiveStats(lm, c);
                std::printf("[%7.1f s] AUs %lld (window %zu, %.0f s)  recv %s  %.1f fps  jitter %.2f ms  CPB %s (%.0f%%)  "
                            "under %d  over %d  corrupt %llu\n",
                            ls.wallNow, (long long)ls.totalAus, lm.aus.size(), ls.windowSpan,
                            formatBitrate(ls.recvBitrate, 2).c_str(), ls.recvFps, ls.jitterMs, formatBits(ls.cpbNow, 2).c_str(),
                            ls.cpbNowFrac * 100, c.underflows, c.overflows, (unsigned long long)lm.corruptPackets);
                const TransportStats& t = lm.transport;
                if (t.active)
                    std::printf("            %s  datagrams %llu  rtp-lost %llu  reordered %llu  rtp-jitter %.2f ms  "
                                "TS cc-err %llu (~%llu pkts)  MDI DF %.1f ms (max %.1f)  MLR %.1f/s\n",
                                t.rtp ? ("RTP PT " + std::to_string(t.payloadType)).c_str() : "raw UDP-TS",
                                (unsigned long long)t.datagrams, (unsigned long long)t.rtpLost,
                                (unsigned long long)t.rtpReordered, t.rtpJitterMs, (unsigned long long)t.ccErrors,
                                (unsigned long long)t.tsLost, t.df, t.dfMax, t.mlr);
                std::fflush(stdout);
            }
            if (lm.finished) break;
        }
        worker.join();
    } else {
        session.run(src);
    }
    StreamModel m = session.snapshot();
    if (!m.error.empty()) std::fprintf(stderr, "error: %s\n", m.error.c_str());
    if (info && m.media.valid) std::printf("%s", m.media.text().c_str());
    if (m.aus.empty()) return 1;

    CpbResult cpb = simulateCpb(m, cfg);
    BitrateStats st = computeBitrateStats(m, cpb);
    const SpsInfo* s = m.activeSps();

    std::printf("Source      : %s\n", m.source.c_str());
    std::printf("Container   : %s\n", m.container.c_str());
    std::printf("Codec       : %s\n", codecName(m.codec));
    if (s) {
        std::printf("Profile     : %s, %s tier, level %s\n", profileName(m.codec, s->profileIdc, s->constraintFlags).c_str(),
                    s->tierHigh ? "High" : "Main", levelName(m.codec, s->levelIdc, s->constraintFlags, s->profileIdc).c_str());
        std::printf("Resolution  : %dx%d, %d-bit, chroma_format_idc %d\n", s->width, s->height, s->bitDepthLuma, s->chromaFormatIdc);
        std::printf("Timing      : %s num_units_in_tick=%u time_scale=%u\n", s->timingInfoPresent ? "yes" : "no",
                    s->numUnitsInTick, s->timeScale);
        std::printf("HRD         : %s (NAL %zu, VCL %zu) low_delay=%d%s\n", s->hrd.present ? "present" : "absent",
                    s->hrd.nal.size(), s->hrd.vcl.size(), s->hrd.lowDelay,
                    s->parsedFully ? "" : (" [SPS parse: " + s->parseError + "]").c_str());
    }
    std::printf("AUs         : %zu  (BP SEI %d, PT SEI %d)  duration %.3f s\n", m.aus.size(), m.bpCount, m.ptCount, st.durationSec);
    std::printf("Frames I/P/B: %d / %d / %d\n", st.frameCount[0], st.frameCount[1], st.frameCount[2]);
    std::printf("Bitrate     : avg %s, peak(1s) %s, min(1s) %s, CV %.1f%%, filler %.2f%% -> %s\n",
                formatBitrate(st.avgBitrate, 3).c_str(), formatBitrate(st.peakBitrate1s, 3).c_str(),
                formatBitrate(st.minBitrate1s, 3).c_str(), st.cv * 100, st.fillerRatio * 100, st.rcMode.c_str());
    std::printf("CPB model   : %s, %s, %s [%s]\n", formatBitrate(cpb.bitRate, 3).c_str(), formatBits(cpb.cpbSize, 3).c_str(),
                cpb.cbr ? "CBR" : "VBR", cpb.paramSource.c_str());
    std::printf("Timing src  : %s; initial delay %.4f s (%s)\n", cpb.timingSource.c_str(), cpb.initialDelay, cpb.initDelaySource.c_str());
    std::printf("Occupancy   : max %s (%.1f%%) @AU %d, min %s (%.1f%%) @AU %d, avg %.1f%%\n",
                formatBits(cpb.maxFull, 3).c_str(), 100 * cpb.maxFull / cpb.cpbSize, cpb.maxIdx,
                formatBits(cpb.minFull, 3).c_str(), 100 * cpb.minFull / cpb.cpbSize, cpb.minIdx, 100 * cpb.avgFull / cpb.cpbSize);
    std::printf("Overflow    : %d   Underflow: %d\n", cpb.overflows, cpb.underflows);
    if (m.transport.active) {
        const TransportStats& t = m.transport;
        std::printf("Transport   : %s, %llu datagrams, RTP lost %llu / reordered %llu / dup %llu, RTP jitter %.2f ms\n",
                    t.rtp ? ("RTP payload type " + std::to_string(t.payloadType)).c_str() : "raw UDP MPEG-TS",
                    (unsigned long long)t.datagrams, (unsigned long long)t.rtpLost, (unsigned long long)t.rtpReordered,
                    (unsigned long long)t.rtpDuplicates, t.rtpJitterMs);
        std::printf("MPEG-TS     : %llu packets, CC errors %llu (~%llu lost), sync errors %llu; MDI DF %.1f ms (max %.1f), MLR max %.1f/s\n",
                    (unsigned long long)t.tsPackets, (unsigned long long)t.ccErrors, (unsigned long long)t.tsLost,
                    (unsigned long long)t.syncErrors, t.df, t.dfMax, t.mlrMax);
    }
    if (m.decoder.enabled) {
        const DecoderInfo& d = m.decoder;
        if (!d.available) {
            std::printf("Decoder     : unavailable (%s)\n", d.error.c_str());
        } else {
            double avg = d.framesOut ? d.totalMs / double(d.framesOut) : 0;
            std::printf("Decoder     : %s, %d thread(s)\n", d.name.c_str(), d.threads);
            std::printf("Output      : %s, %d-bit, %dx%d, %s range; %llu pictures, %llu errors, %llu skipped before IRAP\n",
                        d.pixFmt.c_str(), d.bitDepth, d.width, d.height, d.fullRange ? "full" : "limited",
                        (unsigned long long)d.framesOut, (unsigned long long)d.decodeErrors, (unsigned long long)d.skipped);
            double fd = m.frameDuration();
            std::printf("Decode time : avg %.2f ms, max %.2f ms per AU  -> %.1fx real time\n", avg, d.maxMs,
                        avg > 0 ? fd * 1000.0 / avg : 0.0);
            if (d.latest)
                std::printf("Luma (last) : min %d  max %d  avg %.1f  (code values, %d-bit); below legal %.2f%%, above legal %.2f%%\n",
                            d.latest->yMin, d.latest->yMax, d.latest->yAvg, d.latest->bitDepth,
                            d.latest->belowLegal * 100, d.latest->aboveLegal * 100);
            const SpsInfo* sp = m.activeSps();
            if (sp && sp->bitDepthLuma != d.bitDepth)
                std::printf("WARNING     : SPS bit depth %d differs from decoder output %d\n", sp->bitDepthLuma, d.bitDepth);
        }
    }
    for (const auto& n : cpb.notes) std::printf("Note        : %s\n", n.c_str());
    std::printf("\nConformance:\n");
    for (const auto& c : runConformance(m, cpb, st))
        std::printf("  [%s] %-18s %-36s %-28s %s %s\n", statusName(c.status), c.category.c_str(), c.name.c_str(),
                    c.value.c_str(), c.limit.c_str(), c.detail.empty() ? "" : ("- " + c.detail).c_str());

    if (!csv.empty()) {
        FILE* f = std::fopen(csv.c_str(), "w");
        if (f) {
            std::fprintf(f, "au,type,bytes,dts,bp,pt_cpb_delay,t_ai,t_af,t_r_nominal,t_r,cpb_before,cpb_after,underflow,overflow,"
                            "pts,decode_status,decode_ms,y_min,y_max,y_avg\n");
            for (size_t i = 0; i < m.aus.size(); ++i) {
                const auto& a = m.aus[i];
                const auto& t = cpb.au[i];
                std::fprintf(f, "%zu,%c,%llu,%.6f,%d,%u,%.6f,%.6f,%.6f,%.6f,%.0f,%.0f,%d,%d\n", i, a.picType,
                             (unsigned long long)a.sizeBytes, a.dtsSec, a.hasBP, a.hasPT ? a.pt.cpbRemovalDelay : 0, t.tai,
                             t.taf, t.trn, t.tr, t.fullBefore, t.fullAfter, t.underflow, t.overflow);
                std::fseek(f, -1, SEEK_CUR); // replace newline, append decode columns
                std::fprintf(f, ",%.6f,%d,%.3f,%u,%u,%.2f\n", a.ptsSec, int(a.decodeStatus), a.decodeMs, unsigned(a.yMin),
                             unsigned(a.yMax), a.yAvg);
            }
            std::fclose(f);
        }
    }
    return 0;
}
