#include "mats/st2110/Jxs22.h"

#include <algorithm>

#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace st2110 {

bool parseJxsHeader(const uint8_t* p, size_t size, JxsHeader* out) {
  if (size < 4) return false;
  uint32_t v = rd32(p);
  JxsHeader h;
  h.t = ((v >> 31) & 1) != 0;
  h.k = ((v >> 30) & 1) != 0;
  h.last = ((v >> 29) & 1) != 0;
  h.interlace = int((v >> 27) & 3);
  h.frameCounter = int((v >> 22) & 0x1F);
  h.sepCounter = int((v >> 11) & 0x7FF);
  h.packetCounter = int(v & 0x7FF);
  *out = h;
  return true;
}

void writeJxsHeader(uint8_t* p, const JxsHeader& h) {
  uint32_t v = (uint32_t(h.t) << 31) | (uint32_t(h.k) << 30) | (uint32_t(h.last) << 29) |
               (uint32_t(h.interlace & 3) << 27) | (uint32_t(h.frameCounter & 0x1F) << 22) |
               (uint32_t(h.sepCounter & 0x7FF) << 11) | uint32_t(h.packetCounter & 0x7FF);
  wr32(p, v);
}

Json JxsStats::toJson() const {
  Json j = Json::object();
  if (format.hasRaster()) j["format"] = format.toJson();
  j["packets"] = packets;
  j["frames"] = frames;
  j["parseErrors"] = parseErrors;
  j["frameCounterErrors"] = frameCounterErrors;
  j["packetCounterErrors"] = packetCounterErrors;
  j["socMarkers"] = socMarkers;
  j["packetizationMode"] = last.k ? "slice" : "codestream";
  j["transmissionMode"] = last.t ? "sequential" : "out-of-order allowed";
  j["interlace"] = last.interlace;
  j["lastFrameCounter"] = last.frameCounter;
  Json ppf = Json::object();
  ppf["cur"] = packetsPerFrameCur;
  ppf["min"] = packetsPerFrameMin;
  ppf["max"] = packetsPerFrameMax;
  j["packetsPerFrame"] = ppf;
  Json fb = Json::object();
  fb["min"] = frameBytes.min();
  fb["avg"] = frameBytes.mean();
  fb["max"] = frameBytes.max();
  j["frameBytes"] = fb;
  j["codestreamBitrate"] = codestreamBitrate;
  j["note"] = "RFC 9134 header analysis only; JPEG XS codestream not decoded";
  return j;
}

void JxsAnalyzer::setFormat(const VideoFormat& f) {
  st_.format = f;
  TimingConfig tc;
  tc.declared = f.senderType;
  timing_.setConfig(tc);
}

void JxsAnalyzer::resetCounters() {
  JxsStats fresh;
  fresh.format = st_.format;
  fresh.last = st_.last;
  st_ = fresh;
  timing_.resetCounters();
}

void JxsAnalyzer::finishFrame() {
  if (!inFrame_) return;
  inFrame_ = false;
  ++st_.frames;
  st_.packetsPerFrameCur = framePackets_;
  if (st_.frames == 1 || framePackets_ < st_.packetsPerFrameMin) st_.packetsPerFrameMin = framePackets_;
  st_.packetsPerFrameMax = std::max(st_.packetsPerFrameMax, framePackets_);
  st_.frameBytes.add(double(frameBytes_));
  double fps = st_.format.hasRate() ? st_.format.frameRate() * (st_.format.interlaced ? 2.0 : 1.0) : 0.0;
  if (fps > 0) st_.codestreamBitrate = st_.frameBytes.mean() * 8.0 * fps;
  if (st_.format.hasRate())
    timing_.onFrame(st_.format, frameTs_, arrivals_, framePackets_, tsSource_, frameStartsAtBegin_);
}

void JxsAnalyzer::flush() { finishFrame(); }

void JxsAnalyzer::onPacket(const PacketView& p, const RtpHeader& h) {
  ++st_.packets;
  tsSource_ = p.tsSource;
  const uint8_t* d = p.payload + h.headerSize;
  JxsHeader jh;
  if (!parseJxsHeader(d, h.payloadSize, &jh)) {
    ++st_.parseErrors;
    return;
  }
  if (inFrame_ && h.timestamp != frameTs_) finishFrame();
  int combined = (jh.sepCounter << 11) | jh.packetCounter;
  if (!inFrame_) {
    inFrame_ = true;
    frameTs_ = h.timestamp;
    framePackets_ = 0;
    frameBytes_ = 0;
    arrivals_.clear();
    frameStartsAtBegin_ = combined == 0;
    if (lastFrameCounter_ >= 0 && jh.frameCounter != ((lastFrameCounter_ + 1) & 0x1F)) {
      ++st_.frameCounterErrors;
      if (events_)
        events_->emit(Severity::Warning, "jxs_frame_counter",
                      strf("JPEG XS frame counter %d after %d", jh.frameCounter, lastFrameCounter_), p.timestampNs);
    }
    lastFrameCounter_ = jh.frameCounter;
    if (combined == 0 && h.payloadSize >= 6 && d[4] == 0xFF && d[5] == 0x10) ++st_.socMarkers;
  } else if (lastCombined_ >= 0 && combined != lastCombined_ + 1) {
    ++st_.packetCounterErrors;
  }
  lastCombined_ = combined;
  ++framePackets_;
  frameBytes_ += h.payloadSize >= 4 ? h.payloadSize - 4 : 0;
  arrivals_.push_back(p.timestampNs);
  st_.last = jh;
  if (h.marker) finishFrame();
}

}  // namespace st2110
}  // namespace mats
