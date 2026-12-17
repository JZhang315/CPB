#pragma once
// Native EBML / Matroska / WebM structure parser: element tree, registry, block headers, tracks, statistics,
// CRC-32 verification and validity findings.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "mats/container/ContainerModel.h"
#include "mats/container/FileReader.h"
#include "mats/core/Json.h"

namespace mats::container {

enum class EbmlType { Master, Uint, Int, Float, String, Utf8, Binary, Date, Unknown };

struct EbmlElementInfo {
  uint32_t id;       // with length marker bits, e.g. 0x1A45DFA3
  const char* name;  // "Segment", "Cluster", ...
  EbmlType type;
};
// Registry lookup; nullptr for unknown IDs.
const EbmlElementInfo* ebmlElementInfo(uint32_t id);
const char* ebmlTypeName(EbmlType t);

// Reads an element ID (1..4 bytes, marker kept). Returns the byte length, 0 on error.
int ebmlReadId(const uint8_t* d, size_t n, uint32_t* id);
// Reads a data size vint (1..8 bytes). *unknown is set for the all-ones "unknown size" value. Returns length, 0 on error.
int ebmlReadSize(const uint8_t* d, size_t n, uint64_t* size, bool* unknown);
// Reads a plain vint value (track numbers in blocks, lace sizes). Returns length, 0 on error.
int ebmlReadVint(const uint8_t* d, size_t n, uint64_t* value);

struct EbmlBlockHeader {
  uint64_t trackNumber = 0;
  int16_t timestamp = 0;      // relative to the cluster, in TimestampScale units
  uint8_t flags = 0;
  bool keyframe = false;      // SimpleBlock only (bit 0x80)
  bool invisible = false;
  bool discardable = false;
  int lacing = 0;             // 0 none, 1 Xiph, 2 fixed, 3 EBML
  uint32_t headerSize = 0;    // bytes before the first frame (incl. lace sizes)
  uint32_t frameCount = 1;
  std::vector<uint32_t> frameSizes;
  bool valid = false;
};
// Parses a (Simple)Block header from the element payload. `n` may be a prefix of the payload but `payloadSize`
// must be the full payload size (needed to compute the last lace size).
bool ebmlParseBlockHeader(const uint8_t* d, size_t n, uint64_t payloadSize, bool simpleBlock, EbmlBlockHeader* out);

// Decoders for CodecPrivate payloads that are not ISOBMFF records (those use decodeAvcC/decodeHvcC/decodeAv1C).
Json decodeVp9CodecPrivate(const uint8_t* d, size_t n);
Json decodeOpusHead(const uint8_t* d, size_t n);
Json decodeVorbisPrivate(const uint8_t* d, size_t n);

class EbmlParser {
 public:
  EbmlParser();
  ~EbmlParser();
  EbmlParser(const EbmlParser&) = delete;
  EbmlParser& operator=(const EbmlParser&) = delete;

  Status parse(FileReader& in, const InspectorOptions& options, ContainerReport* report);
  // Sample table (one entry per frame; laced frames expanded) of a track. Re-walks the clusters found by parse().
  Status sampleTable(FileReader& in, uint32_t trackNumber, uint64_t firstIndex, uint64_t count, std::vector<SampleInfo>* out) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace mats::container
