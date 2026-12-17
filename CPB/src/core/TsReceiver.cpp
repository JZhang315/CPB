#include "TsReceiver.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socklen_t = int;
#define CPB_CLOSESOCK closesocket
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#define CPB_CLOSESOCK ::close
#endif

extern "C" {
#include <libavutil/error.h>
}

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace cpb {

namespace {

#ifdef _WIN32
void netInit() {
    static std::once_flag once;
    std::call_once(once, []() {
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
    });
}
#else
void netInit() {}
#endif

} // namespace

bool TsReceiver::handles(const std::string& u) {
    return u.rfind("rtp://", 0) == 0 || u.rfind("udp://", 0) == 0;
}

TsReceiver::TsReceiver(ModelAccess access, std::function<double()> wall, std::atomic<bool>& stop,
                       std::function<void(double)> onIdle)
    : m_access(std::move(access)), m_wall(std::move(wall)), m_stop(stop), m_onIdle(std::move(onIdle)) {
    std::fill(std::begin(m_cc), std::end(m_cc), -1);
    m_dgram.resize(65536);
}

TsReceiver::~TsReceiver() { close(); }

void TsReceiver::close() {
    if (m_sock >= 0) {
        CPB_CLOSESOCK(static_cast<decltype(socket(0, 0, 0))>(m_sock));
        m_sock = -1;
    }
}

bool TsReceiver::open(const std::string& url, const std::map<std::string, std::string>& options, std::string& err) {
    netInit();
    // parse scheme://[@]host:port[?query]
    std::string rest = url.substr(url.find("://") + 3);
    std::string query;
    if (auto q = rest.find('?'); q != std::string::npos) {
        query = rest.substr(q + 1);
        rest = rest.substr(0, q);
    }
    if (!rest.empty() && rest[0] == '@') rest = rest.substr(1);
    auto colon = rest.rfind(':');
    if (colon == std::string::npos) {
        err = "missing port in " + url;
        return false;
    }
    std::string host = rest.substr(0, colon);
    int port = std::atoi(rest.substr(colon + 1).c_str());
    std::string localaddr;
    for (size_t p = 0; p < query.size();) {
        size_t amp = query.find('&', p);
        std::string kv = query.substr(p, amp == std::string::npos ? std::string::npos : amp - p);
        if (kv.rfind("localaddr=", 0) == 0) localaddr = kv.substr(10);
        if (amp == std::string::npos) break;
        p = amp + 1;
    }
    if (auto it = options.find("localaddr"); it != options.end()) localaddr = it->second;

    in_addr group{};
    group.s_addr = htonl(INADDR_ANY);
    if (!host.empty() && host != "0.0.0.0") {
        addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) {
            err = "cannot resolve " + host + " (IPv4 only)";
            return false;
        }
        group = reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr;
        freeaddrinfo(res);
    }
    const bool multicast = (ntohl(group.s_addr) >> 28) == 0xE;

    auto s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#ifdef _WIN32
    if (s == INVALID_SOCKET) {
#else
    if (s < 0) {
#endif
        err = "socket() failed";
        return false;
    }
    m_sock = intptr_t(s);
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof one);
    int rcvbuf = 8 * 1024 * 1024;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvbuf), sizeof rcvbuf);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(uint16_t(port));
    // multicast: bind the wildcard address (portable); unicast: bind the given local address
    addr.sin_addr.s_addr = multicast ? htonl(INADDR_ANY) : group.s_addr;
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        err = "cannot bind UDP port " + std::to_string(port) + " (in use or not a local address)";
        close();
        return false;
    }
    if (multicast) {
        ip_mreq mreq{};
        mreq.imr_multiaddr = group;
        mreq.imr_interface.s_addr = htonl(INADDR_ANY);
        if (!localaddr.empty()) inet_pton(AF_INET, localaddr.c_str(), &mreq.imr_interface);
        if (setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, reinterpret_cast<const char*>(&mreq), sizeof mreq) != 0) {
            err = "cannot join multicast group " + host;
            close();
            return false;
        }
    }
    m_lastData = m_wall();
    m_access([&](StreamModel& m) {
        m.transport.active = true;
        m.transport.multicast = multicast;
        m.addEvent(0, -1, "Listening on " + (host.empty() ? std::string("0.0.0.0") : host) + ":" + std::to_string(port) +
                              (multicast ? " (multicast joined)" : "") + " for MPEG-TS over RTP / UDP");
    });
    return true;
}

bool TsReceiver::receiveDatagram(int timeoutMs) {
    auto s = static_cast<decltype(socket(0, 0, 0))>(m_sock);
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(s, &rf);
    timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    int r = select(int(s) + 1, &rf, nullptr, nullptr, &tv);
    if (r <= 0) return false;
    auto n = recv(s, reinterpret_cast<char*>(m_dgram.data()), int(m_dgram.size()), 0);
    if (n <= 0) return false;
    double wall = m_wall();
    m_lastData = wall;
    processDatagram(m_dgram.data(), size_t(n), wall);
    return true;
}

int TsReceiver::readPacket(void* opaque, uint8_t* buf, int size) {
    return static_cast<TsReceiver*>(opaque)->read(buf, size);
}

int TsReceiver::read(uint8_t* buf, int size) {
    while (m_pendingPos >= m_pending.size()) {
        if (m_stop) return AVERROR_EXIT;
        m_pending.clear();
        m_pendingPos = 0;
        if (!receiveDatagram(100)) {
            double idle = m_wall() - m_lastData;
            if (idle > 2.0) m_onIdle(idle); // UDP is connectionless: keep waiting, report the stall
        }
    }
    int n = int(std::min<size_t>(size_t(size), m_pending.size() - m_pendingPos));
    std::memcpy(buf, m_pending.data() + m_pendingPos, size_t(n));
    m_pendingPos += size_t(n);
    return n;
}

void TsReceiver::processDatagram(const uint8_t* d, size_t n, double wall) {
    m_access([&](StreamModel& m) {
        TransportStats& t = m.transport;
        t.datagrams++;
        t.bytes += n;
        size_t off = 0;
        // RTP (version 2) vs. raw UDP MPEG-TS (starts with the 0x47 sync byte)
        if (n >= 12 && (d[0] >> 6) == 2 && d[0] != 0x47) {
            t.rtp = true;
            const int cc = d[0] & 0x0F;
            const bool ext = (d[0] & 0x10) != 0;
            const bool pad = (d[0] & 0x20) != 0;
            const int pt = d[1] & 0x7F;
            const uint16_t seq = uint16_t((d[2] << 8) | d[3]);
            const uint32_t ts = (uint32_t(d[4]) << 24) | (uint32_t(d[5]) << 16) | (uint32_t(d[6]) << 8) | d[7];
            const uint32_t ssrc = (uint32_t(d[8]) << 24) | (uint32_t(d[9]) << 16) | (uint32_t(d[10]) << 8) | d[11];
            off = 12 + size_t(cc) * 4;
            if (ext && off + 4 <= n) off += 4 + size_t((d[off + 2] << 8) | d[off + 3]) * 4;
            size_t end = n;
            if (pad && n > 0) end -= std::min<size_t>(d[n - 1], n);
            if (off > end) return;
            if (pt != 33 && !m_warnedPayload) {
                m_warnedPayload = true;
                m.addEvent(1, -1, "RTP payload type " + std::to_string(pt) + " (expected 33 = MPEG-TS, RFC 2250)");
            }
            t.payloadType = pt;
            if (m_haveSeq && ssrc != m_ssrc) {
                t.ssrcChanges++;
                m.addEvent(1, -1, "RTP SSRC changed (sender restarted?) - sequence tracking reset");
                m_haveSeq = false;
                m_haveTransit = false;
            }
            m_ssrc = ssrc;
            t.ssrc = ssrc;
            if (!m_haveSeq) {
                m_haveSeq = true;
                m_maxSeq = seq;
            } else {
                int16_t delta = int16_t(seq - m_maxSeq);
                if (delta == 0) {
                    t.rtpDuplicates++;
                } else if (delta > 0) {
                    if (delta > 1) {
                        t.rtpLost += uint64_t(delta - 1);
                        m.addEvent(2, m.nextSerial, "RTP packet loss: " + std::to_string(delta - 1) +
                                                        " packet(s) missing before seq " + std::to_string(seq));
                    }
                    m_maxSeq = seq;
                } else {
                    t.rtpReordered++;
                    if (t.rtpLost > 0) t.rtpLost--; // a late packet was counted as lost
                }
            }
            // RFC 3550 interarrival jitter (90 kHz clock)
            double transit = wall * 90000.0 - double(ts);
            if (m_haveTransit) {
                double dd = std::abs(transit - m_transit);
                if (dd < 90000.0 * 10) m_jitter += (dd - m_jitter) / 16.0; // ignore timestamp jumps
            }
            m_transit = transit;
            m_haveTransit = true;
            t.rtpJitterMs = m_jitter / 90.0;
            processTs(d + off, end - off, wall, m);
        } else {
            processTs(d, n, wall, m);
        }
    });
}

void TsReceiver::processTs(const uint8_t* p, size_t n, double wall, StreamModel& m) {
    TransportStats& t = m.transport;
    if (n < 188 || p[0] != 0x47) {
        if (n) t.syncErrors++;
        return;
    }
    n -= n % 188;
    const int64_t base = m_appended;
    m_pending.insert(m_pending.end(), p, p + n);
    m_appended += int64_t(n);
    uint64_t lostHere = 0;
    for (size_t i = 0; i < n; i += 188) {
        const uint8_t* q = p + i;
        t.tsPackets++;
        if (q[0] != 0x47) {
            t.syncErrors++;
            continue;
        }
        const int pid = ((q[1] & 0x1F) << 8) | q[2];
        if (pid == 0x1FFF) continue;
        const bool pusi = (q[1] & 0x40) != 0;
        const int afc = (q[3] >> 4) & 3;
        const int cc = q[3] & 0x0F;
        const bool disc = (afc & 2) && q[4] > 0 && (q[5] & 0x80);
        if (afc & 1) {
            int last = m_cc[pid];
            if (last >= 0 && !disc && cc != last && cc != ((last + 1) & 15)) {
                int missing = (cc - last - 1) & 15;
                t.ccErrors++;
                t.tsLost += uint64_t(missing);
                lostHere += uint64_t(missing);
                m_ivLost += uint64_t(missing);
                auto it = m_curPes.find(pid);
                if (it != m_curPes.end()) {
                    auto pe = m_pes.find(it->second);
                    if (pe != m_pes.end()) pe->second.damaged = true;
                }
            }
            m_cc[pid] = cc;
            const int64_t offset = base + int64_t(i);
            if (pusi) {
                m_pes[offset] = PesArrival{wall, wall, false};
                m_curPes[pid] = offset;
            } else if (auto it = m_curPes.find(pid); it != m_curPes.end()) {
                auto pe = m_pes.find(it->second);
                if (pe != m_pes.end()) pe->second.end = wall;
            }
        }
    }
    if (lostHere) m.addEvent(2, m.nextSerial, "TS continuity error: ~" + std::to_string(lostHere) + " TS packet(s) lost");
    // bound the PES table (entries far behind the delivered position are no longer needed)
    while (m_pes.size() > 20000) m_pes.erase(m_pes.begin());

    // ---- MDI (RFC 4445): virtual buffer filled by arrivals, drained at the media rate
    if (m_ivStart < 0) {
        m_ivStart = m_ivLast = wall;
    }
    if (m_prevRate > 0) m_vb -= m_prevRate / 8.0 * (wall - m_ivLast);
    m_vb += double(n);
    m_vbMin = std::min(m_vbMin, m_vb - double(n));
    m_vbMax = std::max(m_vbMax, m_vb);
    m_ivBytes += double(n);
    m_ivLast = wall;
    if (wall - m_ivStart >= 1.0) {
        double dur = wall - m_ivStart;
        double rate = m_ivBytes * 8.0 / dur;
        TransportSample s;
        s.wall = wall;
        s.bitrate = rate;
        s.df = m_prevRate > 0 ? (m_vbMax - m_vbMin) * 8.0 / m_prevRate * 1000.0 : 0;
        s.mlr = double(m_ivLost) / dur;
        s.rtpJitterMs = t.rtpJitterMs;
        t.df = s.df;
        t.mlr = s.mlr;
        t.dfMax = std::max(t.dfMax, s.df);
        t.mlrMax = std::max(t.mlrMax, s.mlr);
        t.history.push_back(s);
        double keep = m.windowSec > 0 ? m.windowSec : 3600;
        while (!t.history.empty() && t.history.front().wall < wall - keep) t.history.pop_front();
        m_prevRate = rate;
        m_ivStart = wall;
        m_ivBytes = 0;
        m_ivLost = 0;
        m_vb = m_vbMin = m_vbMax = 0;
    }
}

bool TsReceiver::pesArrival(int64_t pos, PesArrival& out) {
    auto it = m_pes.find(pos);
    if (it == m_pes.end()) return false;
    out = it->second;
    // entries well before this position belong to PES already delivered
    m_pes.erase(m_pes.begin(), m_pes.lower_bound(pos - 8 * 1024 * 1024));
    return true;
}

} // namespace cpb
