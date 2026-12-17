#pragma once
// Common data model of the native container parsers (ISOBMFF / EBML / RIFF / MXF detection).
// Qt-free; consumed by the GUI structure tree, hex view, reports and QC.
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/FrameSource.h"
#include "mats/core/Json.h"
#include "mats/core/Status.h"

namespace mats::container {

enum class ContainerFormat { Unknown = 0, ISOBMFF, EBML, RIFF_AVI, RIFF_WAVE, MXF };
const char* containerFormatName(ContainerFormat f);  // "isobmff", "ebml", "riff_avi", "riff_wave", "mxf", "unknown"

// One structural element (ISOBMFF box, EBML element, RIFF chunk, MXF KLV) for the GUI tree + hex view.
struct Node {
  std::string type;        // box 4CC ("moov"), EBML element name ("Cluster"), RIFF chunk id ("LIST:movi", "avih")
  std::string name;        // human readable ("Movie Box")
  uint64_t offset = 0;     // absolute file offset of the header
  uint64_t size = 0;       // total size incl. header (clamped to the parent/file when the declared size lies)
  uint64_t headerSize = 0;
  Json fields;             // decoded fields (ordered object), may be null for containers
  std::vector<Node> children;
  bool truncated = false;  // declared size exceeded parent/file or payload could not be read
  std::string note;        // free text ("payload elided", "unknown box", error text)

  uint64_t payloadOffset() const { return offset + headerSize; }
  uint64_t payloadSize() const { return size > headerSize ? size - headerSize : 0; }
  // Path lookup: "moov/trak[1]/mdia/minf/stbl/stsd" ([n] = n-th child of that type, 0-based; default 0).
  // A leading "/" is ignored. Returns nullptr when not found.
  const Node* find(const std::string& path) const;
  Node* find(const std::string& path);
  const Node* findChild(const std::string& type, size_t index = 0) const;
  size_t countChildren(const std::string& type) const;
  size_t nodeCount() const;  // nodes in subtree incl. self
  Json toJson(bool includeChildren = true) const;
};
Json toJson(const Node& tree);  // same as tree.toJson(true)

// One sample / frame / chunk of a track.
struct SampleInfo {
  uint64_t index = 0;        // 0-based within the track
  uint64_t offset = 0;       // absolute file offset of the sample data
  uint32_t size = 0;
  int64_t dts = 0;           // decode time (track ticks)
  int64_t cts = 0;           // composition/presentation time (track ticks)
  uint32_t duration = 0;     // ticks
  bool sync = false;
  uint32_t flags = 0;        // ISOBMFF sample_flags (trun/tfhd/trex form; 0x10000 = non-sync) / EBML block flags / AVI idx1 flags
  uint32_t descriptionIndex = 1;  // stsd index (ISOBMFF), 1 otherwise
  Json toJson() const;
};

struct TrackInfo {
  uint32_t id = 0;                      // track_ID / TrackNumber / AVI stream number
  int index = -1;                       // 0-based order of appearance
  StreamDescriptor::Kind kind = StreamDescriptor::Kind::Unknown;
  std::string handler;                  // ISOBMFF handler_type ("vide"), EBML TrackType name, AVI fccType
  std::string sampleEntry;              // sample entry 4CC / EBML CodecID / AVI fccHandler or wFormatTag text
  std::string codec;                    // canonical: "h264","hevc","av1","vp9","vp8","mpeg4","mpeg2video","aac","ac3","eac3","opus","vorbis","mp3","mp2","pcm_s16le","flac","dvb_subtitle","webvtt","tx3g",...
  std::string codecString;              // RFC 6381: "avc1.64001F", "hvc1.1.6.L93.B0", "av01.0.08M.08", "mp4a.40.2", "ec-3", "Opus"
  uint32_t timescale = 0;               // ticks per second of dts/cts/duration
  uint64_t duration = 0;                // ticks
  double durationSec = 0.0;
  int width = 0, height = 0;
  double frameRate = 0.0;               // derived from sample deltas / DefaultDuration / dwRate/dwScale
  int sampleRate = 0, channels = 0, bitsPerSample = 0;
  std::string language;                 // ISO 639-2 ("eng", "und") or BCP 47
  std::string name;
  uint64_t sampleCount = 0;             // samples / frames / chunks (incl. fragments)
  uint64_t keyFrameCount = 0;
  uint64_t totalBytes = 0;
  double avgBitrate = 0.0;              // bit/s over the track duration
  double maxBitrate = 0.0;              // bit/s, maximum over sliding 1 s windows
  uint32_t maxSampleSize = 0;
  uint32_t avgSampleSize = 0;
  uint32_t maxGop = 0;                  // max distance (in samples) between consecutive sync samples
  int64_t editOffsetTicks = 0;          // elst media_time of the first non-empty edit (track ticks); 0 if none
  int64_t emptyEditTicks = 0;           // leading empty edit duration (movie ticks)
  bool hasEditList = false;
  bool isDefault = true, isForced = false, isEnabled = true;
  bool encrypted = false;
  std::string encryptionScheme;         // "cenc", "cbcs", ... (ISOBMFF) / "aes" (EBML)
  bool fragmented = false;              // samples come (also) from movie fragments
  uint32_t fragmentCount = 0;
  int64_t firstDts = 0;
  int64_t minCts = 0;
  Json codecConfig;                     // decoded avcC/hvcC/av1C/esds/dOps/dac3/dec3/vpcC/dfLa/WAVEFORMATEX/BITMAPINFOHEADER...
  Json extra;                           // per-format extras (sample entry fields, EBML Video/Audio fields, strh...)
  std::vector<SampleInfo> samples;      // filled when InspectorOptions::includeSampleTable (capped by maxSamplesPerTrack)
  Json toJson() const;
};

struct FragmentTrackRun {
  uint32_t trackId = 0;
  bool hasTfdt = false;
  uint64_t baseMediaDecodeTime = 0;     // tfdt (or implied from the previous fragment)
  uint32_t sampleCount = 0;
  uint64_t durationTicks = 0;
  uint64_t dataSize = 0;
  uint64_t dataOffset = 0;              // absolute offset of the first sample
  uint32_t firstSampleFlags = 0;
  bool firstSampleIsSync = false;
  uint32_t trunCount = 0;
};

struct FragmentInfo {
  uint64_t moofOffset = 0;
  uint64_t moofSize = 0;
  uint64_t mdatOffset = 0;              // 0 when no mdat follows the moof
  uint64_t mdatSize = 0;
  uint64_t size = 0;                    // moof + following mdat
  uint32_t sequenceNumber = 0;
  bool hasStyp = false;                 // a styp box preceded this fragment (segment start)
  std::vector<FragmentTrackRun> tracks;
  Json toJson() const;
};

struct InspectorOptions {
  uint64_t maxSamplesPerTrack = 100000;  // cap for TrackInfo::samples (0 = all); statistics always cover all samples
  bool includeSampleTable = false;       // fill TrackInfo::samples
  bool parseFragments = true;            // ISOBMFF: decode moof/traf/trun (false: moof nodes only, no fragment stats)
  int maxTreeDepth = 32;                 // recursion cap for all formats
  uint64_t maxClusters = 0;              // EBML: clusters scanned for statistics (0 = all)
  uint64_t maxChunks = 0;                // RIFF: movi chunks scanned for statistics (0 = all)
  size_t maxTreeNodes = 250000;          // overall node cap; payload-level nodes beyond it are elided
  uint32_t maxTreeClusters = 32;         // EBML: clusters whose blocks appear as child nodes (0 = none)
  uint32_t maxTreeMoviChunks = 2000;     // RIFF: movi chunk nodes kept in the tree
  uint32_t maxTreeFragments = 1000;      // ISOBMFF: moof subtrees kept in the tree (beyond: node without children)
  uint32_t maxTableEntriesInTree = 64;   // entries of stts/ctts/stsz/trun... listed in Node::fields
  bool verifyCrc = true;                 // EBML CRC-32 verification
  uint64_t maxBoxReadBytes = 64ull * 1024 * 1024;  // cap on bytes read for a single decoded box/element
};

struct ContainerReport {
  std::string path;
  uint64_t fileSize = 0;
  ContainerFormat format = ContainerFormat::Unknown;
  std::string brand;                    // ISOBMFF major brand / EBML DocType / RIFF form type ("AVI ", "WAVE", "RF64") / "MXF"
  std::vector<std::string> compatibleBrands;
  MediaDescriptor descriptor;           // as far as the container tells (no decoding)
  std::vector<TrackInfo> tracks;
  std::vector<FragmentInfo> fragments;
  Node root;                            // type "root"; children = top-level boxes/elements/chunks
  std::vector<Event> findings;          // category "Container"
  Json summary;                         // format specific summary (faststart, cmaf, hls, counts...)
  bool truncated = false;               // file ends inside a declared structure
  bool partial = false;                 // scanning stopped early (maxClusters/maxChunks)

  const TrackInfo* track(uint32_t id) const;
  bool hasFinding(const std::string& code) const;
  size_t findingCount(Severity minSeverity) const;
  Json toJson(bool includeTree = false) const;
};

// ------------------------------------------------------------------ utilities
// RFC 6381 codecs string from TrackInfo::codecConfig / sampleEntry (also used internally).
std::string codecStringRfc6381(const TrackInfo& t);
// mdhd packed ISO 639-2/T language (3 x 5 bit) -> "eng"; returns "" for 0.
std::string iso639FromPacked(uint16_t packed);
// Canonical codec id for an ISOBMFF sample entry 4CC (+ esds objectTypeIndication for mp4v/mp4a; 0 if none).
std::string codecFromSampleEntry(const std::string& fourcc, int objectTypeIndication = 0);
// Canonical codec id for a Matroska CodecID ("V_MPEG4/ISO/AVC" -> "h264").
std::string codecFromMatroskaId(const std::string& codecId);
// Canonical codec for AVI fccHandler/biCompression ("FMP4" -> "mpeg4") and WAVE format tags (0x55 -> "mp3").
std::string codecFromAviFourcc(const std::string& fourcc);
std::string codecFromWaveFormatTag(uint32_t formatTag, int bitsPerSample = 16, bool isFloat = false);
double fixed1616(uint32_t v);
double fixed88(uint16_t v);
// MP4/MOV time (seconds since 1904-01-01 UTC) -> "YYYY-MM-DDThh:mm:ssZ" ("" for 0).
std::string mp4TimeToIso(uint64_t secondsSince1904);
// Hex string of the first maxBytes bytes ("00 11 22 ..." uppercase, " .." appended when cut).
std::string hexPreview(const uint8_t* data, size_t size, size_t maxBytes = 64);
// Human readable ISOBMFF sample_flags decomposition.
Json decodeSampleFlags(uint32_t flags);
// Short name of the kind enum.
const char* kindName(StreamDescriptor::Kind k);

}  // namespace mats::container
