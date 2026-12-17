#pragma once
// NAL unit layer shared by H.264 / HEVC / VVC: Annex B start code scanning, length prefixed
// (avcC/hvcC/vvcC) splitting, NAL header parsing, emulation prevention removal and an incremental
// Annex B splitter for PES / network delivered byte chunks.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace mats {
namespace codec {

enum class NalCodec { AVC = 0, HEVC, VVC };
const char* nalCodecName(NalCodec c);

// Location of one NAL unit inside a buffer.
struct NalUnitRef {
  size_t offset = 0;       // offset of the first NAL header byte (just after the start code / length field)
  size_t size = 0;         // NAL unit size in bytes (header + payload, emulation prevention bytes included, trailing zeros removed)
  int startCodeLen = 0;    // 3 or 4 for Annex B (4 when a zero_byte precedes 0x000001); length prefix size (1..4) for length-prefixed data
  size_t startOffset() const { return offset - size_t(startCodeLen); }  // offset of the start code / length field
  size_t endOffset() const { return offset + size; }
};

// Annex B scanner: finds all NAL units delimited by 0x000001 / 0x00000001 start codes.
// Trailing zero bytes before the next start code are not counted in `size` (they are trailing_zero_8bits).
// Bytes before the first start code are ignored. Returns the number of NAL units appended to *out.
size_t findNalUnits(const uint8_t* data, size_t size, std::vector<NalUnitRef>* out);
// Position of the next start code (0x000001) at or after `from`, or `size` when none. *startCodeLen receives 3 or 4.
size_t findStartCode(const uint8_t* data, size_t size, size_t from, int* startCodeLen);
// Length prefixed NAL units (ISO BMFF sample / avcC / hvcC / vvcC, lengthSize 1..4). Stops at a truncated length.
// Returns the number of NAL units appended; *truncated (optional) is set when the buffer ended inside a NAL.
size_t splitLengthPrefixedNalUnits(const uint8_t* data, size_t size, int lengthSize, std::vector<NalUnitRef>* out,
                                   bool* truncated = nullptr);

// H.264 nal_unit_type values.
enum H264NalType : int {
  kH264NalUnspecified = 0, kH264NalSliceNonIdr = 1, kH264NalSliceDpA = 2, kH264NalSliceDpB = 3, kH264NalSliceDpC = 4,
  kH264NalSliceIdr = 5, kH264NalSei = 6, kH264NalSps = 7, kH264NalPps = 8, kH264NalAud = 9, kH264NalEndOfSeq = 10,
  kH264NalEndOfStream = 11, kH264NalFiller = 12, kH264NalSpsExt = 13, kH264NalPrefix = 14, kH264NalSubsetSps = 15,
  kH264NalDps = 16, kH264NalSliceAux = 19, kH264NalSliceExt = 20, kH264NalSliceExtDepth = 21
};
// HEVC nal_unit_type values.
enum HevcNalType : int {
  kHevcNalTrailN = 0, kHevcNalTrailR = 1, kHevcNalTsaN = 2, kHevcNalTsaR = 3, kHevcNalStsaN = 4, kHevcNalStsaR = 5,
  kHevcNalRadlN = 6, kHevcNalRadlR = 7, kHevcNalRaslN = 8, kHevcNalRaslR = 9,
  kHevcNalBlaWLp = 16, kHevcNalBlaWRadl = 17, kHevcNalBlaNLp = 18, kHevcNalIdrWRadl = 19, kHevcNalIdrNLp = 20,
  kHevcNalCra = 21, kHevcNalVps = 32, kHevcNalSps = 33, kHevcNalPps = 34, kHevcNalAud = 35, kHevcNalEos = 36,
  kHevcNalEob = 37, kHevcNalFd = 38, kHevcNalPrefixSei = 39, kHevcNalSuffixSei = 40
};
// VVC nal_unit_type values.
enum VvcNalType : int {
  kVvcNalTrail = 0, kVvcNalStsa = 1, kVvcNalRadl = 2, kVvcNalRasl = 3, kVvcNalIdrWRadl = 7, kVvcNalIdrNLp = 8,
  kVvcNalCra = 9, kVvcNalGdr = 10, kVvcNalOpi = 12, kVvcNalDci = 13, kVvcNalVps = 14, kVvcNalSps = 15, kVvcNalPps = 16,
  kVvcNalPrefixAps = 17, kVvcNalSuffixAps = 18, kVvcNalPh = 19, kVvcNalAud = 20, kVvcNalEos = 21, kVvcNalEob = 22,
  kVvcNalPrefixSei = 23, kVvcNalSuffixSei = 24, kVvcNalFd = 25
};

// Parsed NAL unit (header + RBSP with emulation prevention bytes removed).
struct NalUnit {
  NalCodec codec = NalCodec::AVC;
  int type = -1;             // nal_unit_type
  int refIdc = 0;            // H.264 nal_ref_idc (0 for HEVC/VVC)
  int layerId = 0;           // HEVC/VVC nuh_layer_id
  int temporalId = 0;        // HEVC/VVC TemporalId (nuh_temporal_id_plus1 - 1); H.264: 0
  bool forbiddenZeroBit = false;  // true when the forbidden_zero_bit was set (corrupt)
  int headerSize = 0;        // 1 (AVC) or 2 (HEVC/VVC)
  const uint8_t* raw = nullptr;   // NAL unit bytes (header first, emulation prevention bytes present). Not owned.
  size_t rawSize = 0;
  std::vector<uint8_t> rbsp; // payload after the header with emulation prevention removed (rbsp_trailing_bits still present)
  int64_t streamOffset = -1; // absolute offset of the NAL header in the stream (when known)
  int startCodeLen = 0;

  std::string typeName() const;  // e.g. "SPS", "IDR_W_RADL", "TRAIL_R", "PH"
  bool isVcl() const;            // slice / picture data NAL
  bool isSlice() const { return isVcl(); }
  bool isParameterSet() const;   // VPS/SPS/PPS (+ VVC DCI/APS)
  bool isSei() const;
  bool isAud() const;
};

// Parses a NAL unit header and removes emulation prevention bytes. `data` must stay valid while `out->raw` is used.
// Returns false when the data is too short for the header (out->type = -1).
bool parseNalUnit(NalCodec codec, const uint8_t* data, size_t size, NalUnit* out);
// Header only (no RBSP copy).
bool parseNalHeader(NalCodec codec, const uint8_t* data, size_t size, NalUnit* out);
// NAL unit type name per codec ("SPS", "PPS", "SEI", "IDR", "CRA", ...). Returns "Reserved"/"Unspecified" otherwise.
const char* nalTypeName(NalCodec codec, int type);
// VCL classification per codec.
bool isVclNalType(NalCodec codec, int type);
// HEVC/VVC: IRAP (BLA/IDR/CRA/GDR) classification.
bool isIrapNalType(NalCodec codec, int type);

// Incremental Annex B splitter. Feed arbitrary byte chunks (PES payloads, network packets, file blocks);
// complete NAL units are emitted in order with absolute stream offsets. The last NAL unit is only emitted
// on the next start code or on flush() (its end cannot be known earlier).
class AnnexBSplitter {
 public:
  struct Output {
    int64_t offset = 0;            // absolute offset of the NAL header byte in the fed stream
    int startCodeLen = 0;          // 3 or 4
    std::vector<uint8_t> data;     // NAL unit bytes (header + payload, EP bytes present, trailing zeros removed)
  };
  using Callback = std::function<void(const Output&)>;

  explicit AnnexBSplitter(size_t maxNalSize = size_t(64) << 20);
  // Appends bytes; emits complete NAL units into *out (appended) or to the callback.
  void feed(const uint8_t* data, size_t size, std::vector<Output>* out);
  void feed(const uint8_t* data, size_t size, const Callback& cb);
  // Emits the pending (last) NAL unit, if any.
  void flush(std::vector<Output>* out);
  void flush(const Callback& cb);
  void reset();
  int64_t bytesFed() const { return bytesFed_; }
  size_t pendingBytes() const { return buffer_.size(); }
  // Number of bytes that were discarded because no start code was found (leading garbage) or the NAL exceeded maxNalSize.
  int64_t discardedBytes() const { return discarded_; }

 private:
  void process(const Callback& cb, bool flushing);
  std::vector<uint8_t> buffer_;
  int64_t bufferStreamOffset_ = 0;  // stream offset of buffer_[0]
  int64_t bytesFed_ = 0;
  int64_t discarded_ = 0;
  size_t maxNalSize_;
  bool haveStart_ = false;          // buffer_ begins with a start code
  int startCodeLen_ = 0;
  size_t scanPos_ = 0;              // position in buffer_ from which to search the next start code
};

}  // namespace codec
}  // namespace mats
