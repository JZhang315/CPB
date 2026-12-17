// Internal state of the ISOBMFF parser (not installed).
#pragma once
#include <map>
#include <set>
#include <string>
#include <vector>

#include "mats/container/Isobmff.h"

namespace mats::container {

struct SttsEntry {
  uint32_t count = 0, delta = 0;
};
struct CttsEntry {
  uint32_t count = 0;
  int32_t offset = 0;
};
struct StscEntry {
  uint32_t firstChunk = 0, samplesPerChunk = 0, descIndex = 1;
};
struct EditEntry {
  uint64_t segmentDuration = 0;
  int64_t mediaTime = 0;
  double rate = 1.0;
};
struct TrunSample {
  uint32_t duration = 0, size = 0, flags = 0;
  int32_t cto = 0;
};
struct TrunBuild {
  uint32_t flags = 0;
  uint32_t sampleCount = 0;
  bool hasDataOffset = false;
  int32_t dataOffset = 0;
  bool hasFirstSampleFlags = false;
  uint32_t firstSampleFlags = 0;
  uint64_t dataStart = 0;  // absolute offset of the first sample
  uint64_t dataSize = 0;
  uint64_t duration = 0;
  std::vector<TrunSample> samples;  // resolved (defaults applied)
};
struct TrafBuild {
  uint32_t trackId = 0;
  uint32_t tfhdFlags = 0;
  bool hasBaseDataOffset = false;
  uint64_t baseDataOffset = 0;
  uint32_t descIndex = 0;
  bool hasDefDuration = false, hasDefSize = false, hasDefFlags = false;
  uint32_t defDuration = 0, defSize = 0, defFlags = 0;
  bool hasTfdt = false;
  uint64_t tfdt = 0;
  uint64_t base = 0;     // resolved base data offset
  uint64_t dataEnd = 0;  // end of the last run's data
  uint32_t sencSampleCount = 0;
  std::vector<TrunBuild> truns;
};
struct FragBuild {
  uint64_t moofOffset = 0, moofSize = 0, mdatOffset = 0, mdatSize = 0;
  uint32_t seq = 0;
  bool hasStyp = false;
  std::vector<TrafBuild> trafs;
};
struct TrexDefaults {
  uint32_t descIndex = 1, duration = 0, size = 0, flags = 0;
};
struct SidxRef {
  bool isSidx = false;
  uint64_t size = 0;
  uint32_t duration = 0;
  bool startsWithSap = false;
  int sapType = 0;
  uint32_t sapDelta = 0;
};
struct SidxBuild {
  uint64_t offset = 0, boxSize = 0;
  uint32_t referenceId = 0, timescale = 0;
  uint64_t earliestPresentationTime = 0, firstOffset = 0;
  std::vector<SidxRef> refs;
};

struct TrackBuild {
  TrackInfo info;
  bool hasTkhd = false, hasEdts = false, hasMdia = false, hasMdhd = false, hasHdlr = false, hasMinf = false;
  bool hasStbl = false, hasStsd = false, hasStts = false, hasStsc = false, hasStsz = false, hasStco = false;
  uint64_t tkhdDuration = 0;
  uint32_t tkhdFlags = 0;
  std::vector<SttsEntry> stts;
  uint64_t sttsTotal = 0;
  std::vector<CttsEntry> ctts;
  uint64_t cttsTotal = 0;
  bool cttsVersion1 = false;
  std::vector<StscEntry> stsc;
  uint32_t stszDefault = 0;
  uint32_t stszCount = 0;
  std::vector<uint32_t> stsz;
  std::vector<uint64_t> chunkOffsets;
  bool hasStss = false;
  std::vector<uint32_t> stss;
  std::vector<EditEntry> edits;
  int oti = 0;
  std::string handler;
  uint32_t stsdEntryCount = 0;
  bool paramSetsMissing = false;
  // fragment accumulations (filled in the analysis pass)
  uint64_t fragSamples = 0;
};

struct IsobmffParser::Impl {
  FileReader* in = nullptr;
  InspectorOptions opt;
  ContainerReport* rep = nullptr;
  uint64_t fileSize = 0;

  std::vector<TrackBuild> tracks;
  int curTrack = -1;
  std::map<uint32_t, TrexDefaults> trex;
  std::vector<FragBuild> frags;
  int curFrag = -1;
  int curTraf = -1;
  bool pendingStyp = false;
  int lastMoofForMdat = -1;

  uint32_t movieTimescale = 0;
  uint64_t movieDuration = 0;
  bool hasFtyp = false, hasMoov = false, hasMvhd = false, hasMvex = false, hasMehd = false;
  uint64_t mehdDuration = 0;
  uint64_t moovOffset = UINT64_MAX, firstMdatOffset = UINT64_MAX;
  size_t mdatCount = 0;
  uint64_t mdatBytes = 0;
  size_t boxCount = 0;
  size_t nodeCount = 0;
  std::map<std::string, int> unknownBoxes;
  std::vector<SidxBuild> sidxs;
  std::set<std::string> brands;
  bool isCmaf = false;
  std::string metaHandler;        // hdlr in meta: "mdir" / "mdta"
  std::vector<std::string> keys;  // mdta keys
  Json tags = Json::object();
  std::string creationTime;
  uint32_t fragmentTreeCount = 0;
  std::map<std::string, int> findingCount;

  // walker (Isobmff.cpp)
  void walk(uint64_t start, uint64_t end, int depth, Node* parent, const std::string& parentType);
  void parseBox(const BoxHeader& h, uint64_t boxEnd, int depth, Node* node, Node* parentNode, const std::string& parentType);
  void parseSampleEntries(const BoxHeader& h, uint64_t boxEnd, int depth, Node* node, uint32_t count);
  void parseSampleEntry(const BoxHeader& h, uint64_t boxEnd, int depth, Node* node);
  void addChild(Node* parent, Node&& child);
  bool readPayload(const BoxHeader& h, uint64_t boxEnd, std::vector<uint8_t>* buf, size_t maxBytes = 0);
  void finding(Severity sev, const std::string& code, const std::string& message, uint64_t offset = UINT64_MAX,
               Json details = Json(), int maxPerCode = 50);
  void decodeIlstItem(const BoxHeader& h, uint64_t boxEnd, int depth, Node* node);

  // analysis (IsobmffAnalyze.cpp)
  void finalize();
  void analyzeTrack(TrackBuild& t);
  void buildFragments();
  void checkMovieLevel();
  void fillDescriptor();
  // Iterates all samples of a track (moov table then fragments). visitor returns false to stop.
  template <typename Visitor>
  void iterateSamples(const TrackBuild& t, Visitor&& visitor) const;
  uint64_t moovSampleCount(const TrackBuild& t) const;
};

}  // namespace mats::container
