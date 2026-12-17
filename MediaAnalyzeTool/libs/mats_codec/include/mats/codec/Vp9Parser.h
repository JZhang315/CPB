#pragma once
// VP9 bitstream header parser (VP9 Bitstream & Decoding Process Specification v0.6, 2016-03-31).
//  - framing: IVF container (codec fourcc "VP90") and raw frame chunks as delivered by containers
//    (WebM/MKV/MP4 packets): one chunk = one frame or one superframe (Annex B superframe index).
//  - full uncompressed_header() (Section 6.2): profile, show_existing_frame, frame type, refresh flags,
//    ref_frame_idx / sign bias, frame size / render size / frame_size_with_refs, interpolation filter,
//    color config, loop filter, quantization, segmentation, tile info, header_size_in_bytes.
//  - compressed header: skipped, only its size is recorded; tile sizes are read from the tile size markers.
//  - reference model: the 8 reference slots (RefFrameWidth/Height, bit depth, subsampling, frame type...) are
//    tracked and exposed per frame, so a DPB-like view can be built on top.
// Pure syntax parsing, no entropy decoding.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/codec/Av1Parser.h"  // IvfFileHeader / parseIvfFileHeader (shared IVF container helpers)
#include "mats/codec/CodecCommon.h"
#include "mats/codec/CodecId.h"
#include "mats/codec/PictureInfo.h"

namespace mats {
namespace codec {

constexpr int kVp9NumRefFrames = 8;   // NUM_REF_FRAMES
constexpr int kVp9RefsPerFrame = 3;   // REFS_PER_FRAME
constexpr int kVp9MaxSegments = 8;    // MAX_SEGMENTS
constexpr int kVp9SegLvlMax = 4;      // SEG_LVL_MAX
constexpr int kVp9MinTileWidthB64 = 4;
constexpr int kVp9MaxTileWidthB64 = 64;

// frame_type (Section 7.2).
enum Vp9FrameType : int { kVp9KeyFrame = 0, kVp9NonKeyFrame = 1 };
// color_space (Section 7.2.2).
enum Vp9ColorSpace : int {
  kVp9CsUnknown = 0, kVp9CsBt601 = 1, kVp9CsBt709 = 2, kVp9CsSmpte170 = 3, kVp9CsSmpte240 = 4,
  kVp9CsBt2020 = 5, kVp9CsReserved = 6, kVp9CsRgb = 7
};
// interp_filter (Section 7.2.7): literal_to_type maps the 2 bit literal onto these values.
enum Vp9InterpFilter : int {
  kVp9EightTapSmooth = 0, kVp9EightTap = 1, kVp9EightTapSharp = 2, kVp9Bilinear = 3, kVp9Switchable = 4
};
// Reference frame names: INTRA_FRAME 0, LAST_FRAME 1, GOLDEN_FRAME 2, ALTREF_FRAME 3.
enum Vp9RefFrame : int { kVp9IntraFrame = 0, kVp9LastFrame = 1, kVp9GoldenFrame = 2, kVp9AltrefFrame = 3 };

const char* vp9FrameTypeName(int frameType);   // "KEY_FRAME", "NON_KEY_FRAME"
const char* vp9ColorSpaceName(int cs);         // "CS_UNKNOWN", "CS_BT_601", ... "CS_RGB"
const char* vp9InterpFilterName(int f);        // "EIGHTTAP_SMOOTH", "EIGHTTAP", "EIGHTTAP_SHARP", "BILINEAR", "SWITCHABLE"
const char* vp9RefFrameName(int ref);          // "INTRA_FRAME", "LAST_FRAME", "GOLDEN_FRAME", "ALTREF_FRAME"
std::string vp9ProfileName(int profile);       // "Profile 0 (8 bit 4:2:0)", ...

// color_config() (Section 6.2.2) - effective values (inherited from earlier frames when not coded).
struct Vp9ColorConfig {
  bool coded = false;          // color_config() was present in this frame header
  int bitDepth = 8;
  bool tenOrTwelveBit = false; // profile >= 2 only
  int colorSpace = kVp9CsUnknown;
  int colorRange = 0;          // 0 studio swing, 1 full swing
  int subsamplingX = 1;
  int subsamplingY = 1;
  bool reservedZero = false;   // value of the reserved_zero bit (must be 0)
  const char* chromaFormatName() const;  // "4:2:0", "4:2:2", "4:4:0", "4:4:4"
  Json toJson() const;
};

// loop_filter_params() (Section 6.2.8) - effective values after this header.
struct Vp9LoopFilterParams {
  int level = 0;
  int sharpness = 0;
  bool deltaEnabled = false;
  bool deltaUpdate = false;
  bool updateRefDelta[4] = {false, false, false, false};
  bool updateModeDelta[2] = {false, false};
  int refDeltas[4] = {1, 0, -1, -1};   // INTRA, LAST, GOLDEN, ALTREF
  int modeDeltas[2] = {0, 0};
  Json toJson() const;
};

// quantization_params() (Section 6.2.9).
struct Vp9QuantizationParams {
  int baseQIdx = 0;
  int deltaQYDc = 0;
  int deltaQUvDc = 0;
  int deltaQUvAc = 0;
  bool lossless = false;       // base_q_idx == 0 and all deltas 0
  Json toJson() const;
};

// segmentation_params() (Section 6.2.11) - FeatureEnabled/FeatureData are persistent state.
struct Vp9SegmentationParams {
  bool enabled = false;
  bool updateMap = false;
  bool temporalUpdate = false;
  bool updateData = false;
  bool absOrDeltaUpdate = false;
  uint8_t treeProbs[7] = {255, 255, 255, 255, 255, 255, 255};
  uint8_t predProbs[3] = {255, 255, 255};
  bool featureEnabled[kVp9MaxSegments][kVp9SegLvlMax] = {};
  int featureData[kVp9MaxSegments][kVp9SegLvlMax] = {};
  Json toJson() const;
};

// tile_info() (Section 6.2.12).
struct Vp9TileInfo {
  int miCols = 0;
  int miRows = 0;
  int sb64Cols = 0;
  int sb64Rows = 0;
  int minLog2TileCols = 0;
  int maxLog2TileCols = 0;
  int tileColsLog2 = 0;
  int tileRowsLog2 = 0;
  int tileCols() const { return 1 << tileColsLog2; }
  int tileRows() const { return 1 << tileRowsLog2; }
  Json toJson() const;
};

// One frame(): uncompressed_header() + sizes of the compressed header and tile data.
struct Vp9FrameHeader {
  bool valid = false;          // uncompressed header parsed completely
  std::string error;           // first syntax problem (empty when none)
  std::vector<std::string> warnings;  // conformance problems that do not prevent parsing
  int frameMarker = 0;         // must be 2
  int profile = 0;
  bool showExistingFrame = false;
  int frameToShowMapIdx = 0;
  int frameType = kVp9KeyFrame;
  bool showFrame = true;
  bool errorResilientMode = false;
  bool intraOnly = false;
  int resetFrameContext = 0;
  int refreshFrameFlags = 0;   // 0xFF for key frames
  int refFrameIdx[kVp9RefsPerFrame] = {0, 0, 0};
  bool refFrameSignBias[4] = {false, false, false, false};  // indexed by Vp9RefFrame (LAST..ALTREF)
  int sizeFromRef = -1;        // frame_size_with_refs(): i of the first found_ref (frame size copied from slot ref_frame_idx[i]), -1 when coded explicitly
  int frameWidth = 0;
  int frameHeight = 0;
  bool renderAndFrameSizeDifferent = false;
  int renderWidth = 0;
  int renderHeight = 0;
  bool allowHighPrecisionMv = false;
  int interpFilter = kVp9EightTap;
  bool refreshFrameContext = false;
  bool frameParallelDecodingMode = false;
  int frameContextIdx = 0;     // as coded (before being forced to 0 for intra / error resilient frames)
  Vp9ColorConfig color;
  Vp9LoopFilterParams loopFilter;
  Vp9QuantizationParams quant;
  Vp9SegmentationParams segmentation;
  Vp9TileInfo tileInfo;
  int headerSizeInBytes = 0;   // size of compressed_header() (skipped)
  // sizes (bytes)
  int uncompressedHeaderBits = 0;
  int uncompressedHeaderBytes = 0;   // including trailing_bits()
  int64_t frameSizeBytes = 0;        // whole frame (uncompressed + compressed header + tile data)
  int64_t tileDataBytes = 0;
  std::vector<uint32_t> tileSizes;   // one entry per tile (last tile size derived from the frame size)

  bool frameIsIntra() const { return frameType == kVp9KeyFrame || intraOnly; }
  const char* typeName() const;      // "KEY_FRAME", "INTRA_ONLY", "INTER", "SHOW_EXISTING"
  Json toJson() const;
};

// State of one of the 8 reference slots (Section 8.10 reference frame update process).
struct Vp9RefSlot {
  bool valid = false;
  int64_t decodeIndex = -1;    // parser frame index of the frame that last refreshed this slot
  int frameType = kVp9KeyFrame;
  bool intraOnly = false;
  int width = 0;               // RefFrameWidth
  int height = 0;              // RefFrameHeight
  int bitDepth = 8;            // RefBitDepth
  int subsamplingX = 1;        // RefSubsamplingX
  int subsamplingY = 1;
  int baseQIdx = -1;
  bool shown = false;          // the refreshing frame had show_frame = 1
  Json toJson() const;
};

// Superframe index (Annex B.3), located at the end of a chunk.
struct Vp9SuperframeIndex {
  bool present = false;        // marker bytes found at both ends of the index
  bool valid = false;          // sizes consistent with the chunk size
  int framesInSuperframe = 0;
  int bytesPerFrameSize = 0;
  size_t indexBytes = 0;
  std::vector<uint32_t> frameSizes;
  std::string error;
  Json toJson() const;
};
// Parses a superframe index at the end of data[0..size). Returns true when an index is present (check ->valid
// for size consistency). Returns false when the chunk is a single frame.
bool parseVp9SuperframeIndex(const uint8_t* data, size_t size, Vp9SuperframeIndex* out);

// Detection helper for detectVideoCodec(): scores a raw VP9 chunk (one frame / superframe) starting at data[0].
// > 0 when the chunk starts with a VP9 key frame or intra-only frame (frame marker + sync code) or carries a
// consistent superframe index whose frames all start with a frame marker. 0 otherwise.
int vp9ProbeFrame(const uint8_t* data, size_t size);

// One frame emitted by Vp9Parser (decode order).
struct Vp9Picture {
  PictureInfo info;
  Vp9FrameHeader header;
  Vp9RefSlot refSlots[kVp9NumRefFrames];  // reference slot state AFTER this frame's refresh process
  int64_t chunkIndex = 0;                 // IVF frame / container packet index
  int frameInChunk = 0;                   // index inside the superframe
  int framesInChunk = 1;
  bool inSuperframe = false;
  int64_t containerPts = INT64_MIN;       // IVF frame pts (timebase of the IVF header) / caller supplied pts
};

class Vp9Parser {
 public:
  Vp9Parser();
  // StreamFormat::Ivf or StreamFormat::Vp9Raw; Unknown (default) = auto ("DKIF" signature -> IVF, else raw).
  void setFormat(StreamFormat f);
  StreamFormat format() const { return format_; }
  // IVF: arbitrary chunking. Raw: every call must carry exactly one complete frame or superframe (container packet).
  void feed(const uint8_t* data, size_t size);
  // Raw mode with a container timestamp (pts copied to Vp9Picture::containerPts / PictureInfo::pts).
  void feedChunk(const uint8_t* data, size_t size, int64_t pts);
  // End of stream (reports truncated IVF data).
  void flush();
  // FIFO of parsed frames in decode order.
  bool popPicture(Vp9Picture* out);
  size_t pendingPictureCount() const { return out_.size(); }
  void reset();

  const IvfFileHeader& ivfHeader() const { return ivf_; }
  const Vp9FrameHeader& lastFrameHeader() const { return last_; }
  const Vp9FrameHeader* lastKeyFrameHeader() const { return haveKey_ ? &lastKey_ : nullptr; }
  const Vp9RefSlot& refSlot(int i) const { return refs_[(i >= 0 && i < kVp9NumRefFrames) ? i : 0]; }
  Json headersJson() const;
  void encoderParameters(NameValueList* out) const;
  double frameRate() const;    // IVF header rate/scale, refined by IVF pts deltas; 0 when unknown
  int width() const;
  int height() const;
  const EncoderInfo& encoderInfo() const { return encoder_; }
  int64_t parseErrorCount() const { return errors_; }
  const std::string& lastError() const { return lastError_; }
  int64_t chunkCount() const { return chunkCount_; }
  int64_t frameCount() const { return frameCount_; }
  int64_t superframeCount() const { return superframeCount_; }
  int64_t hiddenFrameCount() const { return hiddenCount_; }
  int64_t shownFrameCount() const { return shownCount_; }
  int64_t showExistingCount() const { return showExistingCount_; }
  int64_t bytesFed() const { return fed_; }

 private:
  void detectFormat();
  void processIvf(bool flushing);
  void processChunk(const uint8_t* d, size_t n, int64_t streamOffset, int64_t overheadOffset, int64_t overheadBytes, int64_t pts);
  void parseFrame(const uint8_t* d, size_t n, Vp9FrameHeader* fh);
  bool parseUncompressedHeader(const uint8_t* d, size_t n, Vp9FrameHeader* fh);
  void setupPastIndependence();
  void error(const std::string& msg);

  StreamFormat format_ = StreamFormat::Unknown;
  StreamFormat fixedFormat_ = StreamFormat::Unknown;   // setFormat() value restored by reset()
  std::vector<uint8_t> buf_;
  int64_t bufOffset_ = 0;
  int64_t fed_ = 0;
  IvfFileHeader ivf_;
  bool ivfHeaderDone_ = false;
  int64_t pendingOverheadOffset_ = -1;   // IVF file header bytes attributed to the next frame
  int64_t pendingOverheadBytes_ = 0;
  int64_t lastPts_ = INT64_MIN;
  int64_t minPtsDelta_ = 0;
  // persistent decoder state
  Vp9RefSlot refs_[kVp9NumRefFrames];
  Vp9ColorConfig color_;
  Vp9LoopFilterParams loopFilter_;
  Vp9SegmentationParams segmentation_;
  int lastWidth_ = 0;
  int lastHeight_ = 0;
  bool haveKey_ = false;
  Vp9FrameHeader lastKey_;
  Vp9FrameHeader last_;
  // statistics
  int64_t chunkCount_ = 0;
  int64_t frameCount_ = 0;
  int64_t superframeCount_ = 0;
  int64_t hiddenCount_ = 0;
  int64_t shownCount_ = 0;
  int64_t showExistingCount_ = 0;
  int64_t keyCount_ = 0;
  int64_t intraOnlyCount_ = 0;
  int64_t errorResilientCount_ = 0;
  int qMin_ = -1, qMax_ = -1;
  int lfMin_ = -1, lfMax_ = -1;
  int maxTileCols_ = 0, maxTileRows_ = 0;
  bool usedSegmentation_ = false;
  bool usedLossless_ = false;
  bool usedSwitchableFilter_ = false;
  bool usedFrameParallel_ = false;
  int profilesSeen_ = 0;       // bit mask of profiles
  int64_t errors_ = 0;
  std::string lastError_;
  EncoderInfo encoder_;        // VP9 carries no in-band encoder signature (stays empty)
  std::deque<Vp9Picture> out_;
};

}  // namespace codec
}  // namespace mats
