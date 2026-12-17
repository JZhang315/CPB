// ST 2110-22 / RFC 9134 (JPEG XS) payload header analysis. The JPEG XS codestream itself is not decoded.
#pragma once
#include <cstdint>

#include "mats/core/Json.h"
#include "mats/core/Stats.h"
#include "mats/st2110/FlowEvents.h"
#include "mats/st2110/Packet.h"
#include "mats/st2110/Rtp.h"
#include "mats/st2110/Timing21.h"
#include "mats/st2110/Types.h"

namespace mats {
namespace st2110 {

struct JxsHeader {
  bool t = false;          // transmission mode (1 = sequential)
  bool k = false;          // packetization mode (0 = codestream, 1 = slice)
  bool last = false;       // L: last packet of the packetization unit
  int interlace = 0;       // I: 0 progressive, 2 first field, 3 second field
  int frameCounter = 0;    // F (5 bits)
  int sepCounter = 0;      // SEP (11 bits)
  int packetCounter = 0;   // P (11 bits)
};
bool parseJxsHeader(const uint8_t* payload, size_t size, JxsHeader* out);
void writeJxsHeader(uint8_t* p, const JxsHeader& h);

struct JxsStats {
  VideoFormat format;             // from SDP when available
  uint64_t packets = 0;
  uint64_t frames = 0;
  uint64_t parseErrors = 0;
  uint64_t frameCounterErrors = 0;   // F counter did not advance by one between frames
  uint64_t packetCounterErrors = 0;  // SEP/P counter did not advance by one inside a frame
  uint64_t socMarkers = 0;           // JPEG XS SOC (0xFF10) at the start of a frame
  JxsHeader last;
  int packetsPerFrameCur = 0;
  int packetsPerFrameMin = 0;
  int packetsPerFrameMax = 0;
  RunningStats frameBytes;
  double codestreamBitrate = 0;      // average frame size * frame rate (bit/s)
  Json toJson() const;
};

class JxsAnalyzer {
 public:
  void setFormat(const VideoFormat& f);
  void setEvents(FlowEventEmitter* ev) { events_ = ev; }
  void onPacket(const PacketView& p, const RtpHeader& h);
  void flush();
  void resetCounters();
  const JxsStats& stats() const { return st_; }
  const TimingStats& timing() const { return timing_.stats(); }
  bool hasTiming() const { return st_.format.hasRate(); }

 private:
  void finishFrame();
  JxsStats st_;
  FlowEventEmitter* events_ = nullptr;
  TimingAnalyzer timing_;
  bool inFrame_ = false;
  uint32_t frameTs_ = 0;
  int framePackets_ = 0;
  uint64_t frameBytes_ = 0;
  int lastCombined_ = -1;
  int lastFrameCounter_ = -1;
  bool frameStartsAtBegin_ = false;
  std::vector<int64_t> arrivals_;
  TimestampSource tsSource_ = TimestampSource::Unknown;
};

}  // namespace st2110
}  // namespace mats
