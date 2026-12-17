#include "Session.h"
#include "MediaInfo.h"
#include "TsReceiver.h"
#include "PictureDecoder.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/error.h>
#include <libavutil/log.h>
}

#include <algorithm>
#include <utility>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>

namespace cpb {

namespace {

using Clock = std::chrono::steady_clock;

struct InterruptCtx {
    AnalysisSession* session = nullptr;
    std::atomic<bool>* stop = nullptr;
    Clock::time_point lastActivity = Clock::now();
    int timeoutSec = 10;
    bool network = false;
};

int interruptCb(void* opaque) {
    auto* c = static_cast<InterruptCtx*>(opaque);
    if (c->stop && c->stop->load()) return 1;
    if (!c->network) return 0;
    double idle = std::chrono::duration<double>(Clock::now() - c->lastActivity).count();
    if (idle > 2.0 && c->session) c->session->onIdle(idle);
    return (c->timeoutSec > 0 && idle > c->timeoutSec) ? 1 : 0;
}

std::string avErr(int e) {
    char buf[AV_ERROR_MAX_STRING_SIZE] = {0};
    av_strerror(e, buf, sizeof buf);
    return buf;
}

bool endsWithI(const std::string& s, const std::string& suf) {
    if (s.size() < suf.size()) return false;
    for (size_t i = 0; i < suf.size(); ++i)
        if (std::tolower((unsigned char)s[s.size() - suf.size() + i]) != std::tolower((unsigned char)suf[i])) return false;
    return true;
}

std::string fmt2(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.2f", v);
    return b;
}

} // namespace

AnalysisSession::AnalysisSession() {
    static std::once_flag once;
    std::call_once(once, []() { av_log_set_level(AV_LOG_FATAL); }); // problems are reported as analyzer events
}
AnalysisSession::~AnalysisSession() = default;

bool AnalysisSession::isNetworkUrl(const std::string& u) {
    auto starts = [&](const char* p) { return u.rfind(p, 0) == 0; };
    return starts("rtp://") || starts("udp://") || starts("rtsp://") || starts("rtsps://") || starts("srt://") ||
           starts("tcp://") || starts("http://") || starts("https://") || starts("rist://") || endsWithI(u, ".sdp");
}

std::string AnalysisSession::ffmpegVersion() {
    return std::string("libavformat ") + AV_STRINGIFY(LIBAVFORMAT_VERSION_MAJOR) "." AV_STRINGIFY(LIBAVFORMAT_VERSION_MINOR) +
           " (" + av_version_info() + ")";
}

std::string AnalysisSession::makeSdp(const std::string& address, int port, int pt, Codec codec) {
    const char* enc = codec == Codec::H265 ? "H265" : (codec == Codec::H266 ? "H266" : "H264");
    std::string sdp = "v=0\r\no=- 0 0 IN IP4 127.0.0.1\r\ns=CPB Analyzer\r\nc=IN IP4 " + address +
                      "\r\nt=0 0\r\nm=video " + std::to_string(port) + " RTP/AVP " + std::to_string(pt) +
                      "\r\na=rtpmap:" + std::to_string(pt) + " " + enc + "/90000\r\n";
    if (codec == Codec::H264) sdp += "a=fmtp:" + std::to_string(pt) + " packetization-mode=1\r\n";
    auto path = std::filesystem::temp_directory_path() /
                ("cpbanalyzer_" + std::to_string(port) + "_" + std::to_string(pt) + ".sdp");
    std::ofstream f(path, std::ios::binary);
    f << sdp;
    return path.string();
}

double AnalysisSession::wallSeconds() const {
    return std::chrono::duration<double>(Clock::now() - m_start).count();
}

// Containers without decode timestamps (e.g. Matroska with B-frames) give PTS in DTS
// position. Rebuild a monotonic DTS sequence from the sorted PTS values.
static void fixupTimestamps(StreamModel& m) {
    const auto& ca = std::as_const(m.aus); // read without un-sharing the snapshot's chunks
    const size_t n = ca.size();
    if (n < 2 || m.live) return; // live timelines are kept monotonic while receiving
    bool bad = false;
    for (size_t i = 1; i < n && !bad; ++i)
        if (ca[i].dtsSec <= ca[i - 1].dtsSec) bad = true;
    if (!bad) return;
    std::vector<double> pts(n);
    for (size_t i = 0; i < n; ++i) pts[i] = ca[i].ptsSec;
    std::sort(pts.begin(), pts.end());
    double shift = 0;
    for (size_t i = 0; i < n; ++i) shift = std::max(shift, pts[i] - ca[i].ptsSec);
    for (size_t i = 0; i < n; ++i) {
        m.aus[i].dtsSec = pts[i] - shift;
        m.aus[i].dtsInterpolated = true;
    }
    m.timestampsRebuilt = true;
}

StreamModel AnalysisSession::snapshot() const {
    StreamModel copy;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        copy = m_model;
    }
    copy.wallNow = wallSeconds();
    fixupTimestamps(copy);
    return copy;
}

size_t AnalysisSession::auCount() const {
    std::lock_guard<std::mutex> lk(m_mutex);
    return m_model.aus.size();
}

int64_t AnalysisSession::auSerial() const {
    std::lock_guard<std::mutex> lk(m_mutex);
    return m_model.nextSerial;
}

void AnalysisSession::onIdle(double idleSec) {
    if (m_stallReported) return;
    m_stallReported = true;
    std::lock_guard<std::mutex> lk(m_mutex);
    m_model.wallNow = wallSeconds();
    m_model.addEvent(1, -1, "No data received for " + fmt2(idleSec) + " s (stream stalled)");
}

void AnalysisSession::finalizeAu(AccessUnit& au) {
    if (au.numVcl == 0 && au.sizeBytes == 0) return;
    StreamModel& m = m_model;
    double fd = m.frameDuration();
    au.index = int(m.nextSerial);
    if (au.dts == kNoTs) au.dts = au.pts;
    double raw;
    if (au.dts == kNoTs) {
        au.dtsInterpolated = true;
        raw = m.aus.empty() ? 0.0 : std::as_const(m.aus).back().dtsSec + fd - m.dtsOffset;
    } else {
        raw = double(au.dts) * m.timeBase;
    }
    au.dtsSec = raw + m.dtsOffset;
    double ptsRaw = au.pts != kNoTs ? double(au.pts) * m.timeBase : raw;
    au.ptsSec = ptsRaw + m.dtsOffset;

    if (!m.aus.empty()) {
        const double prev = std::as_const(m.aus).back().dtsSec;
        const double delta = au.dtsSec - prev;
        if (m.live) {
            // live: keep a continuous, monotonic timeline; jumps start a new simulation segment
            if (m_pendingDiscontinuity || delta < -0.5 || delta > std::max(2.0, 30 * fd)) {
                au.discontinuity = true;
                m.discontinuities++;
                m.addEvent(1, au.index, (m_pendingDiscontinuity ? std::string("Stream re-opened") : "Timestamp discontinuity") +
                                            " (DTS jump " + fmt2(delta) + " s) - CPB model restarted at next buffering period");
                m.dtsOffset += (prev + fd) - au.dtsSec;
                au.ptsSec += (prev + fd) - au.dtsSec;
                au.dtsSec = prev + fd;
            } else if (delta <= 0) {
                au.dtsSec = prev + 1e-6; // keep strictly increasing
            }
        } else if (au.dtsSec <= prev - 10.0) {
            au.dtsSec = prev + fd; // file: large backward jump
            au.dtsInterpolated = true;
        }
    }
    m_pendingDiscontinuity = false;
    if (au.spsId >= 0 && m.sps.count(au.spsId)) {
        if (au.irap || m.activeSpsId < 0) m.activeSpsId = au.spsId;
    }
    m.totalBytes += au.sizeBytes;
    m.totalFillerBytes += au.fillerBytes;
    m.nextSerial++;
    if (m_firstDtsSec < 0) m_firstDtsSec = au.dtsSec;
    m_mediaPos = au.dtsSec - m_firstDtsSec;
    m_auCount = m.nextSerial;
    m.aus.push_back(std::move(au));

    // rolling retention window for live sources
    if (m.live && m.windowSec > 0) {
        const auto& ca = std::as_const(m.aus);
        while (ca.size() > 2 && ca.back().dtsSec - ca.front().dtsSec > m.windowSec) m.aus.pop_front();
        const int firstKept = ca.front().index;
        while (!m.seis.empty() && std::as_const(m.seis).front().auIndex < firstKept) m.seis.pop_front();
    }
}

bool AnalysisSession::run(const SourceOptions& opt) {
    m_stop = false;
    m_bytes = 0;
    m_filePos = -1;
    m_fileSize = -1;
    m_auCount = 0;
    m_mediaPos = 0;
    m_mediaDuration = 0;
    m_finishing = false;
    m_firstDtsSec = -1;
    m_start = Clock::now();
    m_pendingDiscontinuity = false;
    const bool network = isNetworkUrl(opt.url);
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_model = StreamModel();
        m_model.source = opt.url;
        m_model.live = network;
        m_model.windowSec = network ? opt.liveWindowSec : 0;
    }
    avformat_network_init();

    bool firstAttempt = true;
    while (!m_stop) {
        std::string err;
        ReadResult r = readInput(opt, network, err);
        if (m_stop || r == ReadResult::Stopped) break;
        bool canRetry = network && opt.reconnect;
        if (!canRetry) {
            std::lock_guard<std::mutex> lk(m_mutex);
            if (!err.empty()) m_model.error = (m_model.aus.empty() ? "" : "Stopped: ") + err;
            break;
        }
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            m_model.wallNow = wallSeconds();
            m_model.reconnects++;
            m_model.addEvent(r == ReadResult::OpenFailed && firstAttempt ? 1 : 2, -1,
                             (r == ReadResult::Eof ? std::string("End of stream") : "Input lost: " + err) +
                                 " - reconnecting in 2 s");
        }
        firstAttempt = false;
        m_pendingDiscontinuity = true;
        for (int i = 0; i < 20 && !m_stop; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    std::lock_guard<std::mutex> lk(m_mutex);
    m_model.wallNow = wallSeconds();
    if (network) m_model.addEvent(0, -1, m_stop ? "Analysis stopped by user" : "Analysis finished");
    m_model.finished = true;
    return m_model.error.empty() || !m_model.aus.empty();
}

AnalysisSession::ReadResult AnalysisSession::readInput(const SourceOptions& opt, bool network, std::string& err) {
    InterruptCtx ictx;
    ictx.session = this;
    ictx.stop = &m_stop;
    ictx.timeoutSec = std::max(opt.networkTimeoutSec, 2);
    ictx.network = network;
    m_stallReported = false;

    AVFormatContext* fmt = avformat_alloc_context();
    fmt->interrupt_callback.callback = interruptCb;
    fmt->interrupt_callback.opaque = &ictx;

    AVDictionary* dict = nullptr;
    if (endsWithI(opt.url, ".sdp"))
        av_dict_set(&dict, "protocol_whitelist", "file,udp,rtp,crypto,data,tcp,rtsp,tls", 0);
    if (network) {
        av_dict_set(&dict, "fifo_size", "65536", AV_DICT_DONT_OVERWRITE); // x188 bytes ring (~12 MB)
        av_dict_set(&dict, "overrun_nonfatal", "1", AV_DICT_DONT_OVERWRITE);
        av_dict_set(&dict, "buffer_size", "16777216", AV_DICT_DONT_OVERWRITE);
        av_dict_set(&dict, "reorder_queue_size", "500", AV_DICT_DONT_OVERWRITE);
    }
    for (const auto& kv : opt.avOptions) av_dict_set(&dict, kv.first.c_str(), kv.second.c_str(), 0);

    // MPEG-TS over RTP (RFC 2250) / UDP: own receiver (RTP + TS analysis, exact arrival times)
    // feeding FFmpeg's MPEG-TS demuxer through a custom AVIOContext.
    auto optIt = opt.avOptions.find("cpb_receiver");
    const bool useRx = TsReceiver::handles(opt.url) && !(optIt != opt.avOptions.end() && optIt->second == "ffmpeg");
    std::unique_ptr<TsReceiver> rx;
    AVIOContext* avio = nullptr;
    auto freeAvio = [&]() {
        if (avio) {
            av_freep(&avio->buffer);
            avio_context_free(&avio);
        }
    };
    int ret;
    if (useRx) {
        av_dict_set(&dict, "cpb_receiver", nullptr, 0);
        rx = std::make_unique<TsReceiver>(
            [this](const std::function<void(StreamModel&)>& fn) {
                std::lock_guard<std::mutex> lk(m_mutex);
                m_model.wallNow = wallSeconds();
                fn(m_model);
            },
            [this]() { return wallSeconds(); }, m_stop, [this](double idle) { onIdle(idle); });
        if (!rx->open(opt.url, opt.avOptions, err)) {
            av_dict_free(&dict);
            avformat_free_context(fmt);
            return ReadResult::OpenFailed;
        }
        const int bufSize = 188 * 348;
        auto* buf = static_cast<unsigned char*>(av_malloc(size_t(bufSize)));
        avio = avio_alloc_context(buf, bufSize, 0, rx.get(), &TsReceiver::readPacket, nullptr, nullptr);
        avio->seekable = 0;
        fmt->pb = avio;
        fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
        ret = avformat_open_input(&fmt, "", av_find_input_format("mpegts"), &dict);
    } else {
        ret = avformat_open_input(&fmt, opt.url.c_str(), nullptr, &dict);
    }
    av_dict_free(&dict);
    if (ret < 0) {
        freeAvio();
        err = "Cannot open '" + opt.url + "': " + avErr(ret);
        return m_stop ? ReadResult::Stopped : ReadResult::OpenFailed;
    }
    ictx.lastActivity = Clock::now();
    if (network) {
        fmt->probesize = 2 * 1024 * 1024;
        fmt->max_analyze_duration = 2 * AV_TIME_BASE; // start analysing quickly
    }
    ret = avformat_find_stream_info(fmt, nullptr);
    const double probeEnd = wallSeconds(); // packets read while probing are returned in a burst after this
    if (ret < 0) {
        avformat_close_input(&fmt);
        freeAvio();
        err = network ? "Waiting for stream - no decodable data (" + avErr(ret) + ")" : "Cannot read stream info: " + avErr(ret);
        return m_stop ? ReadResult::Stopped : ReadResult::OpenFailed;
    }
    int vs = -1;
    Codec codec = Codec::Unknown;
    for (unsigned i = 0; i < fmt->nb_streams; ++i) {
        AVCodecID id = fmt->streams[i]->codecpar->codec_id;
        Codec c = id == AV_CODEC_ID_H264 ? Codec::H264
                  : id == AV_CODEC_ID_HEVC ? Codec::H265
                  : id == AV_CODEC_ID_VVC ? Codec::H266
                  : Codec::Unknown;
        if (c != Codec::Unknown) {
            vs = int(i);
            codec = c;
            break;
        }
    }
    if (vs < 0) {
        avformat_close_input(&fmt);
        freeAvio();
        err = "No H.264 / H.265 / H.266 video stream found.";
        return ReadResult::OpenFailed;
    }
    AVStream* st = fmt->streams[vs];
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        StreamModel& m = m_model;
        if (!m_parser || m.codec != codec) {
            if (m.codec != Codec::Unknown && m.codec != codec)
                m.addEvent(2, -1, std::string("Codec changed to ") + codecName(codec));
            m_parser = CodecParser::create(codec);
            m.codec = codec;
        }
        m.container = fmt->iformat ? fmt->iformat->long_name ? fmt->iformat->long_name : fmt->iformat->name : "";
        m.timeBase = av_q2d(st->time_base);
        AVRational fr = st->avg_frame_rate.num ? st->avg_frame_rate : st->r_frame_rate;
        m.avgFrameRate = fr.num && fr.den ? av_q2d(fr) : 0;
        m.wallNow = wallSeconds();
        long long fsize = -1;
        if (!network && fmt->pb && !(fmt->flags & AVFMT_FLAG_CUSTOM_IO)) fsize = (long long)avio_size(fmt->pb);
        m_fileSize = fsize > 0 ? int64_t(fsize) : -1;
        m_mediaDuration = !network && fmt->duration > 0 ? double(fmt->duration) / AV_TIME_BASE : 0.0;
        const int rev = m.media.revision + 1;
        m.media = buildMediaInfo(fmt, vs, opt.url, fsize, network);
        m.media.revision = rev;
        if (network)
            m.addEvent(0, -1, std::string("Receiving ") + codecName(codec) + " via " + m.container);
    }

    // bitstream filter to Annex-B (no-op for Annex-B input such as TS / RTP / raw)
    const char* bsfName = codec == Codec::H264 ? "h264_mp4toannexb"
                          : codec == Codec::H265 ? "hevc_mp4toannexb"
                                                 : "vvc_mp4toannexb";
    AVBSFContext* bsf = nullptr;
    if (const AVBitStreamFilter* f = av_bsf_get_by_name(bsfName)) {
        if (av_bsf_alloc(f, &bsf) == 0) {
            avcodec_parameters_copy(bsf->par_in, st->codecpar);
            bsf->time_base_in = st->time_base;
            if (av_bsf_init(bsf) < 0) av_bsf_free(&bsf);
        }
    }

    AccessUnit cur;
    bool curOpen = false;
    bool curHasVcl = false;
    double wall = 0;
    // arrival of the packet being processed (exact per-PES times when the own receiver is used)
    double pktRecvStart = 0, pktRecvEnd = 0;
    bool pktExact = false, pktDamaged = false;

    // ---- picture decoding (libavcodec): AU byte streams are queued under the lock and decoded outside it
    std::unique_ptr<PictureDecoder> decoder;
    if (opt.decode) {
        decoder = std::make_unique<PictureDecoder>();
        std::string name, derr;
        bool okDec = decoder->open(codec, opt.decodeThreads, name, derr);
        std::lock_guard<std::mutex> lk(m_mutex);
        DecoderInfo& di = m_model.decoder;
        di.enabled = true;
        di.available = okDec;
        di.name = name;
        di.error = derr;
        di.threads = okDec ? decoder->threads() : 0;
        if (!okDec) {
            m_model.addEvent(1, -1, "Picture decoding unavailable: " + derr);
            decoder.reset();
        }
    }
    struct QueuedAu { int64_t serial; bool irap; char type; double pts; std::vector<uint8_t> bytes; };
    std::vector<QueuedAu> decodeQueue;
    std::vector<uint8_t> curBytes;
    auto finishAu = [&]() { // caller holds m_mutex
        const int64_t before = m_model.nextSerial;
        finalizeAu(cur);
        if (decoder && m_model.nextSerial > before) {
            const AccessUnit& a = std::as_const(m_model.aus).back();
            decodeQueue.push_back({a.index, a.irap, a.picType, a.ptsSec, std::move(curBytes)});
        }
        curBytes.clear();
    };
    auto applyDecode = [&](PictureDecoder::Output& o) {
        std::lock_guard<std::mutex> lk(m_mutex);
        StreamModel& m = m_model;
        DecoderInfo& di = m.decoder;
        const int64_t base = m.aus.empty() ? 0 : std::as_const(m.aus).front().index;
        for (const auto& r : o.results) {
            int64_t pos = r.serial - base;
            if (pos < 0 || pos >= int64_t(m.aus.size())) continue;
            AccessUnit& a = m.aus[size_t(pos)];
            if (r.ms >= 0) a.decodeMs = r.ms;
            if (r.status == 2 || (r.status != 0 && a.decodeStatus != 2)) a.decodeStatus = r.status;
            if (r.haveStats) {
                a.yMin = r.yMin;
                a.yMax = r.yMax;
                a.yAvg = r.yAvg;
            }
            if (r.status == 2) m.addEvent(2, r.serial, "Decode error in AU #" + std::to_string(r.serial));
        }
        di.framesOut += o.frames;
        di.decodeErrors += o.errors;
        di.skipped += o.skipped;
        di.totalMs += o.ms;
        di.maxMs = std::max(di.maxMs, o.maxMs);
        if (!o.pixFmt.empty()) {
            if (!di.pixFmt.empty() && di.pixFmt != o.pixFmt)
                m.addEvent(1, -1, "Decoder output format changed: " + di.pixFmt + " -> " + o.pixFmt);
            di.pixFmt = o.pixFmt;
            di.bitDepth = o.bitDepth;
            di.chromaFormat = o.chromaFormat;
            di.width = o.width;
            di.height = o.height;
            di.fullRange = o.fullRange;
        }
        if (o.latest) di.latest = o.latest;
        for (auto& k : o.keyframes) di.keyframes.push_back(k);
        while (di.keyframes.size() > 60) di.keyframes.pop_front();
        // filmstrip of every picture (display order) under a pixel budget
        constexpr size_t kThumbBudget = size_t(256) << 20;
        constexpr size_t kLivePictures = 1800; // live: rolling window of entries
        auto strip = [](const PicturePreview& p) {
            auto c = std::make_shared<PicturePreview>();
            c->serial = p.serial;
            c->corrupt = p.corrupt;
            c->picType = p.picType;
            c->ptsSec = p.ptsSec;
            c->codedWidth = p.codedWidth;
            c->codedHeight = p.codedHeight;
            c->bitDepth = p.bitDepth;
            c->pixFmt = p.pixFmt;
            c->fullRange = p.fullRange;
            c->yMin = p.yMin;
            c->yMax = p.yMax;
            c->yAvg = p.yAvg;
            return c;
        };
        for (auto& p : o.pictures) {
            const uint64_t ord = di.picturesDropped + di.pictures.size();
            di.pictures.push_back(strip(*p)); // metadata; pixels go to the shared store
            if (p->picType == 'I' || ord % uint64_t(di.thumbStride) == 0) di.thumbs->put(p);
        }
        if (m.live && di.pictures.size() > kLivePictures + 256) {
            const size_t n = di.pictures.size() - kLivePictures;
            for (size_t i = 0; i < n; ++i) di.thumbs->erase(di.pictures[i]->serial);
            di.pictures.erase(di.pictures.begin(), di.pictures.begin() + ptrdiff_t(n));
            di.picturesDropped += n;
        }
        while (di.thumbs->bytes() > kThumbBudget && di.thumbStride < (1 << 12)) {
            di.thumbStride *= 2; // keep every I picture and every stride-th other picture
            for (size_t i = 0; i < di.pictures.size(); ++i) {
                const auto& p = di.pictures[i];
                if (p->picType != 'I' && (di.picturesDropped + i) % uint64_t(di.thumbStride) != 0) di.thumbs->erase(p->serial);
            }
        }
    };
    auto runDecodeQueue = [&]() {
        if (!decoder || decodeQueue.empty()) return;
        PictureDecoder::Output o;
        for (auto& q : decodeQueue) decoder->decode(q.bytes, q.serial, q.irap, q.type, q.pts, wallSeconds(), o);
        decodeQueue.clear();
        applyDecode(o);
    };

    auto processPacket = [&](AVPacket* p) {
        {
        std::lock_guard<std::mutex> lk(m_mutex);
        StreamModel& m = m_model;
        m.wallNow = wall;
        std::vector<NalView> nals = splitAnnexB(p->data, size_t(p->size));
        bool tsUsed = false;
        for (const NalView& n : nals) {
            if (curOpen && m_parser->startsNewAu(n, curHasVcl)) {
                finishAu();
                cur = AccessUnit();
                curOpen = false;
                curHasVcl = false;
            }
            if (!curOpen) {
                cur.index = int(m.nextSerial);
                cur.recvStart = pktRecvStart;
                curOpen = true;
            }
            if (!tsUsed && cur.dts == kNoTs && cur.pts == kNoTs) {
                cur.pts = p->pts == AV_NOPTS_VALUE ? kNoTs : p->pts;
                cur.dts = p->dts == AV_NOPTS_VALUE ? kNoTs : p->dts;
                tsUsed = true;
            }
            cur.recvEnd = std::max(cur.recvEnd, pktRecvEnd);
            if (pktExact) {
                if (pktDamaged) cur.damaged = true;
            } else if (network && wall - probeEnd < 0.05) {
                cur.recvBuffered = true; // reception time hidden by demuxer probing
            }
            if (p->flags & AV_PKT_FLAG_CORRUPT) cur.damaged = true;
            cur.sizeBytes += n.size + n.startCodeLen;
            if (decoder) {
                static const uint8_t sc[4] = {0, 0, 0, 1};
                curBytes.insert(curBytes.end(), sc, sc + 4);
                curBytes.insert(curBytes.end(), n.data, n.data + n.size);
            }
            m_parser->parseNal(n, cur, m);
            if (m_parser->isVcl(n)) curHasVcl = true;
        }
        }
        runDecodeQueue(); // outside the model lock
    };

    // Out-of-band parameter sets (MP4/MKV extradata / SDP sprop-*). They must be known before the
    // first buffering period SEI, which the Annex-B filter may place ahead of the re-inserted SPS.
    {
        const AVCodecParameters* par = bsf ? bsf->par_out : st->codecpar;
        if (par->extradata && par->extradata_size > 4) {
            std::lock_guard<std::mutex> lk(m_mutex);
            auto counts = m_model.nalTypeCounts;
            AccessUnit tmp;
            tmp.index = int(m_model.nextSerial);
            for (const NalView& n : splitAnnexB(par->extradata, size_t(par->extradata_size)))
                m_parser->parseNal(n, tmp, m_model);
            m_model.nalTypeCounts = counts;
        }
    }

    AVPacket* pkt = av_packet_alloc();
    AVPacket* out = av_packet_alloc();
    double firstDts = -1;
    ReadResult result = ReadResult::Eof;
    while (!m_stop) {
        ret = av_read_frame(fmt, pkt);
        if (!network && fmt->pb) m_filePos = int64_t(avio_tell(fmt->pb));
        if (ret == AVERROR(EAGAIN)) continue;
        if (ret < 0) {
            if (m_stop) {
                result = ReadResult::Stopped;
            } else if (ret != AVERROR_EOF) {
                result = ReadResult::Lost;
                if (network && Clock::now() - ictx.lastActivity > std::chrono::seconds(ictx.timeoutSec))
                    err = "no data for " + std::to_string(ictx.timeoutSec) + " s (timeout)";
                else
                    err = avErr(ret);
            }
            break;
        }
        ictx.lastActivity = Clock::now();
        wall = wallSeconds();
        if (m_stallReported) {
            m_stallReported = false;
            std::lock_guard<std::mutex> lk(m_mutex);
            m_model.wallNow = wall;
            m_model.addEvent(0, m_model.nextSerial, "Data flow resumed");
        }
        if (pkt->stream_index != vs) {
            av_packet_unref(pkt);
            continue;
        }
        pktRecvStart = pktRecvEnd = wall;
        pktExact = pktDamaged = false;
        if (rx && pkt->pos >= 0) {
            TsReceiver::PesArrival pa;
            if (rx->pesArrival(pkt->pos, pa)) {
                pktRecvStart = pa.start;
                pktRecvEnd = pa.end;
                pktDamaged = pa.damaged;
                pktExact = true;
            }
        }
        m_bytes += uint64_t(pkt->size);
        if (pkt->flags & AV_PKT_FLAG_CORRUPT) {
            std::lock_guard<std::mutex> lk(m_mutex);
            m_model.corruptPackets++;
            m_corruptSinceEvent++;
            if (!rx && wall - m_lastCorruptEventWall > 1.0) { // own receiver reports RTP / CC loss itself
                m_model.wallNow = wall;
                m_model.addEvent(2, m_model.nextSerial,
                                 "Corrupt / incomplete packet(s) from demuxer (packet loss or continuity error): " +
                                     std::to_string(m_corruptSinceEvent));
                m_lastCorruptEventWall = wall;
                m_corruptSinceEvent = 0;
            }
        }
        if (pkt->dts != AV_NOPTS_VALUE && opt.maxDurationSec > 0) {
            double d = pkt->dts * av_q2d(st->time_base);
            if (firstDts < 0) firstDts = d;
            if (d - firstDts > opt.maxDurationSec ||
                (network && wall > opt.maxDurationSec + 5)) {
                av_packet_unref(pkt);
                result = ReadResult::Stopped;
                m_stop = true;
                break;
            }
        }
        if (bsf) {
            if (av_bsf_send_packet(bsf, pkt) == 0) {
                while (av_bsf_receive_packet(bsf, out) == 0) {
                    processPacket(out);
                    av_packet_unref(out);
                }
            } else {
                av_packet_unref(pkt);
            }
        } else {
            processPacket(pkt);
            av_packet_unref(pkt);
        }
        if (opt.maxAccessUnits > 0 && auSerial() >= opt.maxAccessUnits) {
            result = ReadResult::Stopped;
            m_stop = true;
            break;
        }
    }
    if (bsf) {
        av_bsf_send_packet(bsf, nullptr);
        while (av_bsf_receive_packet(bsf, out) == 0) {
            processPacket(out);
            av_packet_unref(out);
        }
    }
    m_finishing = true;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        // a partial AU at input loss is dropped; at EOF / stop it is complete
        if (curOpen && curHasVcl && result != ReadResult::Lost) finishAu();
    }
    runDecodeQueue();
    if (decoder) {
        PictureDecoder::Output o;
        decoder->flush(wallSeconds(), o);
        applyDecode(o);
    }
    av_packet_free(&pkt);
    av_packet_free(&out);
    av_bsf_free(&bsf);
    avformat_close_input(&fmt);
    freeAvio();
    return result;
}

} // namespace cpb
