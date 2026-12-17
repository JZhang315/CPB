// Demux (FFmpeg libavformat) -> Annex-B -> NAL -> access units -> StreamModel
// Supports files and real-time network sources (RTP / UDP / RTSP / SRT) with a rolling
// retention window, reception timestamps, discontinuity handling and automatic reconnect.
#pragma once

#include "CodecParser.h"
#include "StreamModel.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <string>

namespace cpb {

struct SourceOptions {
    std::string url;                          // file path, rtp://, udp://, rtsp://, srt://, *.sdp
    std::map<std::string, std::string> avOptions; // passed to avformat_open_input
    double maxDurationSec = 0;                // 0 = unlimited (live: until stopped)
    int maxAccessUnits = 0;                   // 0 = unlimited
    int networkTimeoutSec = 5;                // input considered lost if no data for N seconds
    double liveWindowSec = 300;               // live sources: keep the last N seconds of AUs (0 = all)
    bool reconnect = true;                    // live sources: reopen the input after loss / timeout
    bool decode = true;                       // decode pictures with libavcodec (verification, previews, stats)
    int decodeThreads = 0;                    // 0 = automatic
};

class AnalysisSession {
public:
    AnalysisSession();
    ~AnalysisSession();

    // Blocking. Returns false on error (see snapshot().error).
    bool run(const SourceOptions& opt);
    void requestStop() { m_stop = true; }
    bool stopRequested() const { return m_stop; }

    StreamModel snapshot() const;
    size_t auCount() const;
    int64_t auSerial() const; // total AUs received (monotonic, also for live windows)
    uint64_t bytesRead() const { return m_bytes; }
    // Progress of a file analysis (lock free, for progress dialogs): file read position / size in bytes
    // (-1 = unknown) and media time analysed / total duration in seconds (0 = unknown).
    struct Progress {
        int64_t filePos = -1, fileSize = -1;
        double mediaPos = 0, mediaDuration = 0;
        int64_t accessUnits = 0;
        bool finishing = false; // input read completely, decoder flush / final analysis running
    };
    Progress progress() const {
        Progress p;
        p.filePos = m_filePos;
        p.fileSize = m_fileSize;
        p.mediaPos = m_mediaPos;
        p.mediaDuration = m_mediaDuration;
        p.accessUnits = m_auCount;
        p.finishing = m_finishing;
        return p;
    }
    double wallSeconds() const;

    // Creates a temporary SDP file for a raw RTP stream (payload type with dynamic mapping).
    static std::string makeSdp(const std::string& address, int port, int payloadType, Codec codec);
    static std::string ffmpegVersion();
    static bool isNetworkUrl(const std::string& url);

    // used by the FFmpeg interrupt callback
    void onIdle(double idleSec);

private:
    enum class ReadResult { Eof, Lost, Stopped, OpenFailed };
    ReadResult readInput(const SourceOptions& opt, bool network, std::string& err);
    void finalizeAu(AccessUnit& au);

    mutable std::mutex m_mutex;
    StreamModel m_model;
    std::atomic<bool> m_stop{false};
    std::atomic<uint64_t> m_bytes{0};
    std::atomic<int64_t> m_filePos{-1}, m_fileSize{-1}, m_auCount{0};
    std::atomic<double> m_mediaPos{0}, m_mediaDuration{0};
    std::atomic<bool> m_finishing{false};
    double m_firstDtsSec = -1;
    std::unique_ptr<CodecParser> m_parser;
    std::chrono::steady_clock::time_point m_start = std::chrono::steady_clock::now();
    bool m_pendingDiscontinuity = false;
    bool m_stallReported = false;
    double m_lastCorruptEventWall = -10;
    uint64_t m_corruptSinceEvent = 0;
};

} // namespace cpb
