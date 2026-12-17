#include "Analysis.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <iterator>
#include <set>

namespace cpb {

namespace {

std::string fmt(const char* f, double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, f, v);
    return buf;
}

struct H264Level { int idc; const char* name; double mbps, fs, dpbMbs, br, cpb; };
const H264Level kH264Levels[] = {
    {10, "1", 1485, 99, 396, 64, 175},
    {9, "1b", 1485, 99, 396, 128, 350},
    {11, "1.1", 3000, 396, 900, 192, 500},
    {12, "1.2", 6000, 396, 2376, 384, 1000},
    {13, "1.3", 11880, 396, 2376, 768, 2000},
    {20, "2", 11880, 396, 2376, 2000, 2000},
    {21, "2.1", 19800, 792, 4752, 4000, 4000},
    {22, "2.2", 20250, 1620, 8100, 4000, 4000},
    {30, "3", 40500, 1620, 8100, 10000, 10000},
    {31, "3.1", 108000, 3600, 18000, 14000, 14000},
    {32, "3.2", 216000, 5120, 20480, 20000, 20000},
    {40, "4", 245760, 8192, 32768, 20000, 25000},
    {41, "4.1", 245760, 8192, 32768, 50000, 62500},
    {42, "4.2", 522240, 8704, 34816, 50000, 62500},
    {50, "5", 589824, 22080, 110400, 135000, 135000},
    {51, "5.1", 983040, 36864, 184320, 240000, 240000},
    {52, "5.2", 2073600, 36864, 184320, 240000, 240000},
    {60, "6", 4177920, 139264, 696320, 240000, 240000},
    {61, "6.1", 8355840, 139264, 696320, 480000, 480000},
    {62, "6.2", 16711680, 139264, 696320, 800000, 800000},
};

// Shared by HEVC (level_idc = 30*L) and VVC (level_idc = 16*major + 3*minor).
struct XvcLevel { double level; double lumaPs, cpbMain, cpbHigh, lumaSr, brMain, brHigh; };
const XvcLevel kHevcLevels[] = {
    {1.0, 36864, 350, 0, 552960, 128, 0},
    {2.0, 122880, 1500, 0, 3686400, 1500, 0},
    {2.1, 245760, 3000, 0, 7372800, 3000, 0},
    {3.0, 552960, 6000, 0, 16588800, 6000, 0},
    {3.1, 983040, 10000, 0, 33177600, 10000, 0},
    {4.0, 2228224, 12000, 30000, 66846720, 12000, 30000},
    {4.1, 2228224, 20000, 50000, 133693440, 20000, 50000},
    {5.0, 8912896, 25000, 100000, 267386880, 25000, 100000},
    {5.1, 8912896, 40000, 160000, 534773760, 40000, 160000},
    {5.2, 8912896, 60000, 240000, 1069547520, 60000, 240000},
    {6.0, 35651584, 60000, 240000, 1069547520, 60000, 240000},
    {6.1, 35651584, 120000, 480000, 2139095040, 120000, 480000},
    {6.2, 35651584, 240000, 800000, 4278190080.0, 240000, 800000},
};
const XvcLevel kVvcLevels[] = {
    {1.0, 36864, 350, 0, 552960, 128, 0},
    {2.0, 122880, 1500, 0, 3686400, 1500, 0},
    {2.1, 245760, 3000, 0, 7372800, 3000, 0},
    {3.0, 552960, 6000, 0, 16588800, 6000, 0},
    {3.1, 983040, 10000, 0, 33177600, 10000, 0},
    {4.0, 2228224, 12000, 30000, 66846720, 12000, 30000},
    {4.1, 2228224, 20000, 50000, 133693440, 20000, 50000},
    {5.0, 8912896, 25000, 100000, 267386880, 25000, 100000},
    {5.1, 8912896, 40000, 160000, 534773760, 40000, 160000},
    {5.2, 8912896, 60000, 240000, 1069547520, 60000, 240000},
    {6.0, 35651584, 80000, 240000, 1069547520, 60000, 240000},
    {6.1, 35651584, 120000, 480000, 2139095040, 120000, 480000},
    {6.2, 35651584, 180000, 800000, 4278190080.0, 240000, 800000},
    {6.3, 80216064, 240000, 1600000, 4812963840.0, 320000, 1600000},
};

double h264VclFactor(int profileIdc) {
    switch (profileIdc) {
    case 100: return 1250;
    case 110: return 3000;
    case 122: case 244: case 44: return 4000;
    default: return 1000;
    }
}

// HEVC CpbVclFactor (Main/Main10/MSP = 1000; RExt factors by chroma format / bit depth)
double hevcVclFactor(const SpsInfo& s) {
    if (s.profileIdc <= 3 || s.profileIdc == 0) return 1000;
    int bd = std::max(s.bitDepthLuma, s.bitDepthChroma);
    switch (s.chromaFormatIdc) {
    case 0: return bd <= 8 ? 667 : (bd <= 12 ? 1000 : 1333);
    case 1: return bd <= 10 ? 1000 : (bd <= 12 ? 1500 : 3000);
    case 2: return bd <= 10 ? 1667 : 2000;
    default: return bd <= 8 ? 2000 : (bd <= 10 ? 2500 : (bd <= 12 ? 3000 : 4000));
    }
}

double vvcVclFactor(const SpsInfo& s) {
    switch (s.profileIdc) {
    case 33: case 49: case 97: return 2500;  // Main 10 4:4:4
    case 2: case 10: case 66: return 1500;   // Main 12
    case 34: case 42: case 98: return 3000;  // Main 12 4:4:4
    case 35: case 43: case 99: return 4000;  // Main 16 4:4:4
    default: return 1000;
    }
}

double auBits(const AccessUnit& a, bool nal) {
    if (nal) return double(a.sizeBytes) * 8.0;
    uint64_t excl = a.paramSetBytes + a.seiBytes + a.fillerBytes;
    return double(a.sizeBytes > excl ? a.sizeBytes - excl : 0) * 8.0;
}

} // namespace

LevelLimits levelLimits(Codec c, const SpsInfo& s) {
    LevelLimits L;
    if (c == Codec::H264) {
        int idc = s.levelIdc;
        if (idc == 11 && (s.constraintFlags & 0x10) &&
            (s.profileIdc == 66 || s.profileIdc == 77 || s.profileIdc == 88))
            idc = 9;
        for (const auto& l : kH264Levels) {
            if (l.idc == idc) {
                double f = h264VclFactor(s.profileIdc);
                L.valid = true;
                L.name = l.name;
                L.maxLumaPs = l.fs * 256;
                L.maxLumaSr = l.mbps * 256;
                L.maxBr = l.br * f;
                L.maxCpb = l.cpb * f;
                L.nalFactorRatio = 1.2;
                L.maxDpbMbs = l.dpbMbs;
            }
        }
    } else if (c == Codec::H265 || c == Codec::H266) {
        double level = c == Codec::H265 ? s.levelIdc / 30.0 : (s.levelIdc / 16) + (s.levelIdc % 16) / 30.0;
        double f = c == Codec::H265 ? hevcVclFactor(s) : vvcVclFactor(s);
        const XvcLevel* tbl = c == Codec::H265 ? kHevcLevels : kVvcLevels;
        size_t n = c == Codec::H265 ? std::size(kHevcLevels) : std::size(kVvcLevels);
        for (size_t i = 0; i < n; ++i) {
            if (std::fabs(tbl[i].level - level) < 0.02) {
                const XvcLevel& l = tbl[i];
                L.valid = true;
                L.name = levelName(c, s.levelIdc);
                L.maxLumaPs = l.lumaPs;
                L.maxLumaSr = l.lumaSr;
                bool high = s.tierHigh && l.brHigh > 0;
                L.maxBr = (high ? l.brHigh : l.brMain) * f;
                L.maxCpb = (high ? l.cpbHigh : l.cpbMain) * f;
                L.nalFactorRatio = 1.1;
            }
        }
    }
    return L;
}

void defaultHrdFromLevel(const StreamModel& m, double& bitRate, double& cpbSize) {
    bitRate = 0;
    cpbSize = 0;
    if (const SpsInfo* s = m.activeSps()) {
        LevelLimits L = levelLimits(m.codec, *s);
        if (L.valid) {
            bitRate = L.maxBr * L.nalFactorRatio;
            cpbSize = L.maxCpb * L.nalFactorRatio;
        }
    }
    if (bitRate <= 0) {
        // derive from content: 1.5x average bitrate, 1 second buffer
        double bits = 0;
        for (const auto& a : m.aus) bits += double(a.sizeBytes) * 8;
        double dur = m.aus.size() * m.frameDuration();
        bitRate = dur > 0 ? 1.5 * bits / dur : 10e6;
        cpbSize = bitRate;
    }
}

// ============================================================ CPB simulation

namespace {

struct SimParams {
    bool useNal = true;
    int sched = 0;
    double tc = 0;
    bool measured = false;
};

bool bpDelayFor(const BufferingPeriod& bp, const SimParams& p, double& delay, double& offset) {
    const auto& d = p.useNal ? bp.nalInitialDelay : bp.vclInitialDelay;
    const auto& o = p.useNal ? bp.nalInitialOffset : bp.vclInitialOffset;
    const auto& d2 = p.useNal ? bp.vclInitialDelay : bp.nalInitialDelay;
    const auto& o2 = p.useNal ? bp.vclInitialOffset : bp.nalInitialOffset;
    const auto& dd = d.empty() ? d2 : d;
    const auto& oo = d.empty() ? o2 : o;
    if (dd.empty()) return false;
    size_t i = size_t(std::clamp(p.sched, 0, int(dd.size()) - 1));
    delay = dd[i] / 90000.0;
    offset = i < oo.size() ? oo[i] / 90000.0 : 0;
    return true;
}

// Simulates AUs [b, e). Times of the HRD model start at 'timeOffset'; in measured mode they are
// wall-clock times (seconds since session start).
void simulateSegment(const StreamModel& m, const CpbConfig& cfg, const SimParams& p, int b, int e, double timeOffset,
                     bool firstSegment, CpbResult& res) {
    if (b >= e) return;
    bool seiAvail = p.tc > 0 && m.bpCount > 0 && m.ptCount > 0;
    bool useSei = cfg.timing != TimingSource::Dts && seiAvail;
    auto note = [&](const std::string& s) {
        if (std::find(res.notes.begin(), res.notes.end(), s) == res.notes.end()) res.notes.push_back(s);
    };
    if (cfg.timing == TimingSource::Sei && !seiAvail)
        note("Picture timing SEI / buffering period SEI not available - using container DTS.");

    int first = b;
    if (useSei) {
        first = -1;
        for (int i = b; i < e; ++i)
            if (m.aus[size_t(i)].hasBP) {
                first = i;
                break;
            }
        if (first < 0) {
            // no buffering period in this segment: fall back to DTS timing
            useSei = false;
            first = b;
        } else if (first > b && firstSegment) {
            note(std::to_string(first - b) + " access unit(s) before the first buffering period SEI were skipped.");
        }
    }
    if (firstSegment) {
        res.firstAu = first;
        res.timingSource = useSei ? "Buffering period + picture timing SEI" : "Container DTS";
        if (p.measured) res.timingSource += "; arrival = measured network reception";
    }

    // initial delay
    double init = 0, initOff = 0;
    bool haveBpInit = m.aus[size_t(first)].hasBP && bpDelayFor(m.aus[size_t(first)].bp, p, init, initOff);
    std::string initSrc;
    if (cfg.initialDelay >= 0) {
        init = cfg.initialDelay;
        initOff = 0;
        initSrc = "User override";
    } else if (haveBpInit && !cfg.overrideParams) {
        initSrc = "Buffering period SEI (initial_cpb_removal_delay)";
    } else {
        init = 0.9 * res.cpbSize / res.bitRate;
        initOff = 0;
        haveBpInit = false;
        initSrc = "Estimated (90% of CPB size / bit rate)";
    }
    if (firstSegment) {
        res.initialDelay = init;
        res.initDelaySource = initSrc;
    }

    // nominal removal times (relative: first AU removed at 'init')
    std::vector<double> trn(size_t(e), 0.0);
    {
        double anchor = init, prev = init;
        int missingPt = 0, disc = 0, lostBp = 0;
        int64_t prevDelay = -1;
        double base = m.aus[size_t(first)].dtsSec;
        for (int n = first; n < e; ++n) {
            const AccessUnit& a = m.aus[size_t(n)];
            double t;
            bool reanchor = false;
            if (n == first) {
                t = init;
            } else if (useSei) {
                if (a.hasPT && a.pt.delaysPresent) {
                    if (a.hasBP && a.bp.concatenation && m.codec != Codec::H264) {
                        t = prev + p.tc * (a.bp.cpbRemovalDelayDeltaMinus1 + 1);
                    } else if (!a.hasBP && prevDelay >= 0 && int64_t(a.pt.cpbRemovalDelay) <= prevDelay) {
                        // removal delays only increase inside a buffering period: the BP SEI of this
                        // period was lost (e.g. packet loss) -> re-anchor from the decode-time spacing
                        ++lostBp;
                        t = prev + std::max(0.0, a.dtsSec - m.aus[size_t(n - 1)].dtsSec);
                        reanchor = true;
                    } else {
                        t = anchor + p.tc * a.pt.cpbRemovalDelay;
                    }
                } else {
                    ++missingPt;
                    t = prev + std::max(0.0, a.dtsSec - m.aus[size_t(n - 1)].dtsSec);
                }
            } else {
                t = init + (a.dtsSec - base);
            }
            if (n > first && t < prev) {
                ++disc;
                t = prev;
            }
            trn[size_t(n)] = t;
            prev = t;
            if (a.hasBP) anchor = t;
            if (reanchor) anchor = t - p.tc * a.pt.cpbRemovalDelay;
            if (a.hasPT && a.pt.delaysPresent) prevDelay = (a.hasBP && n != first) ? 0 : int64_t(a.pt.cpbRemovalDelay);
            if (a.hasBP && n == first) prevDelay = -1;
        }
        if (lostBp) note(std::to_string(lostBp) + " buffering period(s) without BP SEI (lost?) - removal timing re-anchored.");
        if (missingPt) note("Some AUs lack picture timing SEI - removal time interpolated from DTS.");
        if (disc) note("Removal time discontinuity(ies) detected and clamped.");
    }

    // arrival times
    const double R = res.bitRate;
    const bool measured = p.measured && m.aus[size_t(first)].recvStart >= 0;
    // Wall-clock anchor: the minimum transit time (reception - media schedule) of the segment.
    // Using the first AU would be biased by demuxer probing, which delivers the first packets in a burst.
    double wallBase = 0.0;
    if (measured) {
        wallBase = 1e300;
        for (int n = first; n < e; ++n) {
            const AccessUnit& a = m.aus[size_t(n)];
            if (a.recvEnd >= 0 && !a.recvBuffered) wallBase = std::min(wallBase, a.recvEnd - (trn[size_t(n)] - init));
        }
        if (wallBase > 1e299) wallBase = m.aus[size_t(first)].recvStart;
    }
    double prevTaf = 0;
    double bpInit = init, bpOff = initOff;
    bool damagedSinceBp = false;
    int resyncs = 0;
    for (int n = first; n < e; ++n) {
        const AccessUnit& a = m.aus[size_t(n)];
        AuTiming& t = res.au[size_t(n)];
        t.valid = true;
        t.bits = auBits(a, p.useNal);
        if (measured) {
            // decoder starts removing 'init' after the first AU started to arrive
            t.trn = wallBase + trn[size_t(n)];
            t.tai = a.recvStart;
            t.taf = std::max(a.recvEnd, a.recvStart);
            if (a.recvBuffered) {
                // probe-buffered AU: assume it arrived on schedule (bounded by when we actually got it)
                t.taf = std::min(t.taf, wallBase + trn[size_t(n)] - init);
                t.tai = t.taf;
            }
            if (t.taf < prevTaf) t.taf = prevTaf;
            if (t.tai > t.taf) t.tai = t.taf;
        } else {
            t.trn = timeOffset + trn[size_t(n)];
            if (a.hasBP && haveBpInit && cfg.initialDelay < 0) {
                double d, o;
                if (bpDelayFor(a.bp, p, d, o)) {
                    bpInit = d;
                    bpOff = o;
                }
            }
            if (n == first) {
                t.tai = timeOffset;
            } else if (a.hasBP && damagedSinceBp) {
                // data was lost since the last buffering period: the byte count no longer matches the
                // sender's schedule. Re-synchronise arrival with this BP's initial removal delay.
                t.tai = std::max(prevTaf, t.trn - bpInit);
                ++resyncs;
            } else if (res.cbr) {
                t.tai = prevTaf;
            } else {
                double earliest = t.trn - (a.hasBP ? bpInit : bpInit + bpOff);
                t.tai = std::max(prevTaf, earliest);
            }
            t.taf = t.tai + t.bits / R;
        }
        if (a.hasBP) damagedSinceBp = false;
        if (a.damaged) damagedSinceBp = true;
        t.uncertain = damagedSinceBp && !measured;
        prevTaf = t.taf;
        if (t.taf > t.trn + 1e-9) {
            t.underflow = true;
            t.tr = t.taf;
        } else {
            t.tr = t.trn;
        }
    }

    if (resyncs) note("Packet loss damaged some AUs - HRD arrival re-synchronised at the following buffering period(s).");

    // fullness (two pointers; removal and arrival times are monotonic)
    double cum = 0, removed = 0;
    int k = first;
    for (int n = first; n < e; ++n) {
        AuTiming& t = res.au[size_t(n)];
        while (k < e && res.au[size_t(k)].taf <= t.tr + 1e-12) {
            cum += res.au[size_t(k)].bits;
            ++k;
        }
        double partial = 0;
        if (k < e) {
            const AuTiming& ak = res.au[size_t(k)];
            if (ak.tai < t.tr && ak.taf > ak.tai) partial = ak.bits * (t.tr - ak.tai) / (ak.taf - ak.tai);
        }
        t.fullBefore = cum + partial - removed;
        t.fullAfter = std::max(0.0, t.fullBefore - t.bits);
        removed += t.bits;
        if (t.fullBefore > res.cpbSize * (1 + 1e-9) + 1) t.overflow = true;
    }
}

} // namespace

CpbResult simulateCpb(const StreamModel& m, const CpbConfig& cfg) {
    CpbResult res;
    const int N = int(m.aus.size());
    res.au.resize(size_t(N));
    if (N == 0) return res;

    const SpsInfo* s = m.activeSps();
    bool streamHrd = s && s->hrd.present;
    SimParams p;
    p.useNal = cfg.useNal;

    // ---- parameters
    if (!cfg.overrideParams && streamHrd) {
        const HrdParams& h = s->hrd;
        if (p.useNal && !h.nalPresent) p.useNal = false;
        if (!p.useNal && !h.vclPresent) p.useNal = true;
        const auto& v = p.useNal ? h.nal : h.vcl;
        if (!v.empty()) {
            p.sched = std::clamp(cfg.schedSelIdx, 0, int(v.size()) - 1);
            res.bitRate = double(v[size_t(p.sched)].bitRate);
            res.cpbSize = double(v[size_t(p.sched)].cpbSize);
            res.cbr = v[size_t(p.sched)].cbr;
            res.lowDelay = h.lowDelay;
            res.paramSource = std::string(m.codec == Codec::H266 ? "SPS general/ols timing HRD" : "SPS VUI HRD") +
                              (p.useNal ? " (NAL)" : " (VCL)") + " SchedSelIdx " + std::to_string(p.sched);
        }
    }
    if (res.bitRate <= 0) {
        if (cfg.overrideParams && cfg.bitRate > 0 && cfg.cpbSize > 0) {
            res.bitRate = cfg.bitRate;
            res.cpbSize = cfg.cpbSize;
            res.cbr = cfg.cbr;
            res.paramSource = "User override";
        } else {
            defaultHrdFromLevel(m, res.bitRate, res.cpbSize);
            res.cbr = cfg.overrideParams ? cfg.cbr : false;
            res.paramSource = "Level limits (stream carries no HRD parameters)";
            res.notes.push_back("No HRD parameters found - simulated with maximum bit rate / CPB size of the signalled level.");
        }
    }
    p.tc = (s && s->timingInfoPresent && s->timeScale) ? double(s->numUnitsInTick) / s->timeScale : 0;
    p.measured = cfg.measuredArrival && m.live;
    if (cfg.measuredArrival && !m.live)
        res.notes.push_back("Measured arrival needs a live network source - HRD delivery schedule used.");

    // ---- segments separated by discontinuities (reconnect / timestamp jumps)
    std::vector<int> starts{0};
    for (int i = 1; i < N; ++i)
        if (m.aus[size_t(i)].discontinuity) starts.push_back(i);
    starts.push_back(N);
    if (starts.size() > 2)
        res.notes.push_back(std::to_string(starts.size() - 2) + " discontinuity(ies): the CPB model restarts at the next buffering period after each one.");
    double offset = 0;
    const double fd = m.frameDuration();
    for (size_t sgi = 0; sgi + 1 < starts.size(); ++sgi) {
        simulateSegment(m, cfg, p, starts[sgi], starts[sgi + 1], offset, sgi == 0, res);
        for (int n = starts[sgi + 1] - 1; n >= starts[sgi]; --n)
            if (res.au[size_t(n)].valid) {
                offset = res.au[size_t(n)].tr + fd;
                break;
            }
    }

    // ---- statistics
    double sumFull = 0;
    int cnt = 0;
    double lastTaf = 0;
    for (int n = N - 1; n >= 0; --n)
        if (res.au[size_t(n)].valid) {
            lastTaf = res.au[size_t(n)].taf;
            break;
        }
    res.maxFull = -1;
    res.minFull = 1e300;
    for (int n = 0; n < N; ++n) {
        const AuTiming& t = res.au[size_t(n)];
        if (!t.valid) continue;
        const int serial = m.aus[size_t(n)].index;
        if (t.uncertain) {
            res.uncertainAus++;
            continue;
        }
        if (t.overflow) {
            res.overflows++;
            if (res.firstOverflow < 0) res.firstOverflow = serial;
        }
        if (t.underflow) {
            res.underflows++;
            if (res.firstUnderflow < 0) res.firstUnderflow = serial;
        }
        if (t.fullBefore > res.maxFull) {
            res.maxFull = t.fullBefore;
            res.maxIdx = serial;
        }
        // min / average exclude the end-of-stream drain (no more data arriving)
        if (t.tr < lastTaf || cnt == 0) {
            if (t.fullAfter < res.minFull) {
                res.minFull = t.fullAfter;
                res.minIdx = serial;
            }
            sumFull += 0.5 * (t.fullBefore + t.fullAfter);
            ++cnt;
        }
    }
    res.avgFull = cnt > 0 ? sumFull / cnt : 0;
    if (res.uncertainAus)
        res.notes.push_back(std::to_string(res.uncertainAus) +
                            " AU(s) follow lost data within their buffering period - overflow/underflow not evaluated for them.");
    if (res.minFull > 1e299) res.minFull = 0;
    if (res.maxFull < 0) res.maxFull = 0;
    if (res.lowDelay && res.underflows)
        res.notes.push_back("low_delay_hrd_flag = 1: late (big) pictures are permitted; underflows are reported as warnings.");
    if (m.live) {
        for (int i = 0; i < N; ++i) {
            const AccessUnit& a = m.aus[size_t(i)];
            if (res.au[size_t(i)].valid && a.recvStart >= 0 && !a.recvBuffered) {
                res.clockOffset = a.recvStart - res.au[size_t(i)].tai;
                break;
            }
        }
    }
    res.valid = true;
    return res;
}

// ============================================================ Bitrate statistics

BitrateStats computeBitrateStats(const StreamModel& m, const CpbResult& cpb) {
    BitrateStats st;
    const int N = int(m.aus.size());
    if (N == 0) return st;
    double fd = m.frameDuration();
    double t0 = m.aus.front().dtsSec;
    double t1 = m.aus.back().dtsSec;
    st.durationSec = std::max(fd, t1 - t0 + fd);
    double filler = 0;
    for (const auto& a : m.aus) {
        double b = double(a.sizeBytes) * 8;
        st.totalBits += b;
        filler += double(a.fillerBytes) * 8;
        int ti = a.picType == 'I' ? 0 : (a.picType == 'P' ? 1 : 2);
        if (a.picType != '?') {
            st.avgFrameBits[ti] += b;
            st.frameCount[ti]++;
        }
        if (b > st.maxFrameBits) {
            st.maxFrameBits = b;
            st.maxFrameIdx = a.index;
        }
    }
    for (int i = 0; i < 3; ++i)
        if (st.frameCount[i]) st.avgFrameBits[i] /= st.frameCount[i];
    st.avgBitrate = st.totalBits / st.durationSec;
    st.fillerRatio = st.totalBits > 0 ? filler / st.totalBits : 0;

    // 1 s buckets
    int buckets = std::max(1, int(std::ceil(st.durationSec - 1e-9)));
    st.perSecond.assign(size_t(buckets), 0.0);
    for (const auto& a : m.aus) {
        int b = std::clamp(int((a.dtsSec - t0) / 1.0), 0, buckets - 1);
        st.perSecond[size_t(b)] += double(a.sizeBytes) * 8;
    }
    int full = int(std::floor(st.durationSec + 1e-9));
    if (full >= 2) {
        double mean = 0;
        for (int i = 0; i < full; ++i) mean += st.perSecond[size_t(i)];
        mean /= full;
        double var = 0;
        for (int i = 0; i < full; ++i) var += (st.perSecond[size_t(i)] - mean) * (st.perSecond[size_t(i)] - mean);
        st.stdDev1s = std::sqrt(var / full);
        st.cv = mean > 0 ? st.stdDev1s / mean : 0;
    }

    // sliding window (1 s, frame aligned: window = round(1/fd) frames)
    st.slidingBitrate.assign(size_t(N), 0.0);
    int win = std::max(1, int(std::lround(1.0 / fd)));
    double acc = 0;
    st.peakBitrate1s = 0;
    st.minBitrate1s = 1e300;
    for (int i = 0; i < N; ++i) {
        acc += double(m.aus[size_t(i)].sizeBytes) * 8;
        if (i >= win) acc -= double(m.aus[size_t(i - win)].sizeBytes) * 8;
        int n = std::min(i + 1, win);
        // window not yet filled: mark invalid (-1) unless the stream is shorter than the window
        st.slidingBitrate[size_t(i)] = (i + 1 >= win || N < win) ? acc / (n * fd) : -1.0;
        if (i + 1 >= win) {
            st.peakBitrate1s = std::max(st.peakBitrate1s, st.slidingBitrate[size_t(i)]);
            st.minBitrate1s = std::min(st.minBitrate1s, st.slidingBitrate[size_t(i)]);
        }
    }
    if (N < win) {
        st.peakBitrate1s = st.minBitrate1s = st.avgBitrate;
    }

    // rate control classification
    char buf[256];
    if (st.fillerRatio > 0.001 && st.cv < 0.05) {
        st.rcMode = "CBR";
        std::snprintf(buf, sizeof buf, "Constant rate: per-second bitrate CV %.1f%%, %.1f%% filler data padding.", st.cv * 100, st.fillerRatio * 100);
    } else if (st.cv < 0.08) {
        st.rcMode = "CBR-like";
        std::snprintf(buf, sizeof buf, "Near-constant rate without (much) filler: CV %.1f%%.", st.cv * 100);
    } else if (cpb.valid && cpb.bitRate > 0 && st.peakBitrate1s <= cpb.bitRate * 1.05) {
        st.rcMode = "Capped VBR";
        std::snprintf(buf, sizeof buf, "Variable rate (CV %.1f%%) with peak %.2f Mbps kept below HRD rate %.2f Mbps.", st.cv * 100,
                      st.peakBitrate1s / 1e6, cpb.bitRate / 1e6);
    } else {
        st.rcMode = "VBR";
        std::snprintf(buf, sizeof buf, "Variable rate: CV %.1f%%, peak/avg %.2f.", st.cv * 100,
                      st.avgBitrate > 0 ? st.peakBitrate1s / st.avgBitrate : 0.0);
    }
    st.rcExplanation = buf;
    if (st.minBitrate1s > 1e299) st.minBitrate1s = 0;
    return st;
}

// ============================================================ Live statistics

LiveStats computeLiveStats(const StreamModel& m, const CpbResult& cpb) {
    LiveStats ls;
    ls.live = m.live;
    ls.wallNow = m.wallNow;
    ls.totalAus = m.nextSerial;
    const int N = int(m.aus.size());
    if (N == 0) return ls;
    ls.windowSpan = m.aus.back().dtsSec - m.aus.front().dtsSec;
    const double lastRecv = m.aus.back().recvEnd;
    ls.sinceLastData = lastRecv >= 0 ? std::max(0.0, m.wallNow - lastRecv) : 0;
    // received bitrate / frame rate over the last wall-clock second
    double bits = 0;
    int frames = 0;
    const double ref = (m.live && !m.finished) ? std::max(m.wallNow, lastRecv) : lastRecv;
    double from = ref - 1.0;
    for (int i = N - 1; i >= 0 && m.aus[size_t(i)].recvEnd > from; --i) {
        bits += double(m.aus[size_t(i)].sizeBytes) * 8;
        ++frames;
    }
    double span = std::min(1.0, std::max(1e-3, ref - m.aus.front().recvStart));
    ls.recvBitrate = bits / span;
    ls.recvFps = frames / span;
    // inter-arrival jitter: D = (r_i - r_{i-1}) - (s_i - s_{i-1}), J += (|D| - J) / 16
    double j = 0, minTransit = 1e300, maxTransit = -1e300;
    for (int i = 0; i < N; ++i) {
        const AccessUnit& a = m.aus[size_t(i)];
        if (a.recvStart < 0 || a.recvBuffered) continue;
        double transit = a.recvEnd - a.dtsSec;
        minTransit = std::min(minTransit, transit);
        maxTransit = std::max(maxTransit, transit);
        if (i > 0 && !a.discontinuity && m.aus[size_t(i - 1)].recvStart >= 0 && !m.aus[size_t(i - 1)].recvBuffered) {
            const AccessUnit& b = m.aus[size_t(i - 1)];
            double d = (a.recvEnd - b.recvEnd) - (a.dtsSec - b.dtsSec);
            j += (std::abs(d) - j) / 16.0;
        }
    }
    ls.jitterMs = j * 1000;
    ls.maxJitterMs = maxTransit > minTransit ? (maxTransit - minTransit) * 1000 : 0;
    // latest AU whose removal time is covered by data already received (its fullness is final)
    double covered = -1;
    for (int i = N - 1; i >= 0 && cpb.au.size() == size_t(N); --i)
        if (cpb.au[size_t(i)].valid) {
            covered = cpb.au[size_t(i)].taf;
            break;
        }
    for (int i = N - 1; i >= 0 && cpb.au.size() == size_t(N); --i)
        if (cpb.au[size_t(i)].valid && cpb.au[size_t(i)].tr <= covered) {
            ls.cpbNow = cpb.au[size_t(i)].fullAfter;
            ls.cpbNowFrac = cpb.cpbSize > 0 ? ls.cpbNow / cpb.cpbSize : 0;
            break;
        }
    return ls;
}

// ============================================================ Conformance

std::vector<ConformanceCheck> runConformance(const StreamModel& m, const CpbResult& cpb, const BitrateStats& st) {
    std::vector<ConformanceCheck> out;
    auto add = [&](const std::string& cat, const std::string& name, const std::string& value, const std::string& limit,
                   CheckStatus s, const std::string& detail = {}) {
        out.push_back({cat, name, value, limit, s, detail});
    };
    const SpsInfo* s = m.activeSps();
    if (!s) {
        add("Stream", "Sequence parameter set", "missing", "required", CheckStatus::Fail, "No SPS could be parsed.");
        return out;
    }
    if (!s->parsedFully)
        add("Stream", "SPS parsing", "incomplete", "complete", CheckStatus::Warn, s->parseError);

    // ---- profile / tier / level
    std::string prof = profileName(m.codec, s->profileIdc, s->constraintFlags);
    bool knownProfile = prof.rfind("Profile ", 0) != 0;
    add("Profile/Tier/Level", "Profile", prof + " (idc " + std::to_string(s->profileIdc) + ")", "known profile",
        knownProfile ? CheckStatus::Pass : CheckStatus::Warn);
    if (m.codec != Codec::H264)
        add("Profile/Tier/Level", "Tier", s->tierHigh ? "High" : "Main", "-", CheckStatus::Info);
    LevelLimits L = levelLimits(m.codec, *s);
    add("Profile/Tier/Level", "Level", levelName(m.codec, s->levelIdc, s->constraintFlags, s->profileIdc) +
                                           " (idc " + std::to_string(s->levelIdc) + ")",
        "known level", L.valid ? CheckStatus::Pass : CheckStatus::Warn,
        L.valid ? "" : "Level is not in the built-in level table; level limit checks skipped.");

    double fps = 1.0 / m.frameDuration();
    if (L.valid) {
        double ps = double(s->width) * s->height;
        if (m.codec == Codec::H264) {
            double mbs = std::ceil(s->width / 16.0) * std::ceil(s->height / 16.0);
            add("Profile/Tier/Level", "Frame size (MBs)", fmt("%.0f", mbs), "<= " + fmt("%.0f", L.maxLumaPs / 256),
                mbs <= L.maxLumaPs / 256 ? CheckStatus::Pass : CheckStatus::Fail);
            double mbps = mbs * fps;
            add("Profile/Tier/Level", "Macroblock rate (MB/s)", fmt("%.0f", mbps), "<= " + fmt("%.0f", L.maxLumaSr / 256),
                mbps <= L.maxLumaSr / 256 * 1.01 ? CheckStatus::Pass : CheckStatus::Fail);
        } else {
            add("Profile/Tier/Level", "Luma picture size", fmt("%.0f", ps), "<= " + fmt("%.0f", L.maxLumaPs),
                ps <= L.maxLumaPs ? CheckStatus::Pass : CheckStatus::Fail);
            double maxDim = std::sqrt(L.maxLumaPs * 8);
            bool dimOk = s->width <= maxDim && s->height <= maxDim;
            add("Profile/Tier/Level", "Picture width/height", std::to_string(s->width) + "x" + std::to_string(s->height),
                "<= " + fmt("%.0f", maxDim), dimOk ? CheckStatus::Pass : CheckStatus::Fail);
            double sr = ps * fps;
            add("Profile/Tier/Level", "Luma sample rate", fmt("%.0f", sr), "<= " + fmt("%.0f", L.maxLumaSr),
                sr <= L.maxLumaSr * 1.01 ? CheckStatus::Pass : CheckStatus::Fail);
        }
    }

    // ---- HRD parameters
    const HrdParams& h = s->hrd;
    if (!s->timingInfoPresent)
        add("HRD", "Timing info", "absent", "present", CheckStatus::Warn, "No timing info - removal times derived from container DTS.");
    else
        add("HRD", "Timing info", std::to_string(s->numUnitsInTick) + " / " + std::to_string(s->timeScale),
            "present", CheckStatus::Pass, fmt("%.3f fps", fps));
    if (!h.present) {
        add("HRD", "HRD parameters", "absent", "-", CheckStatus::Info,
            "No NAL/VCL HRD in SPS - CPB analysed against the level limits.");
    } else {
        for (int k = 0; k < 2; ++k) {
            const auto& v = k == 0 ? h.nal : h.vcl;
            const char* kind = k == 0 ? "NAL" : "VCL";
            double ratio = k == 0 ? L.nalFactorRatio : 1.0;
            for (size_t i = 0; i < v.size(); ++i) {
                std::string tag = std::string(kind) + " [" + std::to_string(i) + "] ";
                if (L.valid) {
                    double maxBr = L.maxBr * ratio, maxCpb = L.maxCpb * ratio;
                    add("HRD", tag + "BitRate", formatBitrate(double(v[i].bitRate), 3), "<= " + formatBitrate(maxBr, 3),
                        double(v[i].bitRate) <= maxBr ? CheckStatus::Pass : CheckStatus::Fail);
                    add("HRD", tag + "CpbSize", formatBits(double(v[i].cpbSize), 3), "<= " + formatBits(maxCpb, 3),
                        double(v[i].cpbSize) <= maxCpb ? CheckStatus::Pass : CheckStatus::Fail);
                } else {
                    add("HRD", tag + "BitRate / CpbSize",
                        formatBitrate(double(v[i].bitRate), 3) + " / " + formatBits(double(v[i].cpbSize), 3), "-", CheckStatus::Info);
                }
                add("HRD", tag + "cbr_flag", v[i].cbr ? "1 (CBR)" : "0 (VBR)", "-", CheckStatus::Info);
            }
        }
        // SEI presence
        int irap = 0, irapNoBp = 0, noPt = 0;
        for (const auto& a : m.aus) {
            if (a.irap) {
                ++irap;
                if (!a.hasBP) ++irapNoBp;
            }
            if (!a.hasPT) ++noPt;
        }
        add("SEI", "Buffering period SEI", std::to_string(m.bpCount) + " messages", "present at IRAP",
            m.bpCount == 0 ? CheckStatus::Fail : (irapNoBp ? CheckStatus::Warn : CheckStatus::Pass),
            irapNoBp ? std::to_string(irapNoBp) + " of " + std::to_string(irap) + " IRAP AUs without BP SEI" : "");
        add("SEI", "Picture timing SEI", std::to_string(m.ptCount) + " messages", "every AU",
            m.ptCount == 0 ? CheckStatus::Fail : (noPt ? CheckStatus::Warn : CheckStatus::Pass),
            noPt ? std::to_string(noPt) + " AUs without PT SEI" : "");

        // initial_cpb_removal_delay constraints
        const auto& v = cpb.paramSource.find("VCL") != std::string::npos ? h.vcl : h.nal;
        if (!v.empty() && m.bpCount > 0) {
            double maxInit = 90000.0 * double(v[0].cpbSize) / double(v[0].bitRate);
            uint32_t worst = 0;
            std::set<uint64_t> sums;
            for (const auto& a : m.aus) {
                if (!a.hasBP) continue;
                const auto& d = h.nalPresent ? a.bp.nalInitialDelay : a.bp.vclInitialDelay;
                const auto& o = h.nalPresent ? a.bp.nalInitialOffset : a.bp.vclInitialOffset;
                if (d.empty()) continue;
                worst = std::max(worst, d[0]);
                if (!o.empty()) sums.insert(uint64_t(d[0]) + o[0]);
            }
            add("SEI", "initial_cpb_removal_delay", std::to_string(worst) + fmt(" (%.1f ms)", worst / 90.0),
                "<= 90000*CpbSize/BitRate = " + fmt("%.0f", maxInit),
                worst <= maxInit + 0.5 ? CheckStatus::Pass : CheckStatus::Fail);
            if (sums.size() > 1)
                add("SEI", "initial delay + offset constant", std::to_string(sums.size()) + " distinct values", "1 per CVS",
                    CheckStatus::Warn, "The sum of initial_cpb_removal_delay and offset should be constant within a CVS.");
        }
    }

    // ---- CPB simulation
    if (cpb.valid) {
        add("CPB", "Buffer model", formatBitrate(cpb.bitRate, 3) + ", " + formatBits(cpb.cpbSize, 3) + (cpb.cbr ? ", CBR" : ", VBR"),
            "-", CheckStatus::Info, cpb.paramSource);
        add("CPB", "Overflow", std::to_string(cpb.overflows) + " AU(s)", "0",
            cpb.overflows ? CheckStatus::Fail : CheckStatus::Pass,
            cpb.firstOverflow >= 0 ? "first at AU #" + std::to_string(cpb.firstOverflow) : "");
        add("CPB", "Underflow", std::to_string(cpb.underflows) + " AU(s)", "0",
            cpb.underflows ? (cpb.lowDelay ? CheckStatus::Warn : CheckStatus::Fail) : CheckStatus::Pass,
            cpb.firstUnderflow >= 0 ? "first at AU #" + std::to_string(cpb.firstUnderflow) : "");
        add("CPB", "Maximum occupancy", formatBits(cpb.maxFull, 3) + fmt(" (%.1f%%)", 100 * cpb.maxFull / cpb.cpbSize),
            "<= " + formatBits(cpb.cpbSize, 3), cpb.maxFull <= cpb.cpbSize ? CheckStatus::Pass : CheckStatus::Fail);
        add("CPB", "Minimum occupancy", formatBits(cpb.minFull, 3) + fmt(" (%.1f%%)", 100 * cpb.minFull / cpb.cpbSize),
            ">= 0", CheckStatus::Pass);
    }

    // ---- picture decoding (libavcodec)
    const DecoderInfo& dec = m.decoder;
    if (dec.enabled) {
        if (!dec.available) {
            add("Decoding", "Picture decoder", "unavailable", "-", CheckStatus::Warn, dec.error);
        } else {
            add("Decoding", "Decoded pictures / errors",
                std::to_string(dec.framesOut) + " / " + std::to_string(dec.decodeErrors), "0 errors",
                dec.decodeErrors ? CheckStatus::Fail : (dec.framesOut ? CheckStatus::Pass : CheckStatus::Warn),
                dec.skipped ? std::to_string(dec.skipped) + " AU(s) before the first IRAP not decodable" : "");
            if (dec.bitDepth > 0)
                add("Decoding", "Output bit depth vs SPS",
                    std::to_string(dec.bitDepth) + "-bit (" + dec.pixFmt + ")", std::to_string(s->bitDepthLuma) + "-bit",
                    dec.bitDepth == s->bitDepthLuma ? CheckStatus::Pass : CheckStatus::Fail);
            if (dec.bitDepth > 0 && !dec.fullRange) {
                const int lo = 16 << (dec.bitDepth - 8), hi = 235 << (dec.bitDepth - 8);
                int out = 0, cntD = 0;
                int gmin = 1 << 16, gmax = 0;
                for (const auto& a : m.aus) {
                    if (a.decodeStatus != 1) continue;
                    ++cntD;
                    gmin = std::min<int>(gmin, a.yMin);
                    gmax = std::max<int>(gmax, a.yMax);
                    if (a.yMin < lo || a.yMax > hi) ++out;
                }
                if (cntD)
                    add("Decoding", "Luma within legal range (limited)",
                        std::to_string(gmin) + " .. " + std::to_string(gmax),
                        std::to_string(lo) + " .. " + std::to_string(hi), out ? CheckStatus::Warn : CheckStatus::Pass,
                        out ? std::to_string(out) + " of " + std::to_string(cntD) + " pictures contain sub-black / super-white samples" : "");
            }
        }
    }

    // ---- transport (live sources)
    const TransportStats& tr = m.transport;
    if (tr.active) {
        char b[160];
        if (tr.rtp) {
            add("Transport", "RTP payload type", std::to_string(tr.payloadType), "33 (MPEG-TS, RFC 2250)",
                tr.payloadType == 33 ? CheckStatus::Pass : CheckStatus::Warn);
            double pct = tr.datagrams ? 100.0 * double(tr.rtpLost) / double(tr.datagrams + tr.rtpLost) : 0;
            std::snprintf(b, sizeof b, "%llu (%.3f%%)", (unsigned long long)tr.rtpLost, pct);
            add("Transport", "RTP packets lost", b, "0", tr.rtpLost ? CheckStatus::Warn : CheckStatus::Pass,
                "reordered " + std::to_string(tr.rtpReordered) + ", duplicates " + std::to_string(tr.rtpDuplicates) +
                    ", SSRC changes " + std::to_string(tr.ssrcChanges));
            std::snprintf(b, sizeof b, "%.2f ms", tr.rtpJitterMs);
            add("Transport", "RTP interarrival jitter (RFC 3550)", b, "-", CheckStatus::Info);
        }
        add("Transport", "TS continuity counter errors", std::to_string(tr.ccErrors) + " (~" + std::to_string(tr.tsLost) + " TS packets lost)",
            "0", tr.ccErrors ? CheckStatus::Warn : CheckStatus::Pass,
            cpb.uncertainAus ? std::to_string(cpb.uncertainAus) + " AU(s) in the window not evaluated for CPB conformance" : "");
        add("Transport", "TS sync byte errors", std::to_string(tr.syncErrors), "0", tr.syncErrors ? CheckStatus::Warn : CheckStatus::Pass);
        std::snprintf(b, sizeof b, "DF %.1f ms : MLR %.1f  (max DF %.1f ms, max MLR %.1f)", tr.df, tr.mlr, tr.dfMax, tr.mlrMax);
        add("Transport", "Media Delivery Index (RFC 4445)", b, "MLR 0", tr.mlrMax > 0 ? CheckStatus::Warn : CheckStatus::Info,
            "DF = receive buffer (ms) needed to absorb delivery jitter / bursts");
    } else if (m.live) {
        add("Transport", "Corrupt / lost packets", std::to_string(m.corruptPackets), "0",
            m.corruptPackets ? CheckStatus::Warn : CheckStatus::Pass,
            cpb.uncertainAus ? std::to_string(cpb.uncertainAus) + " AU(s) in the window not evaluated for CPB conformance" : "");
    }
    if (m.live) {
        add("Transport", "Discontinuities / reconnects",
            std::to_string(m.discontinuities) + " / " + std::to_string(m.reconnects), "0",
            (m.discontinuities || m.reconnects) ? CheckStatus::Warn : CheckStatus::Pass);
    }

    // ---- bitrate
    double hrdRate = cpb.bitRate;
    add("Bitrate", "Average bitrate", formatBitrate(st.avgBitrate, 3), hrdRate > 0 ? "<= " + formatBitrate(hrdRate, 3) : "-",
        hrdRate > 0 && st.avgBitrate > hrdRate * 1.01 ? CheckStatus::Warn : CheckStatus::Pass);
    if (L.valid) {
        double maxBr = L.maxBr * L.nalFactorRatio;
        add("Bitrate", "Peak 1 s bitrate vs level MaxBR", formatBitrate(st.peakBitrate1s, 3), "<= " + formatBitrate(maxBr, 3),
            st.peakBitrate1s <= maxBr ? CheckStatus::Pass : CheckStatus::Warn,
            "Informative: the normative check is the CPB model above.");
    }
    add("Bitrate", "Rate control mode", st.rcMode, cpb.cbr ? "CBR (cbr_flag=1)" : "-",
        (cpb.cbr && st.rcMode != "CBR" && st.rcMode != "CBR-like") ? CheckStatus::Warn : CheckStatus::Info, st.rcExplanation);
    return out;
}

} // namespace cpb
