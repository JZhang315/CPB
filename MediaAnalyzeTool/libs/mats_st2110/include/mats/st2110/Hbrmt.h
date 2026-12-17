// SMPTE ST 2022-6 (HBRMT, SDI over RTP) header analysis. PARTIAL: the SDI payload is not deframed; the video
// format codes are decoded best-effort from the ST 2022-6 tables.
#pragma once
#include <cstdint>
#include <string>

#include "mats/core/Json.h"
#include "mats/core/Stats.h"
#include "mats/st2110/FlowEvents.h"
#include "mats/st2110/Packet.h"
#include "mats/st2110/Rtp.h"

namespace mats {
namespace st2110 {

constexpr size_t kHbrmtMediaBytes = 1376;

struct HbrmtHeader {
  int ext = 0;              // number of 32-bit extension words
  bool videoFormatPresent = false;  // F
  int vsid = 0;
  int frameCount = 0;       // FRCount (8 bits)
  int reference = 0;        // R
  int videoSource = 0;      // S
  int fec = 0;
  int clockFrequency = 0;   // CF
  int map = 0;
  int frame = 0;
  int frate = 0;
  int sample = 0;
  uint32_t timestamp = 0;   // present when CF != 0
  size_t headerSize = 0;    // bytes before the SDI media data
};
bool parseHbrmtHeader(const uint8_t* payload, size_t size, HbrmtHeader* out);
// Best-effort names for the FRAME / FRATE / SAMPLE / MAP codes.
std::string hbrmtFrameName(int code);
std::string hbrmtFrateName(int code);
std::string hbrmtSampleName(int code);
double hbrmtFrateHz(int code);

struct HbrmtStats {
  uint64_t packets = 0;
  uint64_t frames = 0;
  uint64_t parseErrors = 0;
  uint64_t sizeErrors = 0;             // media payload != 1376 bytes
  uint64_t frameCountErrors = 0;       // FRCount not incremented by one per frame
  HbrmtHeader last;
  int packetsPerFrameCur = 0;
  int packetsPerFrameMin = 0;
  int packetsPerFrameMax = 0;
  double sdiBitrate = 0;               // estimated from packets per frame * 1376 * 8 * frame rate
  Json toJson() const;
};

class HbrmtAnalyzer {
 public:
  void setEvents(FlowEventEmitter* ev) { events_ = ev; }
  void onPacket(const PacketView& p, const RtpHeader& h);
  void resetCounters();
  const HbrmtStats& stats() const { return st_; }

 private:
  HbrmtStats st_;
  FlowEventEmitter* events_ = nullptr;
  int framePackets_ = 0;
  int lastFrameCount_ = -1;
};

}  // namespace st2110
}  // namespace mats
