#pragma once
// AV1 bitstream syntax parser (AV1 Bitstream & Decoding Process Specification v1.0.0 with Errata 1):
// OBU layer (low overhead "Section 5" format, Annex B length delimited format, IVF container),
// sequence_header_obu, full uncompressed_header() with reference state tracking, tile group sizes,
// metadata OBUs (HDR_CLL, HDR_MDCV, ITU-T T.35, timecode, scalability). Pure syntax parsing, no decoding.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/codec/CodecCommon.h"
#include "mats/codec/CodecId.h"
#include "mats/codec/PictureInfo.h"

namespace mats {
namespace codec {

// OBU types (Section 6.2.2).
enum Av1ObuType : int {
  kAv1ObuSequenceHeader = 1,
  kAv1ObuTemporalDelimiter = 2,
  kAv1ObuFrameHeader = 3,
  kAv1ObuTileGroup = 4,
  kAv1ObuMetadata = 5,
  kAv1ObuFrame = 6,
  kAv1ObuRedundantFrameHeader = 7,
  kAv1ObuTileList = 8,
  kAv1ObuPadding = 15
};
// Frame types (Section 6.8.2).
enum Av1FrameType : int { kAv1KeyFrame = 0, kAv1InterFrame = 1, kAv1IntraOnlyFrame = 2, kAv1SwitchFrame = 3 };
// Metadata types (Section 6.7.1).
enum Av1MetadataType : int {
  kAv1MetadataHdrCll = 1,
  kAv1MetadataHdrMdcv = 2,
  kAv1MetadataScalability = 3,
  kAv1MetadataItutT35 = 4,
  kAv1MetadataTimecode = 5
};
// Reference frame names (LAST_FRAME = 1 ... ALTREF_FRAME = 7), index 0 = INTRA_FRAME.
enum Av1RefFrame : int {
  kAv1IntraFrame = 0, kAv1LastFrame = 1, kAv1Last2Frame = 2, kAv1Last3Frame = 3, kAv1GoldenFrame = 4,
  kAv1BwdrefFrame = 5, kAv1Altref2Frame = 6, kAv1AltrefFrame = 7
};
constexpr int kAv1NumRefFrames = 8;
constexpr int kAv1RefsPerFrame = 7;
constexpr int kAv1PrimaryRefNone = 7;
constexpr int kAv1MaxSegments = 8;
constexpr int kAv1SegLvlMax = 8;

const char* av1ObuTypeName(int type);          // "OBU_SEQUENCE_HEADER", "OBU_TEMPORAL_DELIMITER", ...
const char* av1FrameTypeName(int frameType);   // "KEY_FRAME", "INTER_FRAME", "INTRA_ONLY_FRAME", "SWITCH_FRAME"
const char* av1MetadataTypeName(int type);     // "HDR_CLL", "HDR_MDCV", "SCALABILITY", "ITUT_T35", "TIMECODE"
const char* av1RefFrameName(int refFrame);     // "INTRA_FRAME", "LAST_FRAME", ... "ALTREF_FRAME"
const char* av1InterpolationFilterName(int f); // "EIGHTTAP", "EIGHTTAP_SMOOTH", "EIGHTTAP_SHARP", "BILINEAR", "SWITCHABLE"
const char* av1TxModeName(int txMode);         // "ONLY_4X4", "TX_MODE_LARGEST", "TX_MODE_SELECT"
const char* av1RestorationTypeName(int t);     // "RESTORE_NONE", "RESTORE_WIENER", "RESTORE_SGRPROJ", "RESTORE_SWITCHABLE"
const char* av1GmTypeName(int t);              // "IDENTITY", "TRANSLATION", "ROTZOOM", "AFFINE"
const char* av1ChromaSamplePositionName(int p);// "CSP_UNKNOWN", "CSP_VERTICAL", "CSP_COLOCATED", "CSP_RESERVED"
std::string av1ProfileName(int seqProfile);    // 0 "Main", 1 "High", 2 "Professional"
std::string av1LevelString(int seqLevelIdx);   // 0 -> "2.0", 1 -> "2.1", ... 19 -> "7.3", 31 -> "Maximum parameters", else "Reserved"

// obu_header() + optional obu_size (Section 5.3).
struct Av1ObuHeader {
  bool forbiddenBit = false;
  int type = 0;
  bool extensionFlag = false;
  bool hasSizeField = false;
  bool reservedBit = false;
  int temporalId = 0;          // from obu_extension_header (0 when absent)
  int spatialId = 0;
  uint64_t obuSize = 0;        // payload size (leb128) when hasSizeField, else size derived by the caller
  size_t headerBytes = 0;      // bytes consumed by header + extension + size field
  Json toJson() const;
};
// Parses obu_header (+ extension, + leb128 obu_size when present). Returns false when truncated/invalid
// (forbidden bit set, leb128 longer than 8 bytes). *headerAndSizeBytes receives the consumed byte count.
bool parseAv1ObuHeader(const uint8_t* data, size_t size, Av1ObuHeader* out, size_t* headerAndSizeBytes);
// Reads a leb128 value (max 8 bytes). Returns false when truncated/malformed.
bool av1ReadLeb128(const uint8_t* data, size_t size, size_t* pos, uint64_t* value);

// IVF container file header (32 bytes).
struct IvfFileHeader {
  bool valid = false;
  std::string fourcc;          // "DKIF"
  int version = 0;
  int headerSize = 0;          // 32
  std::string codecFourcc;     // "AV01"
  int width = 0;
  int height = 0;
  uint32_t timebaseDen = 0;    // frame rate numerator ("rate")
  uint32_t timebaseNum = 0;    // frame rate denominator ("scale")
  uint32_t frameCount = 0;     // number of frames (may be 0 when unknown)
  double frameRate() const { return timebaseNum ? double(timebaseDen) / double(timebaseNum) : 0.0; }
  Json toJson() const;
};
bool parseIvfFileHeader(const uint8_t* data, size_t size, IvfFileHeader* out);

struct Av1TimingInfo {
  uint32_t numUnitsInDisplayTick = 0;
  uint32_t timeScale = 0;
  bool equalPictureInterval = false;
  uint32_t numTicksPerPictureMinus1 = 0;
  double frameRate() const;    // time_scale / num_units_in_display_tick (/ (num_ticks_per_picture_minus_1+1) when equal_picture_interval)
  Json toJson() const;
};

struct Av1DecoderModelInfo {
  int bufferDelayLengthMinus1 = 0;
  uint32_t numUnitsInDecodingTick = 0;
  int bufferRemovalTimeLengthMinus1 = 0;
  int framePresentationTimeLengthMinus1 = 0;
  Json toJson() const;
};

struct Av1OperatingPoint {
  uint32_t idc = 0;                    // operating_point_idc (12 bits)
  int seqLevelIdx = 0;
  int seqTier = 0;
  bool decoderModelPresent = false;    // decoder_model_present_for_this_op
  uint32_t decoderBufferDelay = 0;
  uint32_t encoderBufferDelay = 0;
  bool lowDelayModeFlag = false;
  bool initialDisplayDelayPresent = false;
  int initialDisplayDelayMinus1 = 0;
  std::string levelString() const { return av1LevelString(seqLevelIdx); }
  Json toJson() const;
};

struct Av1ColorConfig {
  bool highBitdepth = false;
  bool twelveBit = false;
  int bitDepth = 8;
  bool monoChrome = false;
  int numPlanes = 3;
  bool colorDescriptionPresent = false;
  int colorPrimaries = 2;
  int transferCharacteristics = 2;
  int matrixCoefficients = 2;
  bool colorRange = false;             // 0 = studio (limited) range, 1 = full range
  int subsamplingX = 1;
  int subsamplingY = 1;
  int chromaSamplePosition = 0;
  bool separateUvDeltaQ = false;
  const char* chromaFormatName() const;  // "4:2:0", "4:2:2", "4:4:4", "4:0:0"
  ColourDescription colourDescription() const;
  Json toJson() const;
};

struct Av1SequenceHeader {
  bool valid = false;
  int seqProfile = 0;
  bool stillPicture = false;
  bool reducedStillPictureHeader = false;
  bool timingInfoPresent = false;
  Av1TimingInfo timingInfo;
  bool decoderModelInfoPresent = false;
  Av1DecoderModelInfo decoderModelInfo;
  bool initialDisplayDelayPresent = false;
  std::vector<Av1OperatingPoint> operatingPoints;   // operating_points_cnt_minus_1 + 1 entries
  int frameWidthBits = 0;              // frame_width_bits_minus_1 + 1
  int frameHeightBits = 0;
  int maxFrameWidth = 0;               // max_frame_width_minus_1 + 1
  int maxFrameHeight = 0;
  bool frameIdNumbersPresent = false;
  int deltaFrameIdLengthMinus2 = 0;
  int additionalFrameIdLengthMinus1 = 0;
  bool use128x128Superblock = false;
  bool enableFilterIntra = false;
  bool enableIntraEdgeFilter = false;
  bool enableInterintraCompound = false;
  bool enableMaskedCompound = false;
  bool enableWarpedMotion = false;
  bool enableDualFilter = false;
  bool enableOrderHint = false;
  bool enableJntComp = false;
  bool enableRefFrameMvs = false;
  bool seqChooseScreenContentTools = false;
  int seqForceScreenContentTools = 2;  // 2 = SELECT_SCREEN_CONTENT_TOOLS
  bool seqChooseIntegerMv = false;
  int seqForceIntegerMv = 2;           // 2 = SELECT_INTEGER_MV
  int orderHintBits = 0;               // OrderHintBits (0 when order hints disabled)
  bool enableSuperres = false;
  bool enableCdef = false;
  bool enableRestoration = false;
  Av1ColorConfig colorConfig;
  bool filmGrainParamsPresent = false;

  std::string profileName() const { return av1ProfileName(seqProfile); }
  std::string levelString() const { return operatingPoints.empty() ? "unknown" : operatingPoints[0].levelString(); }
  int tier() const { return operatingPoints.empty() ? 0 : operatingPoints[0].seqTier; }
  int superblockSize() const { return use128x128Superblock ? 128 : 64; }
  int bitDepth() const { return colorConfig.bitDepth; }
  double frameRate() const { return timingInfoPresent ? timingInfo.frameRate() : 0.0; }
  Json toJson() const;
};

struct Av1TileInfo {
  bool uniformTileSpacing = true;
  int tileColsLog2 = 0;
  int tileRowsLog2 = 0;
  int tileCols = 1;
  int tileRows = 1;
  int sbCols = 0;                       // superblock columns of the frame
  int sbRows = 0;
  std::vector<int> miColStarts;         // TileCols + 1 entries (in 4x4 MI units)
  std::vector<int> miRowStarts;         // TileRows + 1 entries
  std::vector<int> tileWidthsSb;        // per column, in superblocks
  std::vector<int> tileHeightsSb;       // per row, in superblocks
  uint32_t contextUpdateTileId = 0;
  int tileSizeBytes = 4;                // tile_size_bytes_minus_1 + 1
  int numTiles() const { return tileCols * tileRows; }
  Json toJson() const;
};

struct Av1QuantizationParams {
  int baseQIdx = 0;
  int deltaQYDc = 0;
  bool diffUvDelta = false;
  int deltaQUDc = 0;
  int deltaQUAc = 0;
  int deltaQVDc = 0;
  int deltaQVAc = 0;
  bool usingQmatrix = false;
  int qmY = 0;
  int qmU = 0;
  int qmV = 0;
  Json toJson() const;
};

struct Av1SegmentationParams {
  bool enabled = false;
  bool updateMap = false;
  bool temporalUpdate = false;
  bool updateData = false;
  bool featureEnabled[kAv1MaxSegments][kAv1SegLvlMax] = {};
  int featureData[kAv1MaxSegments][kAv1SegLvlMax] = {};
  bool segIdPreSkip = false;
  int lastActiveSegId = 0;
  Json toJson() const;
};

struct Av1DeltaParams {
  bool deltaQPresent = false;
  int deltaQRes = 0;
  bool deltaLfPresent = false;
  int deltaLfRes = 0;
  bool deltaLfMulti = false;
  Json toJson() const;
};

struct Av1LoopFilterParams {
  int level[4] = {0, 0, 0, 0};          // loop_filter_level[0..3] (Y vertical, Y horizontal, U, V)
  int sharpness = 0;
  bool deltaEnabled = false;
  bool deltaUpdate = false;
  int refDeltas[kAv1NumRefFrames] = {1, 0, 0, 0, -1, 0, -1, -1};
  int modeDeltas[2] = {0, 0};
  Json toJson() const;
};

struct Av1CdefParams {
  int damping = 3;                      // cdef_damping_minus_3 + 3
  int bits = 0;
  int yPriStrength[8] = {};
  int ySecStrength[8] = {};
  int uvPriStrength[8] = {};
  int uvSecStrength[8] = {};
  Json toJson() const;
};

struct Av1LrParams {
  int frameRestorationType[3] = {0, 0, 0};  // RESTORE_NONE(0) / WIENER(1) / SGRPROJ(2) / SWITCHABLE(3)
  bool usesLr = false;
  int lrUnitShift = 0;
  int lrUvShift = 0;
  int loopRestorationSize[3] = {0, 0, 0};
  Json toJson() const;
};

struct Av1GlobalMotionParams {
  int gmType[kAv1NumRefFrames] = {};               // per ref frame (index 1..7 used): IDENTITY(0) TRANSLATION(1) ROTZOOM(2) AFFINE(3)
  int32_t gmParams[kAv1NumRefFrames][6] = {};      // WARPEDMODEL_PREC_BITS (16) fixed point
  Json toJson() const;
};

struct Av1FilmGrainParams {
  bool applyGrain = false;
  uint32_t grainSeed = 0;
  bool updateGrain = true;
  int filmGrainParamsRefIdx = 0;
  int numYPoints = 0;
  int pointYValue[16] = {};
  int pointYScaling[16] = {};
  bool chromaScalingFromLuma = false;
  int numCbPoints = 0;
  int pointCbValue[16] = {};
  int pointCbScaling[16] = {};
  int numCrPoints = 0;
  int pointCrValue[16] = {};
  int pointCrScaling[16] = {};
  int grainScalingMinus8 = 0;
  int arCoeffLag = 0;
  int arCoeffsYPlus128[24] = {};
  int arCoeffsCbPlus128[25] = {};
  int arCoeffsCrPlus128[25] = {};
  int arCoeffShiftMinus6 = 0;
  int grainScaleShift = 0;
  int cbMult = 0;
  int cbLumaMult = 0;
  int cbOffset = 0;
  int crMult = 0;
  int crLumaMult = 0;
  int crOffset = 0;
  bool overlapFlag = false;
  bool clipToRestrictedRange = false;
  Json toJson() const;
};

// uncompressed_header() (Section 5.9.2) plus derived state.
struct Av1FrameHeader {
  bool valid = false;
  // frame header OBU context
  int temporalId = 0;
  int spatialId = 0;
  // show_existing_frame path
  bool showExistingFrame = false;
  int frameToShowMapIdx = 0;
  uint32_t displayFrameId = 0;
  bool framePresentationTimePresent = false;
  uint32_t framePresentationTime = 0;
  // frame header
  int frameType = kAv1KeyFrame;
  bool frameIsIntra = true;
  bool showFrame = true;
  bool showableFrame = false;
  bool errorResilientMode = false;
  bool disableCdfUpdate = false;
  bool allowScreenContentTools = false;
  bool forceIntegerMv = false;
  uint32_t currentFrameId = 0;
  bool frameSizeOverrideFlag = false;
  uint32_t orderHint = 0;
  int primaryRefFrame = kAv1PrimaryRefNone;
  bool bufferRemovalTimePresent = false;
  std::vector<uint32_t> bufferRemovalTime;     // per operating point (UINT32_MAX when not signalled)
  uint32_t refreshFrameFlags = 0;
  uint32_t refOrderHint[kAv1NumRefFrames] = {};  // ref_order_hint[i] when signalled (error resilient), else RefOrderHint state
  // frame size
  int frameWidth = 0;                  // FrameWidth (downscaled when superres)
  int frameHeight = 0;
  int upscaledWidth = 0;               // UpscaledWidth
  int renderWidth = 0;
  int renderHeight = 0;
  bool renderAndFrameSizeDifferent = false;
  bool useSuperres = false;
  int superresDenom = 8;               // SuperresDenom (8 = no scaling)
  int miCols = 0;
  int miRows = 0;
  bool allowIntrabc = false;
  // references
  bool frameRefsShortSignaling = false;
  int lastFrameIdx = 0;
  int goldFrameIdx = 0;
  int refFrameIdx[kAv1RefsPerFrame] = {};
  uint32_t deltaFrameIdMinus1[kAv1RefsPerFrame] = {};
  uint32_t expectedFrameId[kAv1RefsPerFrame] = {};
  bool foundRef[kAv1RefsPerFrame] = {};         // frame_size_with_refs found_ref flags
  bool allowHighPrecisionMv = false;
  bool isFilterSwitchable = false;
  int interpolationFilter = 0;         // 0 EIGHTTAP, 1 EIGHTTAP_SMOOTH, 2 EIGHTTAP_SHARP, 3 BILINEAR, 4 SWITCHABLE
  bool isMotionModeSwitchable = false;
  bool useRefFrameMvs = false;
  uint32_t orderHints[kAv1NumRefFrames] = {};    // OrderHints[refFrame] (index 1..7)
  bool refFrameSignBias[kAv1NumRefFrames] = {};  // RefFrameSignBias[refFrame] (true = backward reference)
  bool disableFrameEndUpdateCdf = false;
  // coding tools
  Av1TileInfo tileInfo;
  Av1QuantizationParams quantization;
  Av1SegmentationParams segmentation;
  Av1DeltaParams delta;
  bool codedLossless = false;
  bool allLossless = false;
  bool losslessArray[kAv1MaxSegments] = {};
  Av1LoopFilterParams loopFilter;
  Av1CdefParams cdef;
  Av1LrParams lr;
  int txMode = 0;                      // 0 ONLY_4X4, 1 TX_MODE_LARGEST, 2 TX_MODE_SELECT
  bool txModeSelect = false;
  bool referenceSelect = false;
  bool skipModeAllowed = false;
  bool skipModePresent = false;
  int skipModeFrame[2] = {0, 0};
  bool allowWarpedMotion = false;
  bool reducedTxSet = false;
  Av1GlobalMotionParams globalMotion;
  Av1FilmGrainParams filmGrain;
  // derived
  bool hasBackwardReference = false;   // any RefFrameSignBias set (-> PictureType::B)
  size_t headerBits = 0;               // bits consumed by uncompressed_header()
  std::string error;                   // first syntax problem (empty when none)

  const char* frameTypeName() const { return av1FrameTypeName(frameType); }
  Json toJson() const;
};

// metadata_obu() content (last seen of each type is kept by the parser).
struct Av1MetadataTimecode {
  bool present = false;
  int countingType = 0;
  bool fullTimestampFlag = false;
  bool discontinuityFlag = false;
  bool cntDroppedFlag = false;
  int nFrames = 0;
  bool secondsPresent = false, minutesPresent = false, hoursPresent = false;
  int seconds = 0, minutes = 0, hours = 0;
  int timeOffsetLength = 0;
  uint32_t timeOffsetValue = 0;
  std::string toString() const;        // "hh:mm:ss:ff"
  Json toJson() const;
};
struct Av1Metadata {
  int metadataType = 0;
  int64_t streamOffset = -1;
  ContentLightLevel cll;               // HDR_CLL
  MasteringDisplayColourVolume mdcv;   // HDR_MDCV (converted to 0.00002 / 0.0001 cd/m2 units; primaries order R,G,B as in AV1)
  int scalabilityModeIdc = -1;         // SCALABILITY
  T35UserData t35;                     // ITUT_T35
  Av1MetadataTimecode timecode;        // TIMECODE
  size_t payloadSize = 0;
  Json toJson() const;
};

// Summary of one temporal unit.
struct Av1TemporalUnitSummary {
  int64_t index = 0;
  int64_t byteOffset = 0;              // stream offset of the first byte (TD OBU / IVF frame header / Annex B temporal_unit_size)
  int64_t sizeBytes = 0;
  int obuCount = 0;
  int frameCount = 0;                  // frame headers (incl. show_existing_frame)
  int shownFrameType = -1;             // frame_type of the shown frame (-1 when no frame shown in this TU)
  bool showExisting = false;           // the shown frame is a show_existing_frame
  int baseQIdx = -1;                   // of the shown frame
  int tileCount = 0;                   // of the shown frame (or last coded frame)
  int superblockSize = 0;
  bool hasMetadata = false;
  int64_t pts = INT64_MIN;             // IVF frame timestamp when available
  Json toJson() const;
};

class BitReaderCursor;  // internal bit cursor (defined in Av1Parser.cpp)

// A completed coded frame (or show_existing_frame) in decode order.
struct Av1Picture {
  PictureInfo info;
  Av1FrameHeader frameHeader;
  int temporalUnitIndex = 0;
  std::vector<uint32_t> tileSizes;     // bytes per tile (tile_size_minus_1 + 1; the last tile of each tile group gets the remaining size)
  int64_t frameHeaderOffset = -1;      // stream offset of the OBU_FRAME / OBU_FRAME_HEADER
  int64_t frameDataBytes = 0;          // bytes of the frame header + tile group OBUs only (info.sizeBytes also includes preceding TD / sequence header / metadata OBUs and the IVF frame header)
  int tileGroupCount = 0;
  bool fromFrameObu = false;           // OBU_FRAME (header + tile group in one OBU)
  bool complete = true;                // false when tile groups were missing at the next frame header / flush
};

class Av1Parser {
 public:
  Av1Parser();
  // Av1LowOverhead / Av1AnnexB / Ivf; Unknown (default) = auto detect on the first bytes.
  void setFormat(StreamFormat f);
  StreamFormat format() const { return format_; }
  // Feeds stream bytes with arbitrary chunking; running absolute byte offsets are kept internally.
  void feed(const uint8_t* data, size_t size);
  // End of stream: emits the pending frame / temporal unit.
  void flush();
  // FIFO of completed frames in decode order.
  bool popPicture(Av1Picture* out);
  size_t pendingPictureCount() const { return out_.size(); }
  void reset();

  const Av1SequenceHeader* sequenceHeader() const { return haveSeq_ ? &seq_ : nullptr; }
  const Av1FrameHeader& lastFrameHeader() const { return lastFrameHeader_; }
  const IvfFileHeader& ivfHeader() const { return ivf_; }
  const Av1Metadata* metadata(int metadataType) const;  // last metadata of that type, nullptr when none
  Json headersJson() const;
  void encoderParameters(NameValueList* out) const;
  double frameRate() const;            // sequence header timing_info, else IVF timebase, else 0
  int width() const;
  int height() const;
  const EncoderInfo& encoderInfo() const { return encoder_; }
  int64_t parseErrorCount() const { return errors_; }
  const std::string& lastError() const { return lastError_; }
  int64_t temporalUnitCount() const { return tuCount_; }
  const std::vector<Av1TemporalUnitSummary>& temporalUnits() const { return tus_; }
  int64_t obuCount() const { return obuCount_; }
  int64_t frameHeaderCount() const { return frameHeaderCount_; }
  int64_t shownFrameCount() const { return shownCounter_; }
  int64_t bytesFed() const { return fed_; }

 private:
  struct RefSlot {
    bool valid = false;
    uint32_t frameId = 0;
    int frameType = 0;
    uint32_t orderHint = 0;
    int upscaledWidth = 0, frameWidth = 0, frameHeight = 0, renderWidth = 0, renderHeight = 0;
    uint32_t savedOrderHints[kAv1NumRefFrames] = {};
    int32_t gmParams[kAv1NumRefFrames][6] = {};
    int lfRefDeltas[kAv1NumRefFrames] = {1, 0, 0, 0, -1, 0, -1, -1};
    int lfModeDeltas[2] = {0, 0};
    bool featureEnabled[kAv1MaxSegments][kAv1SegLvlMax] = {};
    int featureData[kAv1MaxSegments][kAv1SegLvlMax] = {};
    Av1FilmGrainParams filmGrain;
    int baseQIdx = -1;
    bool showableFrame = false;
    int bitDepth = 8;
    int subsamplingX = 1, subsamplingY = 1;
  };
  struct Preamble {   // non frame OBUs (TD, sequence header, metadata, padding, IVF/Annex B framing) attributed to the next frame
    int64_t offset = -1;
    int64_t bytes = 0;
    int obuCount = 0;
    bool hasMetadata = false;
    bool hasHdr = false;
    bool hasCc = false;
    int ccPairs = 0;
    void clear() { *this = Preamble(); }
  };

  void detectFormat();
  void processBuffer(bool flushing);
  size_t processLowOverhead(const uint8_t* d, size_t n, int64_t base, bool flushing);
  size_t processAnnexB(const uint8_t* d, size_t n, int64_t base, bool flushing);
  size_t processIvf(const uint8_t* d, size_t n, int64_t base, bool flushing);
  void processTemporalUnitBytes(const uint8_t* d, size_t n, int64_t base, bool annexB);
  void processObu(const uint8_t* data, size_t size, int64_t streamOffset, int64_t streamBytes, bool sizeKnown);
  void addPreambleBytes(int64_t offset, int64_t bytes, int obuCount);
  void startTemporalUnit(int64_t offset);
  void finishTemporalUnit();
  void error(const std::string& msg);
  void frameError(const std::string& msg);

  bool parseSequenceHeader(const uint8_t* payload, size_t size, Av1SequenceHeader* out, std::string* err) const;
  bool parseUncompressedHeader(BitReaderCursor& br, const Av1ObuHeader& obu, Av1FrameHeader* fh);
  void parseFrameSize(BitReaderCursor& br, Av1FrameHeader* fh);
  void parseSuperresParams(BitReaderCursor& br, Av1FrameHeader* fh);
  void parseRenderSize(BitReaderCursor& br, Av1FrameHeader* fh);
  void parseFrameSizeWithRefs(BitReaderCursor& br, Av1FrameHeader* fh);
  void setFrameRefs(Av1FrameHeader* fh);
  void parseTileInfo(BitReaderCursor& br, Av1FrameHeader* fh);
  void parseQuantizationParams(BitReaderCursor& br, Av1FrameHeader* fh);
  void parseSegmentationParams(BitReaderCursor& br, Av1FrameHeader* fh);
  void parseLoopFilterParams(BitReaderCursor& br, Av1FrameHeader* fh);
  void parseCdefParams(BitReaderCursor& br, Av1FrameHeader* fh);
  void parseLrParams(BitReaderCursor& br, Av1FrameHeader* fh);
  void parseSkipModeParams(BitReaderCursor& br, Av1FrameHeader* fh);
  void parseGlobalMotionParams(BitReaderCursor& br, Av1FrameHeader* fh);
  void parseFilmGrainParams(BitReaderCursor& br, Av1FrameHeader* fh);
  int32_t readGlobalParam(BitReaderCursor& br, int type, int ref, int idx, const Av1FrameHeader* fh);
  int getRelativeDist(uint32_t a, uint32_t b) const;
  void setupPastIndependence(Av1FrameHeader* fh);
  void loadPrevious(Av1FrameHeader* fh);
  void updateReferences(const Av1FrameHeader& fh);
  bool parseTileGroup(const uint8_t* payload, size_t size, Av1Picture* pic, bool* frameDone);
  void parseMetadata(const uint8_t* payload, size_t size, int64_t streamOffset);
  void beginFrame(const Av1FrameHeader& fh, const Av1ObuHeader& obu, int64_t streamOffset, int64_t streamBytes);
  void emitPendingFrame(bool complete);

  StreamFormat format_ = StreamFormat::Unknown;
  bool formatFixed_ = false;
  std::vector<uint8_t> buf_;
  int64_t bufOffset_ = 0;              // stream offset of buf_[0]
  int64_t fed_ = 0;
  // IVF
  IvfFileHeader ivf_;
  bool ivfHeaderDone_ = false;
  // sequence / reference state
  Av1SequenceHeader seq_;
  bool haveSeq_ = false;
  RefSlot refs_[kAv1NumRefFrames];
  int32_t prevGmParams_[kAv1NumRefFrames][6] = {};
  Av1FrameHeader lastFrameHeader_;
  // pending frame
  bool frameOpen_ = false;
  Av1Picture pending_;
  int nextTileNum_ = 0;
  bool seenFrameHeader_ = false;
  // temporal units
  bool tuOpen_ = false;
  Av1TemporalUnitSummary curTu_;
  std::vector<Av1TemporalUnitSummary> tus_;
  int64_t tuCount_ = 0;
  Preamble preamble_;
  int64_t lastConsumedEnd_ = 0;
  // outputs
  std::deque<Av1Picture> out_;
  int64_t shownCounter_ = 0;
  int64_t obuCount_ = 0;
  int64_t frameHeaderCount_ = 0;
  // metadata
  std::vector<Av1Metadata> metadata_;  // last of each type
  EncoderInfo encoder_;
  // diagnostics
  int64_t errors_ = 0;
  std::string lastError_;
};

// Parses a sequence_header_obu payload (bytes after the OBU header / size field).
bool parseAv1SequenceHeaderObu(const uint8_t* payload, size_t size, Av1SequenceHeader* out);

}  // namespace codec
}  // namespace mats
