#pragma once
// PES header parsing and per-PID PES reassembly.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/core/Time.h"
#include "mats/ts/TsPacket.h"

namespace mats {
namespace ts {

constexpr uint8_t kStreamIdProgramStreamMap = 0xBC;
constexpr uint8_t kStreamIdPrivate1 = 0xBD;
constexpr uint8_t kStreamIdPadding = 0xBE;
constexpr uint8_t kStreamIdPrivate2 = 0xBF;
constexpr uint8_t kStreamIdEcm = 0xF0;
constexpr uint8_t kStreamIdEmm = 0xF1;
constexpr uint8_t kStreamIdDsmcc = 0xF2;
constexpr uint8_t kStreamIdH222Type_E = 0xF8;
constexpr uint8_t kStreamIdProgramStreamDirectory = 0xFF;
constexpr uint8_t kStreamIdExtended = 0xFD;  // uses stream_id_extension

struct PesHeader {
  uint8_t streamId = 0;
  uint16_t packetLength = 0;       // PES_packet_length (0 = unbounded, video only)
  bool hasOptionalHeader = false;  // MPEG-2 optional header present for this stream_id
  uint8_t scrambling = 0;
  bool priority = false;
  bool dataAlignment = false;
  bool copyright = false;
  bool original = false;
  bool hasPts = false;
  bool hasDts = false;
  int64_t pts = kInvalidTimestamp;  // 90 kHz
  int64_t dts = kInvalidTimestamp;
  bool hasEscr = false;
  int64_t escr = kInvalidTimestamp;  // 27 MHz
  bool hasEsRate = false;
  uint32_t esRate = 0;  // in 50 bytes/s units
  bool hasDsmTrickMode = false;
  uint8_t trickModeControl = 0;
  uint8_t trickModeField = 0;  // remaining 5 bits (field_id/intra_slice_refresh/frequency_truncation/rep_cntrl)
  bool hasAdditionalCopyInfo = false;
  uint8_t additionalCopyInfo = 0;
  bool hasCrc = false;
  uint16_t previousPesCrc = 0;
  bool hasExtension = false;
  bool hasPrivateData = false;
  uint8_t privateData[16] = {0};
  bool hasPackHeader = false;
  uint8_t packFieldLength = 0;
  bool hasProgramPacketSequenceCounter = false;
  uint8_t programPacketSequenceCounter = 0;
  bool mpeg1Mpeg2Identifier = false;
  uint8_t originalStuffLength = 0;
  bool hasPStdBuffer = false;
  bool pStdBufferScale = false;
  uint16_t pStdBufferSize = 0;
  bool hasExtension2 = false;
  uint8_t extension2Length = 0;
  bool streamIdExtensionFlag = false;  // false => stream_id_extension present
  uint8_t streamIdExtension = 0;
  bool hasTref = false;
  int64_t tref = kInvalidTimestamp;
  uint8_t headerDataLength = 0;
  int headerLength = 6;  // total bytes from start code prefix to the first payload byte

  bool isVideo() const { return streamId >= 0xE0 && streamId <= 0xEF; }
  bool isAudio() const { return streamId >= 0xC0 && streamId <= 0xDF; }
  std::string streamIdName() const;
  Json toJson() const;
};

// Returns the header length (>= 6) when the header is complete and valid, 0 when more bytes are needed,
// -1 when there is no PES start code prefix.
int parsePesHeader(const uint8_t* data, size_t size, PesHeader* out);
// Name of a stream_id ("video stream 0", "private_stream_1", ...).
std::string pesStreamIdName(uint8_t streamId);
// MPEG-1 system stream PES header variant (used by the PS parser): same return convention.
int parseMpeg1PesHeader(const uint8_t* data, size_t size, PesHeader* out);

struct PesPacket {
  uint16_t pid = 0;  // 0 for program streams (then header.streamId identifies the stream)
  PesHeader header;
  std::vector<uint8_t> payload;  // ES bytes (empty when the reassembler does not collect payload)
  int64_t pts = kInvalidTimestamp;
  int64_t dts = kInvalidTimestamp;
  int64_t byteOffset = -1;        // offset of the first TS packet of this PES
  int64_t arrivalWallNs = 0;
  int64_t streamTimeNs = kInvalidTimestamp;
  int64_t pcrAtStart = kInvalidTimestamp;  // interpolated PCR (27 MHz) when the PES started
  int tsPacketCount = 0;
  size_t totalBytes = 0;  // header + payload bytes seen (even when payload not collected)
  bool complete = true;   // false when terminated early (CC break / flush / new PUSI before length satisfied)
  bool truncated = false; // payload collection stopped at maxPayload
  // Elementary stream position: PES payload bytes of this PID counted from the start of the stream (all PES packets,
  // headers excluded). payload[0] is ES byte `esOffset`.
  int64_t esOffset = 0;
  // Which TS packet carried which payload bytes (filled when the reassembler records the layout): payload bytes
  // [layout[k].payloadOffset, layout[k+1].payloadOffset) came from the TS packet at file offset layout[k].packetOffset.
  struct EsChunk {
    uint32_t payloadOffset = 0;
    int64_t packetOffset = -1;  // file offset of the TS packet (sync byte)
    uint16_t posInPacket = 0;   // position of payload[payloadOffset] inside that packet (from the sync byte)
  };
  std::vector<EsChunk> layout;
};

class PesReassembler {
 public:
  using Callback = std::function<void(const PesPacket&)>;
  using HeaderCallback = std::function<void(const PesHeader&, int64_t byteOffset, int64_t streamTimeNs, int64_t pcrAtStart)>;

  PesReassembler();
  void setPid(uint16_t pid) { pkt_.pid = pid; }
  void setCallback(Callback cb) { cb_ = std::move(cb); }
  void setHeaderCallback(HeaderCallback cb) { hcb_ = std::move(cb); }
  // When false only headers are parsed (no payload copy) - cheap for pure timing analysis.
  void setCollectPayload(bool on) { collect_ = on; }
  void setMaxPayload(size_t bytes) { maxPayload_ = bytes; }
  // Records PesPacket::layout (one entry per TS packet carrying payload bytes).
  void setRecordLayout(bool on) { recordLayout_ = on; }
  int64_t esBytes() const { return esCount_; }  // PES payload bytes seen so far on this PID

  void feed(const TsPacket& pkt, int64_t byteOffset, int64_t streamTimeNs, int64_t arrivalWallNs, int64_t currentPcr);
  void flush();  // emits a pending (unbounded) PES as complete=false
  void reset();

  uint64_t pesCount() const { return count_; }
  uint64_t headerErrors() const { return headerErrors_; }
  uint64_t lengthMismatches() const { return lengthMismatch_; }
  uint64_t discarded() const { return discarded_; }

 private:
  void finish(bool complete);
  void start(const TsPacket& pkt, const uint8_t* d, int n, int64_t byteOffset, int64_t streamTimeNs, int64_t arrivalWallNs, int64_t pcr);
  void append(const uint8_t* d, int n, int64_t packetOffset, int posInPacket);
  void addPayload(const uint8_t* d, size_t n, int64_t packetOffset, int posInPacket);

  Callback cb_;
  HeaderCallback hcb_;
  bool collect_ = true;
  size_t maxPayload_ = 16u * 1024u * 1024u;
  PesPacket pkt_;
  std::vector<uint8_t> head_;  // first bytes until the header is parsed
  bool active_ = false;
  bool headerDone_ = false;
  size_t expectedTotal_ = 0;   // 6 + packetLength when bounded
  int lastCc_ = -1;
  bool recordLayout_ = false;
  int64_t esCount_ = 0;
  uint64_t count_ = 0, headerErrors_ = 0, lengthMismatch_ = 0, discarded_ = 0;
};

}  // namespace ts
}  // namespace mats
