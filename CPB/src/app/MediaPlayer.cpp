#include "MediaPlayer.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/pixdesc.h>
#include <libavutil/time.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>

static double nowSec() { return av_gettime_relative() / 1e6; }

MediaPlayer::MediaPlayer(QObject* parent) : QObject(parent) {}

MediaPlayer::~MediaPlayer() { close(); }

bool MediaPlayer::open(const QString& path, QString& err) {
    close();
    QByteArray p = path.toUtf8();
    if (avformat_open_input(&m_fmt, p.constData(), nullptr, nullptr) < 0) {
        err = "cannot open " + path;
        return false;
    }
    avformat_find_stream_info(m_fmt, nullptr);
    m_stream = av_find_best_stream(m_fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (m_stream < 0) {
        err = "no video stream";
        avformat_close_input(&m_fmt);
        return false;
    }
    AVStream* st = m_fmt->streams[m_stream];
    const AVCodec* codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec) {
        err = "no decoder for this codec in the FFmpeg build";
        avformat_close_input(&m_fmt);
        return false;
    }
    m_dec = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(m_dec, st->codecpar);
    m_dec->thread_count = 0;
    m_dec->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    if (avcodec_open2(m_dec, codec, nullptr) < 0) {
        err = "cannot open decoder";
        avcodec_free_context(&m_dec);
        avformat_close_input(&m_fmt);
        return false;
    }
    m_tb = av_q2d(st->time_base);
    m_start = st->start_time != AV_NOPTS_VALUE ? st->start_time * m_tb : 0;
    m_duration = st->duration != AV_NOPTS_VALUE ? st->duration * m_tb
                 : m_fmt->duration > 0 ? double(m_fmt->duration) / AV_TIME_BASE : 0;
    AVRational fr = st->avg_frame_rate.num ? st->avg_frame_rate : st->r_frame_rate;
    m_frameDur = fr.num && fr.den ? 1.0 / av_q2d(fr) : 0.04;
    m_pkt = av_packet_alloc();
    m_frame = av_frame_alloc();
    m_quit = false;
    m_playing = false;
    m_seekTo = -1;
    m_step = 1;       // show the first picture (decoded from the beginning, no seek)
    m_needKey = true;
    m_havePkt = false;
    m_eofSent = false;
    m_thread = std::thread([this]() { run(); });
    return true;
}

void MediaPlayer::close() {
    if (m_thread.joinable()) {
        {
            std::lock_guard<std::mutex> lk(m_mx);
            m_quit = true;
        }
        m_cv.notify_all();
        m_thread.join();
    }
    if (m_sws) {
        sws_freeContext(m_sws);
        m_sws = nullptr;
    }
    av_frame_free(&m_frame);
    av_packet_free(&m_pkt);
    avcodec_free_context(&m_dec);
    if (m_fmt) avformat_close_input(&m_fmt);
    m_playing = false;
}

void MediaPlayer::play() {
    {
        std::lock_guard<std::mutex> lk(m_mx);
        m_playing = true;
    }
    m_cv.notify_all();
    emit stateChanged(true);
}

void MediaPlayer::pause() {
    if (qEnvironmentVariableIsSet("CPB_PLAYER_DEBUG")) fprintf(stderr, "  CMD pause\n");
    {
        std::lock_guard<std::mutex> lk(m_mx);
        m_playing = false;
    }
    m_cv.notify_all();
    emit stateChanged(false);
}

void MediaPlayer::togglePlay() { m_playing ? pause() : play(); }

void MediaPlayer::seek(double t, double keyHint) {
    if (qEnvironmentVariableIsSet("CPB_PLAYER_DEBUG")) fprintf(stderr, "  CMD seek %.3f\n", t);
    {
        std::lock_guard<std::mutex> lk(m_mx);
        m_seekTo = std::max(t, m_start);
        m_seekHint = keyHint;
        m_step = 0;
    }
    m_cv.notify_all();
}

void MediaPlayer::step(int n) {
    if (m_playing) pause();
    {
        std::lock_guard<std::mutex> lk(m_mx);
        if (n < 0) {
            m_seekTo = std::max(m_start, m_curPts + n * m_frameDur);
            m_seekHint = -1;
        }
        else m_step += n;
    }
    m_cv.notify_all();
}

void MediaPlayer::setSpeed(double s) {
    std::lock_guard<std::mutex> lk(m_mx);
    m_speed = s > 0 ? s : 1.0; // the run loop re-bases its clock when the speed changes
}

void MediaPlayer::setLoop(bool l) {
    std::lock_guard<std::mutex> lk(m_mx);
    m_loop = l;
}

static bool isKeyFrame(const AVFrame* f) {
#ifdef AV_FRAME_FLAG_KEY
    return (f->flags & AV_FRAME_FLAG_KEY) != 0 || f->pict_type == AV_PICTURE_TYPE_I;
#else
    return f->key_frame || f->pict_type == AV_PICTURE_TYPE_I;
#endif
}

bool MediaPlayer::decodeNext(double& pts) {
    for (;;) {
        int r = avcodec_receive_frame(m_dec, m_frame);
        if (r == 0) {
            // after a seek, pictures before the first key picture reference missing data: drop them
            if (m_needKey && !isKeyFrame(m_frame)) {
                av_frame_unref(m_frame);
                continue;
            }
            m_needKey = false;
            int64_t ts = m_frame->best_effort_timestamp != AV_NOPTS_VALUE ? m_frame->best_effort_timestamp : m_frame->pts;
            pts = ts != AV_NOPTS_VALUE ? ts * m_tb : m_curPts + m_frameDur;
            return true;
        }
        if (r == AVERROR_EOF || m_eofSent) return false;
        // decoder needs input: read the next video packet (kept if the decoder refuses it)
        if (!m_havePkt) {
            for (;;) {
                if (av_read_frame(m_fmt, m_pkt) < 0) {
                    avcodec_send_packet(m_dec, nullptr);
                    m_eofSent = true;
                    break;
                }
                if (m_pkt->stream_index == m_stream) {
                    m_havePkt = true;
                    break;
                }
                av_packet_unref(m_pkt);
            }
        }
        if (m_havePkt) {
            int sr = avcodec_send_packet(m_dec, m_pkt);
            if (sr != AVERROR(EAGAIN)) {
                av_packet_unref(m_pkt);
                m_havePkt = false;
            }
        }
    }
}

bool MediaPlayer::seekInternal(double target, double hint) {
    static const bool dbg = qEnvironmentVariableIsSet("CPB_PLAYER_DEBUG");
    const double t0 = nowSec();
    // MPEG-TS / raw streams seek approximately: start before the target, decode from a key picture
    // and retry further back if the first key picture is already past the target. With a key-picture
    // hint from the analysis the first attempt starts right before that picture.
    std::vector<double> back;
    if (hint >= 0 && hint <= target) back.push_back(target - hint + 0.3);
    for (double b : {0.0, 1.0, 3.0, 8.0}) back.push_back(b);
    for (double b : back) {
        double from = std::max(m_start, target - b);
        // at the very beginning a byte seek to 0 is exact (timestamp seeks in TS may land past the first IDR)
        if (from <= m_start + 1e-6 || av_seek_frame(m_fmt, m_stream, int64_t(from / m_tb), AVSEEK_FLAG_BACKWARD) < 0) {
            if (av_seek_frame(m_fmt, -1, 0, AVSEEK_FLAG_BYTE | AVSEEK_FLAG_BACKWARD) < 0)
                av_seek_frame(m_fmt, m_stream, int64_t(m_start / m_tb), AVSEEK_FLAG_BACKWARD | AVSEEK_FLAG_ANY);
            from = m_start;
        }
        avcodec_flush_buffers(m_dec);
        if (m_havePkt) {
            av_packet_unref(m_pkt);
            m_havePkt = false;
        }
        m_eofSent = false;
        m_needKey = true;
        double pts = 0;
        if (!decodeNext(pts)) continue;
        if (pts > target + m_frameDur * 0.5 && from > m_start) { // key picture after the target
            av_frame_unref(m_frame);
            continue;
        }
        while (pts < target - m_frameDur * 0.5) {
            {
                std::lock_guard<std::mutex> lk(m_mx);
                if (m_quit) return false;
            }
            av_frame_unref(m_frame);
            double next = 0;
            if (!decodeNext(next)) return false;
            pts = next;
        }
        m_curPts = pts;
        if (dbg) fprintf(stderr, "  seek %.3f -> %.3f in %.0f ms (hint %.3f, back %.2f)\n", target, pts, (nowSec() - t0) * 1000, hint, b);
        emitFrame(pts);
        return true;
    }
    return false;
}

void MediaPlayer::emitFrame(double pts) {
    static const bool dbg = qEnvironmentVariableIsSet("CPB_PLAYER_DEBUG");
    if (dbg) fprintf(stderr, "  emit pts=%.3f pending=%d\n", pts, int(m_pendingFrames));
    if (m_pendingFrames > 2) { // UI is behind: drop this picture (timing continues)
        av_frame_unref(m_frame);
        return;
    }
    AVFrame* f = m_frame;
    // fit into the view (aspect ratio kept); never upscale beyond 2x
    const double sc = std::min({double(m_outW) / f->width, double(m_outH) / f->height, 2.0});
    int w = std::max(16, int(f->width * sc));
    int h = std::max(16, int(f->height * sc));
    w &= ~1;
    h &= ~1;
    m_sws = sws_getCachedContext(m_sws, f->width, f->height, AVPixelFormat(f->format), w, h, AV_PIX_FMT_RGB24,
                                 SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!m_sws) {
        av_frame_unref(f);
        return;
    }
    int cs = f->colorspace == AVCOL_SPC_BT2020_NCL ? SWS_CS_BT2020
             : (f->colorspace == AVCOL_SPC_BT709 || (f->colorspace == AVCOL_SPC_UNSPECIFIED && f->height >= 720)) ? SWS_CS_ITU709
                                                                                                                  : SWS_CS_DEFAULT;
    sws_setColorspaceDetails(m_sws, sws_getCoefficients(cs), f->color_range == AVCOL_RANGE_JPEG,
                             sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16);
    QImage img(w, h, QImage::Format_RGB888);
    uint8_t* dst[4] = {img.bits(), nullptr, nullptr, nullptr};
    int stride[4] = {int(img.bytesPerLine()), 0, 0, 0};
    sws_scale(m_sws, f->data, f->linesize, 0, f->height, dst, stride);
    av_frame_unref(f);
    m_pendingFrames++;
    emit frameReady(img, pts);
}

bool MediaPlayer::waitUntil(double due) {
    static const bool dbg = qEnvironmentVariableIsSet("CPB_PLAYER_DEBUG");
    if (dbg) fprintf(stderr, "  wait %.1f ms\n", (due - nowSec()) * 1000);
    std::unique_lock<std::mutex> lk(m_mx);
    for (;;) {
        if (m_quit || m_seekTo >= 0 || !m_playing) return false;
        double left = due - nowSec();
        if (left <= 0) return true;
        m_cv.wait_for(lk, std::chrono::microseconds(int64_t(std::min(left, 0.05) * 1e6)));
    }
}

void MediaPlayer::run() {
    double clockWall = 0, clockPts = 0, lastSpeed = 1.0;
    bool clockValid = false;
    for (;;) {
        double seekTo, seekHint;
        int stepReq;
        bool playing;
        double speed;
        bool loop;
        {
            std::unique_lock<std::mutex> lk(m_mx);
            m_cv.wait(lk, [&] { return m_quit || m_playing || m_seekTo >= 0 || m_step > 0; });
            if (m_quit) return;
            seekTo = m_seekTo;
            seekHint = m_seekHint;
            m_seekTo = -1;
            m_seekHint = -1;
            stepReq = m_step;
            if (stepReq > 0) m_step--;
            playing = m_playing;
            speed = m_speed;
            loop = m_loop;
        }
        if (seekTo >= 0) {
            seekInternal(seekTo, seekHint);
            clockValid = false;
            continue;
        }
        double pts = 0;
        static const bool dbg = qEnvironmentVariableIsSet("CPB_PLAYER_DEBUG");
        double td = nowSec();
        bool okDec = decodeNext(pts);
        if (dbg) fprintf(stderr, "  decodeNext ok=%d pts=%.3f took %.1f ms playing=%d step=%d\n", okDec, pts, (nowSec() - td) * 1000, int(playing), stepReq);
        if (!okDec) {
            if (playing && loop) {
                seek(m_start);
                continue;
            }
            {
                std::lock_guard<std::mutex> lk(m_mx);
                m_playing = false;
                m_step = 0;
            }
            QMetaObject::invokeMethod(this, [this]() {
                emit stateChanged(false);
                emit reachedEnd();
            }, Qt::QueuedConnection);
            continue;
        }
        if (stepReq > 0 && !playing) {
            m_curPts = pts;
            emitFrame(pts);
            clockValid = false;
            continue;
        }
        if (speed != lastSpeed) {
            clockValid = false;
            lastSpeed = speed;
        }
        if (!clockValid || pts < clockPts) {
            clockWall = nowSec();
            clockPts = pts;
            clockValid = true;
        }
        double due = clockWall + (pts - clockPts) / speed;
        if (!waitUntil(due)) {
            // interrupted (pause / seek / quit): still show this picture so the position is exact
            m_curPts = pts;
            emitFrame(pts);
            clockValid = false;
            continue;
        }
        if (nowSec() - due > 0.5) { // far behind (slow decode / high speed): re-base the clock
            clockWall = nowSec();
            clockPts = pts;
        }
        m_curPts = pts;
        emitFrame(pts);
    }
}
