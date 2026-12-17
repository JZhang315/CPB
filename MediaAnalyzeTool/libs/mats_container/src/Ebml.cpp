// EBML / Matroska / WebM parser.
#include "mats/container/Ebml.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <set>

#include "mats/container/Isobmff.h"
#include "mats/container/Riff.h"
#include "mats/core/Bytes.h"
#include "mats/core/Crc32.h"
#include "mats/core/StringUtil.h"

namespace mats::container {

namespace {

// Saturating int64 arithmetic: timestamps come straight from (possibly corrupt) files and must not overflow.
int64_t satAdd(int64_t a, int64_t b) {
  if (b > 0 && a > INT64_MAX - b) return INT64_MAX;
  if (b < 0 && a < INT64_MIN - b) return INT64_MIN;
  return a + b;
}
int64_t satSub(int64_t a, int64_t b) {
  if (b == INT64_MIN) return a >= 0 ? INT64_MAX : a - INT64_MIN;
  return satAdd(a, -b);
}
int64_t satMul(int64_t a, int64_t b) {
  if (a == 0 || b == 0) return 0;
  const bool neg = (a < 0) != (b < 0);
  const uint64_t ua = a < 0 ? uint64_t(0) - static_cast<uint64_t>(a) : static_cast<uint64_t>(a);
  const uint64_t ub = b < 0 ? uint64_t(0) - static_cast<uint64_t>(b) : static_cast<uint64_t>(b);
  if (ua > uint64_t(INT64_MAX) / ub) return neg ? INT64_MIN : INT64_MAX;
  const int64_t m = static_cast<int64_t>(ua * ub);
  return neg ? -m : m;
}
int64_t clampToI64(uint64_t v) { return v > uint64_t(INT64_MAX) ? INT64_MAX : static_cast<int64_t>(v); }

const EbmlElementInfo kRegistry[] = {
    // EBML header
    {0x1A45DFA3, "EBML", EbmlType::Master}, {0x4286, "EBMLVersion", EbmlType::Uint}, {0x42F7, "EBMLReadVersion", EbmlType::Uint},
    {0x42F2, "EBMLMaxIDLength", EbmlType::Uint}, {0x42F3, "EBMLMaxSizeLength", EbmlType::Uint}, {0x4282, "DocType", EbmlType::String},
    {0x4287, "DocTypeVersion", EbmlType::Uint}, {0x4285, "DocTypeReadVersion", EbmlType::Uint}, {0x4281, "DocTypeExtension", EbmlType::Master},
    {0x4283, "DocTypeExtensionName", EbmlType::String}, {0x4284, "DocTypeExtensionVersion", EbmlType::Uint},
    // global
    {0xEC, "Void", EbmlType::Binary}, {0xBF, "CRC-32", EbmlType::Binary},
    // segment
    {0x18538067, "Segment", EbmlType::Master},
    {0x114D9B74, "SeekHead", EbmlType::Master}, {0x4DBB, "Seek", EbmlType::Master}, {0x53AB, "SeekID", EbmlType::Binary}, {0x53AC, "SeekPosition", EbmlType::Uint},
    {0x1549A966, "Info", EbmlType::Master}, {0x73A4, "SegmentUID", EbmlType::Binary}, {0x7384, "SegmentFilename", EbmlType::Utf8},
    {0x3CB923, "PrevUID", EbmlType::Binary}, {0x3C83AB, "PrevFilename", EbmlType::Utf8}, {0x3EB923, "NextUID", EbmlType::Binary},
    {0x3E83BB, "NextFilename", EbmlType::Utf8}, {0x4444, "SegmentFamily", EbmlType::Binary}, {0x6924, "ChapterTranslate", EbmlType::Master},
    {0x69FC, "ChapterTranslateEditionUID", EbmlType::Uint}, {0x69BF, "ChapterTranslateCodec", EbmlType::Uint}, {0x69A5, "ChapterTranslateID", EbmlType::Binary},
    {0x2AD7B1, "TimestampScale", EbmlType::Uint}, {0x4489, "Duration", EbmlType::Float}, {0x4461, "DateUTC", EbmlType::Date},
    {0x7BA9, "Title", EbmlType::Utf8}, {0x4D80, "MuxingApp", EbmlType::Utf8}, {0x5741, "WritingApp", EbmlType::Utf8},
    // cluster
    {0x1F43B675, "Cluster", EbmlType::Master}, {0xE7, "Timestamp", EbmlType::Uint}, {0x5854, "SilentTracks", EbmlType::Master},
    {0x58D7, "SilentTrackNumber", EbmlType::Uint}, {0xA7, "Position", EbmlType::Uint}, {0xAB, "PrevSize", EbmlType::Uint},
    {0xA3, "SimpleBlock", EbmlType::Binary}, {0xA0, "BlockGroup", EbmlType::Master}, {0xA1, "Block", EbmlType::Binary},
    {0xA2, "BlockVirtual", EbmlType::Binary}, {0x75A1, "BlockAdditions", EbmlType::Master}, {0xA6, "BlockMore", EbmlType::Master},
    {0xEE, "BlockAddID", EbmlType::Uint}, {0xA5, "BlockAdditional", EbmlType::Binary}, {0x9B, "BlockDuration", EbmlType::Uint},
    {0xFA, "ReferencePriority", EbmlType::Uint}, {0xFB, "ReferenceBlock", EbmlType::Int}, {0xFD, "ReferenceVirtual", EbmlType::Int},
    {0xA4, "CodecState", EbmlType::Binary}, {0x75A2, "DiscardPadding", EbmlType::Int}, {0x8E, "Slices", EbmlType::Master},
    {0xE8, "TimeSlice", EbmlType::Master}, {0xCC, "LaceNumber", EbmlType::Uint}, {0xAF, "EncryptedBlock", EbmlType::Binary},
    // tracks
    {0x1654AE6B, "Tracks", EbmlType::Master}, {0xAE, "TrackEntry", EbmlType::Master}, {0xD7, "TrackNumber", EbmlType::Uint},
    {0x73C5, "TrackUID", EbmlType::Uint}, {0x83, "TrackType", EbmlType::Uint}, {0xB9, "FlagEnabled", EbmlType::Uint},
    {0x88, "FlagDefault", EbmlType::Uint}, {0x55AA, "FlagForced", EbmlType::Uint}, {0x55AB, "FlagHearingImpaired", EbmlType::Uint},
    {0x55AC, "FlagVisualImpaired", EbmlType::Uint}, {0x55AD, "FlagTextDescriptions", EbmlType::Uint}, {0x55AE, "FlagOriginal", EbmlType::Uint},
    {0x55AF, "FlagCommentary", EbmlType::Uint}, {0x9C, "FlagLacing", EbmlType::Uint}, {0x6DE7, "MinCache", EbmlType::Uint},
    {0x6DF8, "MaxCache", EbmlType::Uint}, {0x23E383, "DefaultDuration", EbmlType::Uint}, {0x234E7A, "DefaultDecodedFieldDuration", EbmlType::Uint},
    {0x23314F, "TrackTimestampScale", EbmlType::Float}, {0x537F, "TrackOffset", EbmlType::Int}, {0x55EE, "MaxBlockAdditionID", EbmlType::Uint},
    {0x41E4, "BlockAdditionMapping", EbmlType::Master}, {0x41F0, "BlockAddIDValue", EbmlType::Uint}, {0x41A4, "BlockAddIDName", EbmlType::String},
    {0x41E7, "BlockAddIDType", EbmlType::Uint}, {0x41ED, "BlockAddIDExtraData", EbmlType::Binary}, {0x536E, "Name", EbmlType::Utf8},
    {0x22B59C, "Language", EbmlType::String}, {0x22B59D, "LanguageBCP47", EbmlType::String}, {0x86, "CodecID", EbmlType::String},
    {0x63A2, "CodecPrivate", EbmlType::Binary}, {0x258688, "CodecName", EbmlType::Utf8}, {0x7446, "AttachmentLink", EbmlType::Uint},
    {0x3A9697, "CodecSettings", EbmlType::Utf8}, {0x3B4040, "CodecInfoURL", EbmlType::String}, {0x26B240, "CodecDownloadURL", EbmlType::String},
    {0xAA, "CodecDecodeAll", EbmlType::Uint}, {0x6FAB, "TrackOverlay", EbmlType::Uint}, {0x56AA, "CodecDelay", EbmlType::Uint},
    {0x56BB, "SeekPreRoll", EbmlType::Uint}, {0x6624, "TrackTranslate", EbmlType::Master}, {0x66A5, "TrackTranslateTrackID", EbmlType::Binary},
    {0x66BF, "TrackTranslateCodec", EbmlType::Uint}, {0x66FC, "TrackTranslateEditionUID", EbmlType::Uint},
    {0xE0, "Video", EbmlType::Master}, {0x9A, "FlagInterlaced", EbmlType::Uint}, {0x9D, "FieldOrder", EbmlType::Uint},
    {0x53B8, "StereoMode", EbmlType::Uint}, {0x53C0, "AlphaMode", EbmlType::Uint}, {0x53B9, "OldStereoMode", EbmlType::Uint},
    {0xB0, "PixelWidth", EbmlType::Uint}, {0xBA, "PixelHeight", EbmlType::Uint}, {0x54AA, "PixelCropBottom", EbmlType::Uint},
    {0x54BB, "PixelCropTop", EbmlType::Uint}, {0x54CC, "PixelCropLeft", EbmlType::Uint}, {0x54DD, "PixelCropRight", EbmlType::Uint},
    {0x54B0, "DisplayWidth", EbmlType::Uint}, {0x54BA, "DisplayHeight", EbmlType::Uint}, {0x54B2, "DisplayUnit", EbmlType::Uint},
    {0x54B3, "AspectRatioType", EbmlType::Uint}, {0x2EB524, "UncompressedFourCC", EbmlType::Binary}, {0x2FB523, "GammaValue", EbmlType::Float},
    {0x2383E3, "FrameRate", EbmlType::Float}, {0x55B0, "Colour", EbmlType::Master}, {0x55B1, "MatrixCoefficients", EbmlType::Uint},
    {0x55B2, "BitsPerChannel", EbmlType::Uint}, {0x55B3, "ChromaSubsamplingHorz", EbmlType::Uint}, {0x55B4, "ChromaSubsamplingVert", EbmlType::Uint},
    {0x55B5, "CbSubsamplingHorz", EbmlType::Uint}, {0x55B6, "CbSubsamplingVert", EbmlType::Uint}, {0x55B7, "ChromaSitingHorz", EbmlType::Uint},
    {0x55B8, "ChromaSitingVert", EbmlType::Uint}, {0x55B9, "Range", EbmlType::Uint}, {0x55BA, "TransferCharacteristics", EbmlType::Uint},
    {0x55BB, "Primaries", EbmlType::Uint}, {0x55BC, "MaxCLL", EbmlType::Uint}, {0x55BD, "MaxFALL", EbmlType::Uint},
    {0x55D0, "MasteringMetadata", EbmlType::Master}, {0x55D1, "PrimaryRChromaticityX", EbmlType::Float}, {0x55D2, "PrimaryRChromaticityY", EbmlType::Float},
    {0x55D3, "PrimaryGChromaticityX", EbmlType::Float}, {0x55D4, "PrimaryGChromaticityY", EbmlType::Float}, {0x55D5, "PrimaryBChromaticityX", EbmlType::Float},
    {0x55D6, "PrimaryBChromaticityY", EbmlType::Float}, {0x55D7, "WhitePointChromaticityX", EbmlType::Float}, {0x55D8, "WhitePointChromaticityY", EbmlType::Float},
    {0x55D9, "LuminanceMax", EbmlType::Float}, {0x55DA, "LuminanceMin", EbmlType::Float}, {0x7670, "Projection", EbmlType::Master},
    {0x7671, "ProjectionType", EbmlType::Uint}, {0x7672, "ProjectionPrivate", EbmlType::Binary}, {0x7673, "ProjectionPoseYaw", EbmlType::Float},
    {0x7674, "ProjectionPosePitch", EbmlType::Float}, {0x7675, "ProjectionPoseRoll", EbmlType::Float},
    {0xE1, "Audio", EbmlType::Master}, {0xB5, "SamplingFrequency", EbmlType::Float}, {0x78B5, "OutputSamplingFrequency", EbmlType::Float},
    {0x9F, "Channels", EbmlType::Uint}, {0x7D7B, "ChannelPositions", EbmlType::Binary}, {0x6264, "BitDepth", EbmlType::Uint}, {0x52F1, "Emphasis", EbmlType::Uint},
    {0xE2, "TrackOperation", EbmlType::Master}, {0xE3, "TrackCombinePlanes", EbmlType::Master}, {0xE4, "TrackPlane", EbmlType::Master},
    {0xE5, "TrackPlaneUID", EbmlType::Uint}, {0xE6, "TrackPlaneType", EbmlType::Uint}, {0xE9, "TrackJoinBlocks", EbmlType::Master}, {0xED, "TrackJoinUID", EbmlType::Uint},
    {0x6D80, "ContentEncodings", EbmlType::Master}, {0x6240, "ContentEncoding", EbmlType::Master}, {0x5031, "ContentEncodingOrder", EbmlType::Uint},
    {0x5032, "ContentEncodingScope", EbmlType::Uint}, {0x5033, "ContentEncodingType", EbmlType::Uint}, {0x5034, "ContentCompression", EbmlType::Master},
    {0x4254, "ContentCompAlgo", EbmlType::Uint}, {0x4255, "ContentCompSettings", EbmlType::Binary}, {0x5035, "ContentEncryption", EbmlType::Master},
    {0x47E1, "ContentEncAlgo", EbmlType::Uint}, {0x47E2, "ContentEncKeyID", EbmlType::Binary}, {0x47E7, "ContentEncAESSettings", EbmlType::Master},
    {0x47E8, "AESSettingsCipherMode", EbmlType::Uint}, {0x47E3, "ContentSignature", EbmlType::Binary}, {0x47E4, "ContentSigKeyID", EbmlType::Binary},
    {0x47E5, "ContentSigAlgo", EbmlType::Uint}, {0x47E6, "ContentSigHashAlgo", EbmlType::Uint},
    // cues
    {0x1C53BB6B, "Cues", EbmlType::Master}, {0xBB, "CuePoint", EbmlType::Master}, {0xB3, "CueTime", EbmlType::Uint},
    {0xB7, "CueTrackPositions", EbmlType::Master}, {0xF7, "CueTrack", EbmlType::Uint}, {0xF1, "CueClusterPosition", EbmlType::Uint},
    {0xF0, "CueRelativePosition", EbmlType::Uint}, {0xB2, "CueDuration", EbmlType::Uint}, {0x5378, "CueBlockNumber", EbmlType::Uint},
    {0xEA, "CueCodecState", EbmlType::Uint}, {0xDB, "CueReference", EbmlType::Master}, {0x96, "CueRefTime", EbmlType::Uint},
    // attachments
    {0x1941A469, "Attachments", EbmlType::Master}, {0x61A7, "AttachedFile", EbmlType::Master}, {0x467E, "FileDescription", EbmlType::Utf8},
    {0x466E, "FileName", EbmlType::Utf8}, {0x4660, "FileMimeType", EbmlType::String}, {0x465C, "FileData", EbmlType::Binary}, {0x46AE, "FileUID", EbmlType::Uint},
    // chapters
    {0x1043A770, "Chapters", EbmlType::Master}, {0x45B9, "EditionEntry", EbmlType::Master}, {0x45BC, "EditionUID", EbmlType::Uint},
    {0x45BD, "EditionFlagHidden", EbmlType::Uint}, {0x45DB, "EditionFlagDefault", EbmlType::Uint}, {0x45DD, "EditionFlagOrdered", EbmlType::Uint},
    {0xB6, "ChapterAtom", EbmlType::Master}, {0x73C4, "ChapterUID", EbmlType::Uint}, {0x5654, "ChapterStringUID", EbmlType::Utf8},
    {0x91, "ChapterTimeStart", EbmlType::Uint}, {0x92, "ChapterTimeEnd", EbmlType::Uint}, {0x98, "ChapterFlagHidden", EbmlType::Uint},
    {0x4598, "ChapterFlagEnabled", EbmlType::Uint}, {0x6E67, "ChapterSegmentUID", EbmlType::Binary}, {0x6EBC, "ChapterSegmentEditionUID", EbmlType::Uint},
    {0x63C3, "ChapterPhysicalEquiv", EbmlType::Uint}, {0x8F, "ChapterTrack", EbmlType::Master}, {0x89, "ChapterTrackUID", EbmlType::Uint},
    {0x80, "ChapterDisplay", EbmlType::Master}, {0x85, "ChapString", EbmlType::Utf8}, {0x437C, "ChapLanguage", EbmlType::String},
    {0x437D, "ChapLanguageBCP47", EbmlType::String}, {0x437E, "ChapCountry", EbmlType::String}, {0x6944, "ChapProcess", EbmlType::Master},
    {0x6955, "ChapProcessCodecID", EbmlType::Uint}, {0x450D, "ChapProcessPrivate", EbmlType::Binary}, {0x6911, "ChapProcessCommand", EbmlType::Master},
    {0x6922, "ChapProcessTime", EbmlType::Uint}, {0x6933, "ChapProcessData", EbmlType::Binary},
    // tags
    {0x1254C367, "Tags", EbmlType::Master}, {0x7373, "Tag", EbmlType::Master}, {0x63C0, "Targets", EbmlType::Master},
    {0x68CA, "TargetTypeValue", EbmlType::Uint}, {0x63CA, "TargetType", EbmlType::String}, {0x63C5, "TagTrackUID", EbmlType::Uint},
    {0x63C9, "TagEditionUID", EbmlType::Uint}, {0x63C4, "TagChapterUID", EbmlType::Uint}, {0x63C6, "TagAttachmentUID", EbmlType::Uint},
    {0x67C8, "SimpleTag", EbmlType::Master}, {0x45A3, "TagName", EbmlType::Utf8}, {0x447A, "TagLanguage", EbmlType::String},
    {0x447B, "TagLanguageBCP47", EbmlType::String}, {0x4484, "TagDefault", EbmlType::Uint}, {0x4487, "TagString", EbmlType::Utf8},
    {0x4485, "TagBinary", EbmlType::Binary},
};

enum : uint32_t {
  kIdEbml = 0x1A45DFA3, kIdSegment = 0x18538067, kIdSeekHead = 0x114D9B74, kIdInfo = 0x1549A966, kIdTracks = 0x1654AE6B,
  kIdCluster = 0x1F43B675, kIdCues = 0x1C53BB6B, kIdAttachments = 0x1941A469, kIdChapters = 0x1043A770, kIdTags = 0x1254C367,
  kIdVoid = 0xEC, kIdCrc = 0xBF, kIdTimestamp = 0xE7, kIdSimpleBlock = 0xA3, kIdBlockGroup = 0xA0, kIdBlock = 0xA1,
  kIdBlockDuration = 0x9B, kIdReferenceBlock = 0xFB, kIdTrackEntry = 0xAE, kIdVideo = 0xE0, kIdAudio = 0xE1,
  kIdContentEncodings = 0x6D80, kIdContentEncryption = 0x5035, kIdContentCompression = 0x5034, kIdCuePoint = 0xBB,
  kIdSeek = 0x4DBB, kIdSeekId = 0x53AB, kIdSeekPosition = 0x53AC, kIdChapterAtom = 0xB6, kIdChapterDisplay = 0x80,
  kIdSimpleTag = 0x67C8, kIdTag = 0x7373, kIdAttachedFile = 0x61A7, kIdFileData = 0x465C, kIdCodecPrivate = 0x63A2,
  kIdEditionEntry = 0x45B9, kIdTargets = 0x63C0, kIdColour = 0x55B0, kIdMastering = 0x55D0, kIdCueTrackPositions = 0xB7,
  kIdBlockAdditions = 0x75A1,
};

bool isLevel1(uint32_t id) {
  return id == kIdSeekHead || id == kIdInfo || id == kIdTracks || id == kIdCluster || id == kIdCues || id == kIdAttachments ||
         id == kIdChapters || id == kIdTags || id == kIdSegment || id == kIdEbml;
}

std::string dateUtcToIso(int64_t ns) {
  // ns since 2001-01-01T00:00:00 UTC -> seconds since 1904 (reuse the MP4 formatter): 2001-01-01 = 3061065600 s after 1904
  int64_t secs = ns / 1000000000LL + 3061065600LL;
  if (secs < 0) return "";
  return mp4TimeToIso(static_cast<uint64_t>(secs));
}

const char* trackTypeName(uint64_t t) {
  switch (t) {
    case 1: return "video";
    case 2: return "audio";
    case 3: return "complex";
    case 0x10: return "logo";
    case 0x11: return "subtitle";
    case 0x12: return "buttons";
    case 0x20: return "control";
    case 0x21: return "metadata";
    default: return "unknown";
  }
}

struct TrackB {
  TrackInfo info;
  uint64_t number = 0, uid = 0, type = 0;
  uint64_t defaultDurationNs = 0;
  std::string codecId;
  bool hasCodecPrivate = false;
  bool hasLanguage = false;
  bool hasEncryption = false, hasCompression = false;
  bool flagLacing = true;
  Json video = Json::object(), audio = Json::object(), encodings = Json::array();
  // stats
  uint64_t blocks = 0, frames = 0, keyBlocks = 0, bytes = 0, lacedBlocks = 0;
  int64_t firstNs = INT64_MIN, lastNs = INT64_MIN, lastEndNs = INT64_MIN;
  uint32_t maxFrameSize = 0;
  uint64_t lastKeyBlock = 0, maxGop = 0;
  bool haveKey = false;
  std::map<int64_t, uint64_t> intervalHist;
  std::deque<std::pair<double, uint64_t>> window;
  uint64_t windowBytes = 0, maxWindowBytes = 0;
};

struct ClusterRec {
  uint64_t offset = 0, size = 0, headerSize = 0;
  int64_t timestamp = 0;
  bool unknownSize = false;
  uint64_t blocks = 0;
};

// Pending block info within a BlockGroup (key flag depends on ReferenceBlock siblings).
struct PendingBlock {
  bool valid = false;
  EbmlBlockHeader hdr;
  uint64_t payloadOffset = 0, payloadSize = 0, elementOffset = 0;
  bool hasReference = false;
  uint64_t blockDuration = 0;
  bool hasBlockDuration = false;
};

}  // namespace

// ------------------------------------------------------------------ public helpers
const EbmlElementInfo* ebmlElementInfo(uint32_t id) {
  for (const EbmlElementInfo& e : kRegistry)
    if (e.id == id) return &e;
  return nullptr;
}

const char* ebmlTypeName(EbmlType t) {
  switch (t) {
    case EbmlType::Master: return "master";
    case EbmlType::Uint: return "uint";
    case EbmlType::Int: return "int";
    case EbmlType::Float: return "float";
    case EbmlType::String: return "string";
    case EbmlType::Utf8: return "utf8";
    case EbmlType::Binary: return "binary";
    case EbmlType::Date: return "date";
    default: return "unknown";
  }
}

int ebmlReadId(const uint8_t* d, size_t n, uint32_t* id) {
  if (!d || n == 0 || d[0] == 0) return 0;
  int len = 1;
  while (len <= 4 && !(d[0] & (0x80 >> (len - 1)))) ++len;
  if (len > 4 || size_t(len) > n) return 0;
  uint32_t v = 0;
  for (int i = 0; i < len; ++i) v = (v << 8) | d[i];
  *id = v;
  return len;
}

int ebmlReadVint(const uint8_t* d, size_t n, uint64_t* value) {
  if (!d || n == 0 || d[0] == 0) return 0;
  int len = 1;
  while (len <= 8 && !(d[0] & (0x80 >> (len - 1)))) ++len;
  if (len > 8 || size_t(len) > n) return 0;
  uint64_t v = d[0] & (0xFF >> len);
  for (int i = 1; i < len; ++i) v = (v << 8) | d[i];
  *value = v;
  return len;
}

int ebmlReadSize(const uint8_t* d, size_t n, uint64_t* size, bool* unknown) {
  uint64_t v = 0;
  int len = ebmlReadVint(d, n, &v);
  if (!len) return 0;
  uint64_t allOnes = (len == 8) ? 0x00FFFFFFFFFFFFFFull : ((uint64_t(1) << (7 * len)) - 1);
  *unknown = (v == allOnes);
  *size = v;
  return len;
}

bool ebmlParseBlockHeader(const uint8_t* d, size_t n, uint64_t payloadSize, bool simpleBlock, EbmlBlockHeader* out) {
  *out = EbmlBlockHeader();
  uint64_t tn = 0;
  int l = ebmlReadVint(d, n, &tn);
  if (!l || size_t(l) + 3 > n) return false;
  size_t p = size_t(l);
  out->trackNumber = tn;
  out->timestamp = static_cast<int16_t>(rd16(d + p));
  out->flags = d[p + 2];
  p += 3;
  out->keyframe = simpleBlock && (out->flags & 0x80);
  out->invisible = (out->flags & 0x08) != 0;
  out->discardable = simpleBlock && (out->flags & 0x01);
  out->lacing = (out->flags >> 1) & 3;
  if (out->lacing == 0) {
    out->headerSize = static_cast<uint32_t>(p);
    out->frameCount = 1;
    uint64_t sz = payloadSize > p ? payloadSize - p : 0;
    out->frameSizes.push_back(static_cast<uint32_t>(std::min<uint64_t>(sz, 0xFFFFFFFFu)));
    out->valid = true;
    return true;
  }
  if (p >= n) return false;
  uint32_t frames = uint32_t(d[p]) + 1;
  ++p;
  out->frameCount = frames;
  std::vector<uint64_t> sizes;
  uint64_t sum = 0;
  if (out->lacing == 1) {  // Xiph
    for (uint32_t i = 0; i + 1 < frames; ++i) {
      uint64_t s = 0;
      while (true) {
        if (p >= n) return false;
        uint8_t b = d[p++];
        s += b;
        if (b != 255) break;
      }
      sizes.push_back(s);
      sum += s;
    }
  } else if (out->lacing == 3) {  // EBML
    uint64_t first = 0;
    int fl = ebmlReadVint(d + p, n - p, &first);
    if (!fl) return false;
    p += size_t(fl);
    sizes.push_back(first);
    sum += first;
    int64_t prev = static_cast<int64_t>(first);
    for (uint32_t i = 1; i + 1 < frames; ++i) {
      uint64_t raw = 0;
      int rl = ebmlReadVint(d + p, n - p, &raw);
      if (!rl) return false;
      p += size_t(rl);
      int64_t bias = (int64_t(1) << (7 * rl - 1)) - 1;
      int64_t delta = static_cast<int64_t>(raw) - bias;
      int64_t s = prev + delta;
      if (s < 0) return false;
      sizes.push_back(static_cast<uint64_t>(s));
      sum += static_cast<uint64_t>(s);
      prev = s;
    }
  } else {  // fixed
    uint64_t total = payloadSize > p ? payloadSize - p : 0;
    uint64_t each = frames ? total / frames : 0;
    for (uint32_t i = 0; i + 1 < frames; ++i) {
      sizes.push_back(each);
      sum += each;
    }
  }
  out->headerSize = static_cast<uint32_t>(p);
  uint64_t remaining = payloadSize > p ? payloadSize - p : 0;
  if (sum > remaining) return false;
  sizes.push_back(remaining - sum);
  for (uint64_t s : sizes) out->frameSizes.push_back(static_cast<uint32_t>(std::min<uint64_t>(s, 0xFFFFFFFFu)));
  out->valid = true;
  return true;
}

Json decodeVp9CodecPrivate(const uint8_t* d, size_t n) {
  Json j = Json::object();
  size_t p = 0;
  while (p + 2 <= n) {
    uint8_t id = d[p], len = d[p + 1];
    p += 2;
    if (p + len > n) break;
    uint32_t v = 0;
    for (size_t i = 0; i < len && i < 4; ++i) v = (v << 8) | d[p + i];
    switch (id) {
      case 1: j["profile"] = int(v); break;
      case 2: j["level"] = int(v); break;
      case 3: j["bitDepth"] = int(v); break;
      case 4: j["chromaSubsampling"] = int(v); break;
      default: j[strf("feature_%u", id)] = int(v); break;
    }
    p += len;
  }
  return j;
}

Json decodeOpusHead(const uint8_t* d, size_t n) {
  Json j = Json::object();
  if (n < 19 || std::memcmp(d, "OpusHead", 8) != 0) {
    j["error"] = "OpusHead magic missing";
    return j;
  }
  j["version"] = int(d[8]);
  j["channels"] = int(d[9]);
  j["preSkip"] = int(rd16le(d + 10));
  j["inputSampleRate"] = static_cast<long long>(rd32le(d + 12));
  j["outputGain"] = double(static_cast<int16_t>(rd16le(d + 16))) / 256.0;
  j["channelMappingFamily"] = int(d[18]);
  if (d[18] != 0 && n >= 21) {
    j["streamCount"] = int(d[19]);
    j["coupledCount"] = int(d[20]);
  }
  return j;
}

Json decodeVorbisPrivate(const uint8_t* d, size_t n) {
  Json j = Json::object();
  if (n < 3) {
    j["error"] = "too short";
    return j;
  }
  uint32_t packets = uint32_t(d[0]) + 1;
  size_t p = 1;
  std::vector<uint64_t> sizes;
  for (uint32_t i = 0; i + 1 < packets; ++i) {
    uint64_t s = 0;
    while (p < n) {
      uint8_t b = d[p++];
      s += b;
      if (b != 255) break;
    }
    sizes.push_back(s);
  }
  j["packetCount"] = int(packets);
  if (!sizes.empty() && p + sizes[0] <= n && sizes[0] >= 30) {
    const uint8_t* id = d + p;
    if (id[0] == 1 && std::memcmp(id + 1, "vorbis", 6) == 0) {
      j["vorbisVersion"] = static_cast<long long>(rd32le(id + 7));
      j["channels"] = int(id[11]);
      j["sampleRate"] = static_cast<long long>(rd32le(id + 12));
      j["bitrateMaximum"] = static_cast<int32_t>(rd32le(id + 16));
      j["bitrateNominal"] = static_cast<int32_t>(rd32le(id + 20));
      j["bitrateMinimum"] = static_cast<int32_t>(rd32le(id + 24));
      j["blocksize0"] = 1 << (id[28] & 0x0F);
      j["blocksize1"] = 1 << (id[28] >> 4);
    }
  }
  return j;
}

// ------------------------------------------------------------------ parser
struct EbmlParser::Impl {
  FileReader* in = nullptr;
  InspectorOptions opt;
  ContainerReport* rep = nullptr;
  uint64_t fileSize = 0;

  uint64_t timestampScale = 1000000;
  double infoDuration = 0.0;  // in TimestampScale units
  bool hasInfoDuration = false;
  std::string docType, muxingApp, writingApp, title, dateUtc, segmentUid;
  uint64_t docTypeVersion = 0, docTypeReadVersion = 0, ebmlVersion = 0;
  uint64_t segmentDataStart = 0;
  bool segmentUnknownSize = false;
  bool hasSegment = false, hasInfo = false, hasTracks = false, hasCues = false, hasSeekHead = false, hasChapters = false,
       hasTags = false, hasAttachments = false;
  std::vector<TrackB> tracks;
  int curTrack = -1;
  int curEncoding = -1;
  std::vector<ClusterRec> clusters;
  int64_t clusterTs = 0;
  bool clusterHasTs = false;
  bool clusterTsSeen = false;
  int64_t lastClusterTs = INT64_MIN;
  uint64_t nonMonotonic = 0;
  uint64_t blockCount = 0, frameCount = 0, cuePoints = 0, crcChecked = 0, crcBad = 0, voidBytes = 0, unknownSizeCount = 0;
  bool stoppedAtMaxClusters = false;
  int64_t firstClusterTs = INT64_MIN;
  Json seekEntries = Json::array(), chapters = Json::array(), attachments = Json::array(), tags = Json::object();
  Json curChapter, curTag, curTagTargets, curSimpleTag, curAttachment, curSeek;
  std::string curTagName, curTagString, curTagLang;
  std::map<uint32_t, int> unknownIds;
  std::map<std::string, int> findingCount;
  size_t nodeCount = 0;
  size_t elementCount = 0;
  PendingBlock pending;
  // sample table mode
  bool skipBlocks = false;
  bool tableMode = false;
  uint32_t tableTrack = 0;
  uint64_t tableFirst = 0, tableLast = UINT64_MAX, tableIndex = 0;
  std::vector<SampleInfo>* tableOut = nullptr;

  void finding(Severity sev, const std::string& code, const std::string& msg, uint64_t offset = UINT64_MAX, Json details = Json(), int maxPerCode = 50) {
    int& c = findingCount[code];
    if (++c > maxPerCode) return;
    Event e;
    e.category = "Container";
    e.code = code;
    e.severity = sev;
    e.message = msg;
    e.source = rep->path;
    if (offset != UINT64_MAX) e.byteOffset = static_cast<int64_t>(offset);
    e.details = std::move(details);
    rep->findings.push_back(std::move(e));
  }
  void addChild(Node* parent, Node&& child) {
    ++elementCount;
    if (!parent) return;
    if (nodeCount >= opt.maxTreeNodes) {
      if (parent->note.find("elided") == std::string::npos) parent->note += " [children elided: node cap]";
      return;
    }
    ++nodeCount;
    parent->children.push_back(std::move(child));
  }
  uint32_t ticksPerSecond() const {
    if (timestampScale && 1000000000ull % timestampScale == 0) return static_cast<uint32_t>(1000000000ull / timestampScale);
    return 1000000;
  }
  int64_t nsToTicks(int64_t ns) const {
    uint32_t tps = ticksPerSecond();
    if (tps == 1000000) return ns / 1000;
    return static_cast<int64_t>(std::llround(double(ns) * double(tps) / 1e9));
  }

  // Walks children of [start,end). Returns the position where the walk stopped (for unknown-size parents).
  uint64_t walk(uint64_t start, uint64_t end, int depth, Node* parent, uint32_t parentId, bool parentUnknown, size_t* childCount);
  void leaf(uint32_t id, const EbmlElementInfo* info, uint64_t payloadOffset, uint64_t payloadSize, Node* node, uint32_t parentId, uint64_t elementOffset);
  void onBlock(const EbmlBlockHeader& hdr, uint64_t payloadOffset, uint64_t payloadSize, bool key, uint64_t blockDurationTicks, bool hasBlockDuration, uint64_t elementOffset);
  void verifyCrc(uint64_t crcPayloadOffset, uint64_t parentEnd, uint32_t expected, uint64_t elementOffset, Node* node);
  void finalize();
};

uint64_t EbmlParser::Impl::walk(uint64_t start, uint64_t end, int depth, Node* parent, uint32_t parentId, bool parentUnknown, size_t* childCount) {
  if (depth > opt.maxTreeDepth) {
    finding(Severity::Warning, "max_depth_reached", "element nesting deeper than " + std::to_string(opt.maxTreeDepth), start);
    return end;
  }
  uint64_t pos = start;
  size_t count = 0;
  while (pos < end) {
    size_t avail = static_cast<size_t>(std::min<uint64_t>(end - pos, 12));
    const uint8_t* p = in->view(pos, avail);
    if (!p) {
      finding(Severity::Error, "element_size_overrun", "cannot read element header", pos);
      rep->truncated = true;
      break;
    }
    uint32_t id = 0;
    int idLen = ebmlReadId(p, avail, &id);
    if (!idLen) {
      // Void padding of zero bytes is invalid EBML; report and stop at this level.
      Json det = Json::object();
      det["byte"] = int(p[0]);
      finding(Severity::Error, "ebml_invalid_id", strf("invalid element ID byte 0x%02X at %llu", p[0], static_cast<unsigned long long>(pos)), pos, det);
      if (parent) parent->truncated = true;
      break;
    }
    if (parentUnknown && isLevel1(id) && parentId != kIdSegment) break;  // unknown-size Cluster ends at next level-1 element
    if (parentUnknown && parentId == kIdSegment && (id == kIdSegment || id == kIdEbml)) break;
    uint64_t size = 0;
    bool unknown = false;
    int sizeLen = ebmlReadSize(p + idLen, avail - size_t(idLen), &size, &unknown);
    if (!sizeLen) {
      finding(Severity::Error, "element_size_overrun", "cannot read element size", pos);
      if (parent) parent->truncated = true;
      rep->truncated = true;
      break;
    }
    const EbmlElementInfo* info = ebmlElementInfo(id);
    uint64_t headerSize = uint64_t(idLen) + uint64_t(sizeLen);
    uint64_t payloadOffset = pos + headerSize;
    Node node;
    node.type = info ? info->name : strf("0x%X", id);
    node.name = info ? ebmlTypeName(info->type) : "unknown element";
    node.offset = pos;
    node.headerSize = headerSize;
    node.fields = Json::object();
    node.fields["id"] = strf("0x%X", id);
    if (!info) {
      ++unknownIds[id];
      Json det = Json::object();
      det["id"] = strf("0x%X", id);
      det["parent"] = parent ? parent->type : "";
      det["size"] = static_cast<unsigned long long>(size);
      finding(Severity::Info, "unknown_element", strf("unknown element 0x%X (%llu bytes) in %s", id, static_cast<unsigned long long>(size), parent ? parent->type.c_str() : "?"), pos, det, 20);
    }
    bool isMaster = info && info->type == EbmlType::Master;
    uint64_t elementEnd;
    if (unknown) {
      ++unknownSizeCount;
      node.fields["unknownSize"] = true;
      if (id == kIdSegment) segmentUnknownSize = true;
      if (id == kIdSegment || id == kIdCluster) {
        finding(Severity::Info, "ebml_unknown_size", std::string(node.type) + " has unknown size (live/streaming style)", pos, Json(), 5);
      } else if (!isMaster) {
        finding(Severity::Error, "element_size_overrun", node.type + " has unknown size but is not a master element", pos);
        if (parent) parent->truncated = true;
        break;
      }
      elementEnd = end;
    } else {
      if (size > end - payloadOffset || payloadOffset > end) {
        Json det = Json::object();
        det["element"] = node.type;
        det["declaredSize"] = static_cast<unsigned long long>(size);
        det["available"] = static_cast<unsigned long long>(end > payloadOffset ? end - payloadOffset : 0);
        finding(Severity::Error, "element_size_overrun", strf("%s at %llu declares %llu bytes but only %llu are available", node.type.c_str(), static_cast<unsigned long long>(pos), static_cast<unsigned long long>(size), static_cast<unsigned long long>(end > payloadOffset ? end - payloadOffset : 0)), pos, det);
        node.truncated = true;
        if (parentId == 0 || parentId == kIdSegment) rep->truncated = true;
        elementEnd = end;
      } else {
        elementEnd = payloadOffset + size;
      }
    }
    node.size = elementEnd - pos;
    ++count;

    if (isMaster) {
      // context enter
      bool expandChildren = true;
      if (id == kIdSegment) {
        hasSegment = true;
        segmentDataStart = payloadOffset;
      } else if (id == kIdCluster) {
        if (opt.maxClusters && clusters.size() >= opt.maxClusters) {
          stoppedAtMaxClusters = true;
          rep->partial = true;
          node.note = "not scanned (maxClusters)";
          if (!unknown) {
            addChild(parent, std::move(node));
            pos = elementEnd;
            continue;
          }
          // unknown size: must walk to find the end, but ignore the blocks
          skipBlocks = true;
          size_t cc = 0;
          uint64_t stopped = walk(payloadOffset, elementEnd, depth + 1, nullptr, id, true, &cc);
          skipBlocks = false;
          node.size = stopped - pos;
          addChild(parent, std::move(node));
          pos = stopped;
          continue;
        }
        ClusterRec cr;
        cr.offset = pos;
        cr.headerSize = headerSize;
        cr.unknownSize = unknown;
        clusters.push_back(cr);
        clusterTs = 0;
        clusterHasTs = false;
        if (opt.maxTreeClusters == 0 || clusters.size() > opt.maxTreeClusters) expandChildren = false;
      } else if (id == kIdTrackEntry) {
        TrackB tb;
        tb.info.index = int(tracks.size());
        tracks.push_back(std::move(tb));
        curTrack = int(tracks.size()) - 1;
      } else if (id == kIdInfo) hasInfo = true;
      else if (id == kIdTracks) hasTracks = true;
      else if (id == kIdCues) hasCues = true;
      else if (id == kIdSeekHead) hasSeekHead = true;
      else if (id == kIdChapters) hasChapters = true;
      else if (id == kIdTags) hasTags = true;
      else if (id == kIdAttachments) hasAttachments = true;
      else if (id == kIdCuePoint) ++cuePoints;
      else if (id == kIdChapterAtom) { curChapter = Json::object(); }
      else if (id == kIdTag) { curTag = Json::object(); curTagTargets = Json::object(); }
      else if (id == kIdSimpleTag) { curTagName.clear(); curTagString.clear(); curTagLang.clear(); }
      else if (id == kIdAttachedFile) { curAttachment = Json::object(); }
      else if (id == kIdSeek) { curSeek = Json::object(); }
      else if (id == kIdBlockGroup) { pending = PendingBlock(); }
      else if (id == 0x6240 /*ContentEncoding*/ && curTrack >= 0) {
        tracks[size_t(curTrack)].encodings.push_back(Json::object());
        curEncoding = int(tracks[size_t(curTrack)].encodings.size()) - 1;
      }

      size_t cc = 0;
      uint64_t stopped;
      if (expandChildren || tableMode) {
        Node* target = (expandChildren && !tableMode) ? &node : nullptr;
        stopped = walk(payloadOffset, elementEnd, depth + 1, target, id, unknown, &cc);
      } else {
        stopped = walk(payloadOffset, elementEnd, depth + 1, nullptr, id, unknown, &cc);
        node.note = "block children elided (maxTreeClusters)";
      }
      if (unknown) {
        elementEnd = stopped;
        node.size = elementEnd - pos;
      }
      node.fields["childCount"] = static_cast<unsigned long long>(cc);

      // context leave
      if (id == kIdCluster && !clusters.empty()) {
        ClusterRec& cr = clusters.back();
        cr.size = node.size;
        cr.timestamp = clusterTs;
        node.fields["timestamp"] = static_cast<long long>(clusterTs);
        node.fields["timestampSec"] = double(clusterTs) * double(timestampScale) / 1e9;
        node.fields["blocks"] = static_cast<unsigned long long>(cr.blocks);
        if (!clusterHasTs) finding(Severity::Error, "cluster_without_timestamp", strf("Cluster at %llu has no Timestamp element", static_cast<unsigned long long>(pos)), pos);
      } else if (id == kIdTrackEntry) {
        curTrack = -1;
        curEncoding = -1;
      } else if (id == kIdChapterAtom) {
        if (!curChapter.isNull()) chapters.push_back(curChapter);
        curChapter = Json();
      } else if (id == kIdSimpleTag) {
        if (!curTagName.empty()) {
          Json st = Json::object();
          st["name"] = curTagName;
          st["value"] = curTagString;
          if (!curTagLang.empty()) st["language"] = curTagLang;
          curTag["simpleTags"].push_back(st);
          std::string key = curTagName;
          if (curTagTargets.contains("trackUID")) key += strf("@track:%lld", static_cast<long long>(curTagTargets.get("trackUID", int64_t(0))));
          tags[key] = curTagString;
        }
      } else if (id == kIdTag) {
        if (!curTagTargets.empty()) curTag["targets"] = curTagTargets;
        rep->summary["tagList"].push_back(curTag);
      } else if (id == kIdAttachedFile) {
        attachments.push_back(curAttachment);
      } else if (id == kIdSeek) {
        seekEntries.push_back(curSeek);
      } else if (id == kIdBlockGroup) {
        if (pending.valid) {
          bool key = !pending.hasReference;
          onBlock(pending.hdr, pending.payloadOffset, pending.payloadSize, key, pending.blockDuration, pending.hasBlockDuration, pending.elementOffset);
          node.fields["keyframe"] = key;
        }
        pending = PendingBlock();
      } else if (id == 0x6240) {
        curEncoding = -1;
      }
    } else {
      leaf(id, info, payloadOffset, elementEnd > payloadOffset ? elementEnd - payloadOffset : 0, &node, parentId, pos);
      if (id == kIdCrc && opt.verifyCrc && !tableMode && !parentUnknown) {
        // CRC covers all following siblings up to the parent's end
        verifyCrc(payloadOffset, end, 0, pos, &node);
      }
    }
    addChild(parent, std::move(node));
    pos = elementEnd;
    if (tableMode && tableIndex >= tableLast) break;
  }
  if (childCount) *childCount = count;
  return pos;
}

void EbmlParser::Impl::verifyCrc(uint64_t crcPayloadOffset, uint64_t parentEnd, uint32_t /*expected*/, uint64_t elementOffset, Node* node) {
  const uint8_t* p = in->view(crcPayloadOffset, 4);
  if (!p) return;
  uint32_t stored = rd32le(p);
  uint64_t start = crcPayloadOffset + 4;
  if (parentEnd <= start) return;
  uint64_t len = parentEnd - start;
  if (len > opt.maxBoxReadBytes) {
    node->note = "CRC not verified (element too large)";
    return;
  }
  uint32_t crc = 0;
  std::vector<uint8_t> chunk;
  uint64_t pos = start;
  while (pos < parentEnd) {
    size_t n = static_cast<size_t>(std::min<uint64_t>(parentEnd - pos, 1 << 20));
    if (!in->readVector(pos, n, &chunk)) {
      node->note = "CRC not verified (read error)";
      return;
    }
    crc = crc32Ieee(chunk.data(), chunk.size(), crc);
    pos += n;
  }
  ++crcChecked;
  node->fields["stored"] = strf("0x%08X", stored);
  node->fields["computed"] = strf("0x%08X", crc);
  node->fields["valid"] = stored == crc;
  node->fields["coveredBytes"] = static_cast<unsigned long long>(len);
  if (stored != crc) {
    ++crcBad;
    Json det = Json::object();
    det["stored"] = strf("0x%08X", stored);
    det["computed"] = strf("0x%08X", crc);
    finding(Severity::Error, "crc32_mismatch", strf("CRC-32 at %llu: stored 0x%08X, computed 0x%08X", static_cast<unsigned long long>(elementOffset), stored, crc), elementOffset, det);
  }
}

void EbmlParser::Impl::leaf(uint32_t id, const EbmlElementInfo* info, uint64_t payloadOffset, uint64_t payloadSize, Node* node, uint32_t parentId, uint64_t elementOffset) {
  Json& f = node->fields;
  f["size"] = static_cast<unsigned long long>(payloadSize);
  TrackB* trk = (curTrack >= 0 && curTrack < int(tracks.size())) ? &tracks[size_t(curTrack)] : nullptr;
  EbmlType type = info ? info->type : EbmlType::Unknown;

  // Blocks first (they are binary but need the stats path).
  if (id == kIdSimpleBlock || id == kIdBlock) {
    size_t hdrLen = static_cast<size_t>(std::min<uint64_t>(payloadSize, 4096));
    const uint8_t* p = in->view(payloadOffset, hdrLen);
    EbmlBlockHeader hdr;
    if (!p || !ebmlParseBlockHeader(p, hdrLen, payloadSize, id == kIdSimpleBlock, &hdr)) {
      finding(Severity::Error, "block_header_invalid", strf("%s at %llu has an invalid header", id == kIdSimpleBlock ? "SimpleBlock" : "Block", static_cast<unsigned long long>(elementOffset)), elementOffset);
      node->truncated = true;
      return;
    }
    f["trackNumber"] = static_cast<unsigned long long>(hdr.trackNumber);
    f["timestamp"] = int(hdr.timestamp);
    int64_t absTs = satAdd(clusterTs, hdr.timestamp);
    f["absoluteTimestamp"] = static_cast<long long>(absTs);
    f["absoluteTimeSec"] = double(absTs) * double(timestampScale) / 1e9;
    f["flags"] = strf("0x%02X", hdr.flags);
    if (id == kIdSimpleBlock) {
      f["keyframe"] = hdr.keyframe;
      f["discardable"] = hdr.discardable;
    }
    f["invisible"] = hdr.invisible;
    const char* ln[4] = {"none", "Xiph", "fixed", "EBML"};
    f["lacing"] = ln[hdr.lacing & 3];
    f["frameCount"] = int(hdr.frameCount);
    Json sizes = Json::array();
    for (size_t i = 0; i < hdr.frameSizes.size() && i < opt.maxTableEntriesInTree; ++i) sizes.push_back(static_cast<long long>(hdr.frameSizes[i]));
    f["frameSizes"] = sizes;
    f["headerSize"] = int(hdr.headerSize);
    f["dataOffset"] = static_cast<unsigned long long>(payloadOffset + hdr.headerSize);
    if (id == kIdSimpleBlock) {
      onBlock(hdr, payloadOffset, payloadSize, hdr.keyframe, 0, false, elementOffset);
    } else {
      pending.valid = true;
      pending.hdr = hdr;
      pending.payloadOffset = payloadOffset;
      pending.payloadSize = payloadSize;
      pending.elementOffset = elementOffset;
    }
    return;
  }
  if (id == kIdFileData) {
    f["note"] = "payload elided";
    if (!curAttachment.isNull()) curAttachment["size"] = static_cast<unsigned long long>(payloadSize);
    return;
  }
  if (id == kIdVoid) {
    voidBytes += payloadSize;
    return;
  }
  if (id == kIdCrc) return;  // verified by the caller

  // Generic typed decode (bounded read).
  uint64_t cap = (type == EbmlType::Binary) ? std::min<uint64_t>(payloadSize, opt.maxBoxReadBytes) : std::min<uint64_t>(payloadSize, 1 << 20);
  std::vector<uint8_t> buf;
  if (cap && !in->readVector(payloadOffset, static_cast<size_t>(cap), &buf)) {
    node->truncated = true;
    node->note = "payload unreadable";
    rep->truncated = true;
    return;
  }
  const uint8_t* d = buf.data();
  const size_t n = buf.size();
  uint64_t uval = 0;
  int64_t ival = 0;
  double fval = 0.0;
  std::string sval;
  switch (type) {
    case EbmlType::Uint:
      for (size_t i = 0; i < n && i < 8; ++i) uval = (uval << 8) | d[i];
      f["value"] = static_cast<unsigned long long>(uval);
      break;
    case EbmlType::Int:
      if (n > 0 && n <= 8) {
        ival = (d[0] & 0x80) ? -1 : 0;
        for (size_t i = 0; i < n; ++i) ival = (ival << 8) | d[i];
      }
      f["value"] = static_cast<long long>(ival);
      break;
    case EbmlType::Float:
      if (n == 4) {
        uint32_t bits = rd32(d);
        float fv;
        std::memcpy(&fv, &bits, 4);
        fval = fv;
      } else if (n == 8) {
        uint64_t bits = rd64(d);
        std::memcpy(&fval, &bits, 8);
      }
      f["value"] = fval;
      break;
    case EbmlType::String:
    case EbmlType::Utf8:
      sval.assign(reinterpret_cast<const char*>(d), n);
      while (!sval.empty() && sval.back() == '\0') sval.pop_back();
      f["value"] = sval.size() > 1024 ? sval.substr(0, 1024) + "..." : sval;
      break;
    case EbmlType::Date:
      if (n == 8) ival = static_cast<int64_t>(rd64(d));
      f["value"] = static_cast<long long>(ival);
      f["iso"] = dateUtcToIso(ival);
      break;
    case EbmlType::Binary:
    default:
      if (n > 0) f["hex"] = hexPreview(d, n, 64);
      break;
  }

  // Semantic handling.
  switch (id) {
    case 0x4286: ebmlVersion = uval; break;
    case 0x4282: docType = sval; break;
    case 0x4287: docTypeVersion = uval; break;
    case 0x4285: docTypeReadVersion = uval; break;
    case 0x2AD7B1: if (uval) timestampScale = uval; break;
    case 0x4489: infoDuration = fval; hasInfoDuration = true; f["seconds"] = fval * double(timestampScale) / 1e9; break;
    case 0x4461: dateUtc = dateUtcToIso(ival); break;
    case 0x7BA9: title = sval; break;
    case 0x4D80: muxingApp = sval; break;
    case 0x5741: writingApp = sval; break;
    case 0x73A4: segmentUid = n ? toHex(d, n, true, "") : ""; break;
    case kIdTimestamp:
      clusterTs = static_cast<int64_t>(uval);
      clusterHasTs = true;
      if (!clusterTsSeen) {
        firstClusterTs = clusterTs;
        clusterTsSeen = true;
      }
      if (lastClusterTs != INT64_MIN && clusterTs < lastClusterTs) {
        ++nonMonotonic;
        Json det = Json::object();
        det["previous"] = static_cast<long long>(lastClusterTs);
        det["current"] = static_cast<long long>(clusterTs);
        finding(Severity::Warning, "cluster_timestamp_non_monotonic", strf("Cluster timestamp %lld after %lld", static_cast<long long>(clusterTs), static_cast<long long>(lastClusterTs)), elementOffset, det);
      }
      lastClusterTs = clusterTs;
      f["seconds"] = double(clusterTs) * double(timestampScale) / 1e9;
      break;
    case kIdBlockDuration:
      pending.hasBlockDuration = true;
      pending.blockDuration = uval;
      break;
    case kIdReferenceBlock:
      pending.hasReference = true;
      break;
    case kIdSeekId: {
      uint32_t sid = 0;
      if (n && ebmlReadId(d, n, &sid)) {
        const EbmlElementInfo* ti = ebmlElementInfo(sid);
        f["element"] = ti ? ti->name : strf("0x%X", sid);
        if (!curSeek.isNull()) curSeek["element"] = f["element"];
      }
      break;
    }
    case kIdSeekPosition:
      f["absoluteOffset"] = static_cast<unsigned long long>(segmentDataStart + uval);
      if (!curSeek.isNull()) {
        curSeek["position"] = static_cast<unsigned long long>(uval);
        curSeek["absoluteOffset"] = static_cast<unsigned long long>(segmentDataStart + uval);
      }
      break;
    case 0xF1:  // CueClusterPosition
      f["absoluteOffset"] = static_cast<unsigned long long>(segmentDataStart + uval);
      break;
    case 0xB3:  // CueTime
      f["seconds"] = double(uval) * double(timestampScale) / 1e9;
      break;
    case 0x91: if (!curChapter.isNull()) { curChapter["startNs"] = static_cast<unsigned long long>(uval); curChapter["startSec"] = double(uval) / 1e9; } f["seconds"] = double(uval) / 1e9; break;
    case 0x92: if (!curChapter.isNull()) { curChapter["endNs"] = static_cast<unsigned long long>(uval); curChapter["endSec"] = double(uval) / 1e9; } f["seconds"] = double(uval) / 1e9; break;
    case 0x73C4: if (!curChapter.isNull()) curChapter["uid"] = static_cast<unsigned long long>(uval); break;
    case 0x85: if (!curChapter.isNull()) curChapter["title"] = sval; break;
    case 0x437C: if (!curChapter.isNull()) curChapter["language"] = sval; break;
    case 0x98: if (!curChapter.isNull()) curChapter["hidden"] = uval != 0; break;
    case 0x45A3: curTagName = sval; break;
    case 0x4487: curTagString = sval; break;
    case 0x447A: curTagLang = sval; break;
    case 0x68CA: curTagTargets["targetTypeValue"] = static_cast<unsigned long long>(uval); break;
    case 0x63CA: curTagTargets["targetType"] = sval; break;
    case 0x63C5: curTagTargets["trackUID"] = static_cast<unsigned long long>(uval); break;
    case 0x466E: if (!curAttachment.isNull()) curAttachment["fileName"] = sval; break;
    case 0x4660: if (!curAttachment.isNull()) curAttachment["mimeType"] = sval; break;
    case 0x467E: if (!curAttachment.isNull()) curAttachment["description"] = sval; break;
    case 0x46AE: if (!curAttachment.isNull()) curAttachment["uid"] = static_cast<unsigned long long>(uval); break;
    default: break;
  }
  if (!trk) return;
  TrackInfo& ti = trk->info;
  if (parentId == kIdTrackEntry) {
    switch (id) {
      case 0xD7: trk->number = uval; ti.id = static_cast<uint32_t>(uval); break;
      case 0x73C5: trk->uid = uval; ti.extra["trackUID"] = static_cast<unsigned long long>(uval); break;
      case 0x83:
        trk->type = uval;
        ti.handler = trackTypeName(uval);
        f["name"] = trackTypeName(uval);
        ti.kind = uval == 1 ? StreamDescriptor::Kind::Video : uval == 2 ? StreamDescriptor::Kind::Audio : uval == 0x11 ? StreamDescriptor::Kind::Subtitle : StreamDescriptor::Kind::Data;
        break;
      case 0xB9: ti.isEnabled = uval != 0; break;
      case 0x88: ti.isDefault = uval != 0; break;
      case 0x55AA: ti.isForced = uval != 0; break;
      case 0x9C: trk->flagLacing = uval != 0; break;
      case 0x23E383: trk->defaultDurationNs = uval; f["fps"] = uval ? 1e9 / double(uval) : 0.0; ti.extra["defaultDurationNs"] = static_cast<unsigned long long>(uval); break;
      case 0x536E: ti.name = sval; break;
      case 0x22B59C: if (!trk->hasLanguage) ti.language = sval; trk->hasLanguage = true; break;
      case 0x22B59D: ti.language = sval; trk->hasLanguage = true; break;
      case 0x86: trk->codecId = sval; ti.sampleEntry = sval; ti.codec = codecFromMatroskaId(sval); break;
      case 0x258688: ti.extra["codecName"] = sval; break;
      case 0x56AA: ti.extra["codecDelayNs"] = static_cast<unsigned long long>(uval); break;
      case 0x56BB: ti.extra["seekPreRollNs"] = static_cast<unsigned long long>(uval); break;
      case kIdCodecPrivate: {
        trk->hasCodecPrivate = true;
        const std::string& c = trk->codecId;
        Json cfg;
        if (c == "V_MPEG4/ISO/AVC") cfg = decodeAvcC(d, n);
        else if (c == "V_MPEGH/ISO/HEVC") cfg = decodeHvcC(d, n);
        else if (c == "V_AV1") cfg = decodeAv1C(d, n);
        else if (c == "V_VP9") cfg = decodeVp9CodecPrivate(d, n);
        else if (startsWith(c, "A_AAC")) cfg = decodeAudioSpecificConfig(d, n);
        else if (c == "A_OPUS") cfg = decodeOpusHead(d, n);
        else if (c == "A_VORBIS") cfg = decodeVorbisPrivate(d, n);
        else if (c == "A_FLAC") cfg = (n > 4 && std::memcmp(d, "fLaC", 4) == 0) ? decodeFlacStreamInfo(d + 4, n - 4) : decodeFlacStreamInfo(d, n);
        else if (c == "V_MS/VFW/FOURCC") cfg = decodeBitmapInfoHeader(d, n);
        else if (c == "A_MS/ACM") cfg = decodeWaveFormatEx(d, n);
        if (!cfg.isNull()) {
          for (auto& kv : cfg.asObject()) f[kv.first] = kv.second;
          ti.codecConfig = cfg;
          if (c == "V_MS/VFW/FOURCC" && cfg.contains("biCompression")) ti.codec = codecFromAviFourcc(cfg.get("biCompression", ""));
          if (c == "A_MS/ACM" && cfg.contains("wFormatTag")) ti.codec = codecFromWaveFormatTag(static_cast<uint32_t>(cfg.get("wFormatTag", 0)), cfg.get("wBitsPerSample", 16));
        }
        break;
      }
      default: break;
    }
  } else if (parentId == kIdVideo || parentId == kIdColour || parentId == kIdMastering || parentId == 0x7670) {
    Json& target = parentId == kIdVideo ? trk->video : (parentId == kIdColour ? trk->video["Colour"] : (parentId == kIdMastering ? trk->video["Colour"]["MasteringMetadata"] : trk->video["Projection"]));
    if (info) {
      if (type == EbmlType::Float) target[info->name] = fval;
      else if (type == EbmlType::Uint) target[info->name] = static_cast<unsigned long long>(uval);
      else if (type == EbmlType::Binary) target[info->name] = n ? hexPreview(d, n, 16) : "";
    }
    switch (id) {
      case 0xB0: ti.width = int(uval); break;
      case 0xBA: ti.height = int(uval); break;
      case 0x9A: f["name"] = uval == 1 ? "interlaced" : uval == 2 ? "progressive" : "undetermined"; break;
      case 0x9D: { const char* fo[] = {"progressive", "tff", "undetermined", "", "", "", "bff", "", "", "tff (swapped)", "", "", "", "", "bff (swapped)"}; f["name"] = uval < 15 ? fo[uval] : ""; break; }
      case 0x53B8: f["name"] = uval == 0 ? "mono" : uval == 1 ? "side by side (left first)" : uval == 2 ? "top-bottom (right first)" : uval == 3 ? "top-bottom (left first)" : uval == 11 ? "side by side (right first)" : "other"; break;
      case 0x54B2: f["name"] = uval == 0 ? "pixels" : uval == 1 ? "centimeters" : uval == 2 ? "inches" : uval == 3 ? "display aspect ratio" : "unknown"; break;
      case 0x55B9: f["name"] = uval == 1 ? "broadcast (limited)" : uval == 2 ? "full" : uval == 3 ? "defined by MatrixCoefficients/TransferCharacteristics" : "unspecified"; break;
      default: break;
    }
  } else if (parentId == kIdAudio) {
    if (info) {
      if (type == EbmlType::Float) trk->audio[info->name] = fval;
      else if (type == EbmlType::Uint) trk->audio[info->name] = static_cast<unsigned long long>(uval);
    }
    switch (id) {
      case 0xB5: ti.sampleRate = int(fval + 0.5); break;
      case 0x78B5: ti.extra["outputSamplingFrequency"] = fval; break;
      case 0x9F: ti.channels = int(uval); break;
      case 0x6264: ti.bitsPerSample = int(uval); break;
      default: break;
    }
  } else if (parentId == 0x6240 || parentId == kIdContentCompression || parentId == kIdContentEncryption || parentId == 0x47E7) {
    if (curEncoding >= 0 && curEncoding < int(trk->encodings.size()) && info) {
      Json& enc = trk->encodings[size_t(curEncoding)];
      if (type == EbmlType::Uint) enc[info->name] = static_cast<unsigned long long>(uval);
      else if (type == EbmlType::Binary) enc[info->name] = n ? toHex(d, n, true, "") : "";
    }
    if (id == 0x5033) {
      f["name"] = uval == 0 ? "compression" : uval == 1 ? "encryption" : "unknown";
      if (uval == 1) trk->hasEncryption = true;
      else trk->hasCompression = true;
    }
    if (id == 0x4254) {
      f["name"] = uval == 0 ? "zlib" : uval == 1 ? "bzlib" : uval == 2 ? "lzo1x" : uval == 3 ? "header stripping" : "unknown";
      trk->hasCompression = true;
    }
    if (id == 0x47E1) {
      f["name"] = uval == 0 ? "not encrypted" : uval == 1 ? "DES" : uval == 2 ? "3DES" : uval == 3 ? "Twofish" : uval == 4 ? "Blowfish" : uval == 5 ? "AES" : "unknown";
      trk->hasEncryption = true;
      ti.encryptionScheme = uval == 5 ? "aes" : "other";
    }
  }
}

void EbmlParser::Impl::onBlock(const EbmlBlockHeader& hdr, uint64_t payloadOffset, uint64_t payloadSize, bool key, uint64_t blockDurationTicks, bool hasBlockDuration, uint64_t elementOffset) {
  (void)payloadSize;
  if (skipBlocks) return;
  ++blockCount;
  frameCount += hdr.frameCount;
  if (!clusters.empty()) ++clusters.back().blocks;
  TrackB* trk = nullptr;
  for (TrackB& t : tracks)
    if (t.number == hdr.trackNumber) trk = &t;
  int64_t tsTicks = satAdd(clusterTs, hdr.timestamp);
  int64_t tsNs = satMul(tsTicks, clampToI64(timestampScale));
  uint64_t frameDurNs = 0;
  if (hasBlockDuration && hdr.frameCount) frameDurNs = blockDurationTicks * timestampScale / hdr.frameCount;
  else if (trk && trk->defaultDurationNs) frameDurNs = trk->defaultDurationNs;

  if (tableMode) {
    if (hdr.trackNumber == tableTrack) {
      uint64_t off = payloadOffset + hdr.headerSize;
      for (uint32_t i = 0; i < hdr.frameCount; ++i) {
        if (tableIndex >= tableFirst && tableIndex < tableLast) {
          SampleInfo s;
          s.index = tableIndex;
          s.offset = off;
          s.size = i < hdr.frameSizes.size() ? hdr.frameSizes[i] : 0;
          int64_t frameNs = satAdd(tsNs, satMul(clampToI64(frameDurNs), i));
          s.dts = nsToTicks(frameNs);
          s.cts = s.dts;
          s.duration = static_cast<uint32_t>(nsToTicks(clampToI64(frameDurNs)));
          s.sync = key;
          s.flags = hdr.flags;
          tableOut->push_back(s);
        }
        off += i < hdr.frameSizes.size() ? hdr.frameSizes[i] : 0;
        ++tableIndex;
      }
    }
    return;
  }
  if (!trk) {
    Json det = Json::object();
    det["trackNumber"] = static_cast<unsigned long long>(hdr.trackNumber);
    finding(Severity::Error, "block_unknown_track", strf("block at %llu references track number %llu without TrackEntry", static_cast<unsigned long long>(elementOffset), static_cast<unsigned long long>(hdr.trackNumber)), elementOffset, det);
    return;
  }
  trk->blocks++;
  trk->frames += hdr.frameCount;
  if (hdr.frameCount > 1) trk->lacedBlocks++;
  uint64_t bytes = 0;
  for (uint32_t s : hdr.frameSizes) {
    bytes += s;
    trk->maxFrameSize = std::max(trk->maxFrameSize, s);
  }
  trk->bytes += bytes;
  if (key) {
    trk->keyBlocks++;
    if (trk->haveKey) trk->maxGop = std::max(trk->maxGop, trk->blocks - 1 - trk->lastKeyBlock);
    trk->lastKeyBlock = trk->blocks - 1;
    trk->haveKey = true;
  }
  if (trk->firstNs == INT64_MIN || tsNs < trk->firstNs) trk->firstNs = tsNs;
  if (trk->lastNs != INT64_MIN) {
    int64_t dt = satSub(tsNs, trk->lastNs);
    if (dt > 0 && trk->intervalHist.size() < 4096) trk->intervalHist[dt]++;
    else if (dt > 0 && trk->intervalHist.count(dt)) trk->intervalHist[dt]++;
  }
  trk->lastNs = std::max(trk->lastNs, tsNs);
  int64_t endNs = satAdd(tsNs, satMul(clampToI64(frameDurNs), hdr.frameCount));
  trk->lastEndNs = std::max(trk->lastEndNs, endNs);
  double tsec = double(tsNs) / 1e9;
  trk->window.emplace_back(tsec, bytes);
  trk->windowBytes += bytes;
  while (!trk->window.empty() && trk->window.front().first <= tsec - 1.0) {
    trk->windowBytes -= trk->window.front().second;
    trk->window.pop_front();
  }
  trk->maxWindowBytes = std::max(trk->maxWindowBytes, trk->windowBytes);
  if (opt.includeSampleTable && (opt.maxSamplesPerTrack == 0 || trk->info.samples.size() < opt.maxSamplesPerTrack)) {
    uint64_t off = payloadOffset + hdr.headerSize;
    for (uint32_t i = 0; i < hdr.frameCount; ++i) {
      if (opt.maxSamplesPerTrack && trk->info.samples.size() >= opt.maxSamplesPerTrack) break;
      SampleInfo s;
      s.index = trk->frames - hdr.frameCount + i;
      s.offset = off;
      s.size = i < hdr.frameSizes.size() ? hdr.frameSizes[i] : 0;
      s.dts = nsToTicks(satAdd(tsNs, satMul(clampToI64(frameDurNs), i)));
      s.cts = s.dts;
      s.duration = static_cast<uint32_t>(nsToTicks(clampToI64(frameDurNs)));
      s.sync = key;
      s.flags = hdr.flags;
      trk->info.samples.push_back(s);
      off += s.size;
    }
  }
  // out of file
  uint64_t dataEnd = payloadOffset + hdr.headerSize + bytes;
  if (dataEnd > fileSize) finding(Severity::Error, "sample_offset_out_of_file", strf("block at %llu (track %llu) extends past end of file", static_cast<unsigned long long>(elementOffset), static_cast<unsigned long long>(hdr.trackNumber)), elementOffset);
}

void EbmlParser::Impl::finalize() {
  const uint32_t tps = ticksPerSecond();
  bool webm = docType == "webm";
  if (!hasSegment) finding(Severity::Error, "missing_mandatory_element", "Segment element missing", 0);
  if (hasSegment && !hasInfo) finding(Severity::Error, "missing_mandatory_element", "Info element missing", UINT64_MAX);
  if (hasSegment && !hasTracks) finding(Severity::Error, "missing_mandatory_element", "Tracks element missing", UINT64_MAX);
  if (hasSegment && !hasSeekHead) finding(Severity::Info, "missing_seekhead", "no SeekHead element", UINT64_MAX);
  if (hasSegment && !hasCues) finding(segmentUnknownSize ? Severity::Info : Severity::Warning, "missing_cues", segmentUnknownSize ? "no Cues element (live stream)" : "no Cues element (seeking requires a scan)", UINT64_MAX);
  if (clusterTsSeen && firstClusterTs != 0) finding(Severity::Info, "first_cluster_timestamp_nonzero", strf("first Cluster timestamp is %lld (%.3f s)", static_cast<long long>(firstClusterTs), double(firstClusterTs) * double(timestampScale) / 1e9), UINT64_MAX);

  int64_t lastEndNs = INT64_MIN;
  for (TrackB& t : tracks) {
    TrackInfo& ti = t.info;
    Json det = Json::object();
    det["trackNumber"] = static_cast<unsigned long long>(t.number);
    det["codecId"] = t.codecId;
    if (!t.hasLanguage) ti.language = "eng";  // Matroska default
    ti.timescale = tps;
    ti.sampleCount = t.frames;
    ti.keyFrameCount = t.keyBlocks;
    ti.totalBytes = t.bytes;
    ti.maxSampleSize = t.maxFrameSize;
    ti.avgSampleSize = t.frames ? static_cast<uint32_t>(t.bytes / t.frames) : 0;
    ti.maxGop = static_cast<uint32_t>(std::min<uint64_t>(t.maxGop, 0xFFFFFFFFu));
    if (t.haveKey && t.blocks > t.lastKeyBlock + 1) ti.maxGop = std::max<uint32_t>(ti.maxGop, static_cast<uint32_t>(t.blocks - 1 - t.lastKeyBlock));
    ti.encrypted = t.hasEncryption;
    ti.extra["trackType"] = static_cast<unsigned long long>(t.type);
    ti.extra["blocks"] = static_cast<unsigned long long>(t.blocks);
    ti.extra["lacedBlocks"] = static_cast<unsigned long long>(t.lacedBlocks);
    if (!t.video.empty()) ti.extra["Video"] = t.video;
    if (!t.audio.empty()) ti.extra["Audio"] = t.audio;
    if (!t.encodings.empty()) ti.extra["ContentEncodings"] = t.encodings;
    if (t.hasCompression) ti.extra["compressed"] = true;
    // frame rate
    if (t.defaultDurationNs) ti.frameRate = 1e9 / double(t.defaultDurationNs);
    else if (ti.kind == StreamDescriptor::Kind::Video) {
      int64_t mode = 0;
      uint64_t modeCount = 0;
      for (const auto& kv : t.intervalHist)
        if (kv.second > modeCount) {
          modeCount = kv.second;
          mode = kv.first;
        }
      if (mode > 0) ti.frameRate = 1e9 / double(mode);
    }
    if (ti.kind != StreamDescriptor::Kind::Video) ti.frameRate = 0.0;
    // duration
    if (t.firstNs != INT64_MIN) {
      int64_t endNs = t.lastEndNs > t.lastNs ? t.lastEndNs : t.lastNs;
      ti.firstDts = nsToTicks(t.firstNs);
      ti.minCts = ti.firstDts;
      ti.duration = static_cast<uint64_t>(std::max<int64_t>(0, satSub(nsToTicks(endNs), ti.firstDts)));
      ti.durationSec = (double(endNs) - double(t.firstNs)) / 1e9;
      lastEndNs = std::max(lastEndNs, endNs);
    } else if (hasInfoDuration) {
      ti.durationSec = infoDuration * double(timestampScale) / 1e9;
      ti.duration = static_cast<uint64_t>(ti.durationSec * tps);
    }
    if (ti.durationSec > 0) ti.avgBitrate = double(t.bytes) * 8.0 / ti.durationSec;
    ti.maxBitrate = double(t.maxWindowBytes) * 8.0;
    if (ti.durationSec > 0 && ti.durationSec < 1.0) ti.maxBitrate = std::max(ti.maxBitrate, ti.avgBitrate);
    // findings
    if (t.blocks == 0 && !stoppedAtMaxClusters) finding(Severity::Warning, "track_without_blocks", strf("track %llu (%s) has no blocks", static_cast<unsigned long long>(t.number), t.codecId.c_str()), UINT64_MAX, det);
    if (webm) {
      const std::string& c = t.codecId;
      bool ok = c == "V_VP8" || c == "V_VP9" || c == "V_AV1" || c == "A_VORBIS" || c == "A_OPUS" || c == "S_TEXT/WEBVTT";
      if (!ok) finding(Severity::Error, "webm_codec_not_allowed", strf("track %llu uses %s which is not allowed in WebM", static_cast<unsigned long long>(t.number), c.c_str()), UINT64_MAX, det);
    }
    {
      const std::string& c = t.codecId;
      bool needs = c == "V_MPEG4/ISO/AVC" || c == "V_MPEGH/ISO/HEVC" || c == "V_AV1" || c == "A_VORBIS" || c == "A_FLAC" || startsWith(c, "A_AAC") ||
                   c == "A_OPUS" || c == "V_MS/VFW/FOURCC" || c == "A_MS/ACM" || c == "S_VOBSUB" || c == "S_TEXT/SSA" || c == "S_TEXT/ASS" || c == "V_MPEG4/ISO/ASP" || c == "V_MPEG4/ISO/SP";
      if (needs && !t.hasCodecPrivate) finding(Severity::Warning, "codecprivate_missing", strf("track %llu (%s) has no CodecPrivate", static_cast<unsigned long long>(t.number), c.c_str()), UINT64_MAX, det);
    }
    if (ti.kind == StreamDescriptor::Kind::Video && t.lacedBlocks) finding(Severity::Info, "lacing_in_video", strf("track %llu uses lacing in %llu video block(s)", static_cast<unsigned long long>(t.number), static_cast<unsigned long long>(t.lacedBlocks)), UINT64_MAX, det);
    if (t.hasEncryption) finding(Severity::Info, "encrypted_track", strf("track %llu uses ContentEncryption", static_cast<unsigned long long>(t.number)), UINT64_MAX, det);
    if (ti.codec == "aac" && ti.codecConfig.contains("samplingFrequency") && ti.sampleRate == 0) ti.sampleRate = ti.codecConfig.get("samplingFrequency", 0);
    ti.codecString = codecStringRfc6381(ti);
    rep->tracks.push_back(ti);
  }
  if (hasInfoDuration && lastEndNs != INT64_MIN) {
    double infoSec = infoDuration * double(timestampScale) / 1e9;
    double blockSec = double(lastEndNs) / 1e9;
    if (std::abs(infoSec - blockSec) > 1.0) {
      Json det = Json::object();
      det["infoDurationSec"] = infoSec;
      det["lastBlockEndSec"] = blockSec;
      finding(Severity::Warning, "duration_mismatch", strf("Info.Duration %.3f s differs from last block end %.3f s", infoSec, blockSec), UINT64_MAX, det);
    }
  }
  // summary
  Json& s = rep->summary;
  s["docType"] = docType;
  s["docTypeVersion"] = static_cast<unsigned long long>(docTypeVersion);
  s["docTypeReadVersion"] = static_cast<unsigned long long>(docTypeReadVersion);
  s["ebmlVersion"] = static_cast<unsigned long long>(ebmlVersion);
  s["timestampScale"] = static_cast<unsigned long long>(timestampScale);
  s["ticksPerSecond"] = tps;
  s["duration"] = infoDuration;
  s["durationSec"] = hasInfoDuration ? infoDuration * double(timestampScale) / 1e9 : (lastEndNs != INT64_MIN ? double(lastEndNs) / 1e9 : 0.0);
  s["muxingApp"] = muxingApp;
  s["writingApp"] = writingApp;
  s["title"] = title;
  s["dateUtc"] = dateUtc;
  s["segmentUID"] = segmentUid;
  s["segmentUnknownSize"] = segmentUnknownSize;
  s["unknownSizeElements"] = static_cast<unsigned long long>(unknownSizeCount);
  s["clusterCount"] = static_cast<unsigned long long>(clusters.size());
  s["blockCount"] = static_cast<unsigned long long>(blockCount);
  s["frameCount"] = static_cast<unsigned long long>(frameCount);
  s["cuePointCount"] = static_cast<unsigned long long>(cuePoints);
  s["hasCues"] = hasCues;
  s["hasSeekHead"] = hasSeekHead;
  s["hasChapters"] = hasChapters;
  s["hasTags"] = hasTags;
  s["hasAttachments"] = hasAttachments;
  s["crcElementsChecked"] = static_cast<unsigned long long>(crcChecked);
  s["crcMismatches"] = static_cast<unsigned long long>(crcBad);
  s["voidBytes"] = static_cast<unsigned long long>(voidBytes);
  s["firstClusterTimestamp"] = clusterTsSeen ? Json(static_cast<long long>(firstClusterTs)) : Json();
  s["clusterTimestampNonMonotonic"] = static_cast<unsigned long long>(nonMonotonic);
  s["elementCount"] = static_cast<unsigned long long>(elementCount);
  if (!seekEntries.empty()) s["seekHead"] = seekEntries;
  if (!chapters.empty()) s["chapters"] = chapters;
  if (!attachments.empty()) s["attachments"] = attachments;
  if (!tags.empty()) s["metadata"] = tags;
  if (!unknownIds.empty()) {
    Json u = Json::object();
    for (const auto& kv : unknownIds) u[strf("0x%X", kv.first)] = kv.second;
    s["unknownElements"] = u;
  }
  // descriptor
  MediaDescriptor& md = rep->descriptor;
  md.path = rep->path;
  md.container = webm ? "webm" : "matroska";
  md.containerLong = webm ? "WebM" : "Matroska";
  md.sizeBytes = static_cast<int64_t>(fileSize);
  md.durationSec = s.get("durationSec", 0.0);
  if (md.durationSec > 0) md.bitrate = static_cast<int64_t>(double(fileSize) * 8.0 / md.durationSec);
  md.metadata = tags;
  if (!title.empty()) md.metadata["title"] = title;
  if (!muxingApp.empty()) md.metadata["muxing_app"] = muxingApp;
  if (!writingApp.empty()) md.metadata["writing_app"] = writingApp;
  if (!dateUtc.empty()) md.metadata["date_utc"] = dateUtc;
  for (const TrackB& t : tracks) {
    const TrackInfo& ti = t.info;
    StreamDescriptor sd;
    sd.index = ti.index;
    sd.id = static_cast<int>(ti.id);
    sd.kind = ti.kind;
    sd.codec = ti.codec;
    sd.codecLong = ti.sampleEntry;
    sd.width = ti.width;
    sd.height = ti.height;
    sd.frameRate = ti.frameRate;
    sd.sampleRate = ti.sampleRate;
    sd.channels = ti.channels;
    sd.audioBitDepth = ti.bitsPerSample;
    sd.bitrate = static_cast<int64_t>(ti.avgBitrate);
    sd.language = ti.language;
    sd.title = ti.name;
    sd.durationSec = ti.durationSec;
    sd.frameCount = static_cast<int64_t>(ti.sampleCount);
    sd.isDefault = ti.isDefault;
    sd.gopSize = static_cast<int>(ti.maxGop);
    const Json& c = ti.codecConfig;
    if (ti.codec == "h264" && c.contains("AVCProfileIndication")) { sd.profile = c.get("profileName", ""); sd.level = c.get("AVCLevelIndication", -1); sd.bitDepth = c.get("bit_depth_luma", 8); sd.chromaFormat = c.get("chromaFormatName", "4:2:0"); }
    else if (ti.codec == "hevc" && c.contains("general_profile_idc")) { sd.profile = c.get("profileName", ""); sd.level = c.get("general_level_idc", -1); sd.bitDepth = c.get("bitDepthLuma", 8); sd.chromaFormat = c.get("chromaFormatName", "4:2:0"); }
    else if (ti.codec == "av1" && c.contains("seq_profile")) { sd.profile = c.get("profileName", ""); sd.level = c.get("seq_level_idx_0", -1); sd.bitDepth = c.get("bitDepth", 8); sd.chromaFormat = c.get("chromaFormatName", "4:2:0"); }
    else if (ti.codec == "vp9" && c.contains("profile")) { sd.profile = strf("Profile %d", c.get("profile", 0)); sd.level = c.get("level", -1); sd.bitDepth = c.get("bitDepth", 8); }
    else if (ti.codec == "aac" && c.contains("audioObjectType")) { sd.profile = c.get("profileName", ""); if (c.get("channels", 0) > 0 && sd.channels == 0) sd.channels = c.get("channels", 0); }
    else if (ti.codec == "opus" && c.contains("channels")) { if (sd.channels == 0) sd.channels = c.get("channels", 0); }
    const Json* colour = t.video.find("Colour");
    if (colour) {
      sd.colorPrimaries = colour->get("Primaries", 2);
      sd.colorTrc = colour->get("TransferCharacteristics", 2);
      sd.colorSpace = colour->get("MatrixCoefficients", 2);
      sd.colorRange = colour->get("Range", 0);
      if (colour->contains("BitsPerChannel") && sd.bitDepth == 0) sd.bitDepth = colour->get("BitsPerChannel", 0);
    }
    if (t.video.contains("FlagInterlaced")) sd.interlaced = t.video.get("FlagInterlaced", int64_t(0)) == 1;
    if (t.video.contains("DisplayWidth") && t.video.contains("DisplayHeight") && ti.width && ti.height) {
      int64_t dw = t.video.get("DisplayWidth", int64_t(0)), dh = t.video.get("DisplayHeight", int64_t(0));
      if (dw > 0 && dh > 0) {
        sd.sarNum = static_cast<int>(dw * ti.height);
        sd.sarDen = static_cast<int>(dh * ti.width);
      }
    }
    if (ti.channels == 1) sd.channelLayout = "mono";
    else if (ti.channels == 2) sd.channelLayout = "stereo";
    else if (ti.channels == 6) sd.channelLayout = "5.1";
    else if (ti.channels == 8) sd.channelLayout = "7.1";
    sd.extra["codecId"] = ti.sampleEntry;
    sd.extra["codecString"] = ti.codecString;
    if (ti.encrypted) sd.extra["encrypted"] = true;
    md.streams.push_back(std::move(sd));
  }
  if (rep->truncated) {
    rep->root.truncated = true;
    s["truncated"] = true;
    if (!rep->hasFinding("file_truncated")) finding(Severity::Warning, "file_truncated", "file ends inside a declared element", fileSize);
  }
}

EbmlParser::EbmlParser() : impl_(new Impl) {}
EbmlParser::~EbmlParser() = default;

Status EbmlParser::parse(FileReader& in, const InspectorOptions& options, ContainerReport* report) {
  if (!report) return Status::Error("null report");
  if (!in.isOpen()) return Status::Error("reader not open");
  *impl_ = Impl();
  Impl& im = *impl_;
  im.in = &in;
  im.opt = options;
  im.rep = report;
  im.fileSize = in.size();
  report->format = ContainerFormat::EBML;
  report->fileSize = in.size();
  report->root = Node();
  report->root.type = "root";
  report->root.name = "EBML file";
  report->root.size = in.size();
  im.nodeCount = 1;
  im.walk(0, in.size(), 0, &report->root, 0, false, nullptr);
  report->brand = im.docType;
  im.finalize();
  return Status::Ok();
}

Status EbmlParser::sampleTable(FileReader& in, uint32_t trackNumber, uint64_t firstIndex, uint64_t count, std::vector<SampleInfo>* out) const {
  if (!out) return Status::Error("null output");
  out->clear();
  if (!impl_->rep) return Status::Error("parse() not called");
  bool found = false;
  for (const TrackB& t : impl_->tracks)
    if (t.number == trackNumber) found = true;
  if (!found) return Status::Error(strf("track %u not found", trackNumber));
  // Re-walk the clusters in a scratch state that shares the static information.
  Impl scratch;
  scratch.in = &in;
  scratch.opt = impl_->opt;
  scratch.opt.includeSampleTable = false;
  scratch.opt.verifyCrc = false;
  ContainerReport dummy;
  dummy.path = impl_->rep ? impl_->rep->path : "";
  scratch.rep = &dummy;
  scratch.fileSize = in.size();
  scratch.timestampScale = impl_->timestampScale;
  scratch.tracks = impl_->tracks;
  scratch.tableMode = true;
  scratch.tableTrack = trackNumber;
  scratch.tableFirst = firstIndex;
  scratch.tableLast = count ? firstIndex + count : UINT64_MAX;
  scratch.tableOut = out;
  for (const ClusterRec& cr : impl_->clusters) {
    if (scratch.tableIndex >= scratch.tableLast) break;
    scratch.clusterTs = 0;
    scratch.clusterHasTs = false;
    scratch.clusters.push_back(cr);
    scratch.walk(cr.offset + cr.headerSize, cr.offset + cr.size, 1, nullptr, kIdCluster, false, nullptr);
  }
  return Status::Ok();
}

}  // namespace mats::container
