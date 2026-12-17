#include "CodecParser.h"
#include "H264Parser.h"
#include "H265Parser.h"
#include "H266Parser.h"

#include <cmath>
#include <cstdio>

namespace cpb {

std::vector<NalView> splitAnnexB(const uint8_t* data, size_t size) {
    std::vector<NalView> out;
    size_t i = 0;
    // find first start code
    auto findStart = [&](size_t from, size_t& scLen) -> size_t {
        for (size_t k = from; k + 2 < size; ++k) {
            if (data[k] == 0 && data[k + 1] == 0) {
                if (data[k + 2] == 1) {
                    scLen = 3;
                    if (k > from && data[k - 1] == 0) {
                        scLen = 4;
                        return k - 1;
                    }
                    return k;
                }
            }
        }
        return size;
    };
    size_t scLen = 0;
    size_t pos = findStart(0, scLen);
    while (pos < size) {
        size_t nalStart = pos + scLen;
        size_t nextLen = 0;
        size_t next = findStart(nalStart, nextLen);
        size_t nalEnd = next;
        // trim trailing zero bytes (trailing_zero_8bits) that are not part of the next start code
        size_t end = nalEnd;
        while (end > nalStart && data[end - 1] == 0) --end;
        if (end > nalStart) {
            NalView v;
            v.data = data + nalStart;
            v.size = end - nalStart;
            v.startCodeLen = scLen + (nalEnd - end);
            out.push_back(v);
        }
        pos = next;
        scLen = nextLen;
    }
    (void)i;
    return out;
}

std::unique_ptr<CodecParser> CodecParser::create(Codec c) {
    switch (c) {
    case Codec::H264: return std::make_unique<H264Parser>();
    case Codec::H265: return std::make_unique<H265Parser>();
    case Codec::H266: return std::make_unique<H266Parser>();
    default: return nullptr;
    }
}

std::string seiPayloadName(Codec c, int t) {
    switch (t) {
    case 0: return "buffering_period";
    case 1: return "pic_timing";
    case 2: return "pan_scan_rect";
    case 3: return "filler_payload";
    case 4: return "user_data_registered_itu_t_t35";
    case 5: return "user_data_unregistered";
    case 6: return "recovery_point";
    case 9: return c == Codec::H264 ? "scene_info" : "reserved";
    case 19: return "film_grain_characteristics";
    case 45: return "frame_packing_arrangement";
    case 47: return "display_orientation";
    case 128: return "structure_of_pictures_info";
    case 129: return "active_parameter_sets";
    case 130: return "decoding_unit_info";
    case 131: return "temporal_sub_layer_zero_idx";
    case 132: return "decoded_picture_hash";
    case 133: return "scalable_nesting";
    case 134: return "region_refresh_info";
    case 136: return "time_code";
    case 137: return "mastering_display_colour_volume";
    case 144: return "content_light_level_info";
    case 145: return "dependent_rap_indication";
    case 147: return "alternative_transfer_characteristics";
    case 148: return "ambient_viewing_environment";
    case 149: return "content_colour_volume";
    case 168: return "frame_field_info";
    case 203: return "subpicture_level_info";
    default: break;
    }
    return "payload_" + std::to_string(t);
}

void forEachSeiMessage(const std::vector<uint8_t>& rbsp, size_t headerBytes,
                       const std::function<void(int, const uint8_t*, size_t)>& cb) {
    size_t p = headerBytes;
    const size_t n = rbsp.size();
    while (p < n) {
        // rbsp trailing bits: a single 0x80 byte remains
        if (p + 1 >= n && (rbsp[p] == 0x80 || rbsp[p] == 0x00)) break;
        int type = 0;
        while (p < n && rbsp[p] == 0xFF) {
            type += 255;
            ++p;
        }
        if (p >= n) break;
        type += rbsp[p++];
        size_t size = 0;
        while (p < n && rbsp[p] == 0xFF) {
            size += 255;
            ++p;
        }
        if (p >= n) break;
        size += rbsp[p++];
        if (p + size > n) size = n - p;
        cb(type, rbsp.data() + p, size);
        p += size;
    }
}

void recordParamSet(StreamModel& m, const std::string& kind, int id, int auIndex,
                    const uint8_t* data, size_t size, SyntaxNode&& tree) {
    std::string key = kind + std::to_string(id);
    std::vector<uint8_t> bytes(data, data + size);
    auto it = m.lastParamSetBytes.find(key);
    if (it != m.lastParamSetBytes.end() && it->second == bytes) return;
    if (it != m.lastParamSetBytes.end())
        m.addEvent(1, auIndex, kind + " id " + std::to_string(id) + " changed (" + std::to_string(size) + " bytes)");
    m.lastParamSetBytes[key] = std::move(bytes);
    ParamSetRecord r;
    r.kind = kind;
    r.id = id;
    r.auIndex = auIndex;
    r.sizeBytes = size;
    r.tree = std::move(tree);
    if (m.paramSets.size() < 2000) m.paramSets.push_back(std::move(r));
}

// ---- StreamModel helpers --------------------------------------------------

double StreamModel::vuiFrameDuration() const {
    const SpsInfo* s = activeSps();
    if (!s || !s->timingInfoPresent || s->timeScale == 0 || s->numUnitsInTick == 0) return 0;
    double tc = double(s->numUnitsInTick) / double(s->timeScale);
    switch (codec) {
    case Codec::H264: return 2.0 * tc; // frame = 2 fields
    case Codec::H265: return tc;
    case Codec::H266: return tc * (s->hrd.fixedPicRate ? (s->hrd.elementalDurationInTcMinus1 + 1) : 1);
    default: return 0;
    }
}

double StreamModel::frameDuration() const {
    double d = vuiFrameDuration();
    if (d > 0 && d < 1.0) return d;
    if (avgFrameRate > 0) return 1.0 / avgFrameRate;
    return 1.0 / 25.0;
}

std::string profileName(Codec c, int p, uint32_t cf) {
    switch (c) {
    case Codec::H264:
        switch (p) {
        case 66: return (cf & 0x40) ? "Constrained Baseline" : "Baseline";
        case 77: return "Main";
        case 88: return "Extended";
        case 100:
            if ((cf & 0x0C) == 0x0C) return "Constrained High";
            if (cf & 0x08) return "Progressive High";
            return "High";
        case 110: return (cf & 0x10) ? "High 10 Intra" : "High 10";
        case 122: return (cf & 0x10) ? "High 4:2:2 Intra" : "High 4:2:2";
        case 244: return (cf & 0x10) ? "High 4:4:4 Intra" : "High 4:4:4 Predictive";
        case 44: return "CAVLC 4:4:4 Intra";
        case 83: return "Scalable Baseline";
        case 86: return "Scalable High";
        case 118: return "Multiview High";
        case 128: return "Stereo High";
        case 134: return "MFC High";
        case 138: return "Multiview Depth High";
        }
        break;
    case Codec::H265:
        switch (p) {
        case 1: return "Main";
        case 2: return "Main 10";
        case 3: return "Main Still Picture";
        case 4: return "Format Range Extensions (RExt)";
        case 5: return "High Throughput";
        case 6: return "Multiview Main";
        case 7: return "Scalable Main";
        case 8: return "3D Main";
        case 9: return "Screen Content Coding";
        case 10: return "Scalable RExt";
        case 11: return "High Throughput SCC";
        }
        break;
    case Codec::H266:
        switch (p) {
        case 1: return "Main 10";
        case 2: return "Main 12";
        case 10: return "Main 12 Intra";
        case 17: return "Multilayer Main 10";
        case 33: return "Main 10 4:4:4";
        case 34: return "Main 12 4:4:4";
        case 35: return "Main 16 4:4:4";
        case 42: return "Main 12 4:4:4 Intra";
        case 43: return "Main 16 4:4:4 Intra";
        case 49: return "Multilayer Main 10 4:4:4";
        case 65: return "Main 10 Still Picture";
        case 66: return "Main 12 Still Picture";
        case 97: return "Main 10 4:4:4 Still Picture";
        case 98: return "Main 12 4:4:4 Still Picture";
        case 99: return "Main 16 4:4:4 Still Picture";
        }
        break;
    default: break;
    }
    return "Profile " + std::to_string(p);
}

std::string levelName(Codec c, int l, uint32_t cf, int profileIdc) {
    char buf[32];
    switch (c) {
    case Codec::H264:
        if (l == 9 || (l == 11 && (cf & 0x10) && (profileIdc == 66 || profileIdc == 77 || profileIdc == 88)))
            return "1b";
        std::snprintf(buf, sizeof buf, "%d.%d", l / 10, l % 10);
        return buf;
    case Codec::H265:
        if (l % 30 == 0) std::snprintf(buf, sizeof buf, "%d", l / 30);
        else std::snprintf(buf, sizeof buf, "%d.%d", l / 30, (l % 30) / 3);
        return buf;
    case Codec::H266:
        if (l == 255) return "15.5";
        if (l % 16 == 0) std::snprintf(buf, sizeof buf, "%d", l / 16);
        else std::snprintf(buf, sizeof buf, "%d.%d", l / 16, (l % 16) / 3);
        return buf;
    default: break;
    }
    return std::to_string(l);
}

static std::string fmtScaled(double v, int precision, const char* unit) {
    const char* prefixes[] = {"", "k", "M", "G", "T"};
    int i = 0;
    double a = std::fabs(v);
    while (a >= 1000.0 && i < 4) {
        a /= 1000.0;
        v /= 1000.0;
        ++i;
    }
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f %s%s", i == 0 ? 0 : precision, v, prefixes[i], unit);
    return buf;
}

std::string formatBits(double bits, int precision) { return fmtScaled(bits, precision, "bit"); }
std::string formatBitrate(double bps, int precision) { return fmtScaled(bps, precision, "bps"); }

} // namespace cpb
