#include "mats/st2110/Hbrmt.h"

#include <algorithm>

#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace st2110 {

bool parseHbrmtHeader(const uint8_t* p, size_t size, HbrmtHeader* out) {
  if (size < 8) return false;
  HbrmtHeader h;
  h.ext = p[0] >> 4;
  h.videoFormatPresent = (p[0] & 0x08) != 0;
  h.vsid = p[0] & 0x07;
  h.frameCount = p[1];
  h.reference = p[2] >> 6;
  h.videoSource = (p[2] >> 4) & 3;
  h.fec = (p[2] >> 1) & 7;
  h.clockFrequency = ((p[2] & 1) << 3) | (p[3] >> 5);
  h.map = p[4] >> 4;
  h.frame = ((p[4] & 0x0F) << 4) | (p[5] >> 4);
  h.frate = ((p[5] & 0x0F) << 4) | (p[6] >> 4);
  h.sample = p[6] & 0x0F;
  size_t off = 8;
  if (h.clockFrequency != 0) {
    if (size < off + 4) return false;
    h.timestamp = rd32(p + off);
    off += 4;
  }
  off += size_t(h.ext) * 4;
  if (off > size) return false;
  h.headerSize = off;
  *out = h;
  return true;
}

std::string hbrmtFrameName(int c) {
  switch (c) {
    case 0x10: return "720x486i (525)";
    case 0x11: return "720x576i (625)";
    case 0x20: return "1920x1080i";
    case 0x21: return "1920x1080p";
    case 0x22: return "1920x1080psf";
    case 0x23: return "1280x720p";
    case 0x24: return "2048x1080p";
    case 0x25: return "2048x1080psf";
    default: break;
  }
  return strf("code 0x%02X", c);
}

double hbrmtFrateHz(int c) {
  switch (c) {
    case 0x10: return 60.0;
    case 0x11: return 60000.0 / 1001.0;
    case 0x12: return 50.0;
    case 0x14: return 48.0;
    case 0x15: return 48000.0 / 1001.0;
    case 0x16: return 30.0;
    case 0x17: return 30000.0 / 1001.0;
    case 0x18: return 25.0;
    case 0x1A: return 24.0;
    case 0x1B: return 24000.0 / 1001.0;
    default: break;
  }
  return 0.0;
}

std::string hbrmtFrateName(int c) {
  double hz = hbrmtFrateHz(c);
  if (hz <= 0) return strf("code 0x%02X", c);
  return strf("%.3g Hz", hz);
}

std::string hbrmtSampleName(int c) {
  switch (c) {
    case 0x1: return "4:2:2 10-bit";
    case 0x2: return "4:4:4 10-bit";
    case 0x3: return "4:4:4 12-bit";
    default: break;
  }
  return strf("code 0x%X", c);
}

Json HbrmtStats::toJson() const {
  Json j = Json::object();
  j["packets"] = packets;
  j["frames"] = frames;
  j["parseErrors"] = parseErrors;
  j["sizeErrors"] = sizeErrors;
  j["frameCountErrors"] = frameCountErrors;
  j["vsid"] = last.vsid;
  j["frameCount"] = last.frameCount;
  j["clockFrequency"] = last.clockFrequency;
  j["map"] = last.map;
  j["frame"] = strf("0x%02X", last.frame);
  j["frameName"] = hbrmtFrameName(last.frame);
  j["frate"] = strf("0x%02X", last.frate);
  j["frateName"] = hbrmtFrateName(last.frate);
  j["sample"] = strf("0x%X", last.sample);
  j["sampleName"] = hbrmtSampleName(last.sample);
  Json ppf = Json::object();
  ppf["cur"] = packetsPerFrameCur;
  ppf["min"] = packetsPerFrameMin;
  ppf["max"] = packetsPerFrameMax;
  j["packetsPerFrame"] = ppf;
  j["sdiBitrate"] = sdiBitrate;
  j["note"] = "partial: header analysis only, SDI payload not deframed; format names best effort";
  return j;
}

void HbrmtAnalyzer::resetCounters() {
  HbrmtStats fresh;
  fresh.last = st_.last;
  st_ = fresh;
}

void HbrmtAnalyzer::onPacket(const PacketView& p, const RtpHeader& h) {
  ++st_.packets;
  HbrmtHeader hh;
  if (!parseHbrmtHeader(p.payload + h.headerSize, h.payloadSize, &hh)) {
    ++st_.parseErrors;
    return;
  }
  if (h.payloadSize - hh.headerSize != kHbrmtMediaBytes) ++st_.sizeErrors;
  if (framePackets_ == 0) {
    if (lastFrameCount_ >= 0 && hh.frameCount != ((lastFrameCount_ + 1) & 0xFF)) {
      ++st_.frameCountErrors;
      if (events_)
        events_->emit(Severity::Warning, "hbrmt_frame_count",
                      strf("FRCount %d after %d", hh.frameCount, lastFrameCount_), p.timestampNs);
    }
    lastFrameCount_ = hh.frameCount;
  }
  st_.last = hh;
  ++framePackets_;
  if (h.marker) {
    ++st_.frames;
    st_.packetsPerFrameCur = framePackets_;
    if (st_.frames == 1 || framePackets_ < st_.packetsPerFrameMin) st_.packetsPerFrameMin = framePackets_;
    st_.packetsPerFrameMax = std::max(st_.packetsPerFrameMax, framePackets_);
    double hz = hbrmtFrateHz(hh.frate);
    if (hz > 0) st_.sdiBitrate = double(framePackets_) * double(kHbrmtMediaBytes) * 8.0 * hz;
    framePackets_ = 0;
  }
}

}  // namespace st2110
}  // namespace mats
