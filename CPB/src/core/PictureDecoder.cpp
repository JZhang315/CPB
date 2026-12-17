#include "PictureDecoder.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/intreadwrite.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <chrono>

namespace cpb {

PictureDecoder::PictureDecoder() = default;

PictureDecoder::~PictureDecoder() {
    if (m_sws) sws_freeContext(m_sws);
    if (m_swsThumb) sws_freeContext(m_swsThumb);
    av_frame_free(&m_frame);
    av_packet_free(&m_pkt);
    avcodec_free_context(&m_ctx);
}

int PictureDecoder::threads() const { return m_ctx ? m_ctx->thread_count : 0; }

bool PictureDecoder::open(Codec codec, int threads, std::string& name, std::string& err) {
    AVCodecID id = codec == Codec::H264 ? AV_CODEC_ID_H264 : codec == Codec::H265 ? AV_CODEC_ID_HEVC : AV_CODEC_ID_VVC;
    const AVCodec* dec = avcodec_find_decoder(id);
    if (!dec) {
        err = std::string("no libavcodec decoder for ") + codecName(codec) + " in this FFmpeg build";
        return false;
    }
    m_ctx = avcodec_alloc_context3(dec);
    m_ctx->thread_count = threads; // 0 = auto
    m_ctx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    if (avcodec_open2(m_ctx, dec, nullptr) < 0) {
        err = std::string("cannot open decoder ") + dec->name;
        avcodec_free_context(&m_ctx);
        return false;
    }
    m_pkt = av_packet_alloc();
    m_frame = av_frame_alloc();
    name = dec->long_name ? std::string(dec->name) + " (" + dec->long_name + ")" : dec->name;
    return true;
}

void PictureDecoder::decode(const std::vector<uint8_t>& au, int64_t serial, bool irap, char picType, double ptsSec,
                            double wallNow, Output& out) {
    if (!m_ctx) return;
    if (!m_seenIrap && !irap) {
        // a decoder cannot start before a random access point: not an error
        out.results.push_back({serial, 3, 0.f});
        out.skipped++;
        return;
    }
    m_seenIrap = true;
    m_meta.push_back({serial, picType, ptsSec});
    if (m_meta.size() > 512) m_meta.erase(m_meta.begin());
    auto t0 = std::chrono::steady_clock::now();
    av_packet_unref(m_pkt);
    m_pkt->data = const_cast<uint8_t*>(au.data());
    m_pkt->size = int(au.size());
    m_pkt->pts = serial; // carried through reordering to the output frame
    m_pkt->dts = serial;
    int r = avcodec_send_packet(m_ctx, m_pkt);
    m_pkt->data = nullptr;
    m_pkt->size = 0;
    AuResult self{serial, 0, 0.f};
    if (r < 0 && r != AVERROR(EAGAIN)) {
        self.status = 2;
        out.errors++;
    }
    receive(wallNow, out);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    self.ms = float(ms);
    out.ms += ms;
    out.maxMs = std::max(out.maxMs, ms);
    out.results.push_back(self);
}

void PictureDecoder::flush(double wallNow, Output& out) {
    if (!m_ctx) return;
    avcodec_send_packet(m_ctx, nullptr);
    receive(wallNow, out);
}

void PictureDecoder::receive(double wallNow, Output& out) {
    while (avcodec_receive_frame(m_ctx, m_frame) == 0) {
        AVFrame* f = m_frame;
        int64_t serial = f->pts != AV_NOPTS_VALUE ? f->pts : f->pkt_dts;
        AuResult r{serial, 1, -1.f};
        bool corrupt = f->decode_error_flags != 0;
#ifdef AV_FRAME_FLAG_CORRUPT
        corrupt = corrupt || (f->flags & AV_FRAME_FLAG_CORRUPT);
#endif
        if (corrupt) {
            r.status = 2;
            out.errors++;
        }
        out.frames++;
        Pending meta{serial, '?', 0};
        for (auto it = m_meta.begin(); it != m_meta.end(); ++it)
            if (it->serial == serial) {
                meta = *it;
                m_meta.erase(it);
                break;
            }
        // previews: latest picture at most 10x per second (live player view), all I pictures as thumbnails
        std::shared_ptr<PicturePreview> preview;
        if (wallNow - m_lastPreviewWall >= 0.1 || m_lastPreviewWall < 0) {
            preview = makePreview(f, 960, serial);
            m_lastPreviewWall = wallNow;
        }
        analyse(f, r, preview.get());
        if (preview) {
            preview->picType = meta.type;
            preview->ptsSec = meta.pts;
            out.latest = preview;
        }
        // filmstrip: a small thumbnail of every picture (the I pictures double as keyframe previews)
        auto thumb = makePreview(f, kThumbWidth, serial, true);
        thumb->picType = meta.type;
        thumb->ptsSec = meta.pts;
        thumb->yMin = r.yMin;
        thumb->yMax = r.yMax;
        thumb->yAvg = r.yAvg;
        thumb->corrupt = r.status == 2;
        out.pictures.push_back(thumb);
        if (meta.type == 'I') { // larger keyframe previews (live Picture viewer)
            auto key = makePreview(f, 240, serial);
            key->picType = meta.type;
            key->ptsSec = meta.pts;
            key->yMin = r.yMin;
            key->yMax = r.yMax;
            key->yAvg = r.yAvg;
            out.keyframes.push_back(key);
        }
        const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(AVPixelFormat(f->format));
        out.pixFmt = d ? d->name : "?";
        out.bitDepth = d ? d->comp[0].depth : 0;
        out.chromaFormat = !d ? -1 : d->nb_components < 3 ? 0 : (d->log2_chroma_w == 1 ? (d->log2_chroma_h == 1 ? 1 : 2) : 3);
        out.width = f->width;
        out.height = f->height;
        out.fullRange = f->color_range == AVCOL_RANGE_JPEG;
        out.results.push_back(r);
        av_frame_unref(f);
    }
}

// Luma statistics in native code values over every sample of the picture
// (exact min / max / legal-range checks for 10 / 12-bit content).
void PictureDecoder::analyse(AVFrame* f, AuResult& r, PicturePreview* pv) {
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(AVPixelFormat(f->format));
    if (!d || (d->flags & AV_PIX_FMT_FLAG_HWACCEL)) return;
    const AVComponentDescriptor& c = d->comp[0];
    const int depth = c.depth;
    const bool wide = depth > 8 || c.step > 1;
    const bool be = (d->flags & AV_PIX_FMT_FLAG_BE) != 0;
    const unsigned mask = (1u << depth) - 1;
    const int lo = 16 << (depth - 8), hi = 235 << (depth - 8);
    const int bins = 128;
    std::vector<uint32_t> hist(pv ? bins : 0, 0);
    unsigned mn = mask, mx = 0;
    uint64_t sum = 0, n = 0, below = 0, above = 0;
    const bool fast16 = c.step == 2 && c.shift == 0 && c.offset == 0 && !be && depth > 8; // yuv4xxp10le / 12le
    const bool fast8 = c.step == 1 && c.shift == 0 && depth == 8;
    for (int y = 0; y < f->height; ++y) {
        const uint8_t* row = f->data[c.plane] + ptrdiff_t(y) * f->linesize[c.plane] + c.offset;
        unsigned rmn = mn, rmx = mx;
        uint64_t rsum = 0, rb = 0, ra = 0;
        if (fast16) {
            const uint16_t* q = reinterpret_cast<const uint16_t*>(row);
            for (int x = 0; x < f->width; ++x) {
                const unsigned v = q[x] & mask;
                rmn = v < rmn ? v : rmn;
                rmx = v > rmx ? v : rmx;
                rsum += v;
                rb += int(v) < lo;
                ra += int(v) > hi;
            }
        } else if (fast8) {
            for (int x = 0; x < f->width; ++x) {
                const unsigned v = row[x];
                rmn = v < rmn ? v : rmn;
                rmx = v > rmx ? v : rmx;
                rsum += v;
                rb += int(v) < lo;
                ra += int(v) > hi;
            }
        } else {
            for (int x = 0; x < f->width; ++x) {
                const uint8_t* p = row + ptrdiff_t(x) * c.step;
                unsigned v = wide ? (be ? AV_RB16(p) : AV_RL16(p)) : p[0];
                v = (v >> c.shift) & mask;
                rmn = std::min(rmn, v);
                rmx = std::max(rmx, v);
                rsum += v;
                rb += int(v) < lo;
                ra += int(v) > hi;
            }
        }
        if (pv) { // histogram only for preview pictures
            for (int x = 0; x < f->width; ++x) {
                const uint8_t* p = row + ptrdiff_t(x) * c.step;
                unsigned v = wide ? (be ? AV_RB16(p) : AV_RL16(p)) : p[0];
                v = (v >> c.shift) & mask;
                hist[size_t(uint64_t(v) * bins >> depth)]++;
            }
        }
        mn = rmn;
        mx = rmx;
        sum += rsum;
        below += rb;
        above += ra;
        n += uint64_t(f->width);
    }
    if (!n) return;
    r.haveStats = true;
    r.yMin = uint16_t(mn);
    r.yMax = uint16_t(mx);
    r.yAvg = float(double(sum) / double(n));
    if (pv) {
        pv->yMin = int(mn);
        pv->yMax = int(mx);
        pv->yAvg = double(sum) / double(n);
        pv->belowLegal = double(below) / double(n);
        pv->aboveLegal = double(above) / double(n);
        pv->histogram = std::move(hist);
    }
}

std::shared_ptr<PicturePreview> PictureDecoder::makePreview(AVFrame* f, int maxWidth, int64_t serial, bool thumb) {
    auto pv = std::make_shared<PicturePreview>();
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(AVPixelFormat(f->format));
    pv->serial = serial;
    pv->codedWidth = f->width;
    pv->codedHeight = f->height;
    pv->bitDepth = d ? d->comp[0].depth : 8;
    pv->pixFmt = d ? d->name : "?";
    pv->fullRange = f->color_range == AVCOL_RANGE_JPEG;
    int w = std::min(maxWidth, f->width);
    int h = std::max(2, int(int64_t(f->height) * w / std::max(1, f->width)));
    w &= ~1;
    h &= ~1;
    SwsContext*& sws = thumb ? m_swsThumb : m_sws;
    // thumbnails: area averaging (large reduction factor, no aliasing, fast)
    sws = sws_getCachedContext(sws, f->width, f->height, AVPixelFormat(f->format), w, h, AV_PIX_FMT_RGB24,
                               thumb ? SWS_AREA : (SWS_BILINEAR | SWS_ACCURATE_RND), nullptr, nullptr, nullptr);
    if (!sws) return pv;
    // colour matrix / range of the stream (10-bit -> 8-bit RGB with dithering by swscale)
    int cs = f->colorspace == AVCOL_SPC_BT2020_NCL || f->colorspace == AVCOL_SPC_BT2020_CL ? SWS_CS_BT2020
             : f->colorspace == AVCOL_SPC_BT709 ? SWS_CS_ITU709
             : (f->colorspace == AVCOL_SPC_UNSPECIFIED && f->height >= 720) ? SWS_CS_ITU709
                                                                             : SWS_CS_DEFAULT;
    const int* coef = sws_getCoefficients(cs);
    sws_setColorspaceDetails(sws, coef, pv->fullRange ? 1 : 0, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16);
    pv->width = w;
    pv->height = h;
    pv->rgb.resize(size_t(w) * h * 3);
    uint8_t* dst[4] = {pv->rgb.data(), nullptr, nullptr, nullptr};
    int dstStride[4] = {w * 3, 0, 0, 0};
    sws_scale(sws, f->data, f->linesize, 0, f->height, dst, dstStride);
    return pv;
}

} // namespace cpb
