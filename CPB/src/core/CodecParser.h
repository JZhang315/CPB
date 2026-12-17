// Per-codec NAL unit parsing (parameter sets, SEI, slice headers) and AU boundary detection.
#pragma once

#include "StreamModel.h"

#include <functional>
#include <memory>

namespace cpb {

struct NalView {
    const uint8_t* data = nullptr; // NAL header first byte (no start code)
    size_t size = 0;
    size_t startCodeLen = 0;       // bytes of start code preceding the NAL in the byte stream
};

// Split an Annex-B buffer into NAL units.
std::vector<NalView> splitAnnexB(const uint8_t* data, size_t size);

class CodecParser {
public:
    virtual ~CodecParser() = default;

    // Returns true if NAL 'n' must start a new access unit, given the current AU already has VCL data.
    virtual bool startsNewAu(const NalView& n, bool auHasVcl) = 0;
    // Parse the NAL and attach results to 'au' and the model.
    virtual void parseNal(const NalView& n, AccessUnit& au, StreamModel& m) = 0;
    virtual bool isVcl(const NalView& n) const = 0;
    virtual int nalType(const NalView& n) const = 0;
    virtual std::string nalTypeName(int type) const = 0;

    static std::unique_ptr<CodecParser> create(Codec c);
};

// Helpers shared by parsers ------------------------------------------------
std::string seiPayloadName(Codec c, int payloadType);

// Iterates SEI messages in an RBSP: callback(payloadType, payloadPtr, payloadSize).
void forEachSeiMessage(const std::vector<uint8_t>& rbsp, size_t headerBytes,
                       const std::function<void(int, const uint8_t*, size_t)>& cb);

// Records a parameter set in the model if it is new or changed.
void recordParamSet(StreamModel& m, const std::string& kind, int id, int auIndex,
                    const uint8_t* data, size_t size, SyntaxNode&& tree);

} // namespace cpb
