#pragma once
// Native RIFF parser: AVI (incl. OpenDML) and WAVE / RF64 / BWF.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "mats/container/ContainerModel.h"
#include "mats/container/FileReader.h"
#include "mats/core/Json.h"

namespace mats::container {

// BITMAPINFOHEADER (little-endian, >= 40 bytes). Sets "error" on short input.
Json decodeBitmapInfoHeader(const uint8_t* d, size_t n);
// WAVEFORMAT / WAVEFORMATEX / WAVEFORMATEXTENSIBLE / MPEGLAYER3WAVEFORMAT (>= 14 bytes).
Json decodeWaveFormatEx(const uint8_t* d, size_t n);
// AVI main header 'avih' (56 bytes).
Json decodeAviMainHeader(const uint8_t* d, size_t n);
// AVI stream header 'strh' (>= 48 bytes).
Json decodeAviStreamHeader(const uint8_t* d, size_t n);
// Broadcast Wave Format 'bext' chunk (>= 602 bytes).
Json decodeBext(const uint8_t* d, size_t n);
const char* riffChunkName(const std::string& id);  // "" when unknown
const char* waveFormatTagName(uint32_t tag);

class RiffParser {
 public:
  RiffParser();
  ~RiffParser();
  RiffParser(const RiffParser&) = delete;
  RiffParser& operator=(const RiffParser&) = delete;

  Status parse(FileReader& in, const InspectorOptions& options, ContainerReport* report);
  // AVI: chunk table of a stream from idx1 / OpenDML indexes / movi scan (fallback). WAVE: one entry per 'data' block.
  Status sampleTable(FileReader& in, uint32_t streamId, uint64_t firstIndex, uint64_t count, std::vector<SampleInfo>* out) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace mats::container
