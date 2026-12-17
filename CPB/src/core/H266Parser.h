#pragma once

#include "CodecParser.h"

namespace cpb {

class H266Parser : public CodecParser {
public:
    bool startsNewAu(const NalView& n, bool auHasVcl) override;
    void parseNal(const NalView& n, AccessUnit& au, StreamModel& m) override;
    bool isVcl(const NalView& n) const override { return nalType(n) >= 0 && nalType(n) <= 11; }
    int nalType(const NalView& n) const override { return n.size >= 2 ? (n.data[1] >> 3) : -1; }
    std::string nalTypeName(int type) const override;

private:
    void parseSps(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m);
    void parseVps(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m);
    void parsePps(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m);
    void parseSei(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m);
    void parsePictureHeader(BitReader& r, AccessUnit& au);
    void parsePtl(BitReader& r, bool profileTierPresent, int maxSubLayersMinus1, SpsInfo* s);
    void parseGeneralHrd(BitReader& r, HrdParams& h, int& cpbCnt, bool& duPresent);
    void parseOlsHrd(BitReader& r, HrdParams& h, int first, int maxSub, int cpbCnt, bool duPresent);

    BufferingPeriod m_lastBp;
    bool m_haveBp = false;
    std::map<int, int> m_ppsToSps;
};

} // namespace cpb
