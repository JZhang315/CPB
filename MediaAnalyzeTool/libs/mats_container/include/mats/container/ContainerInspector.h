#pragma once
// Facade: format detection + dispatch to the ISOBMFF / EBML / RIFF / MXF parsers.
#include <cstdint>
#include <string>
#include <vector>

#include "mats/container/ContainerModel.h"
#include "mats/core/Status.h"

namespace mats::container {

class ContainerInspector {
 public:
  using Options = InspectorOptions;

  // Sniffs the first bytes of a file (pass as many as available; 64 KiB is enough for MXF run-in detection).
  static ContainerFormat detectFormat(const uint8_t* head, size_t n);
  static ContainerFormat detectFormat(const std::string& path);

  // Full structural analysis. Returns an error Status only for I/O problems or unknown formats; structural
  // problems of a recognised container are reported in report->findings and the Status is Ok.
  Status analyze(const std::string& path, const Options& options, ContainerReport* report) const;
  Status analyze(const std::string& path, ContainerReport* report) const { return analyze(path, Options(), report); }
  // Same on an in-memory buffer (tests, downloaded segments). report->path is set to `name`.
  Status analyzeBuffer(const uint8_t* data, size_t size, const Options& options, ContainerReport* report, const std::string& name = "<memory>") const;

  // Sample table of one track: ISOBMFF from stts/ctts/stsc/stsz/stco/co64 + trun; EBML from (Simple)Blocks (laced
  // frames expanded); RIFF from idx1 / OpenDML indexes / movi scan. count = 0 -> all samples from firstIndex.
  Status sampleTable(const std::string& path, uint32_t trackId, uint64_t firstIndex, uint64_t count, std::vector<SampleInfo>* out) const;
  Status sampleTable(const std::string& path, const Options& options, uint32_t trackId, uint64_t firstIndex, uint64_t count, std::vector<SampleInfo>* out) const;
};

ContainerFormat detectFormat(const uint8_t* head, size_t n);  // free function alias

}  // namespace mats::container
