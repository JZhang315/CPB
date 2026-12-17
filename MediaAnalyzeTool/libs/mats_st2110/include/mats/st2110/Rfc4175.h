// RFC 4175 / ST 2110-20 payload header parsing and pixel-group packing/unpacking.
#pragma once
#include <cstddef>
#include <cstdint>

#include "mats/core/Frame.h"
#include "mats/st2110/Types.h"

namespace mats {
namespace st2110 {

// One Sample Row Data header (6 bytes): length (bytes), F (field), row number, C (continuation), offset (pixels).
struct SrdHeader {
  uint16_t length = 0;
  bool field = false;
  uint16_t row = 0;
  bool continuation = false;
  uint16_t offset = 0;
};

constexpr int kMaxSrdsPerPacket = 8;   // ST 2110-20 allows at most 3; more is reported as malformed-but-parsed

struct Rfc4175Packet {
  uint16_t extSeqHigh = 0;             // high 16 bits of the 32-bit extended sequence number
  int srdCount = 0;
  SrdHeader srd[kMaxSrdsPerPacket];
  size_t dataOffset = 0;               // offset of the first pixel byte within the RTP payload
  size_t dataBytes = 0;                // sum of SRD lengths
  size_t trailingBytes = 0;            // payload bytes after the declared sample data (padding)
};

// Parses the RFC 4175 payload header that follows the RTP header. Returns false if the SRD chain is malformed
// (lengths exceed the payload, more than kMaxSrdsPerPacket headers, zero-length payload).
bool parseRfc4175(const uint8_t* payload, size_t size, Rfc4175Packet* out);
// Writes the payload header (ext seq + SRDs); returns the number of bytes written (2 + 6 * count).
size_t writeRfc4175Header(uint8_t* p, uint16_t extSeqHigh, const SrdHeader* srds, int count);

// Frame storage format used when reconstructing a flow (Unknown when reconstruction is not supported).
// 4:2:2 8/10/12 -> YUV422P/P10/P12, YCbCr 4:4:4 8/10/12 -> YUV444P/P10/P12, RGB 8/10/12 -> RGB24 (10/12-bit RGB is
// truncated to 8 bits; preview only).
PixelFormat reconstructionFormat(Sampling s, int depth);

// Unpacks `pixels` pixels (a multiple of the pgroup pixel count) from RFC 4175 data into frame row `y` at column `x`.
// The frame must be allocated with reconstructionFormat(). Pixels beyond the frame width are ignored.
void unpackPixels(const uint8_t* data, Sampling s, int depth, int pixels, VideoFrame* frame, int x, int y);
// Packs `pixels` pixels of frame row `y` starting at `x` into RFC 4175 pgroups (inverse of unpackPixels).
void packPixels(const VideoFrame& frame, Sampling s, int depth, int x, int y, int pixels, uint8_t* out);

// Nearest-neighbour decimation by an integer factor so that the result is at most maxWidth wide
// (same pixel format). Returns a copy when no scaling is needed.
VideoFrame downscaleFrame(const VideoFrame& src, int maxWidth);

}  // namespace st2110
}  // namespace mats
