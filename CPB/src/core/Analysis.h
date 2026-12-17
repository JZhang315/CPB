// CPB (HRD) simulation, bitrate statistics and conformance checks.
#pragma once

#include "StreamModel.h"

#include <string>
#include <vector>

namespace cpb {

// ---------------------------------------------------------------- Level limits
struct LevelLimits {
    bool valid = false;
    std::string name;
    double maxLumaPs = 0;      // samples per picture (H.264: MaxFS*256)
    double maxLumaSr = 0;      // samples per second   (H.264: MaxMBPS*256)
    double maxBr = 0;          // bits/s, VCL, already multiplied by profile factor
    double maxCpb = 0;         // bits,   VCL, already multiplied by profile factor
    double nalFactorRatio = 1; // NAL limit = VCL limit * ratio
    double maxDpbMbs = 0;      // H.264 only
};

LevelLimits levelLimits(Codec c, const SpsInfo& sps);

// ---------------------------------------------------------------- CPB sim
enum class TimingSource { Auto, Sei, Dts };

struct CpbConfig {
    bool useNal = true;    // NAL or VCL HRD
    int schedSelIdx = 0;
    bool overrideParams = false; // use bitRate/cpbSize/cbr/initialDelay below
    double bitRate = 0;
    double cpbSize = 0;
    bool cbr = false;
    double initialDelay = -1;   // seconds, <0 = automatic
    TimingSource timing = TimingSource::Auto;
    bool measuredArrival = false; // live: CPB fed by the measured network reception times
};

struct AuTiming {
    bool valid = false;
    double tai = 0;   // initial arrival time
    double taf = 0;   // final arrival time
    double trn = 0;   // nominal removal time
    double tr = 0;    // effective removal time
    double fullBefore = 0; // bits in CPB just before removal
    double fullAfter = 0;  // bits in CPB just after removal
    bool underflow = false;
    bool overflow = false;
    bool uncertain = false; // data was lost since the last buffering period: verdict not evaluated
    double bits = 0;
};

struct CpbResult {
    bool valid = false;
    std::string paramSource;   // "SPS/VUI NAL HRD [0]" / "User override" / "Level limits"
    std::string timingSource;  // "Picture timing SEI" / "Container DTS"
    std::string initDelaySource;
    double bitRate = 0;
    double cpbSize = 0;
    bool cbr = false;
    bool lowDelay = false;
    double initialDelay = 0;   // s
    std::vector<AuTiming> au;
    int firstAu = 0;           // first simulated AU
    double maxFull = 0, minFull = 0, avgFull = 0;
    int maxIdx = -1, minIdx = -1;               // AU serials (AccessUnit::index)
    int underflows = 0, overflows = 0;
    int firstUnderflow = -1, firstOverflow = -1; // AU serials
    int uncertainAus = 0;                        // AUs not evaluated because of data loss
    // live: add to t_ai / t_af / t_r to get the session clock (seconds since reception started); the
    // rolling window is re-simulated from its start, so simulation time restarts with every snapshot
    double clockOffset = 0;
    std::vector<std::string> notes;
};

CpbResult simulateCpb(const StreamModel& m, const CpbConfig& cfg);

// ---------------------------------------------------------------- Bitrate statistics
struct BitrateStats {
    double durationSec = 0;
    double totalBits = 0;
    double avgBitrate = 0;
    double peakBitrate1s = 0;   // sliding 1 s window
    double minBitrate1s = 0;
    double stdDev1s = 0;        // of non-overlapping 1 s buckets
    double cv = 0;              // coefficient of variation
    double fillerRatio = 0;     // filler bits / total bits
    double avgFrameBits[3] = {0, 0, 0}; // I, P, B
    int frameCount[3] = {0, 0, 0};
    double maxFrameBits = 0;
    int maxFrameIdx = -1;
    std::vector<double> perSecond;     // bucketed bitrate
    std::vector<double> slidingBitrate; // per AU: bitrate of the 1s window ending at AU (-1 = window not filled)
    std::string rcMode;         // "CBR", "CBR-like", "VBR", "Capped VBR"
    std::string rcExplanation;
};

BitrateStats computeBitrateStats(const StreamModel& m, const CpbResult& cpb);

// ---------------------------------------------------------------- Live (real-time) statistics
struct LiveStats {
    bool live = false;
    double wallNow = 0;          // seconds since the session started
    double sinceLastData = 0;    // seconds since the last AU byte was received
    double recvBitrate = 0;      // received bitrate over the last wall-clock second
    double recvFps = 0;          // access units received in the last wall-clock second
    double jitterMs = 0;         // RFC 3550 style inter-arrival jitter (reception vs. DTS)
    double maxJitterMs = 0;      // max |transit deviation| in the window
    double cpbNow = 0;           // CPB fullness after the latest simulated removal
    double cpbNowFrac = 0;
    int64_t totalAus = 0;
    double windowSpan = 0;       // media seconds kept in the window
};

LiveStats computeLiveStats(const StreamModel& m, const CpbResult& cpb);

// ---------------------------------------------------------------- Conformance
enum class CheckStatus { Pass, Warn, Fail, Info };

struct ConformanceCheck {
    std::string category;
    std::string name;
    std::string value;
    std::string limit;
    CheckStatus status = CheckStatus::Info;
    std::string detail;
};

std::vector<ConformanceCheck> runConformance(const StreamModel& m, const CpbResult& cpb, const BitrateStats& st);

// Default parameters used when the stream carries no HRD.
void defaultHrdFromLevel(const StreamModel& m, double& bitRate, double& cpbSize);

} // namespace cpb
