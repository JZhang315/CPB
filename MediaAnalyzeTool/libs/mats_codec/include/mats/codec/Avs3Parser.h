#pragma once
// AVS3 video elementary stream header parser (GB/T 33475.2-2020 / IEEE 1857.10, Main/Main10 profile syntax).
//
// Start-code based ES (00 00 01 xx): video_sequence_start 0xB0, video_sequence_end 0xB1, user_data 0xB2,
// intra_picture_header 0xB3, extension 0xB5, inter_picture_header 0xB6, video_edit 0xB7, patch start codes
// 0x00..0x8E, patch end 0x8F.
//
// Coverage / confidence (the syntax was implemented from the standard's structure as used by the reference
// decoders; it has NOT been validated against real encoder output - see docs/FEATURES.md):
//  - sequence_header(): parsed completely for Main (0x20) / Main10 (0x22). For other profiles (High 0x30/0x32,
//    reserved) parsing stops after the CU partition parameters; the rest is reported as unparsed (raw bytes).
//  - intra/inter picture_header(): parsed up to and including the chroma quant parameters (picture_qp,
//    deblocking parameters). Picture-level weight quant / ALF / later fields are not parsed. When library
//    pictures are enabled (library_stream_flag / library_picture_enable_flag) parsing stops after time_code.
//  - start-code emulation prevention inside headers is not undone (header syntax rarely produces it).
//  - extension_data(): sequence_display_extension (id 2) is parsed; other ids are recorded with their size only.
//  - patches: counted and sized; patch headers / data are not parsed.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/codec/CodecCommon.h"
#include "mats/codec/CodecId.h"
#include "mats/codec/Nal.h"
#include "mats/codec/PictureInfo.h"

namespace mats {
namespace codec {

// Start code values (the byte after 00 00 01).
enum Avs3StartCode : int {
  kAvs3PatchStartMin = 0x00,
  kAvs3PatchStartMax = 0x8E,
  kAvs3PatchEnd = 0x8F,
  kAvs3SequenceHeader = 0xB0,
  kAvs3SequenceEnd = 0xB1,
  kAvs3UserData = 0xB2,
  kAvs3IntraPictureHeader = 0xB3,
  kAvs3Extension = 0xB5,
  kAvs3InterPictureHeader = 0xB6,
  kAvs3VideoEdit = 0xB7,
};
enum Avs3Profile : int { kAvs3ProfileMain = 0x20, kAvs3ProfileMain10 = 0x22, kAvs3ProfileHigh = 0x30, kAvs3ProfileHigh10 = 0x32 };
// picture_coding_type of inter pictures.
enum Avs3PictureCodingType : int { kAvs3CodingTypeP = 1, kAvs3CodingTypeB = 2 };
constexpr int kAvs3MaxRplSets = 64;   // sanity limit for num_ref_pic_list_set
constexpr int kAvs3MaxRefPics = 17;   // sanity limit for num_of_ref_pic

const char* avs3StartCodeName(int code);       // "video_sequence_start_code", "patch_start_code", ...
std::string avs3ProfileName(int profileId);    // 0x20 "Main 8 bit", 0x22 "Main 10 bit", 0x30 "High 8 bit", 0x32 "High 10 bit"
std::string avs3LevelName(int levelId);        // 0x20 -> "4.0.30" (Annex B level table), "0x%02X (unknown)" otherwise
double avs3FrameRate(int frameRateCode);       // frame_rate_code -> fps (0 for forbidden/reserved)
const char* avs3AspectRatioName(int code);     // 1 "1:1 (SAR)", 2 "4:3", 3 "16:9", 4 "2.21:1"
const char* avs3ChromaFormatName(int code);    // 1 "4:2:0", 2 "4:2:2", else "reserved"
int avs3SamplePrecisionBits(int code);         // 1 -> 8, 2 -> 10, else 0
const char* avs3ExtensionName(int extensionId);

// reference_picture_list_set(list, rpls).
struct Avs3RefPicListSet {
  bool referenceToLibraryEnableFlag = false;
  int numOfRefPic = 0;
  std::vector<bool> libraryIndexFlag;        // per entry
  std::vector<int> codedValue;               // abs_delta_doi with sign applied / referenced_library_picture_index
  std::vector<int> deltaDoi;                 // derived DOI distance of each reference (differential coding accumulated); library entries: 0
  Json toJson() const;
};

struct Avs3SequenceHeader {
  bool valid = false;                 // fields up to max_dpb_minus1 parsed with consistent marker bits
  std::string error;
  std::vector<std::string> warnings;  // marker bit violations, reserved values
  int markerBitErrors = 0;
  int profileId = 0;
  int levelId = 0;
  bool progressiveSequence = false;
  bool fieldCodedSequence = false;
  bool libraryStreamFlag = false;
  bool libraryPictureEnableFlag = false;
  bool duplicateSequenceHeaderFlag = false;
  int horizontalSize = 0;
  int verticalSize = 0;
  int chromaFormat = 0;
  int samplePrecision = 0;
  int encodingPrecision = 0;          // Main10/High10 only (0 = not coded)
  int aspectRatio = 0;
  int frameRateCode = 0;
  uint32_t bitRateLower = 0;
  uint32_t bitRateUpper = 0;
  bool lowDelay = false;
  bool temporalIdEnableFlag = false;
  uint32_t bbvBufferSize = 0;
  int maxDpbMinus1 = 0;
  // reference picture list sets
  bool rplParsed = false;
  bool rpl1IndexExistFlag = false;
  bool rpl1SameAsRpl0Flag = false;
  std::vector<Avs3RefPicListSet> rpls[2];
  int numRefDefaultActiveMinus1[2] = {0, 0};
  // coding unit partition parameters
  bool partitionParsed = false;
  int log2LcuSizeMinus2 = 0;
  int log2MinCuSizeMinus2 = 0;
  int log2MaxPartRatioMinus2 = 0;
  int maxSplitTimesMinus6 = 0;
  int log2MinQtSizeMinus2 = 0;
  int log2MaxBtSizeMinus2 = 0;
  int log2MaxEqtSizeMinus3 = 0;
  // tool flags (Main / Main10 syntax)
  bool toolsParsed = false;
  bool weightQuantEnableFlag = false;
  bool loadSeqWeightQuantDataFlag = false;
  bool secondaryTransformEnableFlag = false;
  bool saoEnableFlag = false;
  bool alfEnableFlag = false;
  bool affineEnableFlag = false;
  bool smvdEnableFlag = false;
  bool ipcmEnableFlag = false;
  bool amvrEnableFlag = false;
  int numOfHmvpCand = 0;
  bool umveEnableFlag = false;
  bool emvrEnableFlag = false;
  bool ipfEnableFlag = false;
  bool tscpmEnableFlag = false;
  bool dtEnableFlag = false;
  int log2MaxDtSizeMinus4 = 0;
  bool pbtEnableFlag = false;
  int outputReorderDelay = 0;
  bool crossPatchLoopFilterEnableFlag = false;
  bool refColocatedPatchFlag = false;
  bool stablePatchFlag = false;
  bool uniformPatchFlag = false;
  int patchWidthMinus1 = 0;
  int patchHeightMinus1 = 0;
  // parse coverage
  int parsedBits = 0;                 // bits consumed by the parsed part of the payload
  int payloadBits = 0;                // payload size (after the start code) in bits
  std::string unparsedFrom;           // first syntax element that was not parsed ("" when complete)
  std::vector<uint8_t> raw;           // payload bytes (up to 256) for display of the unparsed remainder

  int bitDepth() const;               // luma/chroma sample bit depth from sample_precision
  int codingBitDepth() const;         // encoding_precision when present, else bitDepth()
  double frameRate() const { return avs3FrameRate(frameRateCode); }
  uint64_t bitRateBps() const { return ((uint64_t(bitRateUpper) << 18) | bitRateLower) * 400u; }
  uint64_t bbvBufferSizeBits() const { return uint64_t(bbvBufferSize) * 16u * 1024u; }
  int lcuSize() const { return 1 << (log2LcuSizeMinus2 + 2); }
  bool isMainProfile() const { return profileId == kAvs3ProfileMain || profileId == kAvs3ProfileMain10; }
  Json toJson() const;
};

struct Avs3PictureHeader {
  bool valid = false;                 // parsed through decode_order_index (picture type + DOI known)
  bool qpParsed = false;              // picture_qp available
  bool complete = false;              // parsed through the chroma quant parameters
  std::string error;
  std::vector<std::string> warnings;
  bool intra = true;                  // intra_picture_header (0xB3) vs inter_picture_header (0xB6)
  bool randomAccessDecodableFlag = true;  // inter only
  uint32_t bbvDelay = 0;
  int pictureCodingType = 0;          // inter only: 1 P, 2 B
  bool timeCodeFlag = false;          // intra only
  uint32_t timeCode = 0;
  int decodeOrderIndex = 0;
  int libraryPictureIndex = -1;
  int temporalId = 0;
  int pictureOutputDelay = 0;
  int bbvCheckTimes = 0;
  bool progressiveFrame = true;
  int pictureStructure = 1;
  bool topFieldFirst = false;
  bool repeatFirstField = false;
  bool topFieldPictureFlag = false;
  // reference picture lists
  bool refPicListSetFlag[2] = {false, false};  // true: set taken from the sequence header
  int refPicListSetIdx[2] = {-1, -1};
  Avs3RefPicListSet rpl[2];                    // explicit (flag 0) or copied from the sequence header (flag 1)
  bool numRefIdxActiveOverrideFlag = false;
  int numRefIdxActive[2] = {0, 0};
  // quantisation / loop filter
  bool fixedPictureQpFlag = false;
  int pictureQp = -1;
  bool loopFilterDisableFlag = false;
  bool loopFilterParameterFlag = false;
  int alphaCOffset = 0;
  int betaOffset = 0;
  bool chromaQuantParamDisableFlag = true;
  int chromaQuantParamDeltaCb = 0;
  int chromaQuantParamDeltaCr = 0;
  // parse coverage
  int parsedBits = 0;
  int payloadBits = 0;
  std::string unparsedFrom;
  std::vector<uint8_t> raw;           // payload bytes (up to 64)

  mats::PictureType pictureType() const;  // I / P / B (Unknown for reserved picture_coding_type)
  const char* typeName() const;           // "I", "P", "B", "reserved"
  Json toJson() const;
};

struct Avs3SequenceDisplayExtension {
  bool valid = false;
  int videoFormat = 5;
  bool sampleRange = false;
  bool colourDescription = false;
  int colourPrimaries = 2;
  int transferCharacteristics = 2;
  int matrixCoefficients = 2;
  int displayHorizontalSize = 0;
  int displayVerticalSize = 0;
  bool tdModeFlag = false;
  int tdPackingMode = 0;
  bool viewReverseFlag = false;
  Json toJson() const;
};

struct Avs3ExtensionInfo {
  int extensionId = 0;
  size_t sizeBytes = 0;
  int64_t streamOffset = -1;
  Json toJson() const;
};

// Parses sequence_header() from the payload following the 00 00 01 B0 start code.
// Returns false when the fixed part (up to max_dpb_minus1) is truncated or inconsistent (out->error).
bool parseAvs3SequenceHeader(const uint8_t* payload, size_t size, Avs3SequenceHeader* out);
// Parses intra (startCode 0xB3) / inter (0xB6) picture_header() from the payload after the start code.
// seq may be nullptr (no sequence header yet): parsing then stops after the sequence independent fields.
bool parseAvs3PictureHeader(const uint8_t* payload, size_t size, int startCode, const Avs3SequenceHeader* seq,
                            Avs3PictureHeader* out);
// sequence_display_extension() from the extension payload (first 4 bits = extension_id 2).
bool parseAvs3SequenceDisplayExtension(const uint8_t* payload, size_t size, Avs3SequenceDisplayExtension* out);

// Detection helper for detectVideoCodec(): scans the first start codes of an ES.
// 10 = valid AVS3 sequence header (known profile, all marker bits set); 5 = several inter picture start
// codes (0xB6, never used by MPEG-1/2) without a sequence header; 0 = no AVS3 evidence.
int avs3ProbeStream(const uint8_t* data, size_t size);

// One coded picture: picture header + patches (+ preceding sequence header / extensions / user data).
struct Avs3Picture {
  PictureInfo info;
  Avs3PictureHeader header;
  bool sequenceHeaderBefore = false;
  int patchCount = 0;
  int extensionCount = 0;
  int userDataCount = 0;
  bool sequenceEnd = false;       // video_sequence_end_code follows the picture
  int64_t decodeOrderIndexFull = -1;  // decode_order_index with 256 wrap-arounds accumulated
};

class Avs3Parser {
 public:
  Avs3Parser();
  // Raw ES bytes, arbitrary chunking.
  void feed(const uint8_t* data, size_t size);
  // End of stream: emits the last picture.
  void flush();
  bool popPicture(Avs3Picture* out);
  size_t pendingPictureCount() const { return out_.size(); }
  void reset();

  const Avs3SequenceHeader* sequenceHeader() const { return haveSeq_ ? &seq_ : nullptr; }
  const Avs3SequenceDisplayExtension* sequenceDisplayExtension() const { return display_.valid ? &display_ : nullptr; }
  const Avs3PictureHeader& lastPictureHeader() const { return lastPic_; }
  Json headersJson() const;
  void encoderParameters(NameValueList* out) const;
  double frameRate() const;
  int width() const;
  int height() const;
  const EncoderInfo& encoderInfo() const { return encoder_; }
  int64_t parseErrorCount() const { return errors_; }
  const std::string& lastError() const { return lastError_; }
  int64_t sequenceHeaderCount() const { return seqCount_; }
  int64_t pictureCount() const { return picCount_; }
  int64_t patchCount() const { return patchTotal_; }
  int64_t unitCount() const { return unitCount_; }
  int64_t bytesFed() const { return splitter_.bytesFed(); }

 private:
  void onUnit(const AnnexBSplitter::Output& o);
  void finishPicture(int64_t endOffset);
  void error(const std::string& msg, Avs3Picture* pic = nullptr);

  AnnexBSplitter splitter_;
  Avs3SequenceHeader seq_;
  bool haveSeq_ = false;
  Avs3SequenceDisplayExtension display_;
  std::vector<Avs3ExtensionInfo> extensions_;   // last occurrence of each extension id
  Avs3PictureHeader lastPic_;
  EncoderInfo encoder_;
  std::string userDataText_;
  // picture assembly
  bool picOpen_ = false;
  bool picEnded_ = false;           // sequence end seen: the picture is closed at the next unit
  Avs3Picture cur_;
  int64_t curStart_ = -1;
  bool afterPictureHeader_ = false; // B5/B2 belong to the open picture
  int64_t preambleStart_ = -1;      // first byte of sequence header / extension / user data preceding a picture
  int preambleUnits_ = 0;
  bool preambleSeq_ = false;
  int preambleExt_ = 0;
  int preambleUser_ = 0;
  int preambleErrors_ = 0;
  std::string preambleLastError_;
  int prevDoi_ = -1;
  int64_t doiCycles_ = 0;
  // statistics
  int64_t seqCount_ = 0;
  int64_t picCount_ = 0;
  int64_t patchTotal_ = 0;
  int64_t unitCount_ = 0;
  int64_t iCount_ = 0, pCount_ = 0, bCount_ = 0;
  int qpMin_ = -1, qpMax_ = -1;
  int maxTemporalId_ = 0;
  int maxPatches_ = 0;
  int64_t errors_ = 0;
  std::string lastError_;
  std::deque<Avs3Picture> out_;
};

}  // namespace codec
}  // namespace mats
