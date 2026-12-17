#include "MediaInfo.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/pixdesc.h>
}

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <set>
#include <sstream>

namespace cpb {

namespace {

const char* nz(const char* s) { return s ? s : ""; }

std::string vfmt(const char* f, va_list ap) {
    char buf[512];
    std::vsnprintf(buf, sizeof buf, f, ap);
    return buf;
}

std::string fmtStr(const char* f, ...) {
    va_list ap;
    va_start(ap, f);
    std::string s = vfmt(f, ap);
    va_end(ap);
    return s;
}

std::string fmtDuration(double s) {
    if (!(s >= 0) || !std::isfinite(s)) return "-";
    int h = int(s / 3600);
    int m = int((s - h * 3600) / 60);
    double sec = s - h * 3600 - m * 60;
    if (h) return fmtStr("%d:%02d:%06.3f (%.3f s)", h, m, sec, s);
    return fmtStr("%d:%06.3f (%.3f s)", m, sec, s);
}

std::string fmtRate(double bps) {
    if (bps >= 1e6) return fmtStr("%.3f Mbps", bps / 1e6);
    if (bps >= 1e3) return fmtStr("%.1f kbps", bps / 1e3);
    return fmtStr("%.0f bps", bps);
}

std::string fmtSize(long long b) {
    if (b >= 1LL << 30) return fmtStr("%.2f GiB (%lld bytes)", double(b) / (1LL << 30), b);
    if (b >= 1LL << 20) return fmtStr("%.2f MiB (%lld bytes)", double(b) / (1LL << 20), b);
    if (b >= 1LL << 10) return fmtStr("%.1f KiB (%lld bytes)", double(b) / (1LL << 10), b);
    return fmtStr("%lld bytes", b);
}

std::string fmtRational(AVRational r) { return fmtStr("%d/%d", r.num, r.den); }

std::string fmtFps(AVRational r) {
    if (!r.num || !r.den) return "";
    double f = av_q2d(r);
    return r.den == 1 ? fmtStr("%.3f fps (%d)", f, r.num) : fmtStr("%.3f fps (%d/%d)", f, r.num, r.den);
}

std::string levelText(AVCodecID id, int level) {
    if (level <= 0) return "";
    switch (id) {
    case AV_CODEC_ID_H264:
        if (level == 9) return "1b";
        return fmtStr("%d.%d", level / 10, level % 10);
    case AV_CODEC_ID_HEVC: return fmtStr("%d.%d (general_level_idc %d)", level / 30, (level % 30) / 3, level);
    case AV_CODEC_ID_VVC: return fmtStr("%d.%d (general_level_idc %d)", level / 16, (level % 16) / 3, level);
    default: return fmtStr("%d", level);
    }
}

std::string chromaText(const AVPixFmtDescriptor* d) {
    if (!d) return "";
    if (d->nb_components < 3) return "4:0:0";
    if (d->flags & AV_PIX_FMT_FLAG_RGB) return "RGB";
    int w = d->log2_chroma_w, h = d->log2_chroma_h;
    if (w == 0 && h == 0) return "4:4:4";
    if (w == 1 && h == 0) return "4:2:2";
    if (w == 1 && h == 1) return "4:2:0";
    if (w == 2 && h == 0) return "4:1:1";
    return fmtStr("1/%d x 1/%d", 1 << w, 1 << h);
}

const char* fieldOrderText(AVFieldOrder f) {
    switch (f) {
    case AV_FIELD_PROGRESSIVE: return "progressive";
    case AV_FIELD_TT: return "interlaced, top field first";
    case AV_FIELD_BB: return "interlaced, bottom field first";
    case AV_FIELD_TB: return "interlaced, top coded first, bottom displayed first";
    case AV_FIELD_BT: return "interlaced, bottom coded first, top displayed first";
    default: return nullptr;
    }
}

std::string dispositionText(int d) {
    static const struct {
        int flag;
        const char* name;
    } names[] = {{AV_DISPOSITION_DEFAULT, "default"},         {AV_DISPOSITION_DUB, "dub"},
                 {AV_DISPOSITION_ORIGINAL, "original"},       {AV_DISPOSITION_COMMENT, "comment"},
                 {AV_DISPOSITION_LYRICS, "lyrics"},           {AV_DISPOSITION_KARAOKE, "karaoke"},
                 {AV_DISPOSITION_FORCED, "forced"},           {AV_DISPOSITION_HEARING_IMPAIRED, "hearing impaired"},
                 {AV_DISPOSITION_VISUAL_IMPAIRED, "visual impaired"}, {AV_DISPOSITION_CLEAN_EFFECTS, "clean effects"},
                 {AV_DISPOSITION_ATTACHED_PIC, "attached picture"},   {AV_DISPOSITION_CAPTIONS, "captions"},
                 {AV_DISPOSITION_DESCRIPTIONS, "descriptions"},       {AV_DISPOSITION_METADATA, "metadata"}};
    std::string s;
    for (const auto& n : names)
        if (d & n.flag) s += (s.empty() ? "" : ", ") + std::string(n.name);
    return s;
}

const char* kindOf(AVMediaType t) {
    switch (t) {
    case AVMEDIA_TYPE_VIDEO: return "Video";
    case AVMEDIA_TYPE_AUDIO: return "Audio";
    case AVMEDIA_TYPE_SUBTITLE: return "Subtitle";
    case AVMEDIA_TYPE_ATTACHMENT: return "Attachment";
    default: return "Data";
    }
}

struct Adder {
    std::vector<MediaField>& f;
    void operator()(const std::string& k, const std::string& v) const {
        if (!v.empty()) f.push_back({k, v});
    }
};

void addTags(std::vector<MediaField>& out, const AVDictionary* d, const std::set<std::string>& skip = {}) {
    const AVDictionaryEntry* e = nullptr;
    while ((e = av_dict_iterate(d, e))) {
        if (skip.count(e->key)) continue;
        out.push_back({e->key, e->value});
    }
}

void addSideData(const Adder& add, const AVCodecParameters* par) {
    for (int i = 0; i < par->nb_coded_side_data; ++i) {
        const AVPacketSideData& sd = par->coded_side_data[i];
        switch (sd.type) {
        case AV_PKT_DATA_DISPLAYMATRIX:
            if (sd.size >= 9 * sizeof(int32_t)) {
                double rot = av_display_rotation_get(reinterpret_cast<const int32_t*>(sd.data));
                if (std::isfinite(rot)) add("Rotation", fmtStr("%.0f deg", -rot));
            }
            break;
        case AV_PKT_DATA_MASTERING_DISPLAY_METADATA:
            if (sd.size >= sizeof(AVMasteringDisplayMetadata)) {
                auto* m = reinterpret_cast<const AVMasteringDisplayMetadata*>(sd.data);
                if (m->has_primaries)
                    add("Mastering display primaries",
                        fmtStr("R(%.4f,%.4f) G(%.4f,%.4f) B(%.4f,%.4f) WP(%.4f,%.4f)", av_q2d(m->display_primaries[0][0]),
                               av_q2d(m->display_primaries[0][1]), av_q2d(m->display_primaries[1][0]),
                               av_q2d(m->display_primaries[1][1]), av_q2d(m->display_primaries[2][0]),
                               av_q2d(m->display_primaries[2][1]), av_q2d(m->white_point[0]), av_q2d(m->white_point[1])));
                if (m->has_luminance)
                    add("Mastering display luminance",
                        fmtStr("min %.4f / max %.1f cd/m2", av_q2d(m->min_luminance), av_q2d(m->max_luminance)));
            }
            break;
        case AV_PKT_DATA_CONTENT_LIGHT_LEVEL:
            if (sd.size >= sizeof(AVContentLightMetadata)) {
                auto* c = reinterpret_cast<const AVContentLightMetadata*>(sd.data);
                add("Content light level", fmtStr("MaxCLL %u, MaxFALL %u cd/m2", c->MaxCLL, c->MaxFALL));
            }
            break;
        case AV_PKT_DATA_DOVI_CONF: add("Dolby Vision", "configuration record present"); break;
        case AV_PKT_DATA_STEREO3D: add("Stereo 3D", "present"); break;
        case AV_PKT_DATA_SPHERICAL: add("Spherical video", "present"); break;
        case AV_PKT_DATA_CPB_PROPERTIES:
            if (sd.size >= sizeof(AVCPBProperties)) {
                auto* c = reinterpret_cast<const AVCPBProperties*>(sd.data);
                std::string s;
                if (c->max_bitrate > 0) s += "max " + fmtRate(double(c->max_bitrate));
                if (c->avg_bitrate > 0) s += std::string(s.empty() ? "" : ", ") + "avg " + fmtRate(double(c->avg_bitrate));
                if (c->buffer_size > 0) s += std::string(s.empty() ? "" : ", ") + fmtStr("buffer %lld bits", (long long)c->buffer_size);
                add("Container CPB properties", s);
            }
            break;
        default: break;
        }
    }
}

} // namespace

MediaInfo buildMediaInfo(const AVFormatContext* fmt, int analysedStream, const std::string& source, long long fileSize,
                         bool live) {
    MediaInfo info;
    if (!fmt) return info;
    info.valid = true;

    // ---------------- general
    MediaSection g;
    g.kind = "General";
    g.title = "General";
    Adder ga{g.fields};
    ga("Source", source);
    if (fmt->iformat) {
        std::string f = fmt->iformat->long_name ? fmt->iformat->long_name : fmt->iformat->name;
        if (fmt->iformat->long_name && fmt->iformat->name) f += std::string(" (") + fmt->iformat->name + ")";
        ga("Format", f);
    }
    if (live) ga("Mode", "live / real-time");
    if (fileSize >= 0) ga("File size", fmtSize(fileSize));
    const double dur = fmt->duration > 0 ? double(fmt->duration) / AV_TIME_BASE : -1;
    if (dur > 0) ga("Duration", fmtDuration(dur));
    if (fmt->start_time != AV_NOPTS_VALUE) ga("Start time", fmtStr("%.6f s", double(fmt->start_time) / AV_TIME_BASE));
    if (fmt->bit_rate > 0) ga("Overall bit rate", fmtRate(double(fmt->bit_rate)));
    else if (fileSize > 0 && dur > 0) ga("Overall bit rate", fmtRate(double(fileSize) * 8 / dur));
    int counts[5] = {};
    for (unsigned i = 0; i < fmt->nb_streams; ++i) {
        switch (fmt->streams[i]->codecpar->codec_type) {
        case AVMEDIA_TYPE_VIDEO: ++counts[0]; break;
        case AVMEDIA_TYPE_AUDIO: ++counts[1]; break;
        case AVMEDIA_TYPE_SUBTITLE: ++counts[2]; break;
        default: ++counts[3]; break;
        }
    }
    ga("Streams", fmtStr("%u (video %d, audio %d, subtitle %d, data/other %d)", fmt->nb_streams, counts[0], counts[1],
                         counts[2], counts[3]));
    if (fmt->nb_programs) ga("Programs", fmtStr("%u", fmt->nb_programs));
    if (fmt->nb_chapters) ga("Chapters", fmtStr("%u", fmt->nb_chapters));
    addTags(g.tags, fmt->metadata);
    info.sections.push_back(std::move(g));

    // ---------------- programs (MPEG-TS services)
    for (unsigned p = 0; p < fmt->nb_programs; ++p) {
        const AVProgram* pr = fmt->programs[p];
        MediaSection s;
        s.kind = "Program";
        const AVDictionaryEntry* name = av_dict_get(pr->metadata, "service_name", nullptr, 0);
        s.title = fmtStr("Program %d", pr->program_num) + (name ? std::string(" - ") + name->value : "");
        Adder a{s.fields};
        a("Program number", fmtStr("%d", pr->program_num));
        if (pr->pmt_pid > 0) a("PMT PID", fmtStr("0x%04X (%d)", pr->pmt_pid, pr->pmt_pid));
        if (pr->pcr_pid > 0) a("PCR PID", fmtStr("0x%04X (%d)", pr->pcr_pid, pr->pcr_pid));
        std::string st;
        for (unsigned k = 0; k < pr->nb_stream_indexes; ++k) st += (k ? ", #" : "#") + std::to_string(pr->stream_index[k]);
        a("Streams", st);
        addTags(s.tags, pr->metadata);
        info.sections.push_back(std::move(s));
    }

    // ---------------- streams
    const bool isTs = fmt->iformat && std::string(fmt->iformat->name) == "mpegts";
    int perKind[5] = {};
    for (unsigned i = 0; i < fmt->nb_streams; ++i) {
        const AVStream* st = fmt->streams[i];
        const AVCodecParameters* par = st->codecpar;
        MediaSection s;
        s.kind = kindOf(par->codec_type);
        s.streamIndex = int(i);
        s.analysed = int(i) == analysedStream;
        const AVCodecDescriptor* cd = avcodec_descriptor_get(par->codec_id);
        std::string codec = cd ? (cd->long_name ? cd->long_name : cd->name) : "unknown";
        int& n = perKind[par->codec_type == AVMEDIA_TYPE_VIDEO     ? 0
                         : par->codec_type == AVMEDIA_TYPE_AUDIO   ? 1
                         : par->codec_type == AVMEDIA_TYPE_SUBTITLE ? 2
                                                                    : 3];
        s.title = fmtStr("%s #%d - ", s.kind.c_str(), n++) + codec;
        Adder a{s.fields};
        a("Stream index", fmtStr("%u", i));
        if (st->id) a(isTs ? "PID" : "ID", fmtStr("0x%04X (%d)", st->id, st->id));
        a("Codec", codec + (cd ? std::string(" (") + cd->name + ")" : ""));
        if (isTs && par->codec_tag && par->codec_tag < 0x100) {
            a("Stream type", fmtStr("0x%02X", par->codec_tag)); // PMT stream_type
        } else if (par->codec_tag) {
            char tag[AV_FOURCC_MAX_STRING_SIZE] = {};
            av_fourcc_make_string(tag, par->codec_tag);
            a("Codec tag", tag);
        }
        if (const char* prof = avcodec_profile_name(par->codec_id, par->profile)) a("Profile", prof);
        if (par->codec_type == AVMEDIA_TYPE_VIDEO) a("Level", levelText(par->codec_id, par->level));
        if (par->bit_rate > 0) a("Bit rate", fmtRate(double(par->bit_rate)));

        if (par->codec_type == AVMEDIA_TYPE_VIDEO) {
            if (par->width && par->height) a("Resolution", fmtStr("%d x %d", par->width, par->height));
            AVRational sar = st->sample_aspect_ratio.num ? st->sample_aspect_ratio : par->sample_aspect_ratio;
            if (sar.num && sar.den) {
                a("Sample aspect ratio", fmtRational(sar));
                AVRational dar;
                av_reduce(&dar.num, &dar.den, int64_t(par->width) * sar.num, int64_t(par->height) * sar.den, 1 << 20);
                a("Display aspect ratio", fmtStr("%d:%d (%.3f)", dar.num, dar.den, av_q2d(dar)));
            }
            const AVPixFmtDescriptor* pd = av_pix_fmt_desc_get(AVPixelFormat(par->format));
            if (pd) {
                a("Pixel format", pd->name);
                a("Bit depth", fmtStr("%d bit", pd->comp[0].depth));
                a("Chroma subsampling", chromaText(pd));
            } else if (par->bits_per_raw_sample > 0) {
                a("Bit depth", fmtStr("%d bit", par->bits_per_raw_sample));
            }
            if (par->color_range != AVCOL_RANGE_UNSPECIFIED)
                a("Color range", par->color_range == AVCOL_RANGE_JPEG ? "full (pc)" : "limited (tv)");
            if (par->color_primaries != AVCOL_PRI_UNSPECIFIED)
                a("Color primaries", nz(av_color_primaries_name(par->color_primaries)));
            if (par->color_trc != AVCOL_TRC_UNSPECIFIED) {
                std::string t = nz(av_color_transfer_name(par->color_trc));
                if (par->color_trc == AVCOL_TRC_SMPTE2084) t += " (PQ / HDR10)";
                if (par->color_trc == AVCOL_TRC_ARIB_STD_B67) t += " (HLG)";
                a("Transfer characteristics", t);
            }
            if (par->color_space != AVCOL_SPC_UNSPECIFIED) a("Matrix coefficients", nz(av_color_space_name(par->color_space)));
            if (par->chroma_location != AVCHROMA_LOC_UNSPECIFIED)
                a("Chroma location", nz(av_chroma_location_name(par->chroma_location)));
            if (const char* fo = fieldOrderText(par->field_order)) a("Scan type", fo);
            a("Average frame rate", fmtFps(st->avg_frame_rate));
            if (av_cmp_q(st->r_frame_rate, st->avg_frame_rate) != 0) a("Real base frame rate", fmtFps(st->r_frame_rate));
            if (par->video_delay > 0) a("Reorder delay", fmtStr("%d frame(s) (B-pictures)", par->video_delay));
            addSideData(a, par);
        } else if (par->codec_type == AVMEDIA_TYPE_AUDIO) {
            if (par->sample_rate) a("Sample rate", fmtStr("%d Hz", par->sample_rate));
            if (par->ch_layout.nb_channels) {
                char buf[128] = {};
                av_channel_layout_describe(&par->ch_layout, buf, sizeof buf);
                a("Channels", fmtStr("%d (%s)", par->ch_layout.nb_channels, buf));
            }
            if (const char* sf = av_get_sample_fmt_name(AVSampleFormat(par->format))) a("Sample format", sf);
            if (par->bits_per_raw_sample > 0) a("Bits per sample", fmtStr("%d", par->bits_per_raw_sample));
            else if (par->bits_per_coded_sample > 0) a("Bits per sample", fmtStr("%d", par->bits_per_coded_sample));
            if (par->frame_size > 0) a("Samples per frame", fmtStr("%d", par->frame_size));
            if (par->initial_padding > 0) a("Encoder delay", fmtStr("%d samples", par->initial_padding));
        } else if (par->codec_type == AVMEDIA_TYPE_SUBTITLE) {
            if (par->width && par->height) a("Size", fmtStr("%d x %d", par->width, par->height));
        }

        a("Time base", fmtRational(st->time_base));
        if (st->start_time != AV_NOPTS_VALUE) a("Start time", fmtStr("%.6f s", double(st->start_time) * av_q2d(st->time_base)));
        if (st->duration > 0 && st->duration != AV_NOPTS_VALUE)
            a("Duration", fmtDuration(double(st->duration) * av_q2d(st->time_base)));
        if (st->nb_frames > 0) a("Frame count", fmtStr("%lld", (long long)st->nb_frames));
        if (par->extradata_size > 0) a("Codec private data", fmtStr("%d bytes", par->extradata_size));
        a("Disposition", dispositionText(st->disposition));
        if (const AVDictionaryEntry* l = av_dict_get(st->metadata, "language", nullptr, 0)) a("Language", l->value);
        if (s.analysed) a("CPB analysis", "this stream");
        addTags(s.tags, st->metadata, {"language"});
        info.sections.push_back(std::move(s));
    }
    return info;
}

std::string MediaInfo::text() const {
    std::ostringstream o;
    for (const MediaSection& s : sections) {
        o << s.title << (s.analysed ? "  [analysed]" : "") << "\n";
        size_t w = 0;
        for (const auto& f : s.fields) w = std::max(w, f.key.size());
        for (const auto& f : s.tags) w = std::max(w, f.key.size());
        for (const auto& f : s.fields) o << "  " << f.key << std::string(w - f.key.size() + 2, ' ') << ": " << f.value << "\n";
        for (const auto& f : s.tags) o << "  " << f.key << std::string(w - f.key.size() + 2, ' ') << ": " << f.value << "\n";
        o << "\n";
    }
    return o.str();
}

} // namespace cpb
