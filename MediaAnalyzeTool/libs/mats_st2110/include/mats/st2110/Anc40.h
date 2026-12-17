// ST 2110-40 / RFC 8331 ancillary data: payload parsing/building, DID/SDID names, ST 12-2 timecode, statistics.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/core/Status.h"
#include "mats/st2110/FlowEvents.h"
#include "mats/st2110/Packet.h"
#include "mats/st2110/Rtp.h"

namespace mats {
namespace st2110 {

struct AncPacket {
  bool c = false;              // colour-difference channel (HD) / chroma
  int lineNumber = 0;          // 11 bits (0x7FF = unspecified)
  int horizontalOffset = 0;    // 12 bits (0xFFF = unspecified)
  bool s = false;              // data stream flag
  int streamNum = 0;
  uint16_t did = 0;            // 10-bit words as transmitted (with parity bits)
  uint16_t sdid = 0;
  uint16_t dataCount = 0;
  std::vector<uint16_t> udw;   // 10-bit user data words
  uint16_t checksum = 0;
  bool parityOk = true;        // DID/SDID/DC parity bits valid
  bool checksumOk = true;

  uint8_t did8() const { return uint8_t(did & 0xFF); }
  uint8_t sdid8() const { return uint8_t(sdid & 0xFF); }
  int dataCount8() const { return dataCount & 0xFF; }
};

struct Rfc8331Header {
  uint16_t extSeqHigh = 0;
  uint16_t length = 0;         // octets after the 8-byte payload header
  int ancCount = 0;
  int field = 0;               // F bits: 0 progressive/unspecified, 2 field 1, 3 field 2
};

// 10-bit ANC word with even parity in b8 and !b8 in b9.
uint16_t ancWord(uint8_t value);
bool ancWordParityOk(uint16_t word);
uint16_t ancChecksum(uint16_t did, uint16_t sdid, uint16_t dc, const std::vector<uint16_t>& udw);

// Parses the RFC 8331 payload (after the RTP header). Returns an error for malformed payloads; packets parsed before
// the error are still returned.
Status parseRfc8331(const uint8_t* payload, size_t size, Rfc8331Header* header, std::vector<AncPacket>* packets);
// Builds the RFC 8331 payload (DID/SDID/DC parity and checksums are computed; udw must hold 10-bit words).
std::vector<uint8_t> buildRfc8331Payload(uint16_t extSeqHigh, int field, const std::vector<AncPacket>& packets);
// Convenience: ANC packet with 8-bit user data (parity is added).
AncPacket makeAncPacket(uint8_t did, uint8_t sdid, const std::vector<uint8_t>& data, int line = 9, int hOffset = 0xFFF);

// Human-readable name for a DID/SDID pair (SMPTE RA registry subset).
const char* ancTypeName(uint8_t did, uint8_t sdid);

// SMPTE ST 12-1/12-2 timecode.
struct Timecode {
  int hours = 0, minutes = 0, seconds = 0, frames = 0;
  bool dropFrame = false;
  bool colorFrame = false;
  uint32_t userBits = 0;
  int dbb1 = 0;                // ATC payload type: 0x00 LTC, 0x01 VITC1, 0x02 VITC2
  int dbb2 = 0;
  std::string toString() const;  // "hh:mm:ss:ff" (';' before frames when drop frame)
  bool operator==(const Timecode& o) const {
    return hours == o.hours && minutes == o.minutes && seconds == o.seconds && frames == o.frames &&
           dropFrame == o.dropFrame && colorFrame == o.colorFrame && userBits == o.userBits;
  }
};
// Timecode from a frame count at an integer nominal rate (non drop-frame).
Timecode timecodeFromFrames(int64_t frameCount, int fps);
// ST 12-2 ATC (DID 0x60, SDID 0x60) user data words <-> Timecode.
std::vector<uint8_t> encodeAtc(const Timecode& tc);
bool decodeAtc(const AncPacket& p, Timecode* out);

struct AncTypeCount {
  int did = 0;
  int sdid = 0;
  std::string name;
  uint64_t count = 0;
  int lastLine = 0;
  int lastDataCount = 0;
  uint64_t checksumErrors = 0;
  bool declared = false;       // listed in the SDP DID_SDID parameters
};

struct AncStats {
  uint64_t rtpPackets = 0;
  uint64_t ancPackets = 0;
  uint64_t emptyRtpPackets = 0;   // ANC_Count == 0 (keep-alive)
  uint64_t parseErrors = 0;
  uint64_t parityErrors = 0;
  uint64_t checksumErrors = 0;
  uint64_t undeclaredTypes = 0;   // packets with a DID/SDID not listed in the SDP (only when the SDP lists any)
  int lastField = 0;
  std::vector<AncTypeCount> types;
  bool hasTimecode = false;
  Timecode lastTimecode;
  int lastAfdCode = -1;
  Json toJson() const;
};

class AncAnalyzer {
 public:
  void setDeclared(const std::vector<std::pair<int, int>>& didSdid);
  void setEvents(FlowEventEmitter* ev) { events_ = ev; }
  void onPacket(const PacketView& p, const RtpHeader& h);
  void resetCounters();
  const AncStats& stats() const { return st_; }

 private:
  AncTypeCount& typeFor(uint8_t did, uint8_t sdid);
  AncStats st_;
  std::vector<std::pair<int, int>> declared_;
  FlowEventEmitter* events_ = nullptr;
};

}  // namespace st2110
}  // namespace mats
