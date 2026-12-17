#pragma once
// HEVC luma motion vector derivation (ITU-T H.265 8.5.3.2): merge candidates (spatial, temporal, combined
// bi-predictive, zero), AMVP spatial / temporal candidates, collocated motion vector scaling, plus the
// reference picture list construction from the RPS (8.3.2 / 8.3.4). Internal header.
#include <cstdint>
#include <vector>

#include "HevcSliceData.h"

namespace mats {
namespace codec {
namespace hevc {

struct PuGeom {
  int xCb = 0, yCb = 0, nCbS = 8;
  int xPb = 0, yPb = 0, nPbW = 8, nPbH = 8;
  int partIdx = 0;
  HevcPartMode partMode = HevcPartMode::Part2Nx2N;
};

// 8.5.3.2.2: builds the merge candidate list (MaxNumMergeCand entries) into list[0..*count).
// The selected candidate list[mergeIdx] still needs the 8x4/4x8 bi-prediction restriction (caller).
void deriveMergeList(const PicContext& pic, const SliceContext& slice, const PuGeom& pu, HevcMvCandidate list[5],
                     int* count);

// 8.5.3.2.6: AMVP candidate list (always 2 entries) for list X and refIdxLX.
void deriveAmvpList(const PicContext& pic, const SliceContext& slice, const PuGeom& pu, int X, int refIdxLX,
                    HevcMvCandidate list[2]);

// 8.5.3.2.8 temporal luma motion vector prediction. Returns availability, *mv receives mvLXCol.
bool temporalMv(const PicContext& pic, const SliceContext& slice, int xPb, int yPb, int nPbW, int nPbH, int refIdxLX,
                int X, HevcMv* mv);

// Motion vector scaling (8.5.3.2.8 equations 8-206..8-210).
HevcMv scaleMv(HevcMv mv, int td, int tb);

// Reference picture set + list construction for one slice (8.3.2, 8.3.4).
// `available(poc, &isLongTermMarked)` tells whether a picture is present in the decoder's store.
struct RpsResult {
  std::vector<int32_t> stCurrBefore, stCurrAfter, ltCurr;
  std::vector<int32_t> stFoll, ltFoll;
  std::vector<int32_t> missing;   // referenced POCs absent from the store
};
void deriveRps(const HevcSps& sps, const HevcSliceHeader& sh, int32_t poc, const std::vector<int32_t>& storedPocs,
               RpsResult* out);
void buildRefLists(const HevcSliceHeader& sh, const RpsResult& rps, RefLists* out);

}  // namespace hevc
}  // namespace codec
}  // namespace mats
