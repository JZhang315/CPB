#pragma once

#include "CodecParser.h"

namespace cpb {

class H264Parser : public CodecParser {
public:
    bool startsNewAu(const NalView& n, bool auHasVcl) override;
    void parseNal(const NalView& n, AccessUnit& au, StreamModel& m) override;
    bool isVcl(const NalView& n) const override;
    int nalType(const NalView& n) const override { return n.size ? (n.data[0] & 0x1F) : -1; }
    std::string nalTypeName(int type) const override;

private:
    void parseSps(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m);
    void parseSei(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m);
    void parseSlice(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m);
    void parseVui(BitReader& r, SpsInfo& s);
    void parseHrd(BitReader& r, HrdParams& h, std::vector<SchedParams>& out, const char* name);

    std::map<int, int> m_ppsToSps;
};

} // namespace cpb
