#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mats {

// Planar/semi-planar pixel formats exchanged between decoder, metrics, YUV viewer and GUI.
enum class PixelFormat {
  Unknown = 0,
  YUV420P,     // 8 bit planar 4:2:0 (I420)
  YUV422P,
  YUV444P,
  YUV420P10,   // 10 bit in uint16 little endian, planar
  YUV422P10,
  YUV444P10,
  YUV420P12,
  YUV422P12,
  YUV444P12,
  YUV420P16,
  NV12,        // Y plane + interleaved UV
  NV21,        // Y plane + interleaved VU
  P010,        // NV12 layout, 10 bit in high bits of uint16
  GRAY8,
  GRAY10,
  GRAY16,
  YUYV422,     // packed 4:2:2 (YUY2)
  UYVY422,
  RGB24,       // packed
  BGR24,
  RGBA,
  BGRA,
};

struct PixelFormatInfo {
  const char* name;
  int planes;          // number of planes in memory
  int bitDepth;        // bits per sample
  int bytesPerSample;  // 1 or 2 (for packed RGB: per component)
  int chromaShiftX;    // log2 horizontal subsampling (0 for 4:4:4/packed/gray)
  int chromaShiftY;
  bool packed;         // true for YUYV/UYVY/RGB*
  bool semiPlanar;     // true for NV12/NV21/P010
  bool hasChroma;
  bool isRgb;
};
const PixelFormatInfo& pixelFormatInfo(PixelFormat f);
PixelFormat pixelFormatFromName(const std::string& name);  // "yuv420p", "i420", "nv12", "yuv420p10le", ...
std::vector<PixelFormat> allPixelFormats();
// Frame size in bytes for a raw frame of this format (tight packing).
size_t rawFrameSize(PixelFormat f, int width, int height);

enum class PictureType : char { Unknown = '?', I = 'I', P = 'P', B = 'B', S = 'S', SI = 'i', SP = 'p', BI = 'b' };

struct MotionVector {
  int32_t source = 0;      // -1 past reference, +1 future reference
  uint8_t w = 0, h = 0;    // block size
  int16_t srcX = 0, srcY = 0;   // absolute source position (reference)
  int16_t dstX = 0, dstY = 0;   // absolute destination position (current block centre)
  int32_t motionX = 0, motionY = 0;  // motion in 1/motionScale pel
  uint16_t motionScale = 1;
  uint64_t flags = 0;
};

// Per-block encoding parameters (QP, block type) exported by the decoder.
struct BlockParams {
  int x = 0, y = 0, w = 0, h = 0;   // in pixels
  int qp = -1;                      // quantiser
  int type = -1;                    // codec specific block/MB type (see mats_codec for interpretation)
  int flags = 0;                    // bit0 = intra, bit1 = skip, bit2 = inter, bit3 = bipred
};

struct FrameAnalysis {
  std::vector<MotionVector> motionVectors;
  std::vector<BlockParams> blocks;
  int blockGridW = 0;  // nominal block size used for the grid (16 for MB, CTB size for HEVC, 64 for AV1 SB)
  int blockGridH = 0;
  int qpMin = -1, qpMax = -1;
  double qpAvg = -1;
};

// A decoded picture. Planes own their memory (std::vector) so frames are cheap to move, copy on demand.
struct VideoFrame {
  int width = 0;
  int height = 0;
  PixelFormat format = PixelFormat::Unknown;
  std::array<std::vector<uint8_t>, 4> planes;
  std::array<int, 4> stride{{0, 0, 0, 0}};   // bytes per row

  // timing / stream info
  int64_t pts = INT64_MIN;        // in stream time base units (90 kHz for TS) or as given by decoder
  int64_t dts = INT64_MIN;
  double timeSec = -1.0;          // presentation time in seconds (if known)
  int64_t frameIndex = -1;        // decode order index
  int64_t displayIndex = -1;      // presentation order index
  PictureType pictType = PictureType::Unknown;
  bool keyFrame = false;
  bool interlaced = false;
  bool topFieldFirst = false;
  bool repeatPict = false;
  int pktSize = 0;                // compressed size in bytes
  int64_t pktPos = -1;            // byte position of the packet in the input
  int codedPictureNumber = -1;
  int colorPrimaries = 2, colorTrc = 2, colorSpace = 2, colorRange = 0;  // ISO 23001-8 codes, range: 0 unknown,1 limited,2 full
  int sarNum = 1, sarDen = 1;
  std::shared_ptr<const FrameAnalysis> analysis;  // optional MVs / QP / block types

  bool valid() const { return width > 0 && height > 0 && format != PixelFormat::Unknown; }
  int planeCount() const { return pixelFormatInfo(format).planes; }
  int planeWidth(int plane) const;   // in samples
  int planeHeight(int plane) const;
  int bitDepth() const { return pixelFormatInfo(format).bitDepth; }
  // Allocates planes for width/height/format with tight strides.
  void allocate(int w, int h, PixelFormat f);
  // Sample access (handles 8/16-bit storage; planar + semi-planar chroma). Returns 0 for out of range.
  int sample(int plane, int x, int y) const;
  void setSample(int plane, int x, int y, int value);
  const uint8_t* row(int plane, int y) const { return planes[plane].data() + size_t(y) * stride[plane]; }
  uint8_t* row(int plane, int y) { return planes[plane].data() + size_t(y) * stride[plane]; }
  size_t totalBytes() const;
  std::string describe() const;
};

// Interleaved float PCM audio.
struct AudioFrame {
  int sampleRate = 0;
  int channels = 0;
  int nbSamples = 0;                 // per channel
  std::vector<float> samples;        // interleaved, size = nbSamples * channels, nominal range [-1,1]
  int64_t pts = INT64_MIN;
  double timeSec = -1.0;
  int streamIndex = -1;
  int pktSize = 0;
  uint64_t channelLayout = 0;        // FFmpeg-style channel mask when known

  float sample(int channel, int index) const { return samples[size_t(index) * channels + channel]; }
  double durationSec() const { return sampleRate > 0 ? double(nbSamples) / sampleRate : 0.0; }
};

}  // namespace mats
