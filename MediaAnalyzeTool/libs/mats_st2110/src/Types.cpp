#include "mats/st2110/Types.h"

#include <cmath>

#include "mats/core/StringUtil.h"

namespace mats {
namespace st2110 {

const char* protocolName(FlowProtocol p) {
  switch (p) {
    case FlowProtocol::St2110_20: return "2110-20";
    case FlowProtocol::St2110_22: return "2110-22";
    case FlowProtocol::St2110_30: return "2110-30";
    case FlowProtocol::St2110_31: return "2110-31";
    case FlowProtocol::St2110_40: return "2110-40";
    case FlowProtocol::St2022_6: return "2022-6";
    case FlowProtocol::Ptp: return "PTPv2";
    case FlowProtocol::Rtcp: return "RTCP";
    case FlowProtocol::MpegTsRtp: return "MPTS/RTP";
    case FlowProtocol::MpegTsUdp: return "MPTS/UDP";
    case FlowProtocol::RtpOther: return "RTP";
    case FlowProtocol::UdpOther: return "UDP";
    case FlowProtocol::Unknown: break;
  }
  return "Unknown";
}

const char* protocolKey(FlowProtocol p) {
  switch (p) {
    case FlowProtocol::St2110_20: return "st2110_20";
    case FlowProtocol::St2110_22: return "st2110_22";
    case FlowProtocol::St2110_30: return "st2110_30";
    case FlowProtocol::St2110_31: return "st2110_31";
    case FlowProtocol::St2110_40: return "st2110_40";
    case FlowProtocol::St2022_6: return "st2022_6";
    case FlowProtocol::Ptp: return "ptp";
    case FlowProtocol::Rtcp: return "rtcp";
    case FlowProtocol::MpegTsRtp: return "mpegts_rtp";
    case FlowProtocol::MpegTsUdp: return "mpegts_udp";
    case FlowProtocol::RtpOther: return "rtp_other";
    case FlowProtocol::UdpOther: return "udp_other";
    case FlowProtocol::Unknown: break;
  }
  return "unknown";
}

const char* samplingName(Sampling s) {
  switch (s) {
    case Sampling::YCbCr422: return "YCbCr-4:2:2";
    case Sampling::YCbCr444: return "YCbCr-4:4:4";
    case Sampling::YCbCr420: return "YCbCr-4:2:0";
    case Sampling::RGB: return "RGB";
    case Sampling::ICtCp422: return "ICtCp-4:2:2";
    case Sampling::ICtCp444: return "ICtCp-4:4:4";
    case Sampling::ICtCp420: return "ICtCp-4:2:0";
    case Sampling::XYZ: return "XYZ";
    case Sampling::Key: return "KEY";
    case Sampling::Unknown: break;
  }
  return "unknown";
}

Sampling samplingFromName(const std::string& n) {
  std::string s = toUpper(trim(n));
  if (s == "YCBCR-4:2:2") return Sampling::YCbCr422;
  if (s == "YCBCR-4:4:4") return Sampling::YCbCr444;
  if (s == "YCBCR-4:2:0") return Sampling::YCbCr420;
  if (s == "RGB") return Sampling::RGB;
  if (s == "ICTCP-4:2:2") return Sampling::ICtCp422;
  if (s == "ICTCP-4:4:4") return Sampling::ICtCp444;
  if (s == "ICTCP-4:2:0") return Sampling::ICtCp420;
  if (s == "XYZ") return Sampling::XYZ;
  if (s == "KEY") return Sampling::Key;
  return Sampling::Unknown;
}

const char* packingName(Packing p) {
  switch (p) {
    case Packing::GPM: return "2110GPM";
    case Packing::BPM: return "2110BPM";
    case Packing::Unknown: break;
  }
  return "unknown";
}

const char* senderTypeName(SenderType t) {
  switch (t) {
    case SenderType::N: return "Narrow";
    case SenderType::NL: return "Narrow Linear";
    case SenderType::W: return "Wide";
    case SenderType::Unknown: break;
  }
  return "unknown";
}

const char* senderTypeSdpName(SenderType t) {
  switch (t) {
    case SenderType::N: return "2110TPN";
    case SenderType::NL: return "2110TPNL";
    case SenderType::W: return "2110TPW";
    case SenderType::Unknown: break;
  }
  return "";
}

SenderType senderTypeFromSdp(const std::string& v) {
  std::string s = toUpper(trim(v));
  if (s == "2110TPN") return SenderType::N;
  if (s == "2110TPNL") return SenderType::NL;
  if (s == "2110TPW") return SenderType::W;
  return SenderType::Unknown;
}

const char* flowStatusName(FlowStatus s) {
  switch (s) {
    case FlowStatus::Critical: return "Critical";
    case FlowStatus::Major: return "Major";
    case FlowStatus::Minor: return "Minor";
    case FlowStatus::Ok: return "OK";
    case FlowStatus::NoChecks: return "No checks enabled";
    case FlowStatus::NotActive: return "Not active";
    case FlowStatus::NotMonitored: return "Not monitored";
  }
  return "unknown";
}

std::string VideoFormat::rateString() const {
  if (!hasRate()) return "";
  if (rateDen == 1) return std::to_string(rateNum);
  return std::to_string(rateNum) + "/" + std::to_string(rateDen);
}

std::string VideoFormat::describe() const {
  std::string s;
  if (hasRaster()) s += strf("%dx%d%s", width, height, interlaced ? "i" : (segmented ? "psf" : "p"));
  if (hasRate()) s += strf("%.4g", frameRate());
  if (sampling != Sampling::Unknown) s += std::string(" ") + samplingName(sampling);
  if (depth > 0) s += strf(" %d-bit", depth);
  return trim(s);
}

Json VideoFormat::toJson() const {
  Json j = Json::object();
  j["width"] = width;
  j["height"] = height;
  j["frameRate"] = rateString();
  j["frameRateHz"] = frameRate();
  j["sampling"] = samplingName(sampling);
  j["depth"] = depth;
  j["interlaced"] = interlaced;
  j["segmented"] = segmented;
  j["packing"] = packingName(packing);
  j["senderType"] = senderTypeSdpName(senderType);
  j["colorimetry"] = colorimetry;
  j["tcs"] = tcs;
  j["ssn"] = ssn;
  if (troffUs >= 0) j["troffUs"] = troffUs;
  if (cmax >= 0) j["cmax"] = cmax;
  j["source"] = source;
  j["description"] = describe();
  return j;
}

PgroupInfo pgroupFor(Sampling s, int depth) {
  PgroupInfo p;
  switch (s) {
    case Sampling::YCbCr422:
    case Sampling::ICtCp422:
      if (depth == 8) p = {4, 2};
      else if (depth == 10) p = {5, 2};
      else if (depth == 12) p = {6, 2};
      else if (depth == 16) p = {8, 2};
      break;
    case Sampling::YCbCr444:
    case Sampling::ICtCp444:
    case Sampling::RGB:
    case Sampling::XYZ:
      if (depth == 8) p = {3, 1};
      else if (depth == 10) p = {15, 4};
      else if (depth == 12) p = {9, 2};
      else if (depth == 16) p = {6, 1};
      break;
    case Sampling::YCbCr420:
    case Sampling::ICtCp420:
      // RFC 4175: one pgroup = 4 pixels from two lines (2 per line)
      if (depth == 8) p = {6, 2};
      else if (depth == 10) p = {15, 4};
      else if (depth == 12) p = {9, 2};
      else if (depth == 16) p = {12, 2};
      break;
    case Sampling::Key:
      if (depth == 8) p = {1, 1};
      else if (depth == 10) p = {5, 4};
      else if (depth == 12) p = {3, 2};
      else if (depth == 16) p = {2, 1};
      break;
    case Sampling::Unknown:
      break;
  }
  return p;
}

int64_t unitIndexToNs(int64_t n, int64_t num, int64_t den) {
  // n * den / num seconds without 128-bit intermediates
  int64_t q = n / num, r = n % num;
  return q * den * 1000000000LL + (r * den * 1000000000LL) / num;
}

int64_t mediaTicksAt(int64_t taiNs, int64_t clockRate) {
  int64_t s = taiNs / 1000000000LL, f = taiNs % 1000000000LL;
  return s * clockRate + (f * clockRate) / 1000000000LL;
}

bool nearestStandardRate(double fps, int* num, int* den) {
  static const int kRates[][2] = {{24000, 1001}, {24, 1},    {25, 1},  {30000, 1001}, {30, 1},  {48000, 1001},
                                  {48, 1},       {50, 1},    {60000, 1001}, {60, 1}, {100, 1}, {120000, 1001},
                                  {120, 1}};
  double best = 1e9;
  int bi = -1;
  for (int i = 0; i < int(sizeof(kRates) / sizeof(kRates[0])); ++i) {
    double r = double(kRates[i][0]) / double(kRates[i][1]);
    double err = std::fabs(fps - r) / r;
    if (err < best) {
      best = err;
      bi = i;
    }
  }
  if (bi < 0 || best > 0.005) return false;
  // prefer exact integer rates when the measurement is closer to them
  *num = kRates[bi][0];
  *den = kRates[bi][1];
  return true;
}

Json AudioFormat::toJson() const {
  Json j = Json::object();
  j["encoding"] = encoding;
  j["sampleRate"] = sampleRate;
  j["channels"] = channels;
  j["ptimeMs"] = ptimeMs;
  j["channelOrder"] = channelOrder;
  j["source"] = source;
  return j;
}

}  // namespace st2110
}  // namespace mats
