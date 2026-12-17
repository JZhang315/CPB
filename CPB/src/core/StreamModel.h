// Data model shared between parsers, simulator and UI.
#pragma once

#include "BitReader.h"
#include "ChunkedDeque.h"
#include "MediaInfo.h"

#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <string>
#include <vector>

namespace cpb {

enum class Codec { Unknown, H264, H265, H266 };

inline const char* codecName(Codec c) {
    switch (c) {
    case Codec::H264: return "H.264 / AVC";
    case Codec::H265: return "H.265 / HEVC";
    case Codec::H266: return "H.266 / VVC";
    default: return "Unknown";
    }
}

constexpr int64_t kNoTs = std::numeric_limits<int64_t>::min();

// One CPB delivery schedule (SchedSelIdx).
struct SchedParams {
    uint64_t bitRate = 0;   // bits/s
    uint64_t cpbSize = 0;   // bits
    bool cbr = false;
    uint32_t bitRateValueMinus1 = 0;
    uint32_t cpbSizeValueMinus1 = 0;
};

struct HrdParams {
    bool present = false;
    bool nalPresent = false;
    bool vclPresent = false;
    int bitRateScale = 0;
    int cpbSizeScale = 0;
    int initialCpbRemovalDelayLength = 24;
    int cpbRemovalDelayLength = 24;
    int dpbOutputDelayLength = 24;
    int timeOffsetLength = 24;
    bool lowDelay = false;
    bool subPicParamsPresent = false;   // HEVC sub_pic_hrd / VVC du_hrd
    bool fixedPicRate = false;
    uint32_t elementalDurationInTcMinus1 = 0;
    std::vector<SchedParams> nal;  // for highest sub-layer
    std::vector<SchedParams> vcl;
};

struct SpsInfo {
    int id = -1;
    int vpsId = 0;
    int profileIdc = 0;
    int levelIdc = 0;           // raw level_idc / general_level_idc
    bool tierHigh = false;
    uint32_t constraintFlags = 0; // H.264 constraint_set flags
    int width = 0;
    int height = 0;
    int chromaFormatIdc = 1;
    int bitDepthLuma = 8;
    int bitDepthChroma = 8;
    int maxSubLayersMinus1 = 0;
    bool frameMbsOnly = true;

    bool timingInfoPresent = false;
    uint32_t numUnitsInTick = 0;
    uint32_t timeScale = 0;
    bool fixedFrameRate = false;

    bool picStructPresent = false;      // H.264 pic_struct_present_flag
    bool frameFieldInfoPresent = false; // H.265 frame_field_info_present_flag
    bool fieldSeq = false;

    HrdParams hrd;
    bool hrdInVps = false;
    bool parsedFully = false;
    std::string parseError;
    SyntaxNode tree;
};

// Generic parameter-set record (VPS/SPS/PPS) for display.
struct ParamSetRecord {
    std::string kind; // "VPS", "SPS", "PPS"
    int id = 0;
    int auIndex = 0;
    size_t sizeBytes = 0;
    SyntaxNode tree;
};

struct BufferingPeriod {
    bool valid = false;
    int spsId = 0;
    std::vector<uint32_t> nalInitialDelay, nalInitialOffset;
    std::vector<uint32_t> vclInitialDelay, vclInitialOffset;
    bool concatenation = false;
    uint32_t cpbRemovalDelayDeltaMinus1 = 0;
    bool irapCpbParamsPresent = false;
    uint32_t cpbDelayOffset = 0;
    uint32_t dpbDelayOffset = 0;
    // VVC: lengths are carried in the SEI itself
    int initialCpbRemovalDelayLength = 24;
    int cpbRemovalDelayLength = 24;
    int dpbOutputDelayLength = 24;
    int maxSubLayersMinus1 = 0;
    bool nalPresent = false;
    bool vclPresent = false;
    bool duHrdParamsPresent = false;
    bool cpbRemovalDelayDeltasPresent = false;
    std::vector<uint32_t> cpbRemovalDelayDeltaVal;
};

struct PicTiming {
    bool valid = false;
    bool delaysPresent = false;
    uint32_t cpbRemovalDelay = 0; // in clock ticks (already +1 for HEVC/VVC "minus1" syntax)
    uint32_t dpbOutputDelay = 0;
    int picStruct = -1;
};

struct SeiRecord {
    int auIndex = 0;
    int payloadType = 0;
    int payloadSize = 0;
    int nalType = 0;
    std::string name;
    std::string summary;
    std::shared_ptr<SyntaxNode> tree; // only for BP/PT and a few others
};

struct AccessUnit {
    int index = 0;
    int64_t pts = kNoTs;    // stream time base units
    int64_t dts = kNoTs;
    double ptsSec = 0;
    double dtsSec = 0;
    bool dtsInterpolated = false;
    uint64_t sizeBytes = 0;
    uint64_t fillerBytes = 0;   // filler NAL + filler SEI payload
    uint64_t paramSetBytes = 0;
    uint64_t seiBytes = 0;
    char picType = '?';         // I, P, B, or '?'
    int firstVclNalType = -1;
    bool irap = false;
    bool idr = false;
    int temporalId = 0;
    int numVcl = 0;
    int spsId = -1;

    bool hasBP = false;
    BufferingPeriod bp;
    bool hasPT = false;
    PicTiming pt;

    // live / network reception
    double recvStart = -1;      // wall-clock seconds since session start: first byte of the AU received
    double recvEnd = -1;        // last byte of the AU received
    bool discontinuity = false; // first AU after a timestamp jump / reconnect
    bool damaged = false;       // built from packets the demuxer flagged corrupt (data loss)
    bool recvBuffered = false;  // delivered from the demuxer probe buffer: reception time not measurable

    // picture decoding (libavcodec)
    int8_t decodeStatus = 0;    // 0 not decoded, 1 decoded OK, 2 decode error, 3 skipped (no IRAP yet)
    float decodeMs = 0;         // time spent in send/receive for this AU
    uint16_t yMin = 0, yMax = 0; // luma sample range of the output picture (native code values, e.g. 0..1023)
    float yAvg = 0;
};

// Decoded picture preview (RGB24, scaled) with native sample statistics.
// Filmstrip thumbnail width (pixels) of every decoded picture.
constexpr int kThumbWidth = 160;

struct PicturePreview {
    int64_t serial = -1;
    bool corrupt = false;            // decoder flagged the picture
    char picType = '?';
    double ptsSec = 0;
    int width = 0, height = 0;       // preview size
    int codedWidth = 0, codedHeight = 0;
    int bitDepth = 8;
    std::string pixFmt;
    bool fullRange = false;
    std::vector<uint8_t> rgb;        // width*height*3
    // luma statistics in native code values
    int yMin = 0, yMax = 0;
    double yAvg = 0;
    double belowLegal = 0, aboveLegal = 0; // fraction of luma samples outside 16..235 (scaled to bit depth)
    std::vector<uint32_t> histogram;       // 128 bins over the full code range
};

// Thumbnail pixels of the decoded pictures, owned once per session. Snapshots of the model only carry
// picture metadata plus a pointer to this store, so snapshots that pages keep for interaction cannot keep
// old thumbnails alive: the memory is bounded by the store (live window / thumbnail budget) alone.
class ThumbStore {
public:
    std::shared_ptr<const PicturePreview> get(int64_t serial) const {
        std::lock_guard<std::mutex> lk(m_mutex);
        auto it = m_map.find(serial);
        return it == m_map.end() ? nullptr : it->second;
    }
    void put(std::shared_ptr<const PicturePreview> p) {
        std::lock_guard<std::mutex> lk(m_mutex);
        auto& slot = m_map[p->serial];
        if (slot) m_bytes -= slot->rgb.size();
        m_bytes += p->rgb.size();
        slot = std::move(p);
    }
    void erase(int64_t serial) {
        std::lock_guard<std::mutex> lk(m_mutex);
        auto it = m_map.find(serial);
        if (it == m_map.end()) return;
        m_bytes -= it->second->rgb.size();
        m_map.erase(it);
    }
    size_t bytes() const {
        std::lock_guard<std::mutex> lk(m_mutex);
        return m_bytes;
    }
    size_t count() const {
        std::lock_guard<std::mutex> lk(m_mutex);
        return m_map.size();
    }

private:
    mutable std::mutex m_mutex;
    std::unordered_map<int64_t, std::shared_ptr<const PicturePreview>> m_map;
    size_t m_bytes = 0;
};

struct DecoderInfo {
    bool enabled = false;
    bool available = false;      // decoder found & opened
    std::string name;            // libavcodec decoder name
    std::string error;
    std::string pixFmt;          // output pixel format, e.g. yuv420p10le
    int bitDepth = 0;            // output luma bit depth
    int chromaFormat = -1;       // 0 = 4:0:0, 1 = 4:2:0, 2 = 4:2:2, 3 = 4:4:4
    int width = 0, height = 0;
    bool fullRange = false;
    uint64_t framesOut = 0;      // pictures returned by the decoder
    uint64_t decodeErrors = 0;
    uint64_t skipped = 0;        // AUs before the first decodable IRAP
    double totalMs = 0, maxMs = 0;
    int threads = 0;
    std::shared_ptr<const PicturePreview> latest;
    std::deque<std::shared_ptr<const PicturePreview>> keyframes; // IRAP thumbnails (bounded)
    // Every decoded picture in output (display) order: metadata only (rgb empty). The thumbnail pixels are
    // in 'thumbs'; to bound memory on long inputs only every I picture and every 'thumbStride'-th other
    // picture keeps a thumbnail once the budget is reached.
    std::vector<std::shared_ptr<const PicturePreview>> pictures;
    std::shared_ptr<ThumbStore> thumbs = std::make_shared<ThumbStore>();
    uint64_t picturesDropped = 0; // live: entries removed from the front (rolling window)
    int thumbStride = 1;
};

struct StreamEvent {
    int id = 0;
    double wall = 0;   // seconds since session start
    int64_t au = -1;   // AU serial (-1 = none)
    int severity = 0;  // 0 info, 1 warning, 2 error
    std::string text;
};

// Transport-level statistics for MPEG-TS over RTP (RFC 2250) / UDP, measured by TsReceiver.
struct TransportSample {
    double wall = 0;     // end of the 1 s interval (seconds since session start)
    double bitrate = 0;  // received TS bitrate in the interval
    double df = 0;       // MDI delay factor (ms)
    double mlr = 0;      // MDI media loss rate (TS packets / s)
    double rtpJitterMs = 0;
};

struct TransportStats {
    bool active = false;         // own RTP/UDP receiver in use
    bool rtp = false;            // RTP header present (false = raw UDP MPEG-TS)
    bool multicast = false;
    int payloadType = -1;
    uint32_t ssrc = 0;
    int ssrcChanges = 0;
    uint64_t datagrams = 0;
    uint64_t bytes = 0;
    uint64_t rtpLost = 0;        // missing RTP sequence numbers
    uint64_t rtpReordered = 0;
    uint64_t rtpDuplicates = 0;
    double rtpJitterMs = 0;      // RFC 3550 interarrival jitter
    uint64_t tsPackets = 0;
    uint64_t ccErrors = 0;       // continuity counter errors (all PIDs)
    uint64_t tsLost = 0;         // TS packets estimated lost from CC gaps
    uint64_t syncErrors = 0;     // TS packets without 0x47 sync byte
    double df = 0;               // last interval
    double dfMax = 0;
    double mlr = 0;
    double mlrMax = 0;
    std::deque<TransportSample> history; // per second, bounded by the live window
};

struct StreamModel {
    std::string source;
    std::string container;
    Codec codec = Codec::Unknown;
    double timeBase = 1.0 / 90000.0;
    double avgFrameRate = 0;      // from container
    bool live = false;
    bool finished = false;
    bool timestampsRebuilt = false; // DTS rebuilt from sorted PTS
    std::string error;

    std::map<int, SpsInfo> sps;           // latest SPS per id
    int activeSpsId = -1;
    std::vector<ParamSetRecord> paramSets; // unique parameter sets seen (first + changes)
    std::map<std::string, std::vector<uint8_t>> lastParamSetBytes;
    ChunkedDeque<SeiRecord> seis;   // copy-on-write chunks: snapshots share them
    ChunkedDeque<AccessUnit> aus; // AccessUnit::index is an absolute serial (live windows drop old AUs)
    std::map<int, uint64_t> nalTypeCounts;
    uint64_t totalBytes = 0;
    uint64_t totalFillerBytes = 0;
    int bpCount = 0;
    int ptCount = 0;

    // live / real-time state
    int64_t nextSerial = 0;      // serial of the next AU
    double wallNow = 0;          // seconds since session start (updated by the session)
    double dtsOffset = 0;        // applied to keep the live timeline continuous across discontinuities
    double windowSec = 0;        // retention window (0 = keep everything)
    uint64_t corruptPackets = 0; // packets flagged corrupt by the demuxer (TS continuity / RTP loss)
    int discontinuities = 0;
    int reconnects = 0;
    TransportStats transport;
    DecoderInfo decoder;
    MediaInfo media;              // container / stream description (libavformat)
    std::deque<StreamEvent> events;
    int nextEventId = 0;
    void addEvent(int severity, int64_t au, std::string text) {
        events.push_back({nextEventId++, wallNow, au, severity, std::move(text)});
        if (events.size() > 2000) events.pop_front();
    }

    const SpsInfo* activeSps() const {
        auto it = sps.find(activeSpsId);
        if (it != sps.end()) return &it->second;
        if (!sps.empty()) return &sps.begin()->second;
        return nullptr;
    }

    // Duration of one frame derived from VUI timing (seconds), 0 if unknown.
    double vuiFrameDuration() const;
    // Best estimate for the frame duration in seconds.
    double frameDuration() const;
};

std::string profileName(Codec c, int profileIdc, uint32_t constraintFlags = 0);
std::string levelName(Codec c, int levelIdc, uint32_t constraintFlags = 0, int profileIdc = 0);
std::string formatBits(double bits, int precision = 2);    // "1.23 Mbit"
std::string formatBitrate(double bps, int precision = 2);  // "1.23 Mbps"

} // namespace cpb
