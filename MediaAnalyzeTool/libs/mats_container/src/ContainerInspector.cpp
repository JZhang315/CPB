#include "mats/container/ContainerInspector.h"

#include <algorithm>
#include <cstring>

#include "mats/container/Ebml.h"
#include "mats/container/FileReader.h"
#include "mats/container/Isobmff.h"
#include "mats/container/Mxf.h"
#include "mats/container/Riff.h"
#include "mats/core/Bytes.h"
#include "mats/core/Time.h"

namespace mats::container {

namespace {
bool isIsobmffTopType(const uint8_t* t) {
  static const char* kTypes[] = {"ftyp", "moov", "mdat", "free", "skip", "wide", "styp", "sidx", "moof", "pnot", "uuid",
                                 "pdin", "meta", "junk", "mfra", "emsg", "prft", "ssix", "PICT", "ftab"};
  for (const char* k : kTypes)
    if (std::memcmp(t, k, 4) == 0) return true;
  return false;
}
}  // namespace

ContainerFormat ContainerInspector::detectFormat(const uint8_t* head, size_t n) {
  if (!head || n < 8) return ContainerFormat::Unknown;
  if (head[0] == 0x1A && head[1] == 0x45 && head[2] == 0xDF && head[3] == 0xA3) return ContainerFormat::EBML;
  if (n >= 12 && (std::memcmp(head, "RIFF", 4) == 0 || std::memcmp(head, "RF64", 4) == 0 || std::memcmp(head, "BW64", 4) == 0)) {
    if (std::memcmp(head + 8, "AVI ", 4) == 0 || std::memcmp(head + 8, "AVIX", 4) == 0) return ContainerFormat::RIFF_AVI;
    if (std::memcmp(head + 8, "WAVE", 4) == 0) return ContainerFormat::RIFF_WAVE;
    return ContainerFormat::Unknown;
  }
  uint32_t size = rd32(head);
  if (isIsobmffTopType(head + 4) && (size == 0 || size == 1 || size >= 8)) return ContainerFormat::ISOBMFF;
  // moov/mdat first files whose first box is unusual: check the second box when the first size is plausible
  if (size >= 8 && uint64_t(size) + 8 <= n && isIsobmffTopType(head + size + 4)) return ContainerFormat::ISOBMFF;
  if (mxfFindPartitionPack(head, n) >= 0) return ContainerFormat::MXF;
  return ContainerFormat::Unknown;
}

ContainerFormat detectFormat(const uint8_t* head, size_t n) { return ContainerInspector::detectFormat(head, n); }

ContainerFormat ContainerInspector::detectFormat(const std::string& path) {
  FileReader in;
  if (!in.open(path).ok()) return ContainerFormat::Unknown;
  std::vector<uint8_t> head;
  size_t n = static_cast<size_t>(std::min<uint64_t>(in.size(), 65536 + 16));
  if (!in.readVector(0, n, &head)) return ContainerFormat::Unknown;
  return detectFormat(head.data(), head.size());
}

namespace {
Status dispatchFormat(FileReader& in, const InspectorOptions& options, ContainerReport* report);

// Findings are created by the parsers without host time; stamp them once here (Event::wallTimeNs = detection time).
Status dispatch(FileReader& in, const InspectorOptions& options, ContainerReport* report) {
  Status st = dispatchFormat(in, options, report);
  const int64_t now = nowWallNs();
  for (Event& e : report->findings) {
    if (e.wallTimeNs == 0) e.wallTimeNs = now;
    if (e.source.empty()) e.source = report->path;
    if (e.category.empty()) e.category = "Container";
  }
  return st;
}

Status dispatchFormat(FileReader& in, const InspectorOptions& options, ContainerReport* report) {
  std::vector<uint8_t> head;
  size_t n = static_cast<size_t>(std::min<uint64_t>(in.size(), 65536 + 16));
  if (!in.readVector(0, n, &head)) return Status::Error("cannot read file header");
  ContainerFormat fmt = ContainerInspector::detectFormat(head.data(), head.size());
  report->format = fmt;
  report->fileSize = in.size();
  report->descriptor.path = report->path;
  report->descriptor.sizeBytes = static_cast<int64_t>(in.size());
  switch (fmt) {
    case ContainerFormat::ISOBMFF: {
      IsobmffParser p;
      return p.parse(in, options, report);
    }
    case ContainerFormat::EBML: {
      EbmlParser p;
      return p.parse(in, options, report);
    }
    case ContainerFormat::RIFF_AVI:
    case ContainerFormat::RIFF_WAVE: {
      RiffParser p;
      return p.parse(in, options, report);
    }
    case ContainerFormat::MXF: {
      MxfParser p;
      return p.parse(in, options, report);
    }
    default:
      report->root = Node();
      report->root.type = "root";
      report->root.name = "unknown format";
      report->root.size = in.size();
      return Status::Error("unknown container format");
  }
}
}  // namespace

Status ContainerInspector::analyze(const std::string& path, const Options& options, ContainerReport* report) const {
  if (!report) return Status::Error("null report");
  *report = ContainerReport();
  report->path = path;
  FileReader in;
  Status st = in.open(path);
  if (!st.ok()) return st;
  return dispatch(in, options, report);
}

Status ContainerInspector::analyzeBuffer(const uint8_t* data, size_t size, const Options& options, ContainerReport* report, const std::string& name) const {
  if (!report) return Status::Error("null report");
  *report = ContainerReport();
  report->path = name;
  FileReader in;
  in.openMemory(data, size);
  return dispatch(in, options, report);
}

Status ContainerInspector::sampleTable(const std::string& path, uint32_t trackId, uint64_t firstIndex, uint64_t count, std::vector<SampleInfo>* out) const {
  return sampleTable(path, Options(), trackId, firstIndex, count, out);
}

Status ContainerInspector::sampleTable(const std::string& path, const Options& options, uint32_t trackId, uint64_t firstIndex, uint64_t count, std::vector<SampleInfo>* out) const {
  if (!out) return Status::Error("null output");
  out->clear();
  FileReader in;
  Status st = in.open(path);
  if (!st.ok()) return st;
  std::vector<uint8_t> head;
  size_t n = static_cast<size_t>(std::min<uint64_t>(in.size(), 65536 + 16));
  if (!in.readVector(0, n, &head)) return Status::Error("cannot read file header");
  ContainerFormat fmt = detectFormat(head.data(), head.size());
  Options opt = options;
  opt.includeSampleTable = false;
  opt.maxTreeNodes = 1;  // no tree needed
  opt.verifyCrc = false;
  ContainerReport report;
  report.path = path;
  switch (fmt) {
    case ContainerFormat::ISOBMFF: {
      IsobmffParser p;
      st = p.parse(in, opt, &report);
      if (!st.ok()) return st;
      return p.sampleTable(trackId, firstIndex, count, out);
    }
    case ContainerFormat::EBML: {
      EbmlParser p;
      st = p.parse(in, opt, &report);
      if (!st.ok()) return st;
      return p.sampleTable(in, trackId, firstIndex, count, out);
    }
    case ContainerFormat::RIFF_AVI:
    case ContainerFormat::RIFF_WAVE: {
      RiffParser p;
      st = p.parse(in, opt, &report);
      if (!st.ok()) return st;
      return p.sampleTable(in, trackId, firstIndex, count, out);
    }
    default:
      return Status::Error("sample tables are not available for this format");
  }
}

}  // namespace mats::container
