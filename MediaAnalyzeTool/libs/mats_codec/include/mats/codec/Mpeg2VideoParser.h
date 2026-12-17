#pragma once
// MPEG-1 / MPEG-2 video elementary stream syntax parser (ISO/IEC 11172-2, ISO/IEC 13818-2):
// sequence / GOP / picture headers and extensions, user data (A/53 captions), slice quantiser statistics,
// picture (frame) assembly with field pairing.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/codec/CodecCommon.h"
#include "mats/codec/PictureInfo.h"

namespace mats {
namespace codec {

// Start code values (the byte following 0x000001).
enum Mpeg2StartCode : int {
  kMpeg2ScPicture = 0x00,
  kMpeg2ScSliceMin = 0x01,
  kMpeg2ScSliceMax = 0xAF,
  kMpeg2ScUserData = 0xB2,
  kMpeg2ScSequenceHeader = 0xB3,
  kMpeg2ScSequenceError = 0xB4,
  kMpeg2ScExtension = 0xB5,
  kMpeg2ScSequenceEnd = 0xB7,
  kMpeg2ScGroup = 0xB8
};

// extension_start_code_identifier values.
enum Mpeg2ExtensionId : int {
  kMpeg2ExtSequence = 1,
  kMpeg2ExtSequenceDisplay = 2,
  kMpeg2ExtQuantMatrix = 3,
  kMpeg2ExtCopyright = 4,
  kMpeg2ExtSequenceScalable = 5,
  kMpeg2ExtPictureDisplay = 7,
  kMpeg2ExtPictureCoding = 8,
  kMpeg2ExtPictureSpatialScalable = 9,
  kMpeg2ExtPictureTemporalScalable = 10,
  kMpeg2ExtCameraParameters = 11,
  kMpeg2ExtItuT = 12
};

// Table helpers.
const char* mpeg2StartCodeName(int code);                 // "picture_start_code", "slice", "sequence_header_code"...
const char* mpeg2ExtensionName(int identifier);
const char* mpeg2ProfileName(int profile);                // 1 High, 2 Spatially Scalable, 3 SNR Scalable, 4 Main, 5 Simple
const char* mpeg2LevelName(int level);                    // 4 High, 6 High 1440, 8 Main, 10 Low
// profile_and_level_indication (8 bits incl. escape bit) -> "Main@Main", "4:2:2@High", "Multi-view@Main"...
std::string mpeg2ProfileLevelString(int profileAndLevelIndication);
// frame_rate_code 1..8 with frame_rate_extension_n/d -> fps (0 when invalid)
double mpeg2FrameRate(int frameRateCode, int extN = 0, int extD = 0);
const char* mpeg2AspectRatioName(int code);               // MPEG-2: 1 "1:1 (square sample)", 2 "4:3", 3 "16:9", 4 "2.21:1"
double mpeg1PelAspectRatio(int code);                     // MPEG-1 pel_aspect_ratio table (height/width), 0 when invalid
const char* mpeg2ChromaFormatName(int chromaFormat);      // 1 "4:2:0", 2 "4:2:2", 3 "4:4:4"
const char* mpeg2PictureStructureName(int pictureStructure);  // 1 "Top field", 2 "Bottom field", 3 "Frame"
const char* mpeg2PictureCodingTypeName(int type);         // 1 "I", 2 "P", 3 "B", 4 "D"
const char* mpeg2ScalableModeName(int mode);
// quantiser_scale_code (1..31) -> quantiser_scale (Table 7-6) for q_scale_type 0 / 1
int mpeg2QuantiserScale(int code, bool qScaleType);

struct Mpeg2SequenceHeader {
  bool valid = false;
  int horizontalSizeValue = 0;      // 12 bits
  int verticalSizeValue = 0;        // 12 bits
  int aspectRatioInformation = 0;   // 4 bits
  int frameRateCode = 0;            // 4 bits
  uint32_t bitRateValue = 0;        // 18 bits (0x3FFFF = variable)
  bool markerBit = false;
  int vbvBufferSizeValue = 0;       // 10 bits
  bool constrainedParametersFlag = false;
  bool loadIntraQuantiserMatrix = false;
  uint8_t intraQuantiserMatrix[64] = {0};     // zigzag order, only valid when loaded
  bool loadNonIntraQuantiserMatrix = false;
  uint8_t nonIntraQuantiserMatrix[64] = {0};
  Json toJson() const;
};

struct Mpeg2SequenceExtension {
  bool valid = false;
  int profileAndLevelIndication = 0;  // 8 bits
  bool escapeBit = false;
  int profile = 0;                    // 3 bits (when escapeBit = 0)
  int level = 0;                      // 4 bits
  bool progressiveSequence = false;
  int chromaFormat = 1;               // 1 4:2:0, 2 4:2:2, 3 4:4:4
  int horizontalSizeExtension = 0;    // 2 bits
  int verticalSizeExtension = 0;      // 2 bits
  int bitRateExtension = 0;           // 12 bits
  bool markerBit = false;
  int vbvBufferSizeExtension = 0;     // 8 bits
  bool lowDelay = false;
  int frameRateExtensionN = 0;        // 2 bits
  int frameRateExtensionD = 0;        // 5 bits
  std::string profileLevelString() const { return mpeg2ProfileLevelString(profileAndLevelIndication); }
  Json toJson() const;
};

struct Mpeg2SequenceDisplayExtension {
  bool valid = false;
  int videoFormat = 5;
  bool colourDescription = false;
  int colourPrimaries = 2;
  int transferCharacteristics = 2;
  int matrixCoefficients = 2;
  int displayHorizontalSize = 0;      // 14 bits
  int displayVerticalSize = 0;        // 14 bits
  ColourDescription colour() const;
  Json toJson() const;
};

struct Mpeg2SequenceScalableExtension {
  bool valid = false;
  int scalableMode = 0;               // 0 data partitioning, 1 spatial, 2 SNR, 3 temporal
  int layerId = 0;
  // spatial scalability
  int lowerLayerPredictionHorizontalSize = 0;
  int lowerLayerPredictionVerticalSize = 0;
  int horizontalSubsamplingFactorM = 0, horizontalSubsamplingFactorN = 0;
  int verticalSubsamplingFactorM = 0, verticalSubsamplingFactorN = 0;
  // temporal scalability
  bool pictureMuxEnable = false;
  bool muxToProgressiveSequence = false;
  int pictureMuxOrder = 0;
  int pictureMuxFactor = 0;
  Json toJson() const;
};

struct Mpeg2GopHeader {
  bool valid = false;
  bool dropFrameFlag = false;
  int hours = 0, minutes = 0, seconds = 0, pictures = 0;
  bool closedGop = false;
  bool brokenLink = false;
  std::string timeCodeString() const;   // "hh:mm:ss:ff" (";" before ff when drop frame)
  Json toJson() const;
};

struct Mpeg2PictureHeader {
  bool valid = false;
  int temporalReference = 0;          // 10 bits
  int pictureCodingType = 0;          // 1 I, 2 P, 3 B, 4 D
  int vbvDelay = 0;                   // 16 bits (0xFFFF = variable)
  bool fullPelForwardVector = false;  // P/B (MPEG-1 semantics, must be 0 in MPEG-2)
  int forwardFCode = 0;               // 3 bits
  bool fullPelBackwardVector = false; // B
  int backwardFCode = 0;
  int extraInformationCount = 0;      // number of extra_information_picture bytes
  const char* codingTypeName() const { return mpeg2PictureCodingTypeName(pictureCodingType); }
  Json toJson() const;
};

struct Mpeg2PictureCodingExtension {
  bool valid = false;
  int fCode[2][2] = {{0, 0}, {0, 0}};  // [forward/backward][horizontal/vertical]
  int intraDcPrecision = 0;          // 0..3 -> 8..11 bits
  int pictureStructure = 3;          // 1 top field, 2 bottom field, 3 frame
  bool topFieldFirst = false;
  bool framePredFrameDct = false;
  bool concealmentMotionVectors = false;
  bool qScaleType = false;
  bool intraVlcFormat = false;
  bool alternateScan = false;
  bool repeatFirstField = false;
  bool chroma420Type = false;
  bool progressiveFrame = false;
  bool compositeDisplayFlag = false;
  bool vAxis = false;
  int fieldSequence = 0;
  bool subCarrier = false;
  int burstAmplitude = 0;
  int subCarrierPhase = 0;
  Json toJson() const;
};

struct Mpeg2QuantMatrixExtension {
  bool valid = false;
  bool loadIntraQuantiserMatrix = false;
  bool loadNonIntraQuantiserMatrix = false;
  bool loadChromaIntraQuantiserMatrix = false;
  bool loadChromaNonIntraQuantiserMatrix = false;
  uint8_t intraQuantiserMatrix[64] = {0};
  uint8_t nonIntraQuantiserMatrix[64] = {0};
  uint8_t chromaIntraQuantiserMatrix[64] = {0};
  uint8_t chromaNonIntraQuantiserMatrix[64] = {0};
  Json toJson() const;
};

struct Mpeg2PictureDisplayExtension {
  bool valid = false;
  int numberOfFrameCentreOffsets = 0;   // derived (1..3)
  int frameCentreHorizontalOffset[3] = {0, 0, 0};  // 16 bit signed, 1/16 sample units
  int frameCentreVerticalOffset[3] = {0, 0, 0};
  Json toJson() const;
};

struct Mpeg2CopyrightExtension {
  bool valid = false;
  bool copyrightFlag = false;
  int copyrightIdentifier = 0;
  bool originalOrCopy = false;
  uint64_t copyrightNumber = 0;   // 64 bits assembled from the three parts
  Json toJson() const;
};

// user_data() payload interpretation.
struct Mpeg2UserData {
  bool present = false;
  size_t size = 0;
  std::string text;           // printable text (encoder signatures)
  bool atscA53 = false;       // "GA94" user_identifier
  T35UserData cc;             // hasCcData / ccCount / cc608Count / cc708Count when A/53 cc_data present
  bool dvdCaptions = false;   // 0x43 0x43 0x01 0xF8 (DVD line 21 closed captions)
  bool scte20 = false;        // SCTE 20 style user data (best effort: user_data_type_code 0x03 after reserved byte pattern)
  bool hasCcData() const { return cc.hasCcData || dvdCaptions || scte20; }
  Json toJson() const;
};

// One coded picture (frame or paired fields) emitted by Mpeg2VideoParser.
struct Mpeg2Picture {
  PictureInfo info;
  Mpeg2PictureHeader header;                 // first (or only) field / frame picture header
  Mpeg2PictureCodingExtension codingExt;     // valid when hasCodingExt
  bool hasCodingExt = false;
  bool isFieldPair = false;
  Mpeg2PictureHeader secondFieldHeader;      // when isFieldPair
  Mpeg2PictureCodingExtension secondFieldCodingExt;
  int sliceCount = 0;
  int quantiserScaleCodeMin = -1;            // raw quantiser_scale_code (1..31) of each slice's first macroblock
  int quantiserScaleCodeMax = -1;
  double quantiserScaleCodeAvg = -1.0;
  double quantiserScaleAvg = -1.0;           // mapped through q_scale_type (Table 7-6)
  bool sequenceHeaderBefore = false;         // a sequence_header (+ extensions) precedes this picture in the AU
  bool gopHeaderBefore = false;
  Mpeg2GopHeader gop;                        // valid when gopHeaderBefore
  bool hasQuantMatrixExt = false;
  Mpeg2QuantMatrixExtension quantMatrixExt;
  bool hasPictureDisplayExt = false;
  Mpeg2PictureDisplayExtension displayExt;
  Mpeg2UserData userData;                    // merged flags of all user_data in the AU (text of the first)
  int userDataCount = 0;
  Json toJson() const;
};

// One-shot parsers (payload = bytes following the 4 byte start code). Return false on truncation / invalid values.
bool parseMpeg2SequenceHeader(const uint8_t* payload, size_t size, Mpeg2SequenceHeader* out);
bool parseMpeg2SequenceExtension(const uint8_t* payload, size_t size, Mpeg2SequenceExtension* out);
bool parseMpeg2SequenceDisplayExtension(const uint8_t* payload, size_t size, Mpeg2SequenceDisplayExtension* out);
bool parseMpeg2SequenceScalableExtension(const uint8_t* payload, size_t size, Mpeg2SequenceScalableExtension* out);
bool parseMpeg2GopHeader(const uint8_t* payload, size_t size, Mpeg2GopHeader* out);
bool parseMpeg2PictureHeader(const uint8_t* payload, size_t size, Mpeg2PictureHeader* out);
bool parseMpeg2PictureCodingExtension(const uint8_t* payload, size_t size, Mpeg2PictureCodingExtension* out);
bool parseMpeg2QuantMatrixExtension(const uint8_t* payload, size_t size, Mpeg2QuantMatrixExtension* out);
// Needs the sequence/picture context to derive number_of_frame_centre_offsets.
bool parseMpeg2PictureDisplayExtension(const uint8_t* payload, size_t size, bool progressiveSequence,
                                       const Mpeg2PictureCodingExtension& pce, Mpeg2PictureDisplayExtension* out);
bool parseMpeg2CopyrightExtension(const uint8_t* payload, size_t size, Mpeg2CopyrightExtension* out);
bool parseMpeg2UserData(const uint8_t* payload, size_t size, Mpeg2UserData* out);
// Returns the extension_start_code_identifier of an extension payload (-1 when empty).
int mpeg2ExtensionIdentifier(const uint8_t* payload, size_t size);

class Mpeg2VideoParser {
 public:
  Mpeg2VideoParser();
  ~Mpeg2VideoParser();
  Mpeg2VideoParser(const Mpeg2VideoParser&) = delete;
  Mpeg2VideoParser& operator=(const Mpeg2VideoParser&) = delete;
  Mpeg2VideoParser(Mpeg2VideoParser&&) = default;
  Mpeg2VideoParser& operator=(Mpeg2VideoParser&&) = default;

  // Feeds elementary stream bytes with arbitrary chunking (file blocks / PES payloads). Start code splitting is
  // done internally; byte offsets are relative to the first byte ever fed (reset() restarts at 0).
  void feed(const uint8_t* data, size_t size);
  // End of stream: emits the pending picture.
  void flush();
  // FIFO of completed pictures (decode order). Two field pictures of a frame are merged into one Mpeg2Picture.
  bool popPicture(Mpeg2Picture* out);
  size_t pendingPictures() const { return completed_.size(); }
  void reset();

  bool isMpeg1() const { return mpeg1_; }
  const Mpeg2SequenceHeader* sequenceHeader() const { return seq_.valid ? &seq_ : nullptr; }
  const Mpeg2SequenceExtension* sequenceExtension() const { return seqExt_.valid ? &seqExt_ : nullptr; }
  const Mpeg2SequenceDisplayExtension* sequenceDisplayExtension() const { return seqDisp_.valid ? &seqDisp_ : nullptr; }
  const Mpeg2SequenceScalableExtension* sequenceScalableExtension() const { return seqScal_.valid ? &seqScal_ : nullptr; }
  const Mpeg2GopHeader* lastGopHeader() const { return lastGop_.valid ? &lastGop_ : nullptr; }
  const Mpeg2PictureHeader* lastPictureHeader() const { return lastPic_.valid ? &lastPic_ : nullptr; }
  const Mpeg2PictureCodingExtension* lastPictureCodingExtension() const { return lastPce_.valid ? &lastPce_ : nullptr; }

  // {"sequence_header": {...}, "sequence_extension": {...}, "sequence_display_extension": {...},
  //  "sequence_scalable_extension": {...}, "gop_header": {...}, "last_picture_header": {...},
  //  "last_picture_coding_extension": {...}, "quant_matrix_extension": {...}, "picture_display_extension": {...},
  //  "copyright_extension": {...}, "user_data": {...}}  (only keys that were seen)
  Json headersJson() const;
  // Appends human readable rows (Profile/Level, Resolution, Aspect ratio, Frame rate, ...).
  void encoderParameters(NameValueList* out) const;
  double frameRate() const;        // 0 when unknown
  int width() const;               // horizontal_size incl. extension (0 when unknown)
  int height() const;
  int64_t bitRateBps() const;      // 0 when unknown or variable (0x3FFFF)
  bool bitRateVariable() const;
  int64_t vbvBufferSizeBits() const;
  const EncoderInfo& encoderInfo() const { return encoderInfo_; }
  int64_t parseErrorCount() const { return parseErrors_; }
  int64_t pictureCount() const { return pictureCounter_; }     // emitted frames (field pairs count once)
  int64_t codedPictureCount() const { return codedPictures_; } // coded pictures incl. individual fields
  int64_t sequenceHeaderCount() const { return seqHeaderCount_; }
  int64_t gopHeaderCount() const { return gopCount_; }
  int64_t userDataCount() const { return userDataCount_; }
  int64_t bytesFed() const { return bytesFed_; }

 private:
  struct Unit {
    int64_t startCodeOffset;   // absolute offset of 0x000001
    int code;                  // start code value
    const uint8_t* payload;    // bytes after the start code value
    size_t payloadSize;
  };
  struct PendingAu {
    bool open = false;
    int64_t startOffset = 0;
    int unitCount = 0;
    bool seqHeader = false;
    bool gopHeader = false;
    Mpeg2GopHeader gop;
    Mpeg2UserData userData;
    int userDataCount = 0;
    bool hasCc = false;
    int ccPairs = 0;
    bool hdr = false;
    bool anyUserData = false;
    int errors = 0;
    std::string lastError;
  };
  struct CurrentPicture {
    bool open = false;
    PendingAu au;
    Mpeg2PictureHeader header;
    Mpeg2PictureCodingExtension pce;
    bool hasPce = false;
    Mpeg2QuantMatrixExtension qme;
    bool hasQme = false;
    Mpeg2PictureDisplayExtension pde;
    bool hasPde = false;
    int sliceCount = 0;
    int64_t qsum = 0;
    int64_t qscaleSum = 0;
    int qmin = -1, qmax = -1;
    int64_t endOffset = 0;
  };

  void onUnit(const Unit& u);
  void handleExtension(const Unit& u);
  void handleSlice(const Unit& u);
  void finishPicture(int64_t endOffset);
  void emitFrame(Mpeg2Picture&& pic);
  void addError(const std::string& msg);
  void startAuIfNeeded(const Unit& u);

  std::vector<uint8_t> buffer_;
  int64_t bufferOffset_ = 0;      // absolute offset of buffer_[0]
  int64_t bytesFed_ = 0;
  bool haveStart_ = false;
  size_t scanPos_ = 0;

  Mpeg2SequenceHeader seq_;
  Mpeg2SequenceExtension seqExt_;
  Mpeg2SequenceDisplayExtension seqDisp_;
  Mpeg2SequenceScalableExtension seqScal_;
  Mpeg2GopHeader lastGop_;
  Mpeg2PictureHeader lastPic_;
  Mpeg2PictureCodingExtension lastPce_;
  Mpeg2QuantMatrixExtension lastQme_;
  Mpeg2PictureDisplayExtension lastPde_;
  Mpeg2CopyrightExtension lastCopyright_;
  Mpeg2UserData lastUserData_;
  EncoderInfo encoderInfo_;
  bool mpeg1_ = false;
  bool seqExtSeenAfterSeq_ = false;
  bool seqHeaderSeen_ = false;
  bool firstGopClosed_ = false;
  bool firstGopSeen_ = false;

  PendingAu pending_;
  CurrentPicture cur_;
  bool haveFirstField_ = false;
  Mpeg2Picture firstField_;
  std::deque<Mpeg2Picture> completed_;

  int64_t pictureCounter_ = 0;
  int64_t codedPictures_ = 0;
  int64_t seqHeaderCount_ = 0;
  int64_t gopCount_ = 0;
  int64_t userDataCount_ = 0;
  int64_t parseErrors_ = 0;
  int64_t trBase_ = 0;             // decode index base for temporal_reference -> displayIndex
  bool gopPendingForNextPicture_ = false;
  int lastTemporalReference_ = -1;
  std::string lastError_;
};

}  // namespace codec
}  // namespace mats
