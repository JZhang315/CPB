// SDP (RFC 8866) parser / writer with the ST 2110 / ST 2022 media-type parameters.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "mats/core/Json.h"
#include "mats/core/Status.h"
#include "mats/st2110/Packet.h"
#include "mats/st2110/Types.h"

namespace mats {
namespace st2110 {

struct SdpAttribute {
  std::string name;
  std::string value;
  bool hasValue = false;   // "a=name:value" vs. property attribute "a=name"
  bool operator==(const SdpAttribute& o) const { return name == o.name && value == o.value && hasValue == o.hasValue; }
};

struct SdpConnection {
  std::string netType = "IN";
  std::string addrType = "IP4";
  std::string address;     // without /ttl
  int ttl = -1;
  int count = 1;
  bool valid() const { return !address.empty(); }
  bool operator==(const SdpConnection& o) const {
    return netType == o.netType && addrType == o.addrType && address == o.address && ttl == o.ttl && count == o.count;
  }
};

using FmtpParams = std::vector<std::pair<std::string, std::string>>;  // ordered, keys may repeat (DID_SDID)

struct SdpMedia {
  std::string media;              // video / audio / application
  int port = 0;
  int portCount = 1;
  std::string proto = "RTP/AVP";
  std::vector<std::string> formats;
  std::string information;        // i=
  SdpConnection connection;       // c= (media level)
  std::vector<std::string> bandwidth;  // b= lines (raw)
  std::vector<SdpAttribute> attributes;  // a= lines in order (canonical storage)

  // attribute access
  const SdpAttribute* findAttribute(const std::string& name) const;
  std::string attribute(const std::string& name, const std::string& def = "") const;
  bool hasAttribute(const std::string& name) const { return findAttribute(name) != nullptr; }
  void setAttribute(const std::string& name, const std::string& value);  // replace or append
  void addFlag(const std::string& name);

  // a=rtpmap / a=fmtp helpers (first payload format)
  int payloadType() const;
  std::string encodingName() const;     // "raw", "L24", "smpte291", "jxsv", "SMPTE2022-6", "AM824", "MP2T"
  int clockRate() const;
  int encodingChannels() const;         // audio channel count from rtpmap (default 1)
  FmtpParams fmtp() const;
  std::string fmtpValue(const std::string& key, const std::string& def = "") const;
  bool hasFmtpKey(const std::string& key) const;
  void setRtpmap(int pt, const std::string& encoding, int clock, int channels = 0);
  void setFmtp(int pt, const FmtpParams& params);
  double ptimeMs() const;               // a=ptime (ms), -1 if absent
  std::string mid() const { return attribute("mid"); }
  // a=source-filter: incl IN IP4 <dest> <src>
  bool sourceFilter(uint32_t* dst, uint32_t* src) const;

  bool operator==(const SdpMedia& o) const;
};

struct SdpSession {
  int version = 0;
  std::string originUser = "-";
  std::string originSessionId = "0";
  std::string originSessionVersion = "0";
  std::string originNetType = "IN";
  std::string originAddrType = "IP4";
  std::string originAddress = "0.0.0.0";
  std::string name = "-";
  std::string information;
  SdpConnection connection;
  std::vector<std::string> timing{"0 0"};
  std::vector<SdpAttribute> attributes;
  std::vector<SdpMedia> media;

  static Status parse(const std::string& text, SdpSession* out);
  std::string toString() const;

  // a=group:<semantics> <mid> <mid> ... (e.g. DUP for ST 2022-7)
  std::vector<std::vector<std::string>> groups(const std::string& semantics = "") const;
  // Effective connection (media-level c= falls back to session-level).
  SdpConnection connectionFor(const SdpMedia& m) const;
  // Destination endpoint of a media section (c= address + m= port).
  bool destination(const SdpMedia& m, Endpoint* out) const;
  const SdpMedia* findMid(const std::string& mid) const;

  bool operator==(const SdpSession& o) const;
};

// Protocol implied by an SDP media section.
FlowProtocol protocolFromSdp(const SdpMedia& m);
// ST 2110-20 fmtp -> VideoFormat (sampling, width, height, exactframerate, depth, colorimetry, TCS, PM, TP, SSN,
// interlace, segmented, TROFF, CMAX). Returns false if mandatory parameters are missing.
bool videoFormatFromSdp(const SdpMedia& m, VideoFormat* out);
// Builds the ST 2110-20 fmtp parameter list from a VideoFormat.
FmtpParams videoFormatToFmtp(const VideoFormat& f);
// ST 2110-30/-31 audio: rtpmap (encoding/rate/channels), ptime, channel-order.
bool audioFormatFromSdp(const SdpMedia& m, AudioFormat* out);
// RFC 8331 DID_SDID={0xNN,0xNN} list.
std::vector<std::pair<int, int>> ancDidSdidFromSdp(const SdpMedia& m);

Json sdpToJson(const SdpSession& s);

}  // namespace st2110
}  // namespace mats
