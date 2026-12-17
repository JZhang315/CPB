#include "mats/st2110/Rfc4175.h"

#include <algorithm>
#include <cstring>

#include "mats/core/Bytes.h"

namespace mats {
namespace st2110 {

bool parseRfc4175(const uint8_t* p, size_t size, Rfc4175Packet* out) {
  if (size < 8) return false;
  Rfc4175Packet r;
  r.extSeqHigh = rd16(p);
  size_t off = 2;
  for (;;) {
    if (r.srdCount >= kMaxSrdsPerPacket) return false;
    if (off + 6 > size) return false;
    SrdHeader& s = r.srd[r.srdCount++];
    s.length = rd16(p + off);
    uint16_t rowWord = rd16(p + off + 2);
    uint16_t offWord = rd16(p + off + 4);
    s.field = (rowWord & 0x8000) != 0;
    s.row = uint16_t(rowWord & 0x7FFF);
    s.continuation = (offWord & 0x8000) != 0;
    s.offset = uint16_t(offWord & 0x7FFF);
    off += 6;
    r.dataBytes += s.length;
    if (!s.continuation) break;
  }
  r.dataOffset = off;
  if (r.dataBytes == 0 || off + r.dataBytes > size) return false;
  r.trailingBytes = size - off - r.dataBytes;
  *out = r;
  return true;
}

size_t writeRfc4175Header(uint8_t* p, uint16_t extSeqHigh, const SrdHeader* srds, int count) {
  wr16(p, extSeqHigh);
  size_t off = 2;
  for (int i = 0; i < count; ++i) {
    const SrdHeader& s = srds[i];
    wr16(p + off, s.length);
    wr16(p + off + 2, uint16_t((s.field ? 0x8000 : 0) | (s.row & 0x7FFF)));
    wr16(p + off + 4, uint16_t((i + 1 < count ? 0x8000 : 0) | (s.offset & 0x7FFF)));
    off += 6;
  }
  return off;
}

PixelFormat reconstructionFormat(Sampling s, int depth) {
  switch (s) {
    case Sampling::YCbCr422:
      if (depth == 8) return PixelFormat::YUV422P;
      if (depth == 10) return PixelFormat::YUV422P10;
      if (depth == 12) return PixelFormat::YUV422P12;
      break;
    case Sampling::YCbCr444:
      if (depth == 8) return PixelFormat::YUV444P;
      if (depth == 10) return PixelFormat::YUV444P10;
      if (depth == 12) return PixelFormat::YUV444P12;
      break;
    case Sampling::RGB:
      if (depth == 8 || depth == 10 || depth == 12) return PixelFormat::RGB24;
      break;
    default:
      break;
  }
  return PixelFormat::Unknown;
}

namespace {

inline void put16(uint8_t* row, int idx, int v) {
  row[2 * idx] = uint8_t(v & 0xFF);
  row[2 * idx + 1] = uint8_t((v >> 8) & 0xFF);
}
inline int get16(const uint8_t* row, int idx) { return row[2 * idx] | (row[2 * idx + 1] << 8); }

class BitUnpacker {
 public:
  explicit BitUnpacker(const uint8_t* p) : p_(p) {}
  uint32_t get(int n) {
    while (bits_ < n) {
      acc_ = (acc_ << 8) | *p_++;
      bits_ += 8;
    }
    bits_ -= n;
    return uint32_t((acc_ >> bits_) & ((uint64_t(1) << n) - 1));
  }

 private:
  const uint8_t* p_;
  uint64_t acc_ = 0;
  int bits_ = 0;
};

class BitPacker {
 public:
  explicit BitPacker(uint8_t* p) : p_(p) {}
  void put(uint32_t v, int n) {
    acc_ = (acc_ << n) | (uint64_t(v) & ((uint64_t(1) << n) - 1));
    bits_ += n;
    while (bits_ >= 8) {
      bits_ -= 8;
      *p_++ = uint8_t(acc_ >> bits_);
    }
  }
  void flush() {
    if (bits_ > 0) *p_++ = uint8_t(acc_ << (8 - bits_));
    bits_ = 0;
  }

 private:
  uint8_t* p_;
  uint64_t acc_ = 0;
  int bits_ = 0;
};

}  // namespace

void unpackPixels(const uint8_t* data, Sampling s, int depth, int pixels, VideoFrame* f, int x, int y) {
  if (!f || y < 0 || y >= f->height || x < 0 || x >= f->width || pixels <= 0) return;
  if (x + pixels > f->width) pixels = f->width - x;
  PixelFormat fmt = reconstructionFormat(s, depth);
  if (fmt != f->format) return;
  if (s == Sampling::YCbCr422) {
    uint8_t* yr = f->row(0, y);
    uint8_t* ur = f->row(1, y);
    uint8_t* vr = f->row(2, y);
    int pairs = pixels / 2;
    int cx = x / 2;
    if (depth == 10) {
      for (int i = 0; i < pairs; ++i) {
        const uint8_t* b = data + 5 * i;
        int cb = (b[0] << 2) | (b[1] >> 6);
        int y0 = ((b[1] & 0x3F) << 4) | (b[2] >> 4);
        int cr = ((b[2] & 0x0F) << 6) | (b[3] >> 2);
        int y1 = ((b[3] & 0x03) << 8) | b[4];
        put16(ur, cx + i, cb);
        put16(vr, cx + i, cr);
        put16(yr, x + 2 * i, y0);
        put16(yr, x + 2 * i + 1, y1);
      }
      return;
    }
    if (depth == 8) {
      for (int i = 0; i < pairs; ++i) {
        const uint8_t* b = data + 4 * i;
        ur[cx + i] = b[0];
        yr[x + 2 * i] = b[1];
        vr[cx + i] = b[2];
        yr[x + 2 * i + 1] = b[3];
      }
      return;
    }
    BitUnpacker u(data);
    for (int i = 0; i < pairs; ++i) {
      int cb = int(u.get(depth)), y0 = int(u.get(depth)), cr = int(u.get(depth)), y1 = int(u.get(depth));
      put16(ur, cx + i, cb);
      put16(yr, x + 2 * i, y0);
      put16(vr, cx + i, cr);
      put16(yr, x + 2 * i + 1, y1);
    }
    return;
  }
  BitUnpacker u(data);
  if (s == Sampling::YCbCr444) {
    uint8_t* yr = f->row(0, y);
    uint8_t* ur = f->row(1, y);
    uint8_t* vr = f->row(2, y);
    for (int i = 0; i < pixels; ++i) {
      int cb = int(u.get(depth)), yy = int(u.get(depth)), cr = int(u.get(depth));
      if (depth == 8) {
        ur[x + i] = uint8_t(cb);
        yr[x + i] = uint8_t(yy);
        vr[x + i] = uint8_t(cr);
      } else {
        put16(ur, x + i, cb);
        put16(yr, x + i, yy);
        put16(vr, x + i, cr);
      }
    }
    return;
  }
  if (s == Sampling::RGB) {
    uint8_t* r = f->row(0, y);
    int shift = depth - 8;
    for (int i = 0; i < pixels; ++i) {
      int rr = int(u.get(depth)), gg = int(u.get(depth)), bb = int(u.get(depth));
      uint8_t* px = r + 3 * (x + i);
      px[0] = uint8_t(rr >> shift);
      px[1] = uint8_t(gg >> shift);
      px[2] = uint8_t(bb >> shift);
    }
  }
}

void packPixels(const VideoFrame& f, Sampling s, int depth, int x, int y, int pixels, uint8_t* out) {
  BitPacker pk(out);
  if (s == Sampling::YCbCr422) {
    const uint8_t* yr = f.row(0, y);
    const uint8_t* ur = f.row(1, y);
    const uint8_t* vr = f.row(2, y);
    int cx = x / 2;
    bool wide = depth > 8;
    for (int i = 0; i < pixels / 2; ++i) {
      int cb = wide ? get16(ur, cx + i) : ur[cx + i];
      int y0 = wide ? get16(yr, x + 2 * i) : yr[x + 2 * i];
      int cr = wide ? get16(vr, cx + i) : vr[cx + i];
      int y1 = wide ? get16(yr, x + 2 * i + 1) : yr[x + 2 * i + 1];
      pk.put(uint32_t(cb), depth);
      pk.put(uint32_t(y0), depth);
      pk.put(uint32_t(cr), depth);
      pk.put(uint32_t(y1), depth);
    }
  } else if (s == Sampling::YCbCr444) {
    const uint8_t* yr = f.row(0, y);
    const uint8_t* ur = f.row(1, y);
    const uint8_t* vr = f.row(2, y);
    bool wide = depth > 8;
    for (int i = 0; i < pixels; ++i) {
      pk.put(uint32_t(wide ? get16(ur, x + i) : ur[x + i]), depth);
      pk.put(uint32_t(wide ? get16(yr, x + i) : yr[x + i]), depth);
      pk.put(uint32_t(wide ? get16(vr, x + i) : vr[x + i]), depth);
    }
  } else if (s == Sampling::RGB) {
    const uint8_t* r = f.row(0, y);
    int shift = depth - 8;
    for (int i = 0; i < pixels; ++i) {
      const uint8_t* px = r + 3 * (x + i);
      for (int c = 0; c < 3; ++c) pk.put(uint32_t(px[c]) << shift, depth);
    }
  }
  pk.flush();
}

VideoFrame downscaleFrame(const VideoFrame& src, int maxWidth) {
  if (!src.valid() || maxWidth <= 0 || src.width <= maxWidth) return src;
  int factor = (src.width + maxWidth - 1) / maxWidth;
  VideoFrame out;
  int w = std::max(1, src.width / factor), h = std::max(1, src.height / factor);
  const PixelFormatInfo& info = pixelFormatInfo(src.format);
  if (info.chromaShiftX) w &= ~1;
  if (info.chromaShiftY) h &= ~1;
  if (w <= 0) w = 2;
  if (h <= 0) h = 2;
  out.allocate(w, h, src.format);
  out.pts = src.pts;
  out.timeSec = src.timeSec;
  out.frameIndex = src.frameIndex;
  out.displayIndex = src.displayIndex;
  out.interlaced = src.interlaced;
  out.colorPrimaries = src.colorPrimaries;
  out.colorTrc = src.colorTrc;
  out.colorSpace = src.colorSpace;
  out.colorRange = src.colorRange;
  if (info.packed) {
    int comps = info.isRgb ? ((src.format == PixelFormat::RGBA || src.format == PixelFormat::BGRA) ? 4 : 3) : 2;
    for (int yy = 0; yy < h; ++yy) {
      const uint8_t* s = src.row(0, yy * factor);
      uint8_t* d = out.row(0, yy);
      for (int xx = 0; xx < w; ++xx) std::memcpy(d + xx * comps, s + (xx * factor) * comps, size_t(comps));
    }
    return out;
  }
  int bps = info.bytesPerSample;
  for (int p = 0; p < info.planes; ++p) {
    int pw = out.planeWidth(p), ph = out.planeHeight(p);
    int spw = src.planeWidth(p), sph = src.planeHeight(p);
    for (int yy = 0; yy < ph; ++yy) {
      int sy = std::min(sph - 1, yy * factor);
      const uint8_t* s = src.row(p, sy);
      uint8_t* d = out.row(p, yy);
      for (int xx = 0; xx < pw; ++xx) {
        int sx = std::min(spw - 1, xx * factor);
        std::memcpy(d + xx * bps, s + sx * bps, size_t(bps));
      }
    }
  }
  return out;
}

}  // namespace st2110
}  // namespace mats
