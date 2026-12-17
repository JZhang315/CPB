// Shared enums and format descriptions for ST 2110 / ST 2022 analysis.
#pragma once
#include <cstdint>
#include <string>

#include "mats/core/Json.h"

namespace mats {
namespace st2110 {

enum class FlowProtocol {
  Unknown = 0,
  St2110_20,     // uncompressed video, RFC 4175
  St2110_22,     // compressed video (JPEG XS, RFC 9134)
  St2110_30,     // PCM audio (L16/L24)
  St2110_31,     // AES3 transparent (AM824)
  St2110_40,     // ancillary data, RFC 8331
  St2022_6,      // HBRMT (SDI over IP)
  Ptp,           // IEEE 1588 on UDP 319/320
  Rtcp,
  MpegTsRtp,     // MPEG-TS over RTP (reported only)
  MpegTsUdp,     // MPEG-TS over plain UDP (reported only)
  RtpOther,      // RTP that matched no known payload
  UdpOther,      // non-RTP UDP
};
const char* protocolName(FlowProtocol p);       // "2110-20", "PTPv2", ...
const char* protocolKey(FlowProtocol p);        // "st2110_20", "ptp", ... (JSON keys)
constexpr int kProtocolCount = 13;

enum class Sampling {
  Unknown = 0,
  YCbCr422,
  YCbCr444,
  YCbCr420,
  RGB,
  ICtCp422,
  ICtCp444,
  ICtCp420,
  XYZ,
  Key,
};
const char* samplingName(Sampling s);              // SDP spelling, e.g. "YCbCr-4:2:2"
Sampling samplingFromName(const std::string& s);

enum class Packing { Unknown = 0, GPM, BPM };       // ST 2110-20 general / block packing mode
const char* packingName(Packing p);                 // "2110GPM" / "2110BPM"

// ST 2110-21 sender types.
enum class SenderType { Unknown = 0, N, NL, W };    // narrow gapped, narrow linear, wide
const char* senderTypeName(SenderType t);           // "Narrow" / "Narrow Linear" / "Wide"
const char* senderTypeSdpName(SenderType t);        // "2110TPN" / "2110TPNL" / "2110TPW"
SenderType senderTypeFromSdp(const std::string& s);

enum class FlowStatus { Critical = 0, Major, Minor, Ok, NoChecks, NotActive, NotMonitored };
constexpr int kFlowStatusCount = 7;
const char* flowStatusName(FlowStatus s);

// Raster / timing description of a video essence (from SDP or detected).
struct VideoFormat {
  int width = 0;
  int height = 0;                 // frame height (both fields for interlace)
  int rateNum = 0;                // exact frame rate as rational, e.g. 30000/1001
  int rateDen = 1;
  Sampling sampling = Sampling::Unknown;
  int depth = 0;                  // bits per component
  bool interlaced = false;
  bool segmented = false;         // PsF
  Packing packing = Packing::Unknown;
  SenderType senderType = SenderType::Unknown;
  std::string colorimetry;
  std::string tcs;
  std::string ssn;
  int troffUs = -1;               // TROFF fmtp (microseconds) if signalled
  int cmax = -1;                  // CMAX fmtp if signalled
  std::string source;             // "sdp", "heuristic", "generator"

  bool hasRaster() const { return width > 0 && height > 0; }
  bool hasRate() const { return rateNum > 0 && rateDen > 0; }
  double frameRate() const { return hasRate() ? double(rateNum) / double(rateDen) : 0.0; }
  double framePeriodNs() const { return hasRate() ? 1e9 * double(rateDen) / double(rateNum) : 0.0; }
  std::string rateString() const;      // "30000/1001" or "25"
  std::string describe() const;        // "1920x1080p29.97 YCbCr-4:2:2 10-bit"
  Json toJson() const;
};

// Bytes / pixels of one RFC 4175 pixel group.
struct PgroupInfo {
  int bytes = 0;
  int pixels = 0;   // pixels on a line covered by one pgroup
  bool valid() const { return bytes > 0 && pixels > 0; }
};
PgroupInfo pgroupFor(Sampling s, int depth);

// Exact epoch of unit (frame/field) index n for a rate of num/den units per second: n * den / num seconds, in ns.
int64_t unitIndexToNs(int64_t n, int64_t num, int64_t den);
// Media clock ticks (floor) at a TAI time for a given clock rate (e.g. 90000 for video, 48000 for audio).
int64_t mediaTicksAt(int64_t taiNs, int64_t clockRate);

// Picks the closest standard frame rate for a measured rate (returns false if nothing is within 0.5 %).
bool nearestStandardRate(double fps, int* num, int* den);

struct AudioFormat {
  std::string encoding;           // "L16", "L24", "AM824"
  int sampleRate = 0;
  int channels = 0;
  double ptimeMs = 0;             // packet time
  std::string channelOrder;
  std::string source;
  int bytesPerSample() const { return encoding == "L16" ? 2 : (encoding == "AM824" ? 4 : 3); }
  Json toJson() const;
};

}  // namespace st2110
}  // namespace mats
