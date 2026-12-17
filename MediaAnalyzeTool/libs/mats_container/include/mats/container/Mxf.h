#pragma once
// MXF (SMPTE 377) detection and header partition pack decoding. PARTIAL: no metadata set / index table parsing.
#include <cstdint>
#include <string>

#include "mats/container/ContainerModel.h"
#include "mats/container/FileReader.h"

namespace mats::container {

// Returns the offset of the first partition pack key within the first `n` bytes (run-in allowed up to 64 KiB),
// or -1 when none is found.
int64_t mxfFindPartitionPack(const uint8_t* head, size_t n);
// Operational pattern UL -> "OP1a", "OP2b", "OPAtom", ... ("" if not an OP UL).
std::string mxfOperationalPatternName(const uint8_t* ul16);
// Essence container UL -> short name ("MPEG-2 LGOP", "AVC", "JPEG 2000", "AES3/BWF", "D-10", ...), "" if unknown.
std::string mxfEssenceContainerName(const uint8_t* ul16);

class MxfParser {
 public:
  // Decodes the header partition pack (and walks the top-level KLV packets of the header partition, listing
  // them as nodes). Fills format = MXF, brand = operational pattern, summary, findings. partial = true always.
  Status parse(FileReader& in, const InspectorOptions& options, ContainerReport* report);
};

}  // namespace mats::container
