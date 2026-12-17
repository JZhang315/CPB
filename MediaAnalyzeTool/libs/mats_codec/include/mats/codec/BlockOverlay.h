#pragma once
// Codec agnostic block overlay description used by picture views (block grid, prediction category colouring,
// motion vector arrows, QP heat map, transform size markers, block lookup by pixel position).
//
// Every codec block parser (H264PictureBlocks::toOverlay(), HEVC / VVC / AV1 equivalents) fills this structure so
// the GUI can draw overlays without knowing codec specifics. All coordinates are in luma samples of the displayed
// frame (field pictures are mapped to frame lines by the producer when requested).
#include <cstdint>
#include <string>
#include <vector>

namespace mats {
namespace codec {

enum class BlockCategory : uint8_t {
  Intra = 0,   // intra predicted
  InterL0,     // uni-directional, list 0
  InterL1,     // uni-directional, list 1
  InterBi,     // bi-directional
  Skip,        // skipped (P_Skip / B_Skip / HEVC skip CU)
  Direct,      // H.264 direct (B_Direct_16x16 / B_Direct_8x8) or HEVC merge
  Pcm,         // I_PCM / pcm_flag
  Unknown,     // not decoded / corrupt
  Count
};

inline const char* blockCategoryName(BlockCategory c) {
  switch (c) {
    case BlockCategory::Intra: return "intra";
    case BlockCategory::InterL0: return "L0";
    case BlockCategory::InterL1: return "L1";
    case BlockCategory::InterBi: return "Bi";
    case BlockCategory::Skip: return "skip";
    case BlockCategory::Direct: return "direct";
    case BlockCategory::Pcm: return "pcm";
    default: return "unknown";
  }
}

// Flags of OverlayBlock::flags.
enum OverlayBlockFlags : uint32_t {
  kOverlayFieldBlock = 1u << 0,      // interlaced block (MBAFF field macroblock, field picture block)
  kOverlayTransform8x8 = 1u << 1,    // large transform used (H.264 transform_size_8x8_flag)
  kOverlayLossless = 1u << 2,        // transform bypass / lossless
  kOverlayHasResidual = 1u << 3,     // at least one non-zero coefficient
  kOverlayBottomField = 1u << 4,     // block belongs to the bottom field (field picture / bottom field MB)
};

struct OverlayBlock {
  int32_t x = 0, y = 0, w = 0, h = 0;   // luma samples
  BlockCategory category = BlockCategory::Unknown;
  int16_t qp = 0;                       // luma QP of the block (coding blocks)
  uint8_t depth = 0;                    // partition depth (0 = coding block level)
  uint32_t flags = 0;                   // OverlayBlockFlags
  uint32_t index = 0;                   // codec specific index (H.264: mbAddr; HEVC: CU / PU index)
  bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

struct OverlayVector {
  float x = 0, y = 0;                   // arrow origin (block centre, luma samples)
  float dx = 0, dy = 0;                 // displacement in luma samples (mv / 4 for quarter-pel codecs)
  uint16_t w = 0, h = 0;                // size of the predicted block
  uint8_t list = 0;                     // 0 = L0 (forward), 1 = L1 (backward)
  int8_t refIdx = -1;
  int32_t refPoc = 0;
  uint32_t blockIndex = 0;              // index of the owning OverlayBlock in predictionBlocks
};

struct OverlayTransform {
  int32_t x = 0, y = 0, w = 0, h = 0;   // transform block rectangle
  uint16_t nonZero = 0;                 // non-zero coefficients (luma) when known
};

struct BlockOverlay {
  std::string codec;                    // "H.264", "HEVC", ...
  int width = 0, height = 0;            // overlay area (frame size in luma samples)
  std::vector<OverlayBlock> codingBlocks;      // MB / CU grid; qp is valid here (QP heat map)
  std::vector<OverlayBlock> predictionBlocks;  // partitions / PUs with prediction category
  std::vector<OverlayVector> vectors;          // motion vector arrows
  std::vector<OverlayTransform> transforms;    // transform blocks (only large / non default ones may be listed)
  int qpMin = 0, qpMax = 0;

  void clear() {
    codingBlocks.clear();
    predictionBlocks.clear();
    vectors.clear();
    transforms.clear();
    qpMin = qpMax = 0;
  }
  // Lookup by pixel position (nullptr when none). Linear scan: intended for interactive use.
  const OverlayBlock* codingBlockAt(int px, int py) const {
    for (const OverlayBlock& b : codingBlocks)
      if (b.contains(px, py)) return &b;
    return nullptr;
  }
  const OverlayBlock* predictionBlockAt(int px, int py) const {
    for (const OverlayBlock& b : predictionBlocks)
      if (b.contains(px, py)) return &b;
    return nullptr;
  }
};

}  // namespace codec
}  // namespace mats
