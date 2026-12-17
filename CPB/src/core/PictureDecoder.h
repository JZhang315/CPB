// Picture decoding with libavcodec (H.264 / H.265 / H.266, 8 / 10 / 12-bit) for decode verification,
// native-bit-depth sample statistics and previews (libswscale -> RGB24).
#pragma once

#include "StreamModel.h"

#include <memory>
#include <string>
#include <vector>

struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwsContext;

namespace cpb {

class PictureDecoder {
public:
    struct AuResult {
        int64_t serial = -1;
        int8_t status = 0;      // see AccessUnit::decodeStatus
        float ms = -1;          // decode time attributed to the AU (-1 = unchanged)
        bool haveStats = false;
        uint16_t yMin = 0, yMax = 0;
        float yAvg = 0;
    };
    struct Output {
        std::vector<AuResult> results;
        std::shared_ptr<PicturePreview> latest;
        std::vector<std::shared_ptr<PicturePreview>> keyframes;
        std::vector<std::shared_ptr<PicturePreview>> pictures; // every output picture (display order), small thumbnail
        uint64_t frames = 0, errors = 0, skipped = 0;
        double ms = 0, maxMs = 0;
        std::string pixFmt;
        int bitDepth = 0, chromaFormat = -1, width = 0, height = 0;
        bool fullRange = false;
        std::string error;
    };

    PictureDecoder();
    ~PictureDecoder();

    bool open(Codec codec, int threads, std::string& name, std::string& err);
    // Decode one access unit (Annex-B byte stream). Results for output pictures (display order) are appended.
    void decode(const std::vector<uint8_t>& au, int64_t serial, bool irap, char picType, double ptsSec, double wallNow,
                Output& out);
    void flush(double wallNow, Output& out);
    int threads() const;

private:
    void receive(double wallNow, Output& out);
    void analyse(AVFrame* f, AuResult& r, PicturePreview* preview);
    std::shared_ptr<PicturePreview> makePreview(AVFrame* f, int maxWidth, int64_t serial, bool thumb = false);

    AVCodecContext* m_ctx = nullptr;
    AVPacket* m_pkt = nullptr;
    AVFrame* m_frame = nullptr;
    SwsContext* m_sws = nullptr;      // latest-picture previews
    SwsContext* m_swsThumb = nullptr; // filmstrip thumbnails (own context: no re-init between sizes)
    bool m_seenIrap = false;
    double m_lastPreviewWall = -1;
    struct Pending { int64_t serial; char type; double pts; };
    std::vector<Pending> m_meta; // per serial info for frames still inside the decoder
};

} // namespace cpb
