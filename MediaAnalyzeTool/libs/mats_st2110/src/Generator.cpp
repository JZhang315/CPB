#include "mats/st2110/Generator.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <random>
#include <set>

#include "mats/core/Bytes.h"
#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/st2110/Anc40.h"
#include "mats/st2110/PcapIo.h"
#include "mats/st2110/Rfc4175.h"
#include "mats/st2110/Rtp.h"
#include "mats/st2110/Timing21.h"
#include "mats/st2110/UdpIo.h"

namespace mats {
namespace st2110 {

namespace {

constexpr double kPi = 3.14159265358979323846;

int64_t nowTaiNs() { return nowWallNs() + kTaiUtcOffsetSec * 1000000000LL; }

int64_t firstUnitAtOrAfter(int64_t taiNs, int64_t num, int64_t den) {
  double units = double(taiNs) / 1e9 * double(num) / double(den);
  int64_t n = int64_t(std::floor(units));
  while (unitIndexToNs(n, num, den) < taiNs) ++n;
  while (n > 0 && unitIndexToNs(n - 1, num, den) >= taiNs) --n;
  return n;
}

// RTP (90 kHz) timestamp of unit n, exact for rational rates.
int64_t unitTicks(int64_t n, int64_t num, int64_t den, int64_t clock) {
  int64_t q = n / num, r = n % num;
  return q * clock * den + (r * clock * den) / num;
}

// 5x7 font for digits and ':'
const uint8_t kFont[11][7] = {
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E},
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},
    {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}};

struct Ycc {
  int y, cb, cr;  // 10-bit
};

// 75 % colour bars, BT.709, 10-bit narrow range
const Ycc kBars[8] = {{721, 512, 512}, {674, 176, 543}, {581, 589, 176}, {534, 253, 207},
                      {251, 771, 817}, {204, 435, 848}, {111, 848, 481}, {64, 512, 512}};

class PixelWriter {
 public:
  PixelWriter(VideoFrame* f, Sampling s, int depth) : f_(f), s_(s), depth_(depth) {
    wide_ = pixelFormatInfo(f->format).bytesPerSample == 2;
  }
  void put(int x, int y, const Ycc& c) {
    if (x < 0 || y < 0 || x >= f_->width || y >= f_->height) return;
    if (s_ == Sampling::RGB) {
      double yy = (c.y - 64) / 876.0, cb = (c.cb - 512) / 896.0, cr = (c.cr - 512) / 896.0;
      double r = yy + 1.5748 * cr, g = yy - 0.1873 * cb - 0.4681 * cr, b = yy + 1.8556 * cb;
      uint8_t* p = f_->row(0, y) + 3 * x;
      p[0] = clamp8(r);
      p[1] = clamp8(g);
      p[2] = clamp8(b);
      return;
    }
    store(0, x, y, c.y);
    if (s_ == Sampling::YCbCr422) {
      if (x & 1) return;
      store(1, x / 2, y, c.cb);
      store(2, x / 2, y, c.cr);
    } else {
      store(1, x, y, c.cb);
      store(2, x, y, c.cr);
    }
  }

 private:
  static uint8_t clamp8(double v) {
    double x = std::round(v * 255.0);
    return uint8_t(x < 0 ? 0 : (x > 255 ? 255 : x));
  }
  void store(int plane, int x, int y, int v10) {
    int v = depth_ >= 10 ? v10 << (depth_ - 10) : v10 >> (10 - depth_);
    uint8_t* r = f_->row(plane, y);
    if (wide_) {
      r[2 * x] = uint8_t(v & 0xFF);
      r[2 * x + 1] = uint8_t((v >> 8) & 0xFF);
    } else {
      r[x] = uint8_t(v);
    }
  }
  VideoFrame* f_;
  Sampling s_;
  int depth_;
  bool wide_ = false;
};

uint32_t hash3(int64_t a, int b, int c) {
  uint32_t h = uint32_t(a) * 83492791u ^ uint32_t(b) * 73856093u ^ uint32_t(c) * 19349663u;
  h ^= h >> 13;
  h *= 0x5BD1E995u;
  h ^= h >> 15;
  return h;
}

void drawText(PixelWriter& w, int x0, int y0, const std::string& text, int scale, const Ycc& color) {
  int x = x0;
  for (char ch : text) {
    int idx = ch == ':' ? 10 : (ch >= '0' && ch <= '9' ? ch - '0' : -1);
    if (idx >= 0) {
      for (int r = 0; r < 7; ++r)
        for (int c = 0; c < 5; ++c)
          if (kFont[idx][r] & (0x10 >> c))
            for (int dy = 0; dy < scale; ++dy)
              for (int dx = 0; dx < scale; ++dx) w.put(x + c * scale + dx, y0 + r * scale + dy, color);
    }
    x += 6 * scale;
  }
}

SdpMedia baseMedia(const std::string& kind, const Endpoint& dst, const Endpoint& src, int pt, const std::string& label) {
  SdpMedia m;
  m.media = kind;
  m.port = dst.port;
  m.proto = "RTP/AVP";
  m.formats.push_back(std::to_string(pt));
  m.information = label;
  m.connection.address = ipv4ToString(dst.ip);
  m.connection.ttl = dst.isMulticast() ? 64 : -1;
  if (dst.isMulticast())
    m.attributes.push_back({"source-filter", " incl IN IP4 " + ipv4ToString(dst.ip) + " " + ipv4ToString(src.ip), true});
  return m;
}

void addClockAttributes(SdpMedia* m) {
  m->setAttribute("ts-refclk", "ptp=IEEE1588-2008:traceable");
  m->setAttribute("mediaclk", "direct=0");
}

}  // namespace

// ------------------------------------------------------------------------------------------------ video

VideoGenerator::VideoGenerator(const VideoGenConfig& cfg) : cfg_(cfg) {
  if (cfg_.rateNum <= 0 || cfg_.rateDen <= 0) {
    cfg_.rateNum = 30;
    cfg_.rateDen = 1;
  }
  pg_ = pgroupFor(cfg_.sampling, cfg_.depth);
  if (!pg_.valid() || reconstructionFormat(cfg_.sampling, cfg_.depth) == PixelFormat::Unknown ||
      (cfg_.sampling == Sampling::RGB && cfg_.depth != 8)) {
    cfg_.sampling = Sampling::YCbCr422;
    cfg_.depth = 10;
    pg_ = pgroupFor(cfg_.sampling, cfg_.depth);
  }
  cfg_.width -= cfg_.width % pg_.pixels;
  if (cfg_.startTaiNs <= 0) cfg_.startTaiNs = nowTaiNs();
  baseIndex_ = firstUnitAtOrAfter(cfg_.startTaiNs, cfg_.rateNum, cfg_.rateDen);
  nextExtSeq_ = cfg_.initialExtSeq;
  buildLayout();
}

VideoFormat VideoGenerator::format() const {
  VideoFormat f;
  f.width = cfg_.width;
  f.height = cfg_.height;
  f.rateNum = cfg_.rateNum;
  f.rateDen = cfg_.rateDen;
  f.sampling = cfg_.sampling;
  f.depth = cfg_.depth;
  f.packing = cfg_.packing;
  f.senderType = cfg_.senderType;
  f.colorimetry = cfg_.sampling == Sampling::RGB ? "BT709" : "BT709";
  f.tcs = "SDR";
  f.ssn = "ST2110-20:2017";
  f.source = "generator";
  return f;
}

void VideoGenerator::buildLayout() {
  layout_.clear();
  int lineBytes = cfg_.width / pg_.pixels * pg_.bytes;
  bool bpm = cfg_.packing == Packing::BPM && 180 % pg_.bytes == 0;
  int chunkMax = bpm ? std::max(180, cfg_.maxPayloadBytes / 180 * 180)
                     : std::max(pg_.bytes, cfg_.maxPayloadBytes / pg_.bytes * pg_.bytes);
  if (!bpm && !cfg_.allowMultiSrd) {
    for (int y = 0; y < cfg_.height; ++y) {
      for (int off = 0; off < lineBytes; off += chunkMax) {
        Chunk c;
        c.count = 1;
        c.srd[0].length = uint16_t(std::min(chunkMax, lineBytes - off));
        c.srd[0].row = uint16_t(y);
        c.srd[0].offset = uint16_t(off / pg_.bytes * pg_.pixels);
        layout_.push_back(c);
      }
    }
    return;
  }
  int y = 0, off = 0;
  while (y < cfg_.height) {
    Chunk c;
    int room = chunkMax;
    while (room > 0 && y < cfg_.height && c.count < 3) {
      int len = std::min(room, lineBytes - off);
      len -= len % pg_.bytes;
      if (len <= 0) break;
      SrdHeader& s = c.srd[c.count++];
      s.length = uint16_t(len);
      s.row = uint16_t(y);
      s.offset = uint16_t(off / pg_.bytes * pg_.pixels);
      room -= len;
      off += len;
      if (off >= lineBytes) {
        off = 0;
        ++y;
      }
    }
    layout_.push_back(c);
  }
}

int64_t VideoGenerator::frameEpochNs(int64_t index) const {
  return unitIndexToNs(baseIndex_ + index, cfg_.rateNum, cfg_.rateDen);
}

uint32_t VideoGenerator::rtpTimestamp(int64_t index) const {
  return uint32_t(uint64_t(unitTicks(baseIndex_ + index, cfg_.rateNum, cfg_.rateDen, 90000)) & 0xFFFFFFFFu);
}

double VideoGenerator::troNs() const { return cfg_.troNs >= 0 ? cfg_.troNs : troDefaultFor(format()); }

double VideoGenerator::trsNs() const {
  VideoFormat f = format();
  double t = f.framePeriodNs();
  int n = std::max(1, packetsPerFrame());
  return cfg_.senderType == SenderType::N ? t * ractiveFor(f) / n : t / n;
}

VideoFrame VideoGenerator::renderFrame(int64_t n) const {
  VideoFrame f;
  f.allocate(cfg_.width, cfg_.height, reconstructionFormat(cfg_.sampling, cfg_.depth));
  PixelWriter w(&f, cfg_.sampling, cfg_.depth);
  int W = cfg_.width, H = cfg_.height;
  int barsEnd = H * 2 / 3, rampEnd = H * 5 / 6;
  int period = W + H;
  int shift = int((n * std::max(2, W / 120)) % period);
  int band = std::max(2, W / 64);
  int boxSize = std::max(4, W / 16);
  int boxX = int((n * std::max(1, W / 200)) % std::max(1, W - boxSize));
  int boxY = H / 2 - boxSize / 2;
  const Ycc white{940, 512, 512}, orange{600, 280, 720};
  for (int y = 0; y < H; ++y) {
    for (int x = 0; x < W; ++x) {
      Ycc c{64, 512, 512};
      if (y < barsEnd) {
        c = kBars[std::min(7, x * 8 / W)];
      } else if (y < rampEnd) {
        c = {64 + 876 * x / std::max(1, W - 1), 512, 512};
      } else {
        int a = cfg_.noiseAmplitude;
        int noise = a > 0 ? int(hash3(n, x, y) % uint32_t(2 * a + 1)) - a : 0;
        c = {502 + noise, 512, 512};
      }
      int d = ((x + y - shift) % period + period) % period;
      if (d < band) c = white;
      if (x >= boxX && x < boxX + boxSize && y >= boxY && y < boxY + boxSize) c = orange;
      w.put(x, y, c);
    }
  }
  // burnt-in timecode / frame counter box
  int scale = std::max(1, H / 180);
  int fps = int(std::lround(double(cfg_.rateNum) / double(cfg_.rateDen)));
  std::string tc = timecodeFromFrames(n, fps).toString();
  std::string cnt = std::to_string(n);
  int m = 2 * scale;
  int boxW = int(std::max(tc.size(), cnt.size())) * 6 * scale + 2 * m;
  int boxH = 2 * 8 * scale + 2 * m;
  const Ycc black{64, 512, 512}, yellow{877, 64, 553};
  for (int y = m; y < m + boxH; ++y)
    for (int x = m; x < m + boxW; ++x) w.put(x, y, black);
  drawText(w, 2 * m, 2 * m, tc, scale, yellow);
  drawText(w, 2 * m, 2 * m + 8 * scale, cnt, scale, white);
  f.frameIndex = n;
  f.displayIndex = n;
  return f;
}

std::vector<GeneratedPacket> VideoGenerator::packetize(const VideoFrame& frame, int64_t index) {
  std::vector<GeneratedPacket> out;
  out.reserve(layout_.size());
  int64_t epoch = frameEpochNs(index);
  double tro = troNs(), trs = trsNs();
  uint32_t rtp = rtpTimestamp(index);
  for (size_t k = 0; k < layout_.size(); ++k) {
    const Chunk& c = layout_[k];
    size_t dataBytes = 0;
    for (int i = 0; i < c.count; ++i) dataBytes += c.srd[i].length;
    GeneratedPacket p;
    p.src = cfg_.src;
    p.dst = cfg_.dst;
    p.stream = 0;
    p.frameIndex = index;
    p.indexInFrame = int(k);
    p.marker = k + 1 == layout_.size();
    p.timestampNs = epoch + int64_t(std::llround(tro + double(k) * trs));
    p.data.resize(12 + 2 + 6 * size_t(c.count) + dataBytes);
    uint32_t ext = nextExtSeq_++;
    writeRtpHeader(p.data.data(), p.marker, cfg_.payloadType, uint16_t(ext & 0xFFFF), rtp, cfg_.ssrc);
    size_t off = 12 + writeRfc4175Header(p.data.data() + 12, uint16_t(ext >> 16), c.srd, c.count);
    for (int i = 0; i < c.count; ++i) {
      const SrdHeader& s = c.srd[i];
      int pixels = s.length / pg_.bytes * pg_.pixels;
      packPixels(frame, cfg_.sampling, cfg_.depth, s.offset, s.row, pixels, p.data.data() + off);
      off += s.length;
    }
    out.push_back(std::move(p));
  }
  return out;
}

SdpMedia VideoGenerator::sdpMedia() const {
  SdpMedia m = baseMedia("video", cfg_.dst, cfg_.src, cfg_.payloadType, cfg_.label);
  m.setRtpmap(cfg_.payloadType, "raw", 90000);
  m.setFmtp(cfg_.payloadType, videoFormatToFmtp(format()));
  addClockAttributes(&m);
  return m;
}

// ------------------------------------------------------------------------------------------------ audio

AudioGenerator::AudioGenerator(const AudioGenConfig& cfg) : cfg_(cfg) {
  if (cfg_.sampleRate <= 0) cfg_.sampleRate = 48000;
  if (cfg_.channels <= 0) cfg_.channels = 2;
  if (cfg_.bitDepth != 16) cfg_.bitDepth = 24;
  if (cfg_.ptimeUs <= 0) cfg_.ptimeUs = 1000;
  spp_ = std::max(1, int(int64_t(cfg_.sampleRate) * cfg_.ptimeUs / 1000000));
  startNs_ = cfg_.startTaiNs > 0 ? cfg_.startTaiNs : nowTaiNs();
  startTicks_ = mediaTicksAt(startNs_, cfg_.sampleRate);
  // align the first packet to the media clock
  startNs_ = unitIndexToNs(startTicks_, cfg_.sampleRate, 1);
  seq_ = cfg_.initialSeq;
}

AudioFormat AudioGenerator::format() const {
  AudioFormat a;
  a.encoding = cfg_.bitDepth == 16 ? "L16" : "L24";
  a.sampleRate = cfg_.sampleRate;
  a.channels = cfg_.channels;
  a.ptimeMs = cfg_.ptimeUs / 1000.0;
  a.source = "generator";
  return a;
}

int64_t AudioGenerator::nextTimestampNs() const {
  return startNs_ + unitIndexToNs(sampleIndex_, cfg_.sampleRate, 1);
}

GeneratedPacket AudioGenerator::next() {
  GeneratedPacket p;
  p.src = cfg_.src;
  p.dst = cfg_.dst;
  p.stream = 1;
  p.timestampNs = nextTimestampNs();
  int bps = cfg_.bitDepth / 8;
  p.data.resize(12 + size_t(spp_) * size_t(cfg_.channels) * size_t(bps));
  writeRtpHeader(p.data.data(), false, cfg_.payloadType, seq_++, uint32_t(uint64_t(startTicks_ + sampleIndex_) & 0xFFFFFFFFu),
                 cfg_.ssrc);
  double amp = std::pow(10.0, cfg_.levelDbfs / 20.0) * double((1 << (cfg_.bitDepth - 1)) - 1);
  uint8_t* d = p.data.data() + 12;
  for (int s = 0; s < spp_; ++s) {
    int64_t n = sampleIndex_ + s;
    double ph = 2.0 * kPi * cfg_.toneHz * double(n % (int64_t(cfg_.sampleRate) * 1000)) / double(cfg_.sampleRate);
    int32_t v = int32_t(std::llround(amp * std::sin(ph)));
    for (int c = 0; c < cfg_.channels; ++c) {
      if (bps == 3) {
        d[0] = uint8_t((v >> 16) & 0xFF);
        d[1] = uint8_t((v >> 8) & 0xFF);
        d[2] = uint8_t(v & 0xFF);
      } else {
        d[0] = uint8_t((v >> 8) & 0xFF);
        d[1] = uint8_t(v & 0xFF);
      }
      d += bps;
    }
  }
  sampleIndex_ += spp_;
  return p;
}

SdpMedia AudioGenerator::sdpMedia() const {
  SdpMedia m = baseMedia("audio", cfg_.dst, cfg_.src, cfg_.payloadType, cfg_.label);
  m.setRtpmap(cfg_.payloadType, cfg_.bitDepth == 16 ? "L16" : "L24", cfg_.sampleRate, cfg_.channels);
  std::string order = cfg_.channels == 2 ? "SMPTE2110.(ST)" : (cfg_.channels == 1 ? "SMPTE2110.(M)" : "SMPTE2110.(U" + std::to_string(cfg_.channels) + ")");
  m.setFmtp(cfg_.payloadType, {{"channel-order", order}});
  m.setAttribute("ptime", cfg_.ptimeUs % 1000 == 0 ? std::to_string(cfg_.ptimeUs / 1000) : strf("%.3g", cfg_.ptimeUs / 1000.0));
  addClockAttributes(&m);
  return m;
}

// ------------------------------------------------------------------------------------------------ ANC

AncGenerator::AncGenerator(const AncGenConfig& cfg) : cfg_(cfg) {
  if (cfg_.rateNum <= 0 || cfg_.rateDen <= 0) {
    cfg_.rateNum = 30;
    cfg_.rateDen = 1;
  }
  if (cfg_.startTaiNs <= 0) cfg_.startTaiNs = nowTaiNs();
  baseIndex_ = firstUnitAtOrAfter(cfg_.startTaiNs, cfg_.rateNum, cfg_.rateDen);
}

int64_t AncGenerator::frameEpochNs(int64_t index) const {
  return unitIndexToNs(baseIndex_ + index, cfg_.rateNum, cfg_.rateDen);
}

GeneratedPacket AncGenerator::packetForFrame(int64_t index) {
  GeneratedPacket p;
  p.src = cfg_.src;
  p.dst = cfg_.dst;
  p.stream = 2;
  p.frameIndex = index;
  p.marker = true;
  p.timestampNs = frameEpochNs(index) + int64_t(cfg_.offsetNs);
  int fps = int(std::lround(double(cfg_.rateNum) / double(cfg_.rateDen)));
  Timecode tc = timecodeFromFrames(index, fps);
  std::vector<AncPacket> pk;
  pk.push_back(makeAncPacket(0x60, 0x60, encodeAtc(tc), 9));
  if (cfg_.includeAfd) pk.push_back(makeAncPacket(0x41, 0x05, {uint8_t((cfg_.afdCode & 0xF) << 3), 0, 0, 0, 0, 0, 0, 0}, 11));
  uint32_t ext = extSeq_++;
  std::vector<uint8_t> body = buildRfc8331Payload(uint16_t(ext >> 16), 0, pk);
  p.data.resize(12 + body.size());
  uint32_t rtp = uint32_t(uint64_t(unitTicks(baseIndex_ + index, cfg_.rateNum, cfg_.rateDen, 90000)) & 0xFFFFFFFFu);
  writeRtpHeader(p.data.data(), true, cfg_.payloadType, uint16_t(ext & 0xFFFF), rtp, cfg_.ssrc);
  std::copy(body.begin(), body.end(), p.data.begin() + 12);
  return p;
}

SdpMedia AncGenerator::sdpMedia() const {
  SdpMedia m = baseMedia("video", cfg_.dst, cfg_.src, cfg_.payloadType, cfg_.label);
  m.setRtpmap(cfg_.payloadType, "smpte291", 90000);
  FmtpParams f;
  f.push_back({"DID_SDID", "{0x60,0x60}"});
  if (cfg_.includeAfd) f.push_back({"DID_SDID", "{0x41,0x05}"});
  f.push_back({"exactframerate", cfg_.rateDen == 1 ? std::to_string(cfg_.rateNum)
                                                  : std::to_string(cfg_.rateNum) + "/" + std::to_string(cfg_.rateDen)});
  m.setFmtp(cfg_.payloadType, f);
  addClockAttributes(&m);
  return m;
}

// ------------------------------------------------------------------------------------------------ scenarios

namespace {

class StreamProducer {
 public:
  explicit StreamProducer(const StreamGenSpec& specIn) : spec(resolve(specIn)), video(spec.video), audio(spec.audio), anc(spec.anc) {
    const Impairments& im = spec.impairments;
    drops.insert(im.dropPackets.begin(), im.dropPackets.end());
    dups.insert(im.duplicatePackets.begin(), im.duplicatePackets.end());
    reorders.insert(im.reorderPackets.begin(), im.reorderPackets.end());
    bursts.insert(im.burstFrames.begin(), im.burstFrames.end());
    dropsB.insert(im.dropPacketsLegB.begin(), im.dropPacketsLegB.end());
    rng.seed(im.seed);
  }

  static StreamGenSpec resolve(StreamGenSpec s) {
    if (s.video.startTaiNs <= 0) s.video.startTaiNs = nowTaiNs();
    // align audio / ANC to the first video frame
    int64_t first = unitIndexToNs(firstUnitAtOrAfter(s.video.startTaiNs, s.video.rateNum, s.video.rateDen),
                                  s.video.rateNum, s.video.rateDen);
    s.video.startTaiNs = first;
    if (s.audio.startTaiNs <= 0) s.audio.startTaiNs = first;
    if (s.anc.startTaiNs <= 0) s.anc.startTaiNs = first;
    if (s.anc.rateNum != s.video.rateNum || s.anc.rateDen != s.video.rateDen) {
      s.anc.rateNum = s.video.rateNum;
      s.anc.rateDen = s.video.rateDen;
    }
    return s;
  }

  int64_t contentIndex(int64_t f) const {
    for (const auto& fr : spec.impairments.freezes)
      if (f >= fr.first && f < fr.first + fr.second) return std::max<int64_t>(0, fr.first - 1);
    return f;
  }

  void produce(int64_t f, std::vector<GeneratedPacket>* out, GenerateResult* res) {
    if (spec.includeVideo) produceVideo(f, out, res);
    if (spec.includeAnc) {
      out->push_back(anc.packetForFrame(f));
      ++res->ancPackets;
    }
    if (spec.includeAudio) {
      int64_t end = video.frameEpochNs(f + 1);
      while (audio.nextTimestampNs() < end) {
        out->push_back(audio.next());
        ++res->audioPackets;
      }
    }
  }

  void produceVideo(int64_t f, std::vector<GeneratedPacket>* out, GenerateResult* res) {
    int64_t ci = contentIndex(f);
    if (ci != cachedIndex) {
      cached = video.renderFrame(ci);
      cachedIndex = ci;
    }
    std::vector<GeneratedPacket> pk = video.packetize(cached, f);
    int64_t g0 = globalIndex;
    globalIndex += int64_t(pk.size());
    if (bursts.count(f)) {
      int64_t start = video.frameEpochNs(f) + int64_t(std::llround(video.troNs()));
      for (size_t k = 0; k < pk.size(); ++k) pk[k].timestampNs = start + int64_t(k) * 1000;
    }
    double j = spec.impairments.jitterNs;
    for (auto& p : pk) {
      if (j > 0) {
        std::uniform_real_distribution<double> dist(-j, j);
        p.timestampNs += int64_t(std::llround(dist(rng)));
      }
      if (p.timestampNs <= lastVideoTs) p.timestampNs = lastVideoTs + 1;
      lastVideoTs = p.timestampNs;
    }
    if (spec.seamlessLegB) {
      for (size_t k = 0; k < pk.size(); ++k) {
        if (dropsB.count(g0 + int64_t(k))) continue;
        GeneratedPacket b = pk[k];
        b.dst = spec.legBDst;
        b.src = spec.legBSrc;
        b.stream = 3;
        b.timestampNs += spec.legBDelayNs;
        out->push_back(std::move(b));
        ++res->legBPackets;
      }
    }
    std::vector<int64_t> orig(pk.size());
    for (size_t k = 0; k < pk.size(); ++k) orig[k] = g0 + int64_t(k);
    for (size_t k = 0; k + 1 < pk.size(); ++k) {
      if (!reorders.count(g0 + int64_t(k))) continue;
      std::swap(pk[k].data, pk[k + 1].data);
      std::swap(pk[k].marker, pk[k + 1].marker);
      std::swap(pk[k].indexInFrame, pk[k + 1].indexInFrame);
      std::swap(orig[k], orig[k + 1]);
    }
    for (size_t k = 0; k < pk.size(); ++k) {
      if (drops.count(orig[k])) continue;
      bool dup = dups.count(orig[k]) != 0;
      GeneratedPacket copy;
      if (dup) copy = pk[k];
      out->push_back(std::move(pk[k]));
      ++res->videoPackets;
      if (dup) {
        copy.timestampNs += 100;
        out->push_back(std::move(copy));
        ++res->videoPackets;
      }
    }
  }

  StreamGenSpec spec;
  VideoGenerator video;
  AudioGenerator audio;
  AncGenerator anc;
  std::set<int64_t> drops, dups, reorders, bursts, dropsB;
  std::mt19937 rng;
  VideoFrame cached;
  int64_t cachedIndex = -1;
  int64_t globalIndex = 0;
  int64_t lastVideoTs = INT64_MIN;
};

void sortPending(std::vector<GeneratedPacket>* v) {
  std::stable_sort(v->begin(), v->end(),
                   [](const GeneratedPacket& a, const GeneratedPacket& b) { return a.timestampNs < b.timestampNs; });
}

}  // namespace

SdpSession generateSdp(const StreamGenSpec& specIn) {
  StreamGenSpec spec = StreamProducer::resolve(specIn);
  SdpSession s;
  s.originSessionId = std::to_string(uint32_t(spec.video.ssrc));
  s.originSessionVersion = "1";
  s.originAddress = ipv4ToString(spec.video.src.ip);
  s.name = "MATS ST 2110 test pattern";
  s.timing = {"0 0"};
  if (spec.includeVideo) {
    VideoGenerator vg(spec.video);
    SdpMedia m = vg.sdpMedia();
    if (spec.seamlessLegB) {
      s.attributes.push_back({"group", "DUP primary secondary", true});
      m.setAttribute("mid", "primary");
      s.media.push_back(m);
      VideoGenConfig b = spec.video;
      b.dst = spec.legBDst;
      b.src = spec.legBSrc;
      b.label = spec.video.label + " (leg B)";
      SdpMedia mb = VideoGenerator(b).sdpMedia();
      mb.setAttribute("mid", "secondary");
      s.media.push_back(mb);
    } else {
      s.media.push_back(m);
    }
  }
  if (spec.includeAudio) s.media.push_back(AudioGenerator(spec.audio).sdpMedia());
  if (spec.includeAnc) s.media.push_back(AncGenerator(spec.anc).sdpMedia());
  return s;
}

Status generatePackets(const StreamGenSpec& specIn, const std::function<void(const GeneratedPacket&)>& sink,
                       GenerateResult* result) {
  if (specIn.frames < 0) return Status::Error("generatePackets needs a finite frame count");
  StreamProducer prod(specIn);
  GenerateResult res;
  res.packetsPerFrame = prod.video.packetsPerFrame();
  std::vector<GeneratedPacket> pending;
  int64_t margin = int64_t(prod.spec.impairments.jitterNs) + 1;
  for (int64_t f = 0; f < prod.spec.frames; ++f) {
    prod.produce(f, &pending, &res);
    sortPending(&pending);
    int64_t threshold = prod.video.frameEpochNs(f + 1) - margin;
    size_t n = 0;
    while (n < pending.size() && pending[n].timestampNs < threshold) ++n;
    for (size_t i = 0; i < n; ++i) sink(pending[i]);
    res.totalPackets += n;
    pending.erase(pending.begin(), pending.begin() + std::ptrdiff_t(n));
  }
  for (const auto& p : pending) sink(p);
  res.totalPackets += pending.size();
  res.sdp = generateSdp(prod.spec).toString();
  if (result) *result = res;
  return Status::Ok();
}

Status generatePcap(const std::string& path, const StreamGenSpec& spec, GenerateResult* result,
                    const std::string& sdpPath) {
  PcapWriter w;
  Status st = w.open(path, true);
  if (!st.ok()) return st;
  Status writeErr;
  GenerateResult res;
  st = generatePackets(spec,
                       [&](const GeneratedPacket& p) {
                         if (!writeErr.ok()) return;
                         writeErr = w.writeUdp(p.timestampNs, p.src, p.dst, p.data.data(), p.data.size());
                       },
                       &res);
  w.close();
  if (!st.ok()) return st;
  if (!writeErr.ok()) return writeErr;
  if (!sdpPath.empty()) {
    Status s2 = writeTextFile(sdpPath, res.sdp);
    if (!s2.ok()) return s2;
  }
  if (result) *result = res;
  return Status::Ok();
}

// ------------------------------------------------------------------------------------------------ streamer

GeneratorStreamer::~GeneratorStreamer() { stop(); }

Status GeneratorStreamer::status() const {
  std::lock_guard<std::mutex> lock(statusMutex_);
  return status_;
}

void GeneratorStreamer::setStatus(const Status& s) {
  std::lock_guard<std::mutex> lock(statusMutex_);
  status_ = s;
}

Status GeneratorStreamer::start(const StreamerConfig& cfg) {
  stop();
  cfg_ = cfg;
  if (cfg_.spec.video.startTaiNs <= 0) cfg_.spec.video.startTaiNs = nowTaiNs() + 100000000LL;
  cfg_.spec.audio.startTaiNs = 0;
  cfg_.spec.anc.startTaiNs = 0;
  sdp_ = generateSdp(cfg_.spec).toString();
  setStatus(Status::Ok());
  stop_ = false;
  sent_ = 0;
  running_ = true;
  thread_ = std::thread([this] { run(); });
  return Status::Ok();
}

void GeneratorStreamer::stop() {
  stop_ = true;
  if (thread_.joinable()) thread_.join();
  running_ = false;
}

void GeneratorStreamer::run() {
  StreamProducer prod(cfg_.spec);
  UdpSender sender;
  if (cfg_.sendUdp) {
    Status st = sender.open(prod.spec.video.dst, cfg_.interfaceIp, cfg_.ttl, true);
    if (!st.ok()) {
      setStatus(st);
      running_ = false;
      return;
    }
  }
  GenerateResult res;
  std::vector<GeneratedPacket> pending;
  const int64_t taiOffset = kTaiUtcOffsetSec * 1000000000LL;
  auto emit = [&](const GeneratedPacket& p) {
    if (cfg_.realtime) {
      int64_t wait = (p.timestampNs - taiOffset) - nowWallNs();
      if (wait > 200000) std::this_thread::sleep_for(std::chrono::nanoseconds(wait - 100000));
    }
    if (cfg_.callback) {
      PacketView v;
      v.timestampNs = p.timestampNs;
      v.tsSource = TimestampSource::Synthetic;
      v.src = p.src;
      v.dst = p.dst;
      v.payload = p.data.data();
      v.payloadSize = p.data.size();
      v.wireLength = uint32_t(p.data.size() + 42);
      cfg_.callback(v);
    }
    if (cfg_.sendUdp) {
      Status st = sender.sendTo(p.dst, p.data.data(), p.data.size());
      if (!st.ok()) setStatus(st);
    }
    ++sent_;
  };
  int64_t margin = int64_t(prod.spec.impairments.jitterNs) + 1;
  for (int64_t f = 0; !stop_ && (cfg_.spec.frames < 0 || f < cfg_.spec.frames); ++f) {
    prod.produce(f, &pending, &res);
    sortPending(&pending);
    int64_t threshold = prod.video.frameEpochNs(f + 1) - margin;
    size_t n = 0;
    while (n < pending.size() && pending[n].timestampNs < threshold && !stop_) emit(pending[n++]);
    pending.erase(pending.begin(), pending.begin() + std::ptrdiff_t(n));
  }
  for (const auto& p : pending) {
    if (stop_) break;
    emit(p);
  }
  running_ = false;
}

}  // namespace st2110
}  // namespace mats
