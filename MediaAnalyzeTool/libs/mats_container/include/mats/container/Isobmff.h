#pragma once
// Native ISOBMFF (MP4 / MOV / fMP4 / CMAF) structure parser: box tree, decoded fields, tracks, fragments,
// sample tables and validity findings. No decoding of elementary streams.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "mats/container/ContainerModel.h"
#include "mats/container/FileReader.h"
#include "mats/core/Json.h"

namespace mats::container {

struct BoxHeader {
  uint64_t offset = 0;      // absolute offset of the box
  uint64_t size = 0;        // total declared size (0 = to end -> resolved by the walker)
  uint64_t headerSize = 8;  // 8, 16 (largesize), +16 for uuid
  uint32_t type = 0;
  std::string typeStr;      // 4CC as text ("uuid" for uuid boxes, with uuid in `uuid`)
  bool largeSize = false;
  bool sizeToEnd = false;
  uint8_t uuid[16] = {0};
};

// Reads a box header at pos (needs 8..32 bytes available before `end`). Returns false when fewer than 8 bytes
// remain or the type is not plausible. Does not validate size against `end` (the caller does).
bool readBoxHeader(FileReader& in, uint64_t pos, uint64_t end, BoxHeader* out);
// Human readable box name ("Movie Box"); "" for unknown types.
const char* isobmffBoxName(const std::string& type);
// True for 4CCs that are structurally containers (moov, trak, ...).
bool isobmffIsContainer(const std::string& type);

// --- codec configuration decoders (payload only, without the box header). Also used by the EBML parser
// for CodecPrivate. All return a Json object; an "error" key is set on malformed input.
Json decodeAvcC(const uint8_t* d, size_t n);
Json decodeHvcC(const uint8_t* d, size_t n);
Json decodeAv1C(const uint8_t* d, size_t n);
Json decodeVpcC(const uint8_t* d, size_t n);  // after the FullBox header
Json decodeEsds(const uint8_t* d, size_t n);  // after the FullBox header (ES_Descriptor...)
Json decodeAudioSpecificConfig(const uint8_t* d, size_t n);
Json decodeDOps(const uint8_t* d, size_t n);
Json decodeDac3(const uint8_t* d, size_t n);
Json decodeDec3(const uint8_t* d, size_t n);
Json decodeFlacStreamInfo(const uint8_t* d, size_t n);  // METADATA_BLOCK list after the dfLa FullBox header
Json decodeColr(const uint8_t* d, size_t n);
// Profile names
std::string h264ProfileName(int profileIdc, int constraintFlags);
std::string hevcProfileName(int profileIdc);
std::string av1ProfileName(int seqProfile);
std::string aacObjectTypeName(int aot);

class IsobmffParser {
 public:
  IsobmffParser();
  ~IsobmffParser();
  IsobmffParser(const IsobmffParser&) = delete;
  IsobmffParser& operator=(const IsobmffParser&) = delete;

  // Parses the whole file (streaming, mdat skipped) and fills the report. Returns an error Status only for I/O
  // level problems; structural problems are reported as findings.
  Status parse(FileReader& in, const InspectorOptions& options, ContainerReport* report);
  // Sample table of a track from stts/ctts/stsc/stsz/stco/co64 + trun (fragments). Requires a previous parse().
  Status sampleTable(uint32_t trackId, uint64_t firstIndex, uint64_t count, std::vector<SampleInfo>* out) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace mats::container
