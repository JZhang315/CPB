// cpbsend - test stream sender built on the FFmpeg libraries (libavformat), no ffmpeg executable.
// Remuxes the video stream of a file to MPEG-TS over RTP (RFC 2250, PT 33), MPEG-TS over UDP, or
// (with --es) an elementary RTP payload + SDP file, paced in real time from the packet DTS.
//
//   cpbsend <input> rtp://127.0.0.1:5004 [--loop N]                 MPEG-TS over RTP (default)
//   cpbsend <input> udp://127.0.0.1:1234?pkt_size=1316 [--loop N]   MPEG-TS over UDP
//   cpbsend <input> rtp://127.0.0.1:5004 --es [--sdp out.sdp] [--pt 96]
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavutil/time.h>
}

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static std::string err(int e) {
    char b[AV_ERROR_MAX_STRING_SIZE] = {0};
    av_strerror(e, b, sizeof b);
    return b;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: cpbsend <input> <rtp://host:port | udp://host:port> [--es [--sdp file] [--pt N]] [--loop N]\n");
        return 2;
    }
    std::string in = argv[1], out = argv[2], sdpPath;
    bool ts = true;      // MPEG-TS payload (RTP: RFC 2250 PT 33)
    int pt = 96, loops = 1;
    for (int i = 3; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--es") ts = false;
        else if (a == "--sdp" && i + 1 < argc) sdpPath = argv[++i];
        else if (a == "--pt" && i + 1 < argc) pt = std::atoi(argv[++i]);
        else if (a == "--loop" && i + 1 < argc) loops = std::atoi(argv[++i]);
    }
    avformat_network_init();
    av_log_set_level(AV_LOG_ERROR);

    for (int loop = 0; loop < loops; ++loop) {
        AVFormatContext* ic = nullptr;
        int r = avformat_open_input(&ic, in.c_str(), nullptr, nullptr);
        if (r < 0) { std::fprintf(stderr, "open %s: %s\n", in.c_str(), err(r).c_str()); return 1; }
        if ((r = avformat_find_stream_info(ic, nullptr)) < 0) { std::fprintf(stderr, "stream info: %s\n", err(r).c_str()); return 1; }
        int vs = av_find_best_stream(ic, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (vs < 0) { std::fprintf(stderr, "no video stream\n"); return 1; }
        AVStream* ist = ic->streams[vs];

        // MP4/MKV carry length-prefixed NAL units: convert to Annex-B for RTP / TS
        AVBSFContext* bsf = nullptr;
        const char* bsfName = ist->codecpar->codec_id == AV_CODEC_ID_H264 ? "h264_mp4toannexb"
                              : ist->codecpar->codec_id == AV_CODEC_ID_HEVC ? "hevc_mp4toannexb"
                              : ist->codecpar->codec_id == AV_CODEC_ID_VVC  ? "vvc_mp4toannexb" : nullptr;
        if (const AVBitStreamFilter* f = bsfName ? av_bsf_get_by_name(bsfName) : nullptr) {
            av_bsf_alloc(f, &bsf);
            avcodec_parameters_copy(bsf->par_in, ist->codecpar);
            bsf->time_base_in = ist->time_base;
            if (av_bsf_init(bsf) < 0) av_bsf_free(&bsf);
        }

        AVFormatContext* oc = nullptr;
        const bool rtp = out.rfind("rtp://", 0) == 0;
        r = avformat_alloc_output_context2(&oc, nullptr, ts ? (rtp ? "rtp_mpegts" : "mpegts") : "rtp", out.c_str());
        if (r < 0 || !oc) { std::fprintf(stderr, "output: %s\n", err(r).c_str()); return 1; }
        AVStream* os = avformat_new_stream(oc, nullptr);
        avcodec_parameters_copy(os->codecpar, bsf ? bsf->par_out : ist->codecpar);
        os->codecpar->codec_tag = 0;
        os->time_base = ist->time_base;
        AVDictionary* opts = nullptr;
        if (!ts) av_dict_set_int(&opts, "payload_type", pt, 0);
        if (!(oc->oformat->flags & AVFMT_NOFILE) && (r = avio_open(&oc->pb, out.c_str(), AVIO_FLAG_WRITE)) < 0) {
            std::fprintf(stderr, "avio_open %s: %s\n", out.c_str(), err(r).c_str());
            return 1;
        }
        if ((r = avformat_write_header(oc, &opts)) < 0) { std::fprintf(stderr, "write header: %s\n", err(r).c_str()); return 1; }
        av_dict_free(&opts);
        if (!ts && !sdpPath.empty() && loop == 0) {
            char sdp[16384];
            av_sdp_create(&oc, 1, sdp, sizeof sdp);
            if (FILE* f = std::fopen(sdpPath.c_str(), "w")) { std::fputs(sdp, f); std::fclose(f); }
        }

        AVPacket* pkt = av_packet_alloc();
        AVPacket* bp = av_packet_alloc();
        int64_t t0 = av_gettime_relative(), d0 = AV_NOPTS_VALUE;
        auto send = [&](AVPacket* p) {
            if (p->dts != AV_NOPTS_VALUE) {
                if (d0 == AV_NOPTS_VALUE) d0 = p->dts;
                int64_t due = av_rescale_q(p->dts - d0, ist->time_base, AVRational{1, 1000000});
                int64_t now = av_gettime_relative() - t0;
                if (due > now) av_usleep(unsigned(due - now)); // real-time pacing
            }
            p->stream_index = 0;
            av_packet_rescale_ts(p, ist->time_base, os->time_base);
            av_interleaved_write_frame(oc, p);
        };
        while (av_read_frame(ic, pkt) >= 0) {
            if (pkt->stream_index == vs) {
                if (bsf && av_bsf_send_packet(bsf, pkt) == 0) {
                    while (av_bsf_receive_packet(bsf, bp) == 0) { send(bp); av_packet_unref(bp); }
                } else if (!bsf) {
                    send(pkt);
                }
            }
            av_packet_unref(pkt);
        }
        av_write_trailer(oc);
        if (!(oc->oformat->flags & AVFMT_NOFILE)) avio_closep(&oc->pb);
        avformat_free_context(oc);
        av_packet_free(&pkt);
        av_packet_free(&bp);
        av_bsf_free(&bsf);
        avformat_close_input(&ic);
    }
    return 0;
}
