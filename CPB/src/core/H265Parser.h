#pragma once

#include "CodecParser.h"

namespace cpb {

class H265Parser : public CodecParser {
public:
    bool startsNewAu(const NalView& n, bool auHasVcl) override;
    void parseNal(const NalView& n, AccessUnit& au, StreamModel& m) override;
    bool isVcl(const NalView& n) const override;
    int nalType(const NalView& n) const override { return n.size ? ((n.data[0] >> 1) & 0x3F) : -1; }
    std::string nalTypeName(int type) const override;

    // shared with VPS parsing
    static void parsePtl(BitReader& r, bool profilePresent, int maxSubLayersMinus1, SpsInfo* s);
    static void parseHrd(BitReader& r, bool commonInf, int maxSubLayersMinus1, HrdParams& h);

private:
    void parseSps(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m);
    void parseVps(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m);
    void parsePps(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m);
    void parseSei(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m);
    void parseSlice(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m);
    void parseVui(BitReader& r, SpsInfo& s);

    struct PpsLite {
        int spsId = 0;
        bool dependentSliceSegmentsEnabled = false;
        int numExtraSliceHeaderBits = 0;
    };
    std::map<int, PpsLite> m_pps;
};

} // namespace cpb
