// MPEG-TS over RTP (RFC 2250, payload type 33) / raw UDP receiver.
//
// Receives datagrams on a socket, analyses the RTP header (sequence loss, reordering, SSRC, RFC 3550
// jitter) and every TS packet (sync byte, continuity counter per PID), computes the RFC 4445 Media
// Delivery Index, records when each PES started / finished arriving, and hands the TS byte stream to
// FFmpeg's MPEG-TS demuxer through a custom AVIOContext read callback.
#pragma once

#include "StreamModel.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace cpb {

class TsReceiver {
public:
    struct PesArrival {
        double start = 0; // wall time of the datagram carrying the PES header
        double end = 0;   // wall time of the datagram carrying the last TS packet of the PES
        bool damaged = false;
    };
    // run 'fn' on the shared model under the session lock
    using ModelAccess = std::function<void(const std::function<void(StreamModel&)>&)>;

    TsReceiver(ModelAccess access, std::function<double()> wall, std::atomic<bool>& stop,
               std::function<void(double)> onIdle);
    ~TsReceiver();

    // url: rtp://[@]host:port[?localaddr=IP]  or  udp://[@]host:port
    bool open(const std::string& url, const std::map<std::string, std::string>& options, std::string& err);
    void close();

    // AVIOContext read callback
    static int readPacket(void* opaque, uint8_t* buf, int size);

    // Arrival of the PES whose header TS packet is at byte offset 'pos' (AVPacket::pos).
    bool pesArrival(int64_t pos, PesArrival& out);

    static bool handles(const std::string& url); // rtp:// or udp:// (not SDP / RTSP)

private:
    int read(uint8_t* buf, int size);
    bool receiveDatagram(int timeoutMs);
    void processDatagram(const uint8_t* d, size_t n, double wall);
    void processTs(const uint8_t* ts, size_t n, double wall, StreamModel& m);

    ModelAccess m_access;
    std::function<double()> m_wall;
    std::atomic<bool>& m_stop;
    std::function<void(double)> m_onIdle;

    intptr_t m_sock = -1;
    std::vector<uint8_t> m_dgram;
    std::vector<uint8_t> m_pending; // TS bytes not yet delivered to the demuxer
    size_t m_pendingPos = 0;
    int64_t m_appended = 0;         // total TS bytes appended (stream offset of m_pending end)
    double m_lastData = 0;

    // RTP state
    bool m_haveSeq = false;
    uint16_t m_maxSeq = 0;
    uint32_t m_ssrc = 0;
    bool m_haveTransit = false;
    double m_transit = 0;
    double m_jitter = 0; // 90 kHz units
    bool m_warnedPayload = false;

    // TS state
    int m_cc[8192];
    std::unordered_map<int, int64_t> m_curPes; // pid -> offset of the PES being received
    std::map<int64_t, PesArrival> m_pes;

    // MDI (RFC 4445) per 1 s interval
    double m_ivStart = -1, m_ivLast = 0;
    double m_vb = 0, m_vbMin = 0, m_vbMax = 0;
    double m_ivBytes = 0, m_prevRate = 0;
    uint64_t m_ivLost = 0;
};

} // namespace cpb
