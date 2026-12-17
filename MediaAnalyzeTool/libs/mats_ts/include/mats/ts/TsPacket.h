#pragma once
// MPEG-2 transport stream packet layer: packet parsing and byte-stream synchronisation.
#include <cstddef>
#include <cstdint>
#include <vector>

#include "mats/core/Bytes.h"
#include "mats/core/Time.h"

namespace mats {
namespace ts {

constexpr int kTsPacketSize = 188;
constexpr int kTsPacketSize192 = 192;  // 4-byte timestamp prefix (M2TS / BDAV)
constexpr int kTsPacketSize204 = 204;  // 16-byte Reed-Solomon suffix
constexpr uint8_t kTsSyncByte = 0x47;
constexpr uint16_t kPidNull = 0x1FFF;
constexpr uint16_t kPidPat = 0x0000;
constexpr uint16_t kPidCat = 0x0001;
constexpr uint16_t kPidTsdt = 0x0002;
constexpr uint16_t kPidNit = 0x0010;
constexpr uint16_t kPidSdt = 0x0011;  // SDT / BAT
constexpr uint16_t kPidEit = 0x0012;
constexpr uint16_t kPidRst = 0x0013;
constexpr uint16_t kPidTdt = 0x0014;  // TDT / TOT
constexpr uint16_t kPidNetSync = 0x0015;
constexpr uint16_t kPidRnt = 0x0016;
constexpr uint16_t kPidInband = 0x001C;
constexpr uint16_t kPidMeasurement = 0x001D;
constexpr uint16_t kPidDit = 0x001E;
constexpr uint16_t kPidSit = 0x001F;
constexpr uint16_t kPidAtscBase = 0x1FFB;  // PSIP base PID

struct TsAdaptationField {
  bool present = false;
  uint8_t length = 0;  // adaptation_field_length
  bool discontinuity = false;
  bool randomAccess = false;
  bool esPriority = false;
  bool hasPcr = false;
  bool hasOpcr = false;
  bool hasSplicing = false;
  bool hasPrivateData = false;
  bool hasExtension = false;
  int64_t pcr = kInvalidTimestamp;   // 27 MHz (base*300+ext)
  int64_t opcr = kInvalidTimestamp;  // 27 MHz
  int spliceCountdown = 0;           // signed
  ByteView privateData;              // transport_private_data
  // adaptation field extension
  bool ltwValid = false;
  uint16_t ltwOffset = 0;
  bool piecewiseRateValid = false;
  uint32_t piecewiseRate = 0;
  bool seamlessSpliceValid = false;
  uint8_t spliceType = 0;
  int64_t dtsNextAu = kInvalidTimestamp;  // 90 kHz
};

struct TsPacket {
  const uint8_t* raw = nullptr;     // points to the sync byte; 188 bytes of TS data
  const uint8_t* prefix = nullptr;  // 4-byte timestamp prefix for 192-byte packets, else nullptr
  int packetSize = kTsPacketSize;   // 188 / 192 / 204
  bool syncOk = true;
  bool tei = false;        // transport_error_indicator
  bool pusi = false;       // payload_unit_start_indicator
  bool priority = false;   // transport_priority
  uint16_t pid = 0;
  uint8_t scrambling = 0;  // transport_scrambling_control
  uint8_t afc = 0;         // adaptation_field_control
  uint8_t cc = 0;          // continuity_counter
  TsAdaptationField af;
  const uint8_t* payload = nullptr;
  int payloadSize = 0;

  bool hasPayload() const { return (afc & 1) != 0; }
  bool hasAdaptationField() const { return (afc & 2) != 0; }
  bool isNull() const { return pid == kPidNull; }
  bool hasPcr() const { return af.hasPcr; }
};

// Parses one TS packet. `data` points to the sync byte (for 192-byte packets pass the sync byte pointer and
// set prefix yourself). Returns false when the sync byte is wrong or the adaptation field is malformed; the
// basic header fields are still filled in that case so callers can report the PID.
bool parseTsPacket(const uint8_t* data, TsPacket* out, int packetSize = kTsPacketSize);

// Receives packets from TsSync.
class TsPacketSink {
 public:
  virtual ~TsPacketSink() = default;
  // `pkt` points to the sync byte (even for 192 byte packets: `prefix` is the 4 byte timestamp or nullptr).
  // `byteOffset` is the absolute offset of the sync byte in the input byte stream. `syncOk` is false when the
  // packet was emitted at the expected position but its sync byte is not 0x47 (Sync_byte_error).
  virtual void onTsPacket(const uint8_t* pkt, int packetSize, const uint8_t* prefix, int64_t byteOffset, bool syncOk) = 0;
  virtual void onSyncAcquired(int64_t byteOffset, int packetSize, int64_t skippedBytes) { (void)byteOffset; (void)packetSize; (void)skippedBytes; }
  virtual void onSyncLost(int64_t byteOffset) { (void)byteOffset; }
};

// Byte-stream to packet splitter with sync acquisition / loss per TR 101 290 (5 consecutive good sync bytes to
// acquire, 2 consecutive corrupted ones to lose). Detects 188/192/204 byte packets automatically unless forced.
class TsSync {
 public:
  struct Options {
    int forcedPacketSize = 0;  // 0 = auto detect, else 188/192/204
    int acquireCount = 5;      // consecutive good sync bytes needed to (re)acquire
    int lossCount = 2;         // consecutive bad sync bytes to lose sync
  };
  TsSync() = default;
  explicit TsSync(const Options& o) : opt_(o) {}

  void setOptions(const Options& o) { opt_ = o; }
  const Options& options() const { return opt_; }
  void setSink(TsPacketSink* sink) { sink_ = sink; }

  // Accepts arbitrary chunks. Packets are delivered to the sink as they complete.
  void feed(const uint8_t* data, size_t size);
  // Drops buffered partial data.
  void flush();
  void reset();

  bool synced() const { return synced_; }
  int packetSize() const { return packetSize_; }
  int64_t bytesIn() const { return bytesIn_; }
  int64_t packetsOut() const { return packetsOut_; }
  int64_t skippedBytes() const { return skippedBytes_; }
  int64_t syncLossCount() const { return syncLossCount_; }
  int64_t syncByteErrors() const { return syncByteErrors_; }

 private:
  bool tryAcquire(size_t pos, int* size, int* offsetToSync) const;
  void compact();

  Options opt_;
  TsPacketSink* sink_ = nullptr;
  std::vector<uint8_t> buf_;
  size_t rd_ = 0;              // read position in buf_
  int64_t bufBase_ = 0;        // absolute offset of buf_[0]
  bool synced_ = false;
  int packetSize_ = 0;
  int syncOffset_ = 0;         // offset of sync byte inside the packet (4 for 192)
  int consecutiveBad_ = 0;
  int64_t bytesIn_ = 0;
  int64_t packetsOut_ = 0;
  int64_t skippedBytes_ = 0;
  int64_t skipSinceLoss_ = 0;
  int64_t syncLossCount_ = 0;
  int64_t syncByteErrors_ = 0;
};

}  // namespace ts
}  // namespace mats
