#include "mats/codec/HevcParser.h"

#include <algorithm>
#include <cstring>

#include "mats/core/BitReader.h"
#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

namespace {

constexpr uint8_t kX265Uuid[16] = {0x2c, 0xa2, 0xde, 0x09, 0xb5, 0x17, 0x47, 0xdb,
                                   0xbb, 0x55, 0xa4, 0xfe, 0x7f, 0xc2, 0xfc, 0x4e};

int ceilLog2(uint32_t v) {
  int r = 0;
  while ((uint64_t(1) << r) < v) ++r;
  return r;
}

bool parsePtl(BitReader& br, bool profilePresent, int maxSubLayersMinus1, HevcProfileTierLevel* p) {
  if (profilePresent) {
    p->generalProfileSpace = int(br.u(2));
    p->generalTier = br.flag();
    p->generalProfileIdc = int(br.u(5));
    p->generalProfileCompatibilityFlags = br.u(32);
    p->progressiveSource = br.flag();
    p->interlacedSource = br.flag();
    p->nonPackedConstraint = br.flag();
    p->frameOnlyConstraint = br.flag();
    // 43 bits of constraint flags + 1 bit inbld/reserved
    int idc = p->generalProfileIdc;
    uint32_t compat = p->generalProfileCompatibilityFlags;
    auto compatBit = [compat](int j) { return (compat >> (31 - j)) & 1u; };
    bool rext = (idc >= 4 && idc <= 11) || compatBit(4) || compatBit(5) || compatBit(6) || compatBit(7) ||
                compatBit(8) || compatBit(9) || compatBit(10) || compatBit(11);
    if (rext) {
      p->max12bit = br.flag();
      p->max10bit = br.flag();
      p->max8bit = br.flag();
      p->max422chroma = br.flag();
      p->max420chroma = br.flag();
      p->maxMonochrome = br.flag();
      p->intraConstraint = br.flag();
      p->onePictureOnly = br.flag();
      p->lowerBitRate = br.flag();
      if (idc == 5 || idc == 9 || idc == 10 || idc == 11 || compatBit(5) || compatBit(9) || compatBit(10) || compatBit(11)) {
        p->max14bit = br.flag();
        br.skip(33);
      } else {
        br.skip(34);
      }
    } else if (idc == 2 || compatBit(2)) {
      br.skip(7);
      p->onePictureOnly = br.flag();
      br.skip(35);
    } else {
      br.skip(43);
    }
    p->inbld = br.flag();  // general_inbld_flag or reserved
    p->generalLevelIdc = int(br.u(8));
  }
  p->subLayers.assign(size_t(maxSubLayersMinus1), HevcProfileTierLevel::SubLayer());
  for (int i = 0; i < maxSubLayersMinus1; ++i) {
    p->subLayers[size_t(i)].profilePresent = br.flag();
    p->subLayers[size_t(i)].levelPresent = br.flag();
  }
  if (maxSubLayersMinus1 > 0)
    for (int i = maxSubLayersMinus1; i < 8; ++i) br.skip(2);
  for (int i = 0; i < maxSubLayersMinus1; ++i) {
    auto& s = p->subLayers[size_t(i)];
    if (s.profilePresent) {
      br.skip(2);
      s.tier = br.flag();
      s.profileIdc = int(br.u(5));
      br.skip(32);
      br.skip(4);
      br.skip(43);
      br.skip(1);
    }
    if (s.levelPresent) s.levelIdc = int(br.u(8));
  }
  return !br.overrun();
}

bool parseSubLayerHrd(BitReader& br, int cpbCnt, bool subPic, int bitRateScale, int cpbSizeScale, int cpbSizeDuScale,
                      HrdParameters* h) {
  h->present = true;
  h->cpbCnt = cpbCnt;
  h->bitRateScale = bitRateScale;
  h->cpbSizeScale = cpbSizeScale;
  h->cpbSizeDuScale = cpbSizeDuScale;
  h->cpb.clear();
  for (int i = 0; i < cpbCnt; ++i) {
    HrdCpb c;
    c.bitRateValueMinus1 = br.ue();
    c.cpbSizeValueMinus1 = br.ue();
    if (subPic) {
      c.cpbSizeDuValueMinus1 = br.ue();
      c.bitRateDuValueMinus1 = br.ue();
    }
    c.cbrFlag = br.flag();
    h->cpb.push_back(c);
    if (br.overrun()) return false;
  }
  return true;
}

bool parseHevcHrd(BitReader& br, bool commonInfPresent, int maxSubLayersMinus1, HevcHrd* h) {
  h->present = true;
  if (commonInfPresent) {
    h->nalHrdPresent = br.flag();
    h->vclHrdPresent = br.flag();
    if (h->nalHrdPresent || h->vclHrdPresent) {
      h->subPicHrdParamsPresent = br.flag();
      if (h->subPicHrdParamsPresent) {
        h->tickDivisorMinus2 = int(br.u(8));
        h->duCpbRemovalDelayIncrementLengthMinus1 = int(br.u(5));
        h->subPicCpbParamsInPicTimingSei = br.flag();
        h->dpbOutputDelayDuLengthMinus1 = int(br.u(5));
      }
      h->bitRateScale = int(br.u(4));
      h->cpbSizeScale = int(br.u(4));
      if (h->subPicHrdParamsPresent) h->cpbSizeDuScale = int(br.u(4));
      h->initialCpbRemovalDelayLengthMinus1 = int(br.u(5));
      h->auCpbRemovalDelayLengthMinus1 = int(br.u(5));
      h->dpbOutputDelayLengthMinus1 = int(br.u(5));
    }
  }
  h->subLayers.clear();
  for (int i = 0; i <= maxSubLayersMinus1; ++i) {
    HevcHrd::SubLayer s;
    s.fixedPicRateGeneral = br.flag();
    if (!s.fixedPicRateGeneral) s.fixedPicRateWithinCvs = br.flag();
    else s.fixedPicRateWithinCvs = true;
    if (s.fixedPicRateWithinCvs) s.elementalDurationInTcMinus1 = int(br.ue());
    else s.lowDelayHrd = br.flag();
    if (!s.lowDelayHrd) {
      uint32_t c = br.ue();
      if (c > 31) return false;
      s.cpbCnt = int(c) + 1;
    }
    if (h->nalHrdPresent && !parseSubLayerHrd(br, s.cpbCnt, h->subPicHrdParamsPresent, h->bitRateScale, h->cpbSizeScale, h->cpbSizeDuScale, &s.nal)) return false;
    if (h->vclHrdPresent && !parseSubLayerHrd(br, s.cpbCnt, h->subPicHrdParamsPresent, h->bitRateScale, h->cpbSizeScale, h->cpbSizeDuScale, &s.vcl)) return false;
    h->subLayers.push_back(s);
    if (br.overrun()) return false;
  }
  return true;
}

bool parseScalingListData(BitReader& br, HevcScalingListData* sl) {
  sl->present = true;
  for (int sizeId = 0; sizeId < 4; ++sizeId) {
    for (int matrixId = 0; matrixId < 6; matrixId += (sizeId == 3) ? 3 : 1) {
      sl->predModeFlag[sizeId][matrixId] = br.flag();
      if (!sl->predModeFlag[sizeId][matrixId]) {
        sl->predMatrixIdDelta[sizeId][matrixId] = br.ue();
        if (sl->predMatrixIdDelta[sizeId][matrixId] > uint32_t(matrixId / (sizeId == 3 ? 3 : 1))) return false;
      } else {
        int nextCoef = 8;
        int coefNum = std::min(64, 1 << (4 + (sizeId << 1)));
        if (sizeId > 1) {
          int dc = br.se();
          if (dc < -7 || dc > 247) return false;
          sl->dcCoef[sizeId][matrixId] = dc + 8;
          nextCoef = dc + 8;
        }
        std::vector<uint8_t>& list = sl->lists[sizeId][matrixId];
        list.resize(size_t(coefNum));
        for (int i = 0; i < coefNum; ++i) {
          int delta = br.se();
          if (delta < -128 || delta > 127) return false;
          nextCoef = (nextCoef + delta + 256) % 256;
          list[size_t(i)] = uint8_t(nextCoef);
        }
      }
      if (br.overrun()) return false;
    }
  }
  return true;
}

// st_ref_pic_set(stRpsIdx) with derivation of DeltaPocS0/S1 (7.4.8).
bool parseShortTermRps(BitReader& br, int stRpsIdx, int numShortTermRefPicSets, const std::vector<HevcShortTermRps>& sets,
                       HevcShortTermRps* out) {
  *out = HevcShortTermRps();
  if (stRpsIdx != 0) out->interRefPicSetPrediction = br.flag();
  if (out->interRefPicSetPrediction) {
    if (stRpsIdx == numShortTermRefPicSets) {
      uint32_t d = br.ue();
      if (d >= uint32_t(stRpsIdx)) return false;
      out->deltaIdxMinus1 = int(d);
    }
    out->deltaRpsSign = br.flag();
    uint32_t absDelta = br.ue();
    if (absDelta > 32767) return false;
    out->absDeltaRpsMinus1 = int(absDelta);
    int refIdx = stRpsIdx - (out->deltaIdxMinus1 + 1);
    if (refIdx < 0 || refIdx >= int(sets.size())) return false;
    const HevcShortTermRps& ref = sets[size_t(refIdx)];
    int32_t deltaRps = (1 - 2 * (out->deltaRpsSign ? 1 : 0)) * (out->absDeltaRpsMinus1 + 1);
    int numDelta = ref.numDeltaPocs();
    std::vector<bool> usedByCurr(size_t(numDelta) + 1, false), useDelta(size_t(numDelta) + 1, true);
    for (int j = 0; j <= numDelta; ++j) {
      usedByCurr[size_t(j)] = br.flag();
      if (!usedByCurr[size_t(j)]) useDelta[size_t(j)] = br.flag();
    }
    if (br.overrun()) return false;
    int nNeg = ref.numNegativePics(), nPos = ref.numPositivePics();
    // S0
    for (int j = nPos - 1; j >= 0; --j) {
      int32_t dPoc = ref.deltaPocS1[size_t(j)] + deltaRps;
      if (dPoc < 0 && useDelta[size_t(nNeg + j)]) {
        out->deltaPocS0.push_back(dPoc);
        out->usedByCurrPicS0.push_back(usedByCurr[size_t(nNeg + j)]);
      }
    }
    if (deltaRps < 0 && useDelta[size_t(numDelta)]) {
      out->deltaPocS0.push_back(deltaRps);
      out->usedByCurrPicS0.push_back(usedByCurr[size_t(numDelta)]);
    }
    for (int j = 0; j < nNeg; ++j) {
      int32_t dPoc = ref.deltaPocS0[size_t(j)] + deltaRps;
      if (dPoc < 0 && useDelta[size_t(j)]) {
        out->deltaPocS0.push_back(dPoc);
        out->usedByCurrPicS0.push_back(usedByCurr[size_t(j)]);
      }
    }
    // S1
    for (int j = nNeg - 1; j >= 0; --j) {
      int32_t dPoc = ref.deltaPocS0[size_t(j)] + deltaRps;
      if (dPoc > 0 && useDelta[size_t(j)]) {
        out->deltaPocS1.push_back(dPoc);
        out->usedByCurrPicS1.push_back(usedByCurr[size_t(j)]);
      }
    }
    if (deltaRps > 0 && useDelta[size_t(numDelta)]) {
      out->deltaPocS1.push_back(deltaRps);
      out->usedByCurrPicS1.push_back(usedByCurr[size_t(numDelta)]);
    }
    for (int j = 0; j < nPos; ++j) {
      int32_t dPoc = ref.deltaPocS1[size_t(j)] + deltaRps;
      if (dPoc > 0 && useDelta[size_t(nNeg + j)]) {
        out->deltaPocS1.push_back(dPoc);
        out->usedByCurrPicS1.push_back(usedByCurr[size_t(nNeg + j)]);
      }
    }
  } else {
    uint32_t nNeg = br.ue(), nPos = br.ue();
    if (nNeg > 16 || nPos > 16) return false;
    int32_t poc = 0;
    for (uint32_t i = 0; i < nNeg; ++i) {
      uint32_t d = br.ue();
      if (d > 32767) return false;
      poc -= int32_t(d) + 1;
      out->deltaPocS0.push_back(poc);
      out->usedByCurrPicS0.push_back(br.flag());
    }
    poc = 0;
    for (uint32_t i = 0; i < nPos; ++i) {
      uint32_t d = br.ue();
      if (d > 32767) return false;
      poc += int32_t(d) + 1;
      out->deltaPocS1.push_back(poc);
      out->usedByCurrPicS1.push_back(br.flag());
    }
  }
  return !br.overrun();
}

bool parseHevcVui(BitReader& br, int maxSubLayersMinus1, HevcVui* v) {
  v->aspectRatioInfoPresent = br.flag();
  if (v->aspectRatioInfoPresent) {
    v->aspectRatioIdc = int(br.u(8));
    if (v->aspectRatioIdc == 255) {
      v->sarWidth = int(br.u(16));
      v->sarHeight = int(br.u(16));
    }
  }
  v->overscanInfoPresent = br.flag();
  if (v->overscanInfoPresent) v->overscanAppropriate = br.flag();
  v->videoSignalTypePresent = br.flag();
  if (v->videoSignalTypePresent) {
    v->videoFormat = int(br.u(3));
    v->videoFullRange = br.flag();
    v->colour.fullRange = v->videoFullRange;
    v->colour.fullRangeKnown = true;
    v->colour.present = br.flag();
    if (v->colour.present) {
      v->colour.primaries = int(br.u(8));
      v->colour.transfer = int(br.u(8));
      v->colour.matrix = int(br.u(8));
    }
  }
  v->chromaLocInfoPresent = br.flag();
  if (v->chromaLocInfoPresent) {
    v->chromaSampleLocTypeTopField = int(br.ue());
    v->chromaSampleLocTypeBottomField = int(br.ue());
  }
  v->neutralChromaIndication = br.flag();
  v->fieldSeq = br.flag();
  v->frameFieldInfoPresent = br.flag();
  v->defaultDisplayWindow = br.flag();
  if (v->defaultDisplayWindow) {
    v->defDispWinLeft = int(br.ue());
    v->defDispWinRight = int(br.ue());
    v->defDispWinTop = int(br.ue());
    v->defDispWinBottom = int(br.ue());
  }
  v->timingInfoPresent = br.flag();
  if (v->timingInfoPresent) {
    v->numUnitsInTick = br.u(32);
    v->timeScale = br.u(32);
    v->pocProportionalToTiming = br.flag();
    if (v->pocProportionalToTiming) v->numTicksPocDiffOneMinus1 = int(br.ue());
    v->hrdParametersPresent = br.flag();
    if (v->hrdParametersPresent && !parseHevcHrd(br, true, maxSubLayersMinus1, &v->hrd)) return false;
  }
  if (br.overrun()) return false;
  v->bitstreamRestriction = br.flag();
  if (v->bitstreamRestriction) {
    v->tilesFixedStructure = br.flag();
    v->motionVectorsOverPicBoundaries = br.flag();
    v->restrictedRefPicLists = br.flag();
    v->minSpatialSegmentationIdc = int(br.ue());
    v->maxBytesPerPicDenom = int(br.ue());
    v->maxBitsPerMinCuDenom = int(br.ue());
    v->log2MaxMvLengthHorizontal = int(br.ue());
    v->log2MaxMvLengthVertical = int(br.ue());
  }
  return !br.overrun();
}

const char* kHevcPicStructNames[] = {"frame", "top field", "bottom field", "top field, bottom field",
                                     "bottom field, top field", "top, bottom, top", "bottom, top, bottom",
                                     "frame doubling", "frame tripling", "top field paired with previous bottom",
                                     "bottom field paired with previous top", "top field paired with next bottom",
                                     "bottom field paired with next top"};

}  // namespace

// ---------------------------------------------------------------- struct helpers / Json

std::string HevcProfileTierLevel::profileName() const {
  auto compat = [this](int j) { return (generalProfileCompatibilityFlags >> (31 - j)) & 1u; };
  switch (generalProfileIdc) {
    case 1: return "Main";
    case 2: return "Main 10";
    case 3: return "Main Still Picture";
    case 4: {
      // format range extensions profiles (A.3.5)
      if (maxMonochrome && max12bit && !max10bit) return "Monochrome 12";
      if (maxMonochrome && max10bit) return "Monochrome 10";
      if (maxMonochrome && max8bit) return "Monochrome";
      if (maxMonochrome) return "Monochrome 16";
      if (max420chroma && max12bit) return intraConstraint ? "Main 12 Intra" : "Main 12";
      if (max422chroma && max10bit) return intraConstraint ? "Main 4:2:2 10 Intra" : "Main 4:2:2 10";
      if (max422chroma && max12bit) return intraConstraint ? "Main 4:2:2 12 Intra" : "Main 4:2:2 12";
      if (max8bit) return intraConstraint ? "Main 4:4:4 Intra" : "Main 4:4:4";
      if (max10bit) return intraConstraint ? "Main 4:4:4 10 Intra" : "Main 4:4:4 10";
      if (max12bit) return intraConstraint ? "Main 4:4:4 12 Intra" : "Main 4:4:4 12";
      if (intraConstraint) return "Main 4:4:4 16 Intra";
      return "Format Range Extensions";
    }
    case 5: return "High Throughput 4:4:4";
    case 6: return "Multiview Main";
    case 7: return "Scalable Main";
    case 8: return "3D Main";
    case 9: return "Screen Content Coding (SCC)";
    case 10: return "Scalable Format Range Extensions";
    case 11: return "High Throughput SCC";
    default:
      if (compat(1)) return "Main (compat)";
      if (compat(2)) return "Main 10 (compat)";
      return strf("Unknown (%d)", generalProfileIdc);
  }
}

std::string HevcProfileTierLevel::levelName() const { return hevcLevelString(generalLevelIdc); }

Json HevcProfileTierLevel::toJson() const {
  Json j = Json::object();
  j.set("general_profile_space", generalProfileSpace);
  j.set("general_tier_flag", Json(strf("%d (%s)", generalTier ? 1 : 0, tierName().c_str())));
  j.set("general_profile_idc", Json(strf("%d (%s)", generalProfileIdc, profileName().c_str())));
  std::string compat;
  for (int i = 0; i < 32; ++i) compat += ((generalProfileCompatibilityFlags >> (31 - i)) & 1u) ? '1' : '0';
  j.set("general_profile_compatibility_flags", compat);
  j.set("general_progressive_source_flag", progressiveSource);
  j.set("general_interlaced_source_flag", interlacedSource);
  j.set("general_non_packed_constraint_flag", nonPackedConstraint);
  j.set("general_frame_only_constraint_flag", frameOnlyConstraint);
  if (generalProfileIdc >= 4) {
    j.set("general_max_12bit_constraint_flag", max12bit);
    j.set("general_max_10bit_constraint_flag", max10bit);
    j.set("general_max_8bit_constraint_flag", max8bit);
    j.set("general_max_422chroma_constraint_flag", max422chroma);
    j.set("general_max_420chroma_constraint_flag", max420chroma);
    j.set("general_max_monochrome_constraint_flag", maxMonochrome);
    j.set("general_intra_constraint_flag", intraConstraint);
    j.set("general_one_picture_only_constraint_flag", onePictureOnly);
    j.set("general_lower_bit_rate_constraint_flag", lowerBitRate);
  }
  j.set("general_level_idc", Json(strf("%d (%s)", generalLevelIdc, levelName().c_str())));
  if (!subLayers.empty()) {
    Json a = Json::array();
    for (const auto& s : subLayers) {
      Json e = Json::object();
      e.set("sub_layer_profile_present_flag", s.profilePresent);
      e.set("sub_layer_level_present_flag", s.levelPresent);
      if (s.profilePresent) {
        e.set("sub_layer_profile_idc", s.profileIdc);
        e.set("sub_layer_tier_flag", s.tier);
      }
      if (s.levelPresent) e.set("sub_layer_level_idc", Json(strf("%d (%s)", s.levelIdc, hevcLevelString(s.levelIdc).c_str())));
      a.push_back(e);
    }
    j.set("sub_layers", a);
  }
  return j;
}

uint64_t HevcHrd::bitRateBps() const {
  if (subLayers.empty()) return 0;
  const HrdParameters& h = nalHrdPresent ? subLayers[0].nal : subLayers[0].vcl;
  return h.bitRateBps();
}
uint64_t HevcHrd::cpbSizeBits() const {
  if (subLayers.empty()) return 0;
  const HrdParameters& h = nalHrdPresent ? subLayers[0].nal : subLayers[0].vcl;
  return h.cpbSizeBits();
}
bool HevcHrd::isCbr() const {
  if (subLayers.empty()) return false;
  const HrdParameters& h = nalHrdPresent ? subLayers[0].nal : subLayers[0].vcl;
  return h.isCbr();
}

Json HevcHrd::toJson() const {
  Json j = Json::object();
  j.set("nal_hrd_parameters_present_flag", nalHrdPresent);
  j.set("vcl_hrd_parameters_present_flag", vclHrdPresent);
  j.set("sub_pic_hrd_params_present_flag", subPicHrdParamsPresent);
  if (subPicHrdParamsPresent) {
    j.set("tick_divisor_minus2", tickDivisorMinus2);
    j.set("du_cpb_removal_delay_increment_length_minus1", duCpbRemovalDelayIncrementLengthMinus1);
    j.set("sub_pic_cpb_params_in_pic_timing_sei_flag", subPicCpbParamsInPicTimingSei);
    j.set("dpb_output_delay_du_length_minus1", dpbOutputDelayDuLengthMinus1);
  }
  j.set("bit_rate_scale", bitRateScale);
  j.set("cpb_size_scale", cpbSizeScale);
  j.set("initial_cpb_removal_delay_length_minus1", initialCpbRemovalDelayLengthMinus1);
  j.set("au_cpb_removal_delay_length_minus1", auCpbRemovalDelayLengthMinus1);
  j.set("dpb_output_delay_length_minus1", dpbOutputDelayLengthMinus1);
  Json a = Json::array();
  for (const auto& s : subLayers) {
    Json e = Json::object();
    e.set("fixed_pic_rate_general_flag", s.fixedPicRateGeneral);
    e.set("fixed_pic_rate_within_cvs_flag", s.fixedPicRateWithinCvs);
    if (s.fixedPicRateWithinCvs) e.set("elemental_duration_in_tc_minus1", s.elementalDurationInTcMinus1);
    e.set("low_delay_hrd_flag", s.lowDelayHrd);
    e.set("cpb_cnt", s.cpbCnt);
    if (nalHrdPresent) e.set("nal_hrd", s.nal.toJson());
    if (vclHrdPresent) e.set("vcl_hrd", s.vcl.toJson());
    a.push_back(e);
  }
  j.set("sub_layers", a);
  return j;
}

double HevcVps::frameRate() const {
  if (!timingInfoPresent || !numUnitsInTick || !timeScale) return 0.0;
  return double(timeScale) / double(numUnitsInTick);
}

Json HevcVps::toJson() const {
  Json j = Json::object();
  j.set("vps_video_parameter_set_id", vpsId);
  j.set("vps_base_layer_internal_flag", baseLayerInternal);
  j.set("vps_base_layer_available_flag", baseLayerAvailable);
  j.set("vps_max_layers_minus1", maxLayers - 1);
  j.set("vps_max_sub_layers_minus1", maxSubLayers - 1);
  j.set("vps_temporal_id_nesting_flag", temporalIdNesting);
  j.set("profile_tier_level", ptl.toJson());
  j.set("vps_sub_layer_ordering_info_present_flag", subLayerOrderingInfoPresent);
  Json ord = Json::array();
  for (const auto& o : ordering) {
    Json e = Json::object();
    e.set("vps_max_dec_pic_buffering_minus1", o.maxDecPicBufferingMinus1);
    e.set("vps_max_num_reorder_pics", o.maxNumReorderPics);
    e.set("vps_max_latency_increase_plus1", o.maxLatencyIncreasePlus1);
    ord.push_back(e);
  }
  j.set("sub_layer_ordering_info", ord);
  j.set("vps_max_layer_id", maxLayerId);
  j.set("vps_num_layer_sets_minus1", numLayerSets - 1);
  j.set("vps_timing_info_present_flag", timingInfoPresent);
  if (timingInfoPresent) {
    j.set("vps_num_units_in_tick", Json(double(numUnitsInTick)));
    j.set("vps_time_scale", Json(double(timeScale)));
    j.set("vps_poc_proportional_to_timing_flag", pocProportionalToTiming);
    if (pocProportionalToTiming) j.set("vps_num_ticks_poc_diff_one_minus1", numTicksPocDiffOneMinus1);
    j.set("derived_frame_rate", fpsString(frameRate()));
    j.set("vps_num_hrd_parameters", numHrdParameters);
    Json h = Json::array();
    for (const auto& x : hrd) h.push_back(x.toJson());
    if (!hrd.empty()) j.set("hrd_parameters", h);
  }
  j.set("vps_extension_flag", extensionPresent);
  return j;
}

Json HevcScalingListData::toJson() const {
  Json j = Json::object();
  j.set("scaling_list_data_present", present);
  if (!present) return j;
  for (int sizeId = 0; sizeId < 4; ++sizeId) {
    for (int matrixId = 0; matrixId < 6; matrixId += (sizeId == 3) ? 3 : 1) {
      Json e = Json::object();
      e.set("scaling_list_pred_mode_flag", predModeFlag[sizeId][matrixId]);
      if (!predModeFlag[sizeId][matrixId]) e.set("scaling_list_pred_matrix_id_delta", Json(double(predMatrixIdDelta[sizeId][matrixId])));
      else {
        if (sizeId > 1) e.set("scaling_list_dc_coef", dcCoef[sizeId][matrixId]);
        Json a = Json::array();
        for (uint8_t c : lists[sizeId][matrixId]) a.push_back(int(c));
        e.set("coefficients", a);
      }
      j.set(strf("sizeId_%d_matrixId_%d", sizeId, matrixId), e);
    }
  }
  return j;
}

int HevcShortTermRps::numUsedByCurr() const {
  int n = 0;
  for (bool b : usedByCurrPicS0) n += b ? 1 : 0;
  for (bool b : usedByCurrPicS1) n += b ? 1 : 0;
  return n;
}

Json HevcShortTermRps::toJson() const {
  Json j = Json::object();
  j.set("inter_ref_pic_set_prediction_flag", interRefPicSetPrediction);
  if (interRefPicSetPrediction) {
    j.set("delta_idx_minus1", deltaIdxMinus1);
    j.set("delta_rps_sign", deltaRpsSign);
    j.set("abs_delta_rps_minus1", absDeltaRpsMinus1);
  }
  j.set("num_negative_pics", numNegativePics());
  j.set("num_positive_pics", numPositivePics());
  std::string s0, s1;
  for (size_t i = 0; i < deltaPocS0.size(); ++i) s0 += strf("%s%d%s", i ? " " : "", deltaPocS0[i], usedByCurrPicS0[i] ? "*" : "");
  for (size_t i = 0; i < deltaPocS1.size(); ++i) s1 += strf("%s%d%s", i ? " " : "", deltaPocS1[i], usedByCurrPicS1[i] ? "*" : "");
  j.set("DeltaPocS0 (* = used_by_curr_pic)", s0);
  j.set("DeltaPocS1 (* = used_by_curr_pic)", s1);
  return j;
}

Rational HevcVui::sar() const {
  Rational r;
  if (!aspectRatioInfoPresent) return r;
  if (aspectRatioIdc == 255) {
    r.num = uint32_t(sarWidth);
    r.den = uint32_t(sarHeight);
    return r;
  }
  aspectRatioIdcToSar(aspectRatioIdc, &r);
  return r;
}

double HevcVui::frameRate() const {
  if (!timingInfoPresent || !numUnitsInTick || !timeScale) return 0.0;
  return double(timeScale) / double(numUnitsInTick);
}

Json HevcVui::toJson() const {
  Json j = Json::object();
  j.set("aspect_ratio_info_present_flag", aspectRatioInfoPresent);
  if (aspectRatioInfoPresent) {
    j.set("aspect_ratio_idc", Json(strf("%d (%s)", aspectRatioIdc, aspectRatioIdcName(aspectRatioIdc))));
    if (aspectRatioIdc == 255) {
      j.set("sar_width", sarWidth);
      j.set("sar_height", sarHeight);
    }
  }
  j.set("overscan_info_present_flag", overscanInfoPresent);
  if (overscanInfoPresent) j.set("overscan_appropriate_flag", overscanAppropriate);
  j.set("video_signal_type_present_flag", videoSignalTypePresent);
  if (videoSignalTypePresent) {
    j.set("video_format", Json(strf("%d (%s)", videoFormat, videoFormatName(videoFormat))));
    j.set("video_full_range_flag", videoFullRange);
    j.set("colour_description_present_flag", colour.present);
    if (colour.present) {
      j.set("colour_primaries", Json(strf("%d (%s)", colour.primaries, colourPrimariesName(colour.primaries))));
      j.set("transfer_characteristics", Json(strf("%d (%s)", colour.transfer, transferCharacteristicsName(colour.transfer))));
      j.set("matrix_coeffs", Json(strf("%d (%s)", colour.matrix, matrixCoefficientsName(colour.matrix))));
    }
  }
  j.set("chroma_loc_info_present_flag", chromaLocInfoPresent);
  if (chromaLocInfoPresent) {
    j.set("chroma_sample_loc_type_top_field", chromaSampleLocTypeTopField);
    j.set("chroma_sample_loc_type_bottom_field", chromaSampleLocTypeBottomField);
  }
  j.set("neutral_chroma_indication_flag", neutralChromaIndication);
  j.set("field_seq_flag", fieldSeq);
  j.set("frame_field_info_present_flag", frameFieldInfoPresent);
  j.set("default_display_window_flag", defaultDisplayWindow);
  if (defaultDisplayWindow) {
    j.set("def_disp_win_left_offset", defDispWinLeft);
    j.set("def_disp_win_right_offset", defDispWinRight);
    j.set("def_disp_win_top_offset", defDispWinTop);
    j.set("def_disp_win_bottom_offset", defDispWinBottom);
  }
  j.set("vui_timing_info_present_flag", timingInfoPresent);
  if (timingInfoPresent) {
    j.set("vui_num_units_in_tick", Json(double(numUnitsInTick)));
    j.set("vui_time_scale", Json(double(timeScale)));
    j.set("derived_frame_rate", fpsString(frameRate()));
    j.set("vui_poc_proportional_to_timing_flag", pocProportionalToTiming);
    if (pocProportionalToTiming) j.set("vui_num_ticks_poc_diff_one_minus1", numTicksPocDiffOneMinus1);
    j.set("vui_hrd_parameters_present_flag", hrdParametersPresent);
    if (hrdParametersPresent) j.set("hrd_parameters", hrd.toJson());
  }
  j.set("bitstream_restriction_flag", bitstreamRestriction);
  if (bitstreamRestriction) {
    j.set("tiles_fixed_structure_flag", tilesFixedStructure);
    j.set("motion_vectors_over_pic_boundaries_flag", motionVectorsOverPicBoundaries);
    j.set("restricted_ref_pic_lists_flag", restrictedRefPicLists);
    j.set("min_spatial_segmentation_idc", minSpatialSegmentationIdc);
    j.set("max_bytes_per_pic_denom", maxBytesPerPicDenom);
    j.set("max_bits_per_min_cu_denom", maxBitsPerMinCuDenom);
    j.set("log2_max_mv_length_horizontal", log2MaxMvLengthHorizontal);
    j.set("log2_max_mv_length_vertical", log2MaxMvLengthVertical);
  }
  return j;
}

int HevcSps::width() const {
  int w = picWidthInLumaSamples - subWidthC() * (confWinLeft + confWinRight);
  return w > 0 ? w : 0;
}
int HevcSps::height() const {
  int h = picHeightInLumaSamples - subHeightC() * (confWinTop + confWinBottom);
  return h > 0 ? h : 0;
}

Json HevcSps::toJson() const {
  Json j = Json::object();
  j.set("sps_video_parameter_set_id", vpsId);
  j.set("sps_max_sub_layers_minus1", maxSubLayers - 1);
  j.set("sps_temporal_id_nesting_flag", temporalIdNesting);
  j.set("profile_tier_level", ptl.toJson());
  j.set("sps_seq_parameter_set_id", spsId);
  j.set("chroma_format_idc", Json(strf("%d (%s)", chromaFormatIdc, chromaFormatName(chromaFormatIdc))));
  if (chromaFormatIdc == 3) j.set("separate_colour_plane_flag", separateColourPlane);
  j.set("pic_width_in_luma_samples", picWidthInLumaSamples);
  j.set("pic_height_in_luma_samples", picHeightInLumaSamples);
  j.set("conformance_window_flag", conformanceWindow);
  if (conformanceWindow) {
    j.set("conf_win_left_offset", confWinLeft);
    j.set("conf_win_right_offset", confWinRight);
    j.set("conf_win_top_offset", confWinTop);
    j.set("conf_win_bottom_offset", confWinBottom);
  }
  j.set("derived_size", Json(strf("%dx%d", width(), height())));
  j.set("bit_depth_luma_minus8", bitDepthLuma - 8);
  j.set("bit_depth_chroma_minus8", bitDepthChroma - 8);
  j.set("log2_max_pic_order_cnt_lsb_minus4", log2MaxPicOrderCntLsb - 4);
  j.set("sps_sub_layer_ordering_info_present_flag", subLayerOrderingInfoPresent);
  Json ord = Json::array();
  for (const auto& o : ordering) {
    Json e = Json::object();
    e.set("sps_max_dec_pic_buffering_minus1", o.maxDecPicBufferingMinus1);
    e.set("sps_max_num_reorder_pics", o.maxNumReorderPics);
    e.set("sps_max_latency_increase_plus1", o.maxLatencyIncreasePlus1);
    ord.push_back(e);
  }
  j.set("sub_layer_ordering_info", ord);
  j.set("log2_min_luma_coding_block_size_minus3", log2MinLumaCodingBlockSize - 3);
  j.set("log2_diff_max_min_luma_coding_block_size", log2DiffMaxMinLumaCodingBlockSize);
  j.set("derived_ctb_size", ctbSize());
  j.set("derived_min_cb_size", minCbSize());
  j.set("log2_min_luma_transform_block_size_minus2", log2MinLumaTransformBlockSize - 2);
  j.set("log2_diff_max_min_luma_transform_block_size", log2DiffMaxMinLumaTransformBlockSize);
  j.set("derived_min_tb_size", minTbSize());
  j.set("derived_max_tb_size", maxTbSize());
  j.set("max_transform_hierarchy_depth_inter", maxTransformHierarchyDepthInter);
  j.set("max_transform_hierarchy_depth_intra", maxTransformHierarchyDepthIntra);
  j.set("scaling_list_enabled_flag", scalingListEnabled);
  if (scalingListEnabled) {
    j.set("sps_scaling_list_data_present_flag", scalingListDataPresent);
    if (scalingListDataPresent) j.set("scaling_list_data", scalingList.toJson());
  }
  j.set("amp_enabled_flag", ampEnabled);
  j.set("sample_adaptive_offset_enabled_flag", sampleAdaptiveOffsetEnabled);
  j.set("pcm_enabled_flag", pcmEnabled);
  if (pcmEnabled) {
    j.set("pcm_sample_bit_depth_luma_minus1", pcmBitDepthLuma - 1);
    j.set("pcm_sample_bit_depth_chroma_minus1", pcmBitDepthChroma - 1);
    j.set("log2_min_pcm_luma_coding_block_size_minus3", log2MinPcmLumaCodingBlockSize - 3);
    j.set("log2_diff_max_min_pcm_luma_coding_block_size", log2DiffMaxMinPcmLumaCodingBlockSize);
    j.set("pcm_loop_filter_disabled_flag", pcmLoopFilterDisabled);
  }
  j.set("num_short_term_ref_pic_sets", int(shortTermRps.size()));
  Json rps = Json::array();
  for (const auto& r : shortTermRps) rps.push_back(r.toJson());
  j.set("st_ref_pic_set", rps);
  j.set("long_term_ref_pics_present_flag", longTermRefPicsPresent);
  if (longTermRefPicsPresent) {
    j.set("num_long_term_ref_pics_sps", int(ltRefPicPocLsbSps.size()));
    Json lt = Json::array();
    for (size_t i = 0; i < ltRefPicPocLsbSps.size(); ++i) lt.push_back(Json(strf("%u%s", ltRefPicPocLsbSps[i], usedByCurrPicLtSps[i] ? "*" : "")));
    j.set("lt_ref_pic_poc_lsb_sps", lt);
  }
  j.set("sps_temporal_mvp_enabled_flag", temporalMvpEnabled);
  j.set("strong_intra_smoothing_enabled_flag", strongIntraSmoothingEnabled);
  j.set("vui_parameters_present_flag", vuiPresent);
  if (vuiPresent) j.set("vui_parameters", vui.toJson());
  j.set("sps_extension_present_flag", extensionPresent);
  if (extensionPresent) {
    j.set("sps_range_extension_flag", rangeExtension);
    j.set("sps_multilayer_extension_flag", multilayerExtension);
    j.set("sps_3d_extension_flag", extension3d);
    j.set("sps_scc_extension_flag", sccExtension);
    j.set("sps_extension_4bits", extension4bits);
    if (rangeExtension) {
      Json r = Json::object();
      r.set("transform_skip_rotation_enabled_flag", transformSkipRotationEnabled);
      r.set("transform_skip_context_enabled_flag", transformSkipContextEnabled);
      r.set("implicit_rdpcm_enabled_flag", implicitRdpcmEnabled);
      r.set("explicit_rdpcm_enabled_flag", explicitRdpcmEnabled);
      r.set("extended_precision_processing_flag", extendedPrecisionProcessing);
      r.set("intra_smoothing_disabled_flag", intraSmoothingDisabled);
      r.set("high_precision_offsets_enabled_flag", highPrecisionOffsetsEnabled);
      r.set("persistent_rice_adaptation_enabled_flag", persistentRiceAdaptationEnabled);
      r.set("cabac_bypass_alignment_enabled_flag", cabacBypassAlignmentEnabled);
      j.set("sps_range_extension", r);
    }
    if (sccExtension) {
      Json s = Json::object();
      s.set("sps_curr_pic_ref_enabled_flag", sccCurrPicRefEnabled);
      s.set("palette_mode_enabled_flag", paletteModeEnabled);
      if (paletteModeEnabled) {
        s.set("palette_max_size", paletteMaxSize);
        s.set("delta_palette_max_predictor_size", deltaPaletteMaxPredictorSize);
      }
      s.set("motion_vector_resolution_control_idc", motionVectorResolutionControlIdc);
      s.set("intra_boundary_filtering_disabled_flag", intraBoundaryFilteringDisabled);
      j.set("sps_scc_extension", s);
    }
  }
  return j;
}

void HevcPps::tileGrid(const HevcSps& sps, std::vector<int>* colWidths, std::vector<int>* rowHeights) const {
  int wCtb = sps.picWidthInCtbs(), hCtb = sps.picHeightInCtbs();
  colWidths->clear();
  rowHeights->clear();
  if (!tilesEnabled) {
    colWidths->push_back(wCtb);
    rowHeights->push_back(hCtb);
    return;
  }
  if (uniformSpacing) {
    for (int i = 0; i < numTileColumns; ++i) colWidths->push_back(((i + 1) * wCtb) / numTileColumns - (i * wCtb) / numTileColumns);
    for (int j = 0; j < numTileRows; ++j) rowHeights->push_back(((j + 1) * hCtb) / numTileRows - (j * hCtb) / numTileRows);
  } else {
    int sum = 0;
    for (int i = 0; i < numTileColumns - 1 && i < int(columnWidthMinus1.size()); ++i) {
      colWidths->push_back(columnWidthMinus1[size_t(i)] + 1);
      sum += columnWidthMinus1[size_t(i)] + 1;
    }
    colWidths->push_back(wCtb - sum);
    sum = 0;
    for (int j = 0; j < numTileRows - 1 && j < int(rowHeightMinus1.size()); ++j) {
      rowHeights->push_back(rowHeightMinus1[size_t(j)] + 1);
      sum += rowHeightMinus1[size_t(j)] + 1;
    }
    rowHeights->push_back(hCtb - sum);
  }
}

Json HevcPps::toJson() const {
  Json j = Json::object();
  j.set("pps_pic_parameter_set_id", ppsId);
  j.set("pps_seq_parameter_set_id", spsId);
  j.set("dependent_slice_segments_enabled_flag", dependentSliceSegmentsEnabled);
  j.set("output_flag_present_flag", outputFlagPresent);
  j.set("num_extra_slice_header_bits", numExtraSliceHeaderBits);
  j.set("sign_data_hiding_enabled_flag", signDataHidingEnabled);
  j.set("cabac_init_present_flag", cabacInitPresent);
  j.set("num_ref_idx_l0_default_active_minus1", numRefIdxL0DefaultActive - 1);
  j.set("num_ref_idx_l1_default_active_minus1", numRefIdxL1DefaultActive - 1);
  j.set("init_qp_minus26", initQp - 26);
  j.set("constrained_intra_pred_flag", constrainedIntraPred);
  j.set("transform_skip_enabled_flag", transformSkipEnabled);
  j.set("cu_qp_delta_enabled_flag", cuQpDeltaEnabled);
  if (cuQpDeltaEnabled) j.set("diff_cu_qp_delta_depth", diffCuQpDeltaDepth);
  j.set("pps_cb_qp_offset", cbQpOffset);
  j.set("pps_cr_qp_offset", crQpOffset);
  j.set("pps_slice_chroma_qp_offsets_present_flag", sliceChromaQpOffsetsPresent);
  j.set("weighted_pred_flag", weightedPred);
  j.set("weighted_bipred_flag", weightedBipred);
  j.set("transquant_bypass_enabled_flag", transquantBypassEnabled);
  j.set("tiles_enabled_flag", tilesEnabled);
  j.set("entropy_coding_sync_enabled_flag", entropyCodingSyncEnabled);
  if (tilesEnabled) {
    j.set("num_tile_columns_minus1", numTileColumns - 1);
    j.set("num_tile_rows_minus1", numTileRows - 1);
    j.set("uniform_spacing_flag", uniformSpacing);
    if (!uniformSpacing) {
      Json c = Json::array(), r = Json::array();
      for (int v : columnWidthMinus1) c.push_back(v);
      for (int v : rowHeightMinus1) r.push_back(v);
      j.set("column_width_minus1", c);
      j.set("row_height_minus1", r);
    }
    j.set("loop_filter_across_tiles_enabled_flag", loopFilterAcrossTilesEnabled);
  }
  j.set("pps_loop_filter_across_slices_enabled_flag", loopFilterAcrossSlicesEnabled);
  j.set("deblocking_filter_control_present_flag", deblockingFilterControlPresent);
  if (deblockingFilterControlPresent) {
    j.set("deblocking_filter_override_enabled_flag", deblockingFilterOverrideEnabled);
    j.set("pps_deblocking_filter_disabled_flag", ppsDeblockingFilterDisabled);
    if (!ppsDeblockingFilterDisabled) {
      j.set("pps_beta_offset_div2", betaOffsetDiv2);
      j.set("pps_tc_offset_div2", tcOffsetDiv2);
    }
  }
  j.set("pps_scaling_list_data_present_flag", scalingListDataPresent);
  if (scalingListDataPresent) j.set("scaling_list_data", scalingList.toJson());
  j.set("lists_modification_present_flag", listsModificationPresent);
  j.set("log2_parallel_merge_level_minus2", log2ParallelMergeLevel - 2);
  j.set("slice_segment_header_extension_present_flag", sliceSegmentHeaderExtensionPresent);
  j.set("pps_extension_present_flag", extensionPresent);
  if (extensionPresent) {
    j.set("pps_range_extension_flag", rangeExtension);
    j.set("pps_multilayer_extension_flag", multilayerExtension);
    j.set("pps_3d_extension_flag", extension3d);
    j.set("pps_scc_extension_flag", sccExtension);
    j.set("pps_extension_4bits", extension4bits);
    if (rangeExtension) {
      Json r = Json::object();
      if (transformSkipEnabled) r.set("log2_max_transform_skip_block_size_minus2", log2MaxTransformSkipBlockSize - 2);
      r.set("cross_component_prediction_enabled_flag", crossComponentPredictionEnabled);
      r.set("chroma_qp_offset_list_enabled_flag", chromaQpOffsetListEnabled);
      if (chromaQpOffsetListEnabled) {
        r.set("diff_cu_chroma_qp_offset_depth", diffCuChromaQpOffsetDepth);
        Json cb = Json::array(), cr = Json::array();
        for (int v : cbQpOffsetList) cb.push_back(v);
        for (int v : crQpOffsetList) cr.push_back(v);
        r.set("cb_qp_offset_list", cb);
        r.set("cr_qp_offset_list", cr);
      }
      r.set("log2_sao_offset_scale_luma", log2SaoOffsetScaleLuma);
      r.set("log2_sao_offset_scale_chroma", log2SaoOffsetScaleChroma);
      j.set("pps_range_extension", r);
    }
  }
  return j;
}

std::string HevcClockTimestamp::toString() const { return strf("%02d:%02d:%02d:%02d", hours, minutes, seconds, nFrames); }

Json HevcClockTimestamp::toJson() const {
  Json j = Json::object();
  j.set("clock_timestamp_flag", present);
  if (!present) return j;
  j.set("units_field_based_flag", unitsFieldBased);
  j.set("counting_type", countingType);
  j.set("full_timestamp_flag", fullTimestamp);
  j.set("discontinuity_flag", discontinuity);
  j.set("cnt_dropped_flag", cntDropped);
  j.set("n_frames", nFrames);
  j.set("seconds_value", seconds);
  j.set("minutes_value", minutes);
  j.set("hours_value", hours);
  j.set("time_offset_length", timeOffsetLength);
  j.set("time_offset_value", timeOffset);
  j.set("timecode", toString());
  return j;
}

const char* HevcPicTiming::picStructName() const {
  if (picStruct >= 0 && picStruct <= 12) return kHevcPicStructNames[picStruct];
  return "reserved";
}
const char* HevcPicTiming::sourceScanTypeName() const {
  switch (sourceScanType) {
    case 0: return "interlaced";
    case 1: return "progressive";
    case 2: return "unknown";
    default: return "reserved";
  }
}

Json HevcPicTiming::toJson() const {
  Json j = Json::object();
  if (hasFrameFieldInfo) {
    j.set("pic_struct", Json(strf("%d (%s)", picStruct, picStructName())));
    j.set("source_scan_type", Json(strf("%d (%s)", sourceScanType, sourceScanTypeName())));
    j.set("duplicate_flag", duplicateFlag);
  }
  if (hasDelays) {
    j.set("au_cpb_removal_delay_minus1", Json(double(auCpbRemovalDelayMinus1)));
    j.set("pic_dpb_output_delay", Json(double(picDpbOutputDelay)));
  }
  return j;
}

Json HevcBufferingPeriod::toJson() const {
  Json j = Json::object();
  j.set("bp_seq_parameter_set_id", spsId);
  j.set("irap_cpb_params_present_flag", irapCpbParamsPresent);
  if (irapCpbParamsPresent) {
    j.set("cpb_delay_offset", Json(double(cpbDelayOffset)));
    j.set("dpb_delay_offset", Json(double(dpbDelayOffset)));
  }
  j.set("concatenation_flag", concatenation);
  j.set("au_cpb_removal_delay_delta_minus1", Json(double(auCpbRemovalDelayDeltaMinus1)));
  auto arr = [](const std::vector<Delay>& v) {
    Json a = Json::array();
    for (const auto& d : v) {
      Json e = Json::object();
      e.set("initial_cpb_removal_delay", Json(double(d.initialCpbRemovalDelay)));
      e.set("initial_cpb_removal_offset", Json(double(d.initialCpbRemovalDelayOffset)));
      a.push_back(e);
    }
    return a;
  };
  j.set("nal", arr(nal));
  j.set("vcl", arr(vcl));
  return j;
}

Json HevcRecoveryPoint::toJson() const {
  Json j = Json::object();
  j.set("recovery_poc_cnt", recoveryPocCnt);
  j.set("exact_match_flag", exactMatch);
  j.set("broken_link_flag", brokenLink);
  return j;
}

const char* HevcDecodedPictureHash::hashTypeName() const {
  switch (hashType) {
    case 0: return "MD5";
    case 1: return "CRC";
    case 2: return "checksum";
    default: return "reserved";
  }
}

Json HevcDecodedPictureHash::toJson() const {
  Json j = Json::object();
  j.set("hash_type", Json(strf("%d (%s)", hashType, hashTypeName())));
  Json a = Json::array();
  for (const auto& v : values) a.push_back(v);
  j.set("values", a);
  return j;
}

bool HevcSei::hasCcData() const {
  for (const auto& t : t35)
    if (t.hasCcData) return true;
  return false;
}
int HevcSei::ccPairCount() const {
  int n = 0;
  for (const auto& t : t35) n += t.ccCount;
  return n;
}
bool HevcSei::hasHdr10Plus() const {
  for (const auto& t : t35)
    if (t.hdr10Plus || t.dolbyVisionRpu) return true;
  return false;
}

Json HevcSei::toJson() const {
  Json j = Json::object();
  for (const auto& m : messages) {
    std::string key = m.name;
    if (j.contains(key)) {
      int k = 2;
      while (j.contains(key + strf("#%d", k))) ++k;
      key += strf("#%d", k);
    }
    Json e = m.fields.isObject() ? m.fields : Json::object();
    e.set("payload_type", m.payloadType);
    e.set("payload_size", Json(double(m.payloadSize)));
    e.set("nal", m.suffix ? "SUFFIX_SEI" : "PREFIX_SEI");
    j.set(key, e);
  }
  return j;
}

const char* hevcSeiPayloadTypeName(int type, bool suffix) {
  if (suffix) {
    switch (type) {
      case 3: return "filler_payload";
      case 4: return "user_data_registered_itu_t_t35";
      case 5: return "user_data_unregistered";
      case 17: return "progressive_refinement_segment_end";
      case 22: return "post_filter_hint";
      case 132: return "decoded_picture_hash";
      case 146: return "coded_region_completion";
      default: return "reserved_sei_message";
    }
  }
  switch (type) {
    case 0: return "buffering_period";
    case 1: return "pic_timing";
    case 2: return "pan_scan_rect";
    case 3: return "filler_payload";
    case 4: return "user_data_registered_itu_t_t35";
    case 5: return "user_data_unregistered";
    case 6: return "recovery_point";
    case 9: return "scene_info";
    case 15: return "picture_snapshot";
    case 16: return "progressive_refinement_segment_start";
    case 17: return "progressive_refinement_segment_end";
    case 19: return "film_grain_characteristics";
    case 22: return "post_filter_hint";
    case 23: return "tone_mapping_info";
    case 45: return "frame_packing_arrangement";
    case 47: return "display_orientation";
    case 56: return "green_metadata";
    case 128: return "structure_of_pictures_info";
    case 129: return "active_parameter_sets";
    case 130: return "decoding_unit_info";
    case 131: return "temporal_sub_layer_zero_idx";
    case 133: return "scalable_nesting";
    case 134: return "region_refresh_info";
    case 135: return "no_display";
    case 136: return "time_code";
    case 137: return "mastering_display_colour_volume";
    case 138: return "segmented_rect_frame_packing_arrangement";
    case 139: return "temporal_motion_constrained_tile_sets";
    case 140: return "chroma_resampling_filter_hint";
    case 141: return "knee_function_info";
    case 142: return "colour_remapping_info";
    case 143: return "deinterlaced_field_identification";
    case 144: return "content_light_level_info";
    case 145: return "dependent_rap_indication";
    case 146: return "coded_region_completion";
    case 147: return "alternative_transfer_characteristics";
    case 148: return "ambient_viewing_environment";
    case 149: return "content_colour_volume";
    case 150: return "equirectangular_projection";
    case 151: return "cubemap_projection";
    case 154: return "sphere_rotation";
    case 155: return "regionwise_packing";
    case 156: return "omni_viewport";
    case 157: return "regional_nesting";
    case 158: return "mcts_extraction_info_sets";
    case 159: return "mcts_extraction_info_nesting";
    case 160: return "layers_not_present";
    case 161: return "inter_layer_constrained_tile_sets";
    case 162: return "bsp_nesting";
    case 163: return "bsp_initial_arrival_time";
    case 164: return "sub_bitstream_property";
    case 165: return "alpha_channel_info";
    case 166: return "overlay_info";
    case 167: return "temporal_mv_prediction_constraints";
    case 168: return "frame_field_info";
    case 176: return "three_dimensional_reference_displays_info";
    case 177: return "depth_representation_info";
    case 178: return "multiview_scene_info";
    case 179: return "multiview_acquisition_info";
    case 180: return "multiview_view_position";
    case 181: return "alternative_depth_info";
    case 200: return "sei_manifest";
    case 201: return "sei_prefix_indication";
    case 202: return "annotated_regions";
    case 205: return "shutter_interval_info";
    default: return "reserved_sei_message";
  }
}

Json HevcPredWeightTable::toJson() const {
  Json j = Json::object();
  j.set("luma_log2_weight_denom", lumaLog2WeightDenom);
  j.set("delta_chroma_log2_weight_denom", deltaChromaLog2WeightDenom);
  auto listJson = [](const std::vector<HevcWeightEntry>& l) {
    Json a = Json::array();
    for (const auto& e : l) {
      Json w = Json::object();
      w.set("luma_weight_flag", e.lumaWeightFlag);
      if (e.lumaWeightFlag) {
        w.set("delta_luma_weight", e.deltaLumaWeight);
        w.set("luma_offset", e.lumaOffset);
      }
      w.set("chroma_weight_flag", e.chromaWeightFlag);
      if (e.chromaWeightFlag) {
        w.set("delta_chroma_weight", Json(strf("%d,%d", e.deltaChromaWeight[0], e.deltaChromaWeight[1])));
        w.set("delta_chroma_offset", Json(strf("%d,%d", e.deltaChromaOffset[0], e.deltaChromaOffset[1])));
      }
      a.push_back(w);
    }
    return a;
  };
  j.set("l0", listJson(l0));
  if (!l1.empty()) j.set("l1", listJson(l1));
  return j;
}

const char* HevcSliceHeader::sliceTypeName() const {
  switch (sliceType) {
    case 0: return "B";
    case 1: return "P";
    case 2: return "I";
  }
  return "?";
}
mats::PictureType HevcSliceHeader::pictureType() const {
  switch (sliceType) {
    case 0: return mats::PictureType::B;
    case 1: return mats::PictureType::P;
    case 2: return mats::PictureType::I;
  }
  return mats::PictureType::Unknown;
}

Json HevcSliceHeader::toJson() const {
  Json j = Json::object();
  j.set("nal_unit_type", Json(strf("%d (%s)", nalType, nalTypeName(NalCodec::HEVC, nalType))));
  j.set("nuh_temporal_id", temporalId);
  j.set("first_slice_segment_in_pic_flag", firstSliceSegmentInPic);
  if (nalType >= 16 && nalType <= 23) j.set("no_output_of_prior_pics_flag", noOutputOfPriorPics);
  j.set("slice_pic_parameter_set_id", ppsId);
  j.set("dependent_slice_segment_flag", dependentSliceSegment);
  j.set("slice_segment_address", Json(double(sliceSegmentAddress)));
  if (dependentSliceSegment) return j;
  j.set("slice_type", Json(strf("%d (%s)", sliceType, sliceTypeName())));
  j.set("pic_output_flag", picOutputFlag);
  j.set("colour_plane_id", colourPlaneId);
  j.set("slice_pic_order_cnt_lsb", Json(double(slicePicOrderCntLsb)));
  j.set("short_term_ref_pic_set_sps_flag", shortTermRefPicSetSpsFlag);
  if (shortTermRefPicSetSpsFlag) j.set("short_term_ref_pic_set_idx", shortTermRefPicSetIdx);
  else j.set("st_ref_pic_set_bits", Json(double(shortTermRefPicSetBits)));
  j.set("short_term_rps", shortTermRps.toJson());
  j.set("num_long_term_sps", numLongTermSps);
  j.set("num_long_term_pics", numLongTermPics);
  if (!longTerm.empty()) {
    Json a = Json::array();
    for (const auto& lt : longTerm) {
      Json e = Json::object();
      if (lt.ltIdxSps >= 0) e.set("lt_idx_sps", lt.ltIdxSps);
      else {
        e.set("poc_lsb_lt", Json(double(lt.pocLsbLt)));
        e.set("used_by_curr_pic_lt_flag", lt.usedByCurrPicLt);
      }
      e.set("delta_poc_msb_present_flag", lt.deltaPocMsbPresent);
      if (lt.deltaPocMsbPresent) e.set("delta_poc_msb_cycle_lt", Json(double(lt.deltaPocMsbCycleLt)));
      a.push_back(e);
    }
    j.set("long_term_pics", a);
  }
  j.set("slice_temporal_mvp_enabled_flag", sliceTemporalMvpEnabled);
  j.set("slice_sao_luma_flag", sliceSaoLuma);
  j.set("slice_sao_chroma_flag", sliceSaoChroma);
  if (sliceType != 2) {
    j.set("num_ref_idx_active_override_flag", numRefIdxActiveOverride);
    j.set("num_ref_idx_l0_active", numRefIdxL0Active);
    if (sliceType == 0) j.set("num_ref_idx_l1_active", numRefIdxL1Active);
    j.set("NumPicTotalCurr", numPicTotalCurr);
    j.set("ref_pic_list_modification_flag_l0", refPicListModificationL0);
    j.set("ref_pic_list_modification_flag_l1", refPicListModificationL1);
    if (sliceType == 0) j.set("mvd_l1_zero_flag", mvdL1Zero);
    j.set("cabac_init_flag", cabacInit);
    if (sliceTemporalMvpEnabled) {
      j.set("collocated_from_l0_flag", collocatedFromL0);
      j.set("collocated_ref_idx", collocatedRefIdx);
    }
    if (predWeightTable.present) j.set("pred_weight_table", predWeightTable.toJson());
    j.set("five_minus_max_num_merge_cand", fiveMinusMaxNumMergeCand);
    j.set("derived_max_num_merge_cand", maxNumMergeCand());
  }
  j.set("slice_qp_delta", sliceQpDelta);
  j.set("derived_slice_qp_y", sliceQpY);
  j.set("slice_cb_qp_offset", sliceCbQpOffset);
  j.set("slice_cr_qp_offset", sliceCrQpOffset);
  j.set("cu_chroma_qp_offset_enabled_flag", cuChromaQpOffsetEnabled);
  j.set("deblocking_filter_override_flag", deblockingFilterOverride);
  j.set("slice_deblocking_filter_disabled_flag", sliceDeblockingFilterDisabled);
  if (!sliceDeblockingFilterDisabled) {
    j.set("slice_beta_offset_div2", sliceBetaOffsetDiv2);
    j.set("slice_tc_offset_div2", sliceTcOffsetDiv2);
  }
  j.set("slice_loop_filter_across_slices_enabled_flag", sliceLoopFilterAcrossSlicesEnabled);
  j.set("num_entry_point_offsets", Json(double(numEntryPointOffsets)));
  if (numEntryPointOffsets > 0) {
    j.set("offset_len_minus1", offsetLenMinus1);
    Json a = Json::array();
    for (size_t i = 0; i < entryPointOffsetMinus1.size() && i < 64; ++i) a.push_back(Json(double(entryPointOffsetMinus1[i]) + 1));
    j.set("entry_point_offsets", a);
  }
  if (sliceSegmentHeaderExtensionLength) j.set("slice_segment_header_extension_length", Json(double(sliceSegmentHeaderExtensionLength)));
  j.set("header_bits", Json(double(headerBits)));
  return j;
}

// ---------------------------------------------------------------- VPS / SPS / PPS parsing

bool HevcParser::parseVps(const uint8_t* rbsp, size_t size, HevcVps* out) {
  if (!out) return false;
  *out = HevcVps();
  if (!rbsp || size < 4) return false;
  BitReader br(rbsp, size);
  out->vpsId = int(br.u(4));
  out->baseLayerInternal = br.flag();
  out->baseLayerAvailable = br.flag();
  out->maxLayers = int(br.u(6)) + 1;
  out->maxSubLayers = int(br.u(3)) + 1;
  out->temporalIdNesting = br.flag();
  br.skip(16);  // vps_reserved_0xffff_16bits
  if (!parsePtl(br, true, out->maxSubLayers - 1, &out->ptl)) return false;
  out->subLayerOrderingInfoPresent = br.flag();
  out->ordering.assign(size_t(out->maxSubLayers), HevcSubLayerOrderingInfo());
  for (int i = out->subLayerOrderingInfoPresent ? 0 : out->maxSubLayers - 1; i < out->maxSubLayers; ++i) {
    HevcSubLayerOrderingInfo& o = out->ordering[size_t(i)];
    o.maxDecPicBufferingMinus1 = int(br.ue());
    o.maxNumReorderPics = int(br.ue());
    o.maxLatencyIncreasePlus1 = int(br.ue());
  }
  if (!out->subLayerOrderingInfoPresent)
    for (int i = 0; i < out->maxSubLayers - 1; ++i) out->ordering[size_t(i)] = out->ordering[size_t(out->maxSubLayers - 1)];
  out->maxLayerId = int(br.u(6));
  uint32_t nls = br.ue();
  if (nls > 1023) return false;
  out->numLayerSets = int(nls) + 1;
  for (int i = 1; i < out->numLayerSets; ++i)
    for (int j = 0; j <= out->maxLayerId; ++j) br.skip(1);
  if (br.overrun()) return false;
  out->valid = true;
  out->timingInfoPresent = br.flag();
  if (out->timingInfoPresent) {
    out->numUnitsInTick = br.u(32);
    out->timeScale = br.u(32);
    out->pocProportionalToTiming = br.flag();
    if (out->pocProportionalToTiming) out->numTicksPocDiffOneMinus1 = int(br.ue());
    uint32_t nh = br.ue();
    if (nh > 1024) return false;
    out->numHrdParameters = int(nh);
    for (int i = 0; i < out->numHrdParameters; ++i) {
      uint32_t idx = br.ue();
      (void)idx;
      bool cprms = true;
      if (i > 0) cprms = br.flag();
      HevcHrd h;
      if (!parseHevcHrd(br, cprms, out->maxSubLayers - 1, &h)) return false;
      out->hrd.push_back(h);
    }
  }
  out->extensionPresent = br.flag();
  return !br.overrun();
}

bool HevcParser::parseSps(const uint8_t* rbsp, size_t size, HevcSps* out) {
  if (!out) return false;
  *out = HevcSps();
  if (!rbsp || size < 4) return false;
  BitReader br(rbsp, size);
  out->vpsId = int(br.u(4));
  out->maxSubLayers = int(br.u(3)) + 1;
  out->temporalIdNesting = br.flag();
  if (!parsePtl(br, true, out->maxSubLayers - 1, &out->ptl)) return false;
  uint32_t spsId = br.ue();
  if (spsId > 15) return false;
  out->spsId = int(spsId);
  uint32_t cf = br.ue();
  if (cf > 3) return false;
  out->chromaFormatIdc = int(cf);
  if (cf == 3) out->separateColourPlane = br.flag();
  uint32_t w = br.ue(), h = br.ue();
  if (w == 0 || h == 0 || w > 16888 || h > 16888) return false;
  out->picWidthInLumaSamples = int(w);
  out->picHeightInLumaSamples = int(h);
  out->conformanceWindow = br.flag();
  if (out->conformanceWindow) {
    out->confWinLeft = int(br.ue());
    out->confWinRight = int(br.ue());
    out->confWinTop = int(br.ue());
    out->confWinBottom = int(br.ue());
  }
  uint32_t bdl = br.ue(), bdc = br.ue();
  if (bdl > 8 || bdc > 8) return false;
  out->bitDepthLuma = 8 + int(bdl);
  out->bitDepthChroma = 8 + int(bdc);
  uint32_t l2poc = br.ue();
  if (l2poc > 12) return false;
  out->log2MaxPicOrderCntLsb = int(l2poc) + 4;
  out->subLayerOrderingInfoPresent = br.flag();
  out->ordering.assign(size_t(out->maxSubLayers), HevcSubLayerOrderingInfo());
  for (int i = out->subLayerOrderingInfoPresent ? 0 : out->maxSubLayers - 1; i < out->maxSubLayers; ++i) {
    HevcSubLayerOrderingInfo& o = out->ordering[size_t(i)];
    o.maxDecPicBufferingMinus1 = int(br.ue());
    o.maxNumReorderPics = int(br.ue());
    o.maxLatencyIncreasePlus1 = int(br.ue());
  }
  if (!out->subLayerOrderingInfoPresent)
    for (int i = 0; i < out->maxSubLayers - 1; ++i) out->ordering[size_t(i)] = out->ordering[size_t(out->maxSubLayers - 1)];
  uint32_t l2cb = br.ue(), l2diff = br.ue();
  if (l2cb > 3 || l2diff > 3) return false;
  out->log2MinLumaCodingBlockSize = int(l2cb) + 3;
  out->log2DiffMaxMinLumaCodingBlockSize = int(l2diff);
  uint32_t l2tb = br.ue(), l2tbdiff = br.ue();
  if (l2tb > 3 || l2tbdiff > 3) return false;
  out->log2MinLumaTransformBlockSize = int(l2tb) + 2;
  out->log2DiffMaxMinLumaTransformBlockSize = int(l2tbdiff);
  out->maxTransformHierarchyDepthInter = int(br.ue());
  out->maxTransformHierarchyDepthIntra = int(br.ue());
  if (out->maxTransformHierarchyDepthInter > 4 || out->maxTransformHierarchyDepthIntra > 4) return false;
  out->scalingListEnabled = br.flag();
  if (out->scalingListEnabled) {
    out->scalingListDataPresent = br.flag();
    if (out->scalingListDataPresent && !parseScalingListData(br, &out->scalingList)) return false;
  }
  out->ampEnabled = br.flag();
  out->sampleAdaptiveOffsetEnabled = br.flag();
  out->pcmEnabled = br.flag();
  if (out->pcmEnabled) {
    out->pcmBitDepthLuma = int(br.u(4)) + 1;
    out->pcmBitDepthChroma = int(br.u(4)) + 1;
    out->log2MinPcmLumaCodingBlockSize = int(br.ue()) + 3;
    out->log2DiffMaxMinPcmLumaCodingBlockSize = int(br.ue());
    out->pcmLoopFilterDisabled = br.flag();
  }
  uint32_t numRps = br.ue();
  if (numRps > 64) return false;
  for (uint32_t i = 0; i < numRps; ++i) {
    HevcShortTermRps rps;
    if (!parseShortTermRps(br, int(i), int(numRps), out->shortTermRps, &rps)) return false;
    out->shortTermRps.push_back(rps);
  }
  out->longTermRefPicsPresent = br.flag();
  if (out->longTermRefPicsPresent) {
    uint32_t n = br.ue();
    if (n > 32) return false;
    for (uint32_t i = 0; i < n; ++i) {
      out->ltRefPicPocLsbSps.push_back(br.u(out->log2MaxPicOrderCntLsb));
      out->usedByCurrPicLtSps.push_back(br.flag());
    }
  }
  out->temporalMvpEnabled = br.flag();
  out->strongIntraSmoothingEnabled = br.flag();
  if (br.overrun()) return false;
  out->valid = true;
  out->vuiPresent = br.flag();
  if (out->vuiPresent && !parseHevcVui(br, out->maxSubLayers - 1, &out->vui)) return false;
  out->extensionPresent = br.flag();
  if (out->extensionPresent) {
    out->rangeExtension = br.flag();
    out->multilayerExtension = br.flag();
    out->extension3d = br.flag();
    out->sccExtension = br.flag();
    out->extension4bits = int(br.u(4));
    if (out->rangeExtension) {
      out->transformSkipRotationEnabled = br.flag();
      out->transformSkipContextEnabled = br.flag();
      out->implicitRdpcmEnabled = br.flag();
      out->explicitRdpcmEnabled = br.flag();
      out->extendedPrecisionProcessing = br.flag();
      out->intraSmoothingDisabled = br.flag();
      out->highPrecisionOffsetsEnabled = br.flag();
      out->persistentRiceAdaptationEnabled = br.flag();
      out->cabacBypassAlignmentEnabled = br.flag();
    }
    if (out->multilayerExtension) out->interViewMvVertConstraint = br.flag();
    if (out->extension3d) {
      // sps_3d_extension: two loops of flags/ue - skip best effort
      for (int d = 0; d <= 1; ++d) {
        br.skip(1);  // iv_di_mc_enabled
        br.skip(1);  // iv_mv_scal_enabled
        if (d == 0) {
          br.ue();   // log2_ivmc_sub_pb_size_minus3
          br.skip(1); br.skip(1); br.skip(1);
        } else {
          br.skip(1); br.skip(1); br.skip(1); br.skip(1);
          br.ue();
          br.skip(1);
        }
      }
    }
    if (out->sccExtension) {
      out->sccCurrPicRefEnabled = br.flag();
      out->paletteModeEnabled = br.flag();
      if (out->paletteModeEnabled) {
        out->paletteMaxSize = int(br.ue());
        out->deltaPaletteMaxPredictorSize = int(br.ue());
        bool predictorInit = br.flag();
        if (predictorInit) {
          uint32_t n = br.ue();
          if (n > 128) return false;
          int comps = out->chromaFormatIdc == 0 ? 1 : 3;
          for (int c = 0; c < comps; ++c)
            for (uint32_t i = 0; i <= n; ++i) br.skip(size_t(c == 0 ? out->bitDepthLuma : out->bitDepthChroma));
        }
      }
      out->motionVectorResolutionControlIdc = int(br.u(2));
      out->intraBoundaryFilteringDisabled = br.flag();
    }
  }
  return !br.overrun();
}

bool HevcParser::parsePps(const uint8_t* rbsp, size_t size, HevcPps* out) {
  if (!out) return false;
  *out = HevcPps();
  if (!rbsp || size < 2) return false;
  BitReader br(rbsp, size);
  uint32_t ppsId = br.ue(), spsId = br.ue();
  if (ppsId > 63 || spsId > 15) return false;
  out->ppsId = int(ppsId);
  out->spsId = int(spsId);
  out->dependentSliceSegmentsEnabled = br.flag();
  out->outputFlagPresent = br.flag();
  out->numExtraSliceHeaderBits = int(br.u(3));
  out->signDataHidingEnabled = br.flag();
  out->cabacInitPresent = br.flag();
  uint32_t l0 = br.ue(), l1 = br.ue();
  if (l0 > 14 || l1 > 14) return false;
  out->numRefIdxL0DefaultActive = int(l0) + 1;
  out->numRefIdxL1DefaultActive = int(l1) + 1;
  int initQpMinus26 = br.se();
  if (initQpMinus26 < -62 || initQpMinus26 > 25) return false;
  out->initQp = 26 + initQpMinus26;
  out->constrainedIntraPred = br.flag();
  out->transformSkipEnabled = br.flag();
  out->cuQpDeltaEnabled = br.flag();
  if (out->cuQpDeltaEnabled) out->diffCuQpDeltaDepth = int(br.ue());
  out->cbQpOffset = br.se();
  out->crQpOffset = br.se();
  out->sliceChromaQpOffsetsPresent = br.flag();
  out->weightedPred = br.flag();
  out->weightedBipred = br.flag();
  out->transquantBypassEnabled = br.flag();
  out->tilesEnabled = br.flag();
  out->entropyCodingSyncEnabled = br.flag();
  if (out->tilesEnabled) {
    uint32_t cols = br.ue(), rows = br.ue();
    if (cols > 19 || rows > 21) return false;
    out->numTileColumns = int(cols) + 1;
    out->numTileRows = int(rows) + 1;
    out->uniformSpacing = br.flag();
    if (!out->uniformSpacing) {
      for (int i = 0; i < out->numTileColumns - 1; ++i) out->columnWidthMinus1.push_back(int(br.ue()));
      for (int i = 0; i < out->numTileRows - 1; ++i) out->rowHeightMinus1.push_back(int(br.ue()));
    }
    out->loopFilterAcrossTilesEnabled = br.flag();
  }
  out->loopFilterAcrossSlicesEnabled = br.flag();
  out->deblockingFilterControlPresent = br.flag();
  if (out->deblockingFilterControlPresent) {
    out->deblockingFilterOverrideEnabled = br.flag();
    out->ppsDeblockingFilterDisabled = br.flag();
    if (!out->ppsDeblockingFilterDisabled) {
      out->betaOffsetDiv2 = br.se();
      out->tcOffsetDiv2 = br.se();
    }
  }
  out->scalingListDataPresent = br.flag();
  if (out->scalingListDataPresent && !parseScalingListData(br, &out->scalingList)) return false;
  out->listsModificationPresent = br.flag();
  uint32_t pml = br.ue();
  if (pml > 4) return false;
  out->log2ParallelMergeLevel = int(pml) + 2;
  out->sliceSegmentHeaderExtensionPresent = br.flag();
  if (br.overrun()) return false;
  out->valid = true;
  out->extensionPresent = br.flag();
  if (out->extensionPresent) {
    out->rangeExtension = br.flag();
    out->multilayerExtension = br.flag();
    out->extension3d = br.flag();
    out->sccExtension = br.flag();
    out->extension4bits = int(br.u(4));
    if (out->rangeExtension) {
      if (out->transformSkipEnabled) out->log2MaxTransformSkipBlockSize = int(br.ue()) + 2;
      out->crossComponentPredictionEnabled = br.flag();
      out->chromaQpOffsetListEnabled = br.flag();
      if (out->chromaQpOffsetListEnabled) {
        out->diffCuChromaQpOffsetDepth = int(br.ue());
        uint32_t len = br.ue();
        if (len > 5) return false;
        for (uint32_t i = 0; i <= len; ++i) {
          out->cbQpOffsetList.push_back(br.se());
          out->crQpOffsetList.push_back(br.se());
        }
      }
      out->log2SaoOffsetScaleLuma = int(br.ue());
      out->log2SaoOffsetScaleChroma = int(br.ue());
    }
    if (out->sccExtension) {
      out->ppsCurrPicRefEnabled = br.flag();
      // remaining SCC fields (act offsets / palette predictor) skipped
    }
  }
  return !br.overrun();
}

// ---------------------------------------------------------------- SEI

namespace {

void parseHevcSeiPayload(int type, bool suffix, const uint8_t* p, size_t size, const HevcSps* sps, HevcSei* out,
                         HevcSeiMessage* msg) {
  BitReader br(p, size);
  Json& f = msg->fields;
  f = Json::object();
  const HevcHrd* hrd = (sps && sps->vuiPresent && sps->vui.hrdParametersPresent) ? &sps->vui.hrd : nullptr;
  if (suffix && type == 132) {
    HevcDecodedPictureHash h;
    h.present = true;
    h.hashType = int(br.u(8));
    int comps = (sps && sps->chromaFormatIdc == 0) ? 1 : 3;
    for (int c = 0; c < comps; ++c) {
      if (h.hashType == 0) {
        if (br.bitsLeft() < 128) break;
        std::string hex;
        for (int k = 0; k < 16; ++k) hex += strf("%02x", br.u(8));
        h.values.push_back(hex);
      } else if (h.hashType == 1) {
        h.values.push_back(strf("%04x", br.u(16)));
      } else if (h.hashType == 2) {
        h.values.push_back(strf("%08x", br.u(32)));
      }
    }
    out->pictureHash = h;
    f = h.toJson();
    return;
  }
  switch (type) {
    case 0: {  // buffering_period
      HevcBufferingPeriod bp;
      bp.present = true;
      bp.spsId = int(br.ue());
      if (hrd) {
        if (!hrd->subPicHrdParamsPresent) {
          bp.irapCpbParamsPresent = br.flag();
          if (bp.irapCpbParamsPresent) {
            bp.cpbDelayOffset = br.u(hrd->auCpbRemovalDelayLengthMinus1 + 1);
            bp.dpbDelayOffset = br.u(hrd->dpbOutputDelayLengthMinus1 + 1);
          }
        }
        bp.concatenation = br.flag();
        bp.auCpbRemovalDelayDeltaMinus1 = br.u(hrd->auCpbRemovalDelayLengthMinus1 + 1);
        int len = hrd->initialCpbRemovalDelayLengthMinus1 + 1;
        int cpbCnt = hrd->subLayers.empty() ? 1 : hrd->subLayers[0].cpbCnt;
        if (hrd->nalHrdPresent) {
          for (int i = 0; i < cpbCnt; ++i) {
            HevcBufferingPeriod::Delay d;
            d.initialCpbRemovalDelay = br.u(len);
            d.initialCpbRemovalDelayOffset = br.u(len);
            if (hrd->subPicHrdParamsPresent || bp.irapCpbParamsPresent) { br.u(len); br.u(len); }
            bp.nal.push_back(d);
          }
        }
        if (hrd->vclHrdPresent) {
          for (int i = 0; i < cpbCnt; ++i) {
            HevcBufferingPeriod::Delay d;
            d.initialCpbRemovalDelay = br.u(len);
            d.initialCpbRemovalDelayOffset = br.u(len);
            if (hrd->subPicHrdParamsPresent || bp.irapCpbParamsPresent) { br.u(len); br.u(len); }
            bp.vcl.push_back(d);
          }
        }
      }
      out->bufferingPeriod = bp;
      f = bp.toJson();
      break;
    }
    case 1: {  // pic_timing
      HevcPicTiming pt;
      pt.present = true;
      if (sps && sps->vuiPresent && sps->vui.frameFieldInfoPresent) {
        pt.hasFrameFieldInfo = true;
        pt.picStruct = int(br.u(4));
        pt.sourceScanType = int(br.u(2));
        pt.duplicateFlag = br.flag();
      }
      if (hrd && (hrd->nalHrdPresent || hrd->vclHrdPresent)) {
        pt.hasDelays = true;
        pt.auCpbRemovalDelayMinus1 = br.u(hrd->auCpbRemovalDelayLengthMinus1 + 1);
        pt.picDpbOutputDelay = br.u(hrd->dpbOutputDelayLengthMinus1 + 1);
        if (hrd->subPicHrdParamsPresent) pt.picDpbOutputDuDelay = br.u(hrd->dpbOutputDelayDuLengthMinus1 + 1);
      }
      out->picTiming = pt;
      f = pt.toJson();
      if (!sps) f.set("note", "active SPS unknown: fields not decoded");
      break;
    }
    case 2: {
      out->hasPanScanRect = true;
      f.set("pan_scan_rect_id", Json(double(br.ue())));
      bool cancel = br.flag();
      f.set("pan_scan_rect_cancel_flag", cancel);
      if (!cancel) {
        uint32_t cnt = br.ue();
        if (cnt > 2) cnt = 2;
        Json rects = Json::array();
        for (uint32_t i = 0; i <= cnt; ++i) {
          Json r = Json::object();
          r.set("left_offset", br.se());
          r.set("right_offset", br.se());
          r.set("top_offset", br.se());
          r.set("bottom_offset", br.se());
          rects.push_back(r);
        }
        f.set("rects", rects);
        f.set("pan_scan_rect_persistence_flag", br.flag());
      }
      break;
    }
    case 4: {
      T35UserData t = parseT35UserData(p, size);
      out->t35.push_back(t);
      f = t.toJson();
      break;
    }
    case 5: {
      if (size >= 16) {
        std::string uuid = toHex(p, 16);
        out->unregisteredUuids.push_back(uuid);
        f.set("uuid_iso_iec_11578", uuid);
        std::string text = printableText(p + 16, size - 16);
        f.set("user_data_payload", text);
        bool isX265 = std::memcmp(p, kX265Uuid, 16) == 0;
        if (isX265 || text.find("options:") != std::string::npos || (!out->encoder.present && text.size() > 8)) {
          EncoderInfo info = parseEncoderInfoText(text);
          if (isX265 && info.name.empty()) info.name = "x265";
          if (isX265 || !out->encoder.present || !info.options.empty()) out->encoder = info;
        }
      } else {
        f.set("note", "payload shorter than UUID");
      }
      break;
    }
    case 6: {
      HevcRecoveryPoint rp;
      rp.present = true;
      rp.recoveryPocCnt = br.se();
      rp.exactMatch = br.flag();
      rp.brokenLink = br.flag();
      out->recoveryPoint = rp;
      f = rp.toJson();
      break;
    }
    case 45: {
      out->hasFramePackingArrangement = true;
      f.set("frame_packing_arrangement_id", Json(double(br.ue())));
      bool cancel = br.flag();
      f.set("frame_packing_arrangement_cancel_flag", cancel);
      if (!cancel) {
        int fpType = int(br.u(7));
        out->framePackingArrangementType = fpType;
        f.set("frame_packing_arrangement_type", fpType);
        bool quincunx = br.flag();
        f.set("quincunx_sampling_flag", quincunx);
        f.set("content_interpretation_type", int(br.u(6)));
        f.set("spatial_flipping_flag", br.flag());
        f.set("frame0_flipped_flag", br.flag());
        f.set("field_views_flag", br.flag());
        f.set("current_frame_is_frame0_flag", br.flag());
        f.set("frame0_self_contained_flag", br.flag());
        f.set("frame1_self_contained_flag", br.flag());
        if (!quincunx && fpType != 5) {
          f.set("frame0_grid_position_x", int(br.u(4)));
          f.set("frame0_grid_position_y", int(br.u(4)));
          f.set("frame1_grid_position_x", int(br.u(4)));
          f.set("frame1_grid_position_y", int(br.u(4)));
        }
        f.set("frame_packing_arrangement_reserved_byte", int(br.u(8)));
        f.set("frame_packing_arrangement_persistence_flag", br.flag());
      }
      f.set("upsampled_aspect_ratio_flag", br.flag());
      break;
    }
    case 47: {
      out->hasDisplayOrientation = true;
      bool cancel = br.flag();
      f.set("display_orientation_cancel_flag", cancel);
      if (!cancel) {
        f.set("hor_flip", br.flag());
        f.set("ver_flip", br.flag());
        f.set("anticlockwise_rotation", Json(double(br.u(16)) * 360.0 / 65536.0));
        f.set("display_orientation_persistence_flag", br.flag());
      }
      break;
    }
    case 129: {  // active_parameter_sets
      out->hasActiveParameterSets = true;
      out->activeVpsId = int(br.u(4));
      f.set("active_video_parameter_set_id", out->activeVpsId);
      f.set("self_contained_cvs_flag", br.flag());
      f.set("no_parameter_set_update_flag", br.flag());
      uint32_t n = br.ue();
      if (n > 15) n = 15;
      Json a = Json::array();
      out->activeSpsIds.clear();
      for (uint32_t i = 0; i <= n; ++i) {
        int id = int(br.ue());
        out->activeSpsIds.push_back(id);
        a.push_back(id);
      }
      f.set("active_seq_parameter_set_id", a);
      break;
    }
    case 136: {  // time_code
      out->hasTimeCode = true;
      int n = int(br.u(2));
      Json a = Json::array();
      out->timeCodes.clear();
      for (int i = 0; i < n; ++i) {
        HevcClockTimestamp c;
        c.present = br.flag();
        if (c.present) {
          c.unitsFieldBased = br.flag();
          c.countingType = int(br.u(5));
          c.fullTimestamp = br.flag();
          c.discontinuity = br.flag();
          c.cntDropped = br.flag();
          c.nFrames = int(br.u(9));
          if (c.fullTimestamp) {
            c.secondsPresent = c.minutesPresent = c.hoursPresent = true;
            c.seconds = int(br.u(6));
            c.minutes = int(br.u(6));
            c.hours = int(br.u(5));
          } else {
            c.secondsPresent = br.flag();
            if (c.secondsPresent) {
              c.seconds = int(br.u(6));
              c.minutesPresent = br.flag();
              if (c.minutesPresent) {
                c.minutes = int(br.u(6));
                c.hoursPresent = br.flag();
                if (c.hoursPresent) c.hours = int(br.u(5));
              }
            }
          }
          c.timeOffsetLength = int(br.u(5));
          if (c.timeOffsetLength > 0) c.timeOffset = br.i(c.timeOffsetLength);
        }
        out->timeCodes.push_back(c);
        a.push_back(c.toJson());
      }
      f.set("num_clock_ts", n);
      f.set("clock_timestamps", a);
      break;
    }
    case 137: {
      MasteringDisplayColourVolume m;
      m.present = true;
      for (int i = 0; i < 3; ++i) {
        m.primariesX[i] = uint16_t(br.u(16));
        m.primariesY[i] = uint16_t(br.u(16));
      }
      m.whitePointX = uint16_t(br.u(16));
      m.whitePointY = uint16_t(br.u(16));
      m.maxLuminance = br.u(32);
      m.minLuminance = br.u(32);
      out->mdcv = m;
      f = m.toJson();
      break;
    }
    case 144: {
      ContentLightLevel c;
      c.present = true;
      c.maxContentLightLevel = uint16_t(br.u(16));
      c.maxPicAverageLightLevel = uint16_t(br.u(16));
      out->cll = c;
      f = c.toJson();
      break;
    }
    case 147: {
      int t = int(br.u(8));
      out->alternativeTransferCharacteristics = t;
      f.set("preferred_transfer_characteristics", Json(strf("%d (%s)", t, transferCharacteristicsName(t))));
      break;
    }
    case 3:
      break;
    default:
      if (size > 0) f.set("payload_hex", toHex(p, size < 32 ? size : 32) + (size > 32 ? "..." : ""));
      break;
  }
  if (br.overrun()) f.set("truncated", true);
}

}  // namespace

bool HevcParser::parseSei(const uint8_t* rbsp, size_t size, bool suffix, const HevcSps* activeSps, HevcSei* out) {
  if (!out || !rbsp) return false;
  size_t pos = 0;
  bool ok = true;
  int guard = 0;
  while (pos < size && ++guard < 1024) {
    if (rbsp[pos] == 0x80 && pos + 1 == size) break;
    if (rbsp[pos] == 0x00) {
      bool allZero = true;
      for (size_t k = pos; k < size; ++k)
        if (rbsp[k] != 0 && rbsp[k] != 0x80) { allZero = false; break; }
      if (allZero) break;
    }
    uint32_t payloadType = 0;
    while (pos < size && rbsp[pos] == 0xFF) { payloadType += 255; ++pos; }
    if (pos >= size) { ok = false; break; }
    payloadType += rbsp[pos++];
    uint32_t payloadSize = 0;
    while (pos < size && rbsp[pos] == 0xFF) { payloadSize += 255; ++pos; }
    if (pos >= size) { ok = false; break; }
    payloadSize += rbsp[pos++];
    HevcSeiMessage msg;
    msg.payloadType = int(payloadType);
    msg.payloadSize = payloadSize;
    msg.suffix = suffix;
    msg.name = hevcSeiPayloadTypeName(int(payloadType), suffix);
    size_t avail = size - pos;
    bool truncated = payloadSize > avail;
    size_t n = truncated ? avail : payloadSize;
    parseHevcSeiPayload(int(payloadType), suffix, rbsp + pos, n, activeSps, out, &msg);
    if (truncated) {
      msg.fields.set("truncated", true);
      ok = false;
    }
    out->messages.push_back(std::move(msg));
    pos += n;
    if (truncated) break;
  }
  return ok;
}

// ---------------------------------------------------------------- slice segment header

bool HevcParser::parseSliceHeader(const NalUnit& nal, const HevcSps& sps, const HevcPps& pps, HevcSliceHeader* out) {
  return parseSliceHeader(nal, [&sps](int) { return &sps; }, [&pps](int) { return &pps; }, out);
}

bool HevcParser::parseSliceHeader(const NalUnit& nal, const std::function<const HevcSps*(int)>& spsLookup,
                                  const std::function<const HevcPps*(int)>& ppsLookup, HevcSliceHeader* out) {
  if (!out) return false;
  *out = HevcSliceHeader();
  out->nalType = nal.type;
  out->temporalId = nal.temporalId;
  if (nal.rbsp.empty()) return false;
  BitReader br(nal.rbsp);
  out->firstSliceSegmentInPic = br.flag();
  if (nal.type >= kHevcNalBlaWLp && nal.type <= 23) out->noOutputOfPriorPics = br.flag();
  uint32_t ppsId = br.ue();
  if (ppsId > 63) return false;
  out->ppsId = int(ppsId);
  const HevcPps* pps = ppsLookup ? ppsLookup(int(ppsId)) : nullptr;
  if (!pps || !pps->valid) return false;
  const HevcSps* sps = spsLookup ? spsLookup(pps->spsId) : nullptr;
  if (!sps || !sps->valid) return false;
  out->spsId = pps->spsId;
  if (!out->firstSliceSegmentInPic) {
    if (pps->dependentSliceSegmentsEnabled) out->dependentSliceSegment = br.flag();
    int bits = ceilLog2(uint32_t(sps->picSizeInCtbs()));
    out->sliceSegmentAddress = br.u(bits);
    if (out->sliceSegmentAddress >= uint32_t(sps->picSizeInCtbs())) return false;
  }
  if (!out->dependentSliceSegment) {
    out->sliceReservedFlags = br.u(pps->numExtraSliceHeaderBits);
    uint32_t st = br.ue();
    if (st > 2) return false;
    out->sliceType = int(st);
    if (pps->outputFlagPresent) out->picOutputFlag = br.flag();
    if (sps->separateColourPlane) out->colourPlaneId = int(br.u(2));
    bool idr = nal.type == kHevcNalIdrWRadl || nal.type == kHevcNalIdrNLp;
    if (!idr) {
      out->slicePicOrderCntLsb = br.u(sps->log2MaxPicOrderCntLsb);
      out->shortTermRefPicSetSpsFlag = br.flag();
      int numRps = int(sps->shortTermRps.size());
      if (!out->shortTermRefPicSetSpsFlag) {
        size_t before = br.bitPos();
        if (!parseShortTermRps(br, numRps, numRps, sps->shortTermRps, &out->shortTermRps)) return false;
        out->shortTermRefPicSetBits = br.bitPos() - before;
      } else {
        if (numRps == 0) return false;
        if (numRps > 1) out->shortTermRefPicSetIdx = int(br.u(ceilLog2(uint32_t(numRps))));
        if (out->shortTermRefPicSetIdx >= numRps) return false;
        out->shortTermRps = sps->shortTermRps[size_t(out->shortTermRefPicSetIdx)];
      }
      if (sps->longTermRefPicsPresent) {
        int numLtSps = int(sps->ltRefPicPocLsbSps.size());
        if (numLtSps > 0) {
          uint32_t n = br.ue();
          if (n > uint32_t(numLtSps)) return false;
          out->numLongTermSps = int(n);
        }
        uint32_t n = br.ue();
        if (n > 32) return false;
        out->numLongTermPics = int(n);
        for (int i = 0; i < out->numLongTermSps + out->numLongTermPics; ++i) {
          HevcSliceHeader::LongTerm lt;
          if (i < out->numLongTermSps) {
            lt.ltIdxSps = numLtSps > 1 ? int(br.u(ceilLog2(uint32_t(numLtSps)))) : 0;
            if (lt.ltIdxSps < numLtSps) {
              lt.pocLsbLt = sps->ltRefPicPocLsbSps[size_t(lt.ltIdxSps)];
              lt.usedByCurrPicLt = sps->usedByCurrPicLtSps[size_t(lt.ltIdxSps)];
            }
          } else {
            lt.pocLsbLt = br.u(sps->log2MaxPicOrderCntLsb);
            lt.usedByCurrPicLt = br.flag();
          }
          lt.deltaPocMsbPresent = br.flag();
          if (lt.deltaPocMsbPresent) lt.deltaPocMsbCycleLt = br.ue();
          out->longTerm.push_back(lt);
          if (br.overrun()) return false;
        }
      }
      if (sps->temporalMvpEnabled) out->sliceTemporalMvpEnabled = br.flag();
    }
    if (sps->sampleAdaptiveOffsetEnabled) {
      out->sliceSaoLuma = br.flag();
      if (sps->chromaArrayType() != 0) out->sliceSaoChroma = br.flag();
    }
    if (br.overrun()) return false;
    if (out->sliceType != 2) {
      out->numRefIdxL0Active = pps->numRefIdxL0DefaultActive;
      out->numRefIdxL1Active = out->sliceType == 0 ? pps->numRefIdxL1DefaultActive : 0;
      out->numRefIdxActiveOverride = br.flag();
      if (out->numRefIdxActiveOverride) {
        uint32_t l0 = br.ue();
        if (l0 > 14) return false;
        out->numRefIdxL0Active = int(l0) + 1;
        if (out->sliceType == 0) {
          uint32_t l1 = br.ue();
          if (l1 > 14) return false;
          out->numRefIdxL1Active = int(l1) + 1;
        }
      }
      // NumPicTotalCurr
      int total = out->shortTermRps.numUsedByCurr();
      for (const auto& lt : out->longTerm) total += lt.usedByCurrPicLt ? 1 : 0;
      if (pps->ppsCurrPicRefEnabled) ++total;
      out->numPicTotalCurr = total;
      if (pps->listsModificationPresent && total > 1) {
        int bits = ceilLog2(uint32_t(total));
        out->refPicListModificationL0 = br.flag();
        if (out->refPicListModificationL0)
          for (int i = 0; i < out->numRefIdxL0Active; ++i) out->listEntryL0.push_back(br.u(bits));
        if (out->sliceType == 0) {
          out->refPicListModificationL1 = br.flag();
          if (out->refPicListModificationL1)
            for (int i = 0; i < out->numRefIdxL1Active; ++i) out->listEntryL1.push_back(br.u(bits));
        }
      }
      if (out->sliceType == 0) out->mvdL1Zero = br.flag();
      if (pps->cabacInitPresent) out->cabacInit = br.flag();
      if (out->sliceTemporalMvpEnabled) {
        if (out->sliceType == 0) out->collocatedFromL0 = br.flag();
        if ((out->collocatedFromL0 && out->numRefIdxL0Active > 1) || (!out->collocatedFromL0 && out->numRefIdxL1Active > 1)) {
          uint32_t idx = br.ue();
          if (idx > 14) return false;
          out->collocatedRefIdx = int(idx);
        }
      }
      if ((pps->weightedPred && out->sliceType == 1) || (pps->weightedBipred && out->sliceType == 0)) {
        HevcPredWeightTable& w = out->predWeightTable;
        w.present = true;
        uint32_t denom = br.ue();
        if (denom > 7) return false;
        w.lumaLog2WeightDenom = int(denom);
        if (sps->chromaArrayType() != 0) {
          w.deltaChromaLog2WeightDenom = br.se();
          int cd = w.lumaLog2WeightDenom + w.deltaChromaLog2WeightDenom;
          if (cd < 0 || cd > 7) return false;
        }
        auto readList = [&](int count, std::vector<HevcWeightEntry>& list) {
          list.assign(size_t(count), HevcWeightEntry());
          for (int i = 0; i < count; ++i) list[size_t(i)].lumaWeightFlag = br.flag();
          if (sps->chromaArrayType() != 0)
            for (int i = 0; i < count; ++i) list[size_t(i)].chromaWeightFlag = br.flag();
          for (int i = 0; i < count; ++i) {
            HevcWeightEntry& e = list[size_t(i)];
            if (e.lumaWeightFlag) {
              e.deltaLumaWeight = br.se();
              e.lumaOffset = br.se();
            }
            if (e.chromaWeightFlag) {
              for (int j = 0; j < 2; ++j) {
                e.deltaChromaWeight[j] = br.se();
                e.deltaChromaOffset[j] = br.se();
              }
            }
          }
          return !br.overrun();
        };
        if (!readList(out->numRefIdxL0Active, w.l0)) return false;
        if (out->sliceType == 0 && !readList(out->numRefIdxL1Active, w.l1)) return false;
      }
      uint32_t fm = br.ue();
      if (fm > 4) return false;
      out->fiveMinusMaxNumMergeCand = int(fm);
      if (sps->motionVectorResolutionControlIdc == 2) out->useIntegerMv = br.flag();
    }
    out->sliceQpDelta = br.se();
    out->sliceQpY = pps->initQp + out->sliceQpDelta;
    if (pps->sliceChromaQpOffsetsPresent) {
      out->sliceCbQpOffset = br.se();
      out->sliceCrQpOffset = br.se();
    }
    if (pps->chromaQpOffsetListEnabled) out->cuChromaQpOffsetEnabled = br.flag();
    if (pps->deblockingFilterOverrideEnabled) out->deblockingFilterOverride = br.flag();
    out->sliceDeblockingFilterDisabled = pps->ppsDeblockingFilterDisabled;
    out->sliceBetaOffsetDiv2 = pps->betaOffsetDiv2;
    out->sliceTcOffsetDiv2 = pps->tcOffsetDiv2;
    if (out->deblockingFilterOverride) {
      out->sliceDeblockingFilterDisabled = br.flag();
      if (!out->sliceDeblockingFilterDisabled) {
        out->sliceBetaOffsetDiv2 = br.se();
        out->sliceTcOffsetDiv2 = br.se();
      }
    }
    out->sliceLoopFilterAcrossSlicesEnabled = pps->loopFilterAcrossSlicesEnabled;
    if (pps->loopFilterAcrossSlicesEnabled && (out->sliceSaoLuma || out->sliceSaoChroma || !out->sliceDeblockingFilterDisabled))
      out->sliceLoopFilterAcrossSlicesEnabled = br.flag();
  }
  if (br.overrun()) return false;
  if (pps->tilesEnabled || pps->entropyCodingSyncEnabled) {
    out->numEntryPointOffsets = br.ue();
    uint32_t maxEntries = uint32_t(sps->picSizeInCtbs()) + 440;
    if (out->numEntryPointOffsets > maxEntries) return false;
    if (out->numEntryPointOffsets > 0) {
      uint32_t ol = br.ue();
      if (ol > 31) return false;
      out->offsetLenMinus1 = int(ol);
      for (uint32_t i = 0; i < out->numEntryPointOffsets; ++i) {
        uint32_t v = br.u(out->offsetLenMinus1 + 1);
        if (i < 4096) out->entryPointOffsetMinus1.push_back(v);
        if (br.overrun()) return false;
      }
    }
  }
  if (pps->sliceSegmentHeaderExtensionPresent) {
    out->sliceSegmentHeaderExtensionLength = br.ue();
    if (out->sliceSegmentHeaderExtensionLength > 256) return false;
    br.skip(size_t(out->sliceSegmentHeaderExtensionLength) * 8);
  }
  // byte_alignment(): one bit equal to 1 then zeros
  br.skip(1);
  br.byteAlign();
  out->headerBits = br.bitPos();
  if (br.overrun()) return false;
  if (!out->dependentSliceSegment) {
    int qpBdOffset = 6 * (sps->bitDepthLuma - 8);
    if (out->sliceQpY < -qpBdOffset || out->sliceQpY > 51) return false;
  }
  out->valid = true;
  return true;
}

// ---------------------------------------------------------------- access unit assembly

struct HevcParser::Pending {
  HevcPicture pic;
  int64_t firstOffset = -1;
  bool hasVcl = false;
  HevcSliceHeader firstSlice;
  int qpMin = 1000, qpMax = -1000;
  double qpSum = 0;
  int qpCount = 0;

  void addNal(const NalUnit& nal) {
    int64_t start = nal.streamOffset >= 0 ? nal.streamOffset - nal.startCodeLen : -1;
    if (firstOffset < 0 && start >= 0) firstOffset = start;
    pic.info.sizeBytes += int64_t(nal.rawSize) + nal.startCodeLen;
    pic.info.nalCount++;
    pic.nalTypes.push_back(nal.type);
  }
};

HevcParser::HevcParser() = default;
HevcParser::~HevcParser() = default;

void HevcParser::reset() {
  vps_.clear();
  sps_.clear();
  pps_.clear();
  activeSpsId_ = activePpsId_ = -1;
  pending_.reset();
  prefix_.reset();
  ready_.clear();
  readyPos_ = 0;
  firstPictureInStream_ = true;
  eosSeen_ = false;
  lastSei_.clear();
  lastSlice_ = HevcSliceHeader();
  haveLastSlice_ = false;
  encoderInfo_ = EncoderInfo();
  parseErrors_ = 0;
  pictureCount_ = 0;
  nalCount_ = 0;
  lastError_.clear();
  prevTid0PocLsb_ = prevTid0PocMsb_ = 0;
  havePrevTid0_ = false;
  lastFieldPending_ = false;
}

const HevcVps* HevcParser::vps(int id) const {
  auto it = vps_.find(id);
  return it == vps_.end() ? nullptr : &it->second;
}
const HevcSps* HevcParser::sps(int id) const {
  auto it = sps_.find(id);
  return it == sps_.end() ? nullptr : &it->second;
}
const HevcPps* HevcParser::pps(int id) const {
  auto it = pps_.find(id);
  return it == pps_.end() ? nullptr : &it->second;
}
const HevcSps* HevcParser::activeSps() const {
  if (activeSpsId_ >= 0) return sps(activeSpsId_);
  return sps_.empty() ? nullptr : &sps_.begin()->second;
}
const HevcPps* HevcParser::activePps() const {
  if (activePpsId_ >= 0) return pps(activePpsId_);
  return pps_.empty() ? nullptr : &pps_.begin()->second;
}
const HevcVps* HevcParser::activeVps() const {
  const HevcSps* s = activeSps();
  if (s) {
    const HevcVps* v = vps(s->vpsId);
    if (v) return v;
  }
  return vps_.empty() ? nullptr : &vps_.begin()->second;
}

void HevcParser::error(const std::string& msg) {
  ++parseErrors_;
  lastError_ = msg;
  Pending* p = pending_ ? pending_.get() : prefix_.get();
  if (p) {
    p->pic.info.parseErrors++;
    p->pic.info.lastError = msg;
    p->pic.info.flags |= kPicParseError;
  }
}

void HevcParser::addPendingNonVcl(const NalUnit& nal) {
  if (!prefix_) prefix_.reset(new Pending());
  prefix_->addNal(nal);
}

void HevcParser::mergeSei(HevcSei& dst, const HevcSei& src) {
  for (const auto& m : src.messages) dst.messages.push_back(m);
  if (src.bufferingPeriod.present) dst.bufferingPeriod = src.bufferingPeriod;
  if (src.picTiming.present) dst.picTiming = src.picTiming;
  if (src.recoveryPoint.present) dst.recoveryPoint = src.recoveryPoint;
  if (src.pictureHash.present) dst.pictureHash = src.pictureHash;
  if (src.hasActiveParameterSets) {
    dst.hasActiveParameterSets = true;
    dst.activeVpsId = src.activeVpsId;
    dst.activeSpsIds = src.activeSpsIds;
  }
  dst.hasPanScanRect |= src.hasPanScanRect;
  dst.hasFramePackingArrangement |= src.hasFramePackingArrangement;
  if (src.framePackingArrangementType >= 0) dst.framePackingArrangementType = src.framePackingArrangementType;
  dst.hasDisplayOrientation |= src.hasDisplayOrientation;
  if (src.hasTimeCode) {
    dst.hasTimeCode = true;
    dst.timeCodes = src.timeCodes;
  }
  if (src.alternativeTransferCharacteristics >= 0) dst.alternativeTransferCharacteristics = src.alternativeTransferCharacteristics;
  if (src.mdcv.present) dst.mdcv = src.mdcv;
  if (src.cll.present) dst.cll = src.cll;
  for (const auto& t : src.t35) dst.t35.push_back(t);
  for (const auto& u : src.unregisteredUuids) dst.unregisteredUuids.push_back(u);
  if (src.encoder.present) dst.encoder = src.encoder;
}

void HevcParser::startNewPicture(const NalUnit& nal, const HevcSliceHeader& sh) {
  std::unique_ptr<Pending> p(new Pending());
  if (prefix_) {
    p->firstOffset = prefix_->firstOffset;
    p->pic.info.sizeBytes = prefix_->pic.info.sizeBytes;
    p->pic.info.nalCount = prefix_->pic.info.nalCount;
    p->pic.nalTypes = prefix_->pic.nalTypes;
    mergeSei(p->pic.sei, prefix_->pic.sei);
    p->pic.hasAud = prefix_->pic.hasAud;
    p->pic.audPicType = prefix_->pic.audPicType;
    p->pic.hasEosBefore = prefix_->pic.hasEosBefore;
    p->pic.info.parseErrors = prefix_->pic.info.parseErrors;
    p->pic.info.lastError = prefix_->pic.info.lastError;
    p->pic.info.flags = prefix_->pic.info.flags;
    prefix_.reset();
  }
  p->hasVcl = true;
  p->firstSlice = sh;
  p->pic.spsId = sh.spsId;
  p->pic.ppsId = sh.ppsId;
  p->pic.nalType = nal.type;
  p->pic.irap = nal.type >= 16 && nal.type <= 23;
  const HevcSps* s = sps(sh.spsId);
  if (s) p->pic.vpsId = s->vpsId;
  // POC derivation (8.3.1)
  bool idr = nal.type == kHevcNalIdrWRadl || nal.type == kHevcNalIdrNLp;
  bool bla = nal.type >= kHevcNalBlaWLp && nal.type <= kHevcNalBlaNLp;
  bool noRaslOutput = idr || bla || firstPictureInStream_ || eosSeen_ || !havePrevTid0_;
  if (!p->pic.irap) noRaslOutput = false;
  p->pic.noRaslOutputFlag = p->pic.irap && noRaslOutput;
  int32_t maxLsb = s ? s->maxPicOrderCntLsb() : 256;
  int32_t lsb = idr ? 0 : int32_t(sh.slicePicOrderCntLsb);
  int32_t msb = 0;
  if (p->pic.irap && noRaslOutput) {
    msb = 0;
  } else {
    int32_t prevLsb = prevTid0PocLsb_, prevMsb = prevTid0PocMsb_;
    if (lsb < prevLsb && (prevLsb - lsb) >= maxLsb / 2) msb = prevMsb + maxLsb;
    else if (lsb > prevLsb && (lsb - prevLsb) > maxLsb / 2) msb = prevMsb - maxLsb;
    else msb = prevMsb;
  }
  p->pic.pocMsb = msb;
  p->pic.poc = msb + lsb;
  p->pic.info.poc = p->pic.poc;
  p->pic.info.pocValid = true;
  // update prevTid0Pic: TemporalId 0, not RASL/RADL/sub-layer non-reference
  bool rasl = nal.type == kHevcNalRaslN || nal.type == kHevcNalRaslR;
  bool radl = nal.type == kHevcNalRadlN || nal.type == kHevcNalRadlR;
  bool slnr = nal.type < 16 && (nal.type % 2) == 0;
  if (nal.temporalId == 0 && !rasl && !radl && !slnr) {
    prevTid0PocLsb_ = lsb;
    prevTid0PocMsb_ = msb;
    havePrevTid0_ = true;
  }
  firstPictureInStream_ = false;
  eosSeen_ = false;
  if (s) {
    p->pic.info.width = s->width();
    p->pic.info.height = s->height();
  }
  p->pic.info.temporalId = nal.temporalId;
  pending_ = std::move(p);
}

void HevcParser::finishPicture() {
  if (!pending_) return;
  std::unique_ptr<Pending> p = std::move(pending_);
  HevcPicture& pic = p->pic;
  PictureInfo& info = pic.info;
  info.byteOffset = p->firstOffset;
  bool anyB = false, anyP = false, allI = true;
  int indep = 0, dep = 0;
  for (const auto& s : pic.slices) {
    if (s.dependentSliceSegment) { ++dep; continue; }
    ++indep;
    if (s.sliceType == 0) anyB = true;
    if (s.sliceType == 1) anyP = true;
    if (s.sliceType != 2) allI = false;
  }
  pic.independentSliceCount = indep;
  pic.dependentSliceCount = dep;
  if (indep == 0) info.type = mats::PictureType::Unknown;
  else if (allI) info.type = mats::PictureType::I;
  else if (anyB) info.type = mats::PictureType::B;
  else if (anyP) info.type = mats::PictureType::P;
  info.sliceCount = indep;
  int t = pic.nalType;
  bool idr = t == kHevcNalIdrWRadl || t == kHevcNalIdrNLp;
  bool bla = t >= kHevcNalBlaWLp && t <= kHevcNalBlaNLp;
  bool cra = t == kHevcNalCra;
  bool rasl = t == kHevcNalRaslN || t == kHevcNalRaslR;
  bool radl = t == kHevcNalRadlN || t == kHevcNalRadlR;
  bool slnr = t >= 0 && t < 16 && (t % 2) == 0;
  info.isIrap = pic.irap;
  info.isKeyFrame = pic.irap;
  info.isReference = !slnr;
  if (idr) info.flags |= kPicIdr | kPicClosedGopStart;
  if (bla) info.flags |= kPicBla | kPicClosedGopStart;
  if (cra) info.flags |= kPicCra;
  if (rasl) info.flags |= kPicRasl;
  if (radl) info.flags |= kPicRadl;
  if (slnr) info.flags |= kPicSubLayerNonRef;
  if (pic.irap && !pic.slices.empty() && pic.slices.front().noOutputOfPriorPics) info.flags |= kPicNoOutputOfPriorPics;
  if (pic.sei.recoveryPoint.present) {
    info.flags |= kPicRecoveryPoint;
    info.hasRecoveryPointSei = true;
  }
  if (p->qpCount > 0) {
    info.qpMin = p->qpMin;
    info.qpMax = p->qpMax;
    info.qpAvg = p->qpSum / p->qpCount;
  }
  const HevcPps* pp = pps(pic.ppsId);
  info.tileCount = pp ? pp->tileCount() : 1;
  info.hasSei = !pic.sei.messages.empty();
  info.hasPicTiming = pic.sei.picTiming.present;
  info.hasCcData = pic.sei.hasCcData();
  info.ccPairCount = pic.sei.ccPairCount();
  info.hasHdrMetadata = pic.sei.hasHdr();
  const HevcSps* s = sps(pic.spsId);
  bool fieldSeq = s && s->vuiPresent && s->vui.fieldSeq;
  if (pic.sei.picTiming.present && pic.sei.picTiming.hasFrameFieldInfo) {
    int ps = pic.sei.picTiming.picStruct;
    if (fieldSeq || ps == 1 || ps == 2 || (ps >= 9 && ps <= 12)) {
      if (ps == 1 || ps == 9 || ps == 11) info.fieldStructure = FieldStructure::TopField;
      else if (ps == 2 || ps == 10 || ps == 12) info.fieldStructure = FieldStructure::BottomField;
    }
    if (ps == 3 || ps == 5) info.flags |= kPicTopFieldFirst;
    if (ps == 5 || ps == 6 || ps == 7 || ps == 8) info.flags |= kPicRepeatFirstField;
  } else if (fieldSeq) {
    // field coded without pic_struct: alternate parity by POC
    info.fieldStructure = (pic.poc % 2 == 0) ? FieldStructure::TopField : FieldStructure::BottomField;
  }
  info.codecTypeName = nalTypeName(NalCodec::HEVC, t);
  if (pic.sei.encoder.present && (!encoderInfo_.present || !pic.sei.encoder.options.empty())) encoderInfo_ = pic.sei.encoder;
  if (info.hasSei) lastSei_ = pic.sei;

  // field pairing for field_seq streams: pair consecutive opposite parity fields with consecutive POC
  bool isField = info.fieldStructure == FieldStructure::TopField || info.fieldStructure == FieldStructure::BottomField;
  if (lastFieldPending_ && !ready_.empty()) {
    HevcPicture& first = ready_.back();
    bool complementary = isField && first.info.fieldStructure != info.fieldStructure &&
                         first.info.fieldStructure != FieldStructure::FieldPair && !pic.irap &&
                         pic.poc == first.poc + 1;
    if (complementary) {
      PictureInfo& fi = first.info;
      fi.fieldStructure = FieldStructure::FieldPair;
      if (first.info.fieldStructure == FieldStructure::TopField) fi.flags |= kPicTopFieldFirst;
      fi.sizeBytes += info.sizeBytes;
      fi.nalCount += info.nalCount;
      fi.sliceCount += info.sliceCount;
      if (info.qpMin >= 0) {
        if (fi.qpMin < 0) { fi.qpMin = info.qpMin; fi.qpMax = info.qpMax; fi.qpAvg = info.qpAvg; }
        else {
          double n1 = double(first.independentSliceCount), n2 = double(pic.independentSliceCount);
          fi.qpMin = std::min(fi.qpMin, info.qpMin);
          fi.qpMax = std::max(fi.qpMax, info.qpMax);
          fi.qpAvg = (n1 + n2) > 0 ? (fi.qpAvg * n1 + info.qpAvg * n2) / (n1 + n2) : fi.qpAvg;
        }
      }
      if (fi.type == mats::PictureType::Unknown) fi.type = info.type;
      else if (fi.type != mats::PictureType::I && info.type == mats::PictureType::B) fi.type = info.type;
      fi.isReference = fi.isReference || info.isReference;
      fi.hasSei |= info.hasSei;
      fi.hasPicTiming |= info.hasPicTiming;
      fi.hasCcData |= info.hasCcData;
      fi.ccPairCount += info.ccPairCount;
      fi.hasHdrMetadata |= info.hasHdrMetadata;
      fi.parseErrors += info.parseErrors;
      fi.flags |= info.flags & kPicParseError;
      for (auto& sl : pic.slices) first.slices.push_back(sl);
      for (int nt : pic.nalTypes) first.nalTypes.push_back(nt);
      mergeSei(first.sei, pic.sei);
      first.independentSliceCount += pic.independentSliceCount;
      first.dependentSliceCount += pic.dependentSliceCount;
      fi.codecTypeName += " + " + std::string(nalTypeName(NalCodec::HEVC, t)) + " (field pair)";
      lastFieldPending_ = false;
      return;
    }
    lastFieldPending_ = false;
  }
  ready_.push_back(std::move(pic));
  ++pictureCount_;
  lastFieldPending_ = isField;
}

void HevcParser::feedNal(const NalUnit& nal) {
  ++nalCount_;
  if (nal.type < 0) {
    error("invalid NAL header");
    return;
  }
  if (nal.forbiddenZeroBit) error("forbidden_zero_bit set");
  if (nal.layerId != 0) {
    // enhancement layers (SHVC/MV-HEVC) are attached to the current AU without parsing
    if (pending_) pending_->addNal(nal);
    else addPendingNonVcl(nal);
    return;
  }
  int t = nal.type;
  bool startsNewAu = t == kHevcNalVps || t == kHevcNalSps || t == kHevcNalPps || t == kHevcNalAud || t == kHevcNalPrefixSei ||
                     (t >= 41 && t <= 44) || (t >= 48 && t <= 55);
  if (startsNewAu && pending_ && pending_->hasVcl) finishPicture();
  if (t == kHevcNalEos || t == kHevcNalEob) {
    if (pending_ && pending_->hasVcl) {
      pending_->addNal(nal);
      finishPicture();
    } else {
      addPendingNonVcl(nal);
    }
    eosSeen_ = true;
    if (prefix_) prefix_->pic.hasEosBefore = true;
    return;
  }
  switch (t) {
    case kHevcNalVps: {
      HevcVps v;
      bool ok = parseVps(nal.rbsp.data(), nal.rbsp.size(), &v);
      addPendingNonVcl(nal);
      if (v.valid) {
        vps_[v.vpsId] = v;
        if (!ok) error("VPS timing/HRD part malformed");
      } else {
        error("VPS parse failed");
      }
      break;
    }
    case kHevcNalSps: {
      HevcSps s;
      bool ok = parseSps(nal.rbsp.data(), nal.rbsp.size(), &s);
      addPendingNonVcl(nal);
      if (s.valid) {
        sps_[s.spsId] = s;
        if (!ok) error("SPS VUI/extension part malformed");
      } else {
        error("SPS parse failed");
      }
      break;
    }
    case kHevcNalPps: {
      HevcPps p;
      bool ok = parsePps(nal.rbsp.data(), nal.rbsp.size(), &p);
      addPendingNonVcl(nal);
      if (p.valid) {
        pps_[p.ppsId] = p;
        if (!ok) error("PPS extension part malformed");
      } else {
        error("PPS parse failed");
      }
      break;
    }
    case kHevcNalAud: {
      addPendingNonVcl(nal);
      prefix_->pic.hasAud = true;
      if (!nal.rbsp.empty()) prefix_->pic.audPicType = nal.rbsp[0] >> 5;
      break;
    }
    case kHevcNalPrefixSei: {
      addPendingNonVcl(nal);
      HevcSei sei;
      if (!parseSei(nal.rbsp.data(), nal.rbsp.size(), false, activeSps(), &sei)) error("prefix SEI malformed/truncated");
      mergeSei(prefix_->pic.sei, sei);
      if (sei.encoder.present) encoderInfo_ = sei.encoder;
      break;
    }
    case kHevcNalSuffixSei: {
      HevcSei sei;
      if (!parseSei(nal.rbsp.data(), nal.rbsp.size(), true, activeSps(), &sei)) error("suffix SEI malformed/truncated");
      if (pending_) {
        pending_->addNal(nal);
        mergeSei(pending_->pic.sei, sei);
      } else {
        addPendingNonVcl(nal);
        mergeSei(prefix_->pic.sei, sei);
      }
      break;
    }
    case kHevcNalFd: {
      if (pending_) pending_->addNal(nal);
      else addPendingNonVcl(nal);
      break;
    }
    default: {
      if (t <= 31) {
        if (t >= 22) {
          // reserved VCL types: attach opaque
          if (!pending_) {
            std::unique_ptr<Pending> p(new Pending());
            if (prefix_) { p->firstOffset = prefix_->firstOffset; p->pic.info.sizeBytes = prefix_->pic.info.sizeBytes; p->pic.info.nalCount = prefix_->pic.info.nalCount; prefix_.reset(); }
            p->hasVcl = true;
            p->pic.nalType = t;
            pending_ = std::move(p);
          }
          pending_->addNal(nal);
          break;
        }
        HevcSliceHeader sh;
        bool ok = parseSliceHeader(nal, [this](int id) { return sps(id); }, [this](int id) { return pps(id); }, &sh);
        if (!ok && !sh.valid) {
          if (!pending_) {
            std::unique_ptr<Pending> p(new Pending());
            if (prefix_) { p->firstOffset = prefix_->firstOffset; p->pic.info.sizeBytes = prefix_->pic.info.sizeBytes; p->pic.info.nalCount = prefix_->pic.info.nalCount; mergeSei(p->pic.sei, prefix_->pic.sei); prefix_.reset(); }
            p->hasVcl = true;
            p->pic.nalType = t;
            p->pic.irap = t >= 16 && t <= 23;
            pending_ = std::move(p);
          }
          pending_->addNal(nal);
          error(!pps(sh.ppsId) ? "slice references unknown PPS/SPS" : "slice segment header parse failed");
          break;
        }
        activePpsId_ = sh.ppsId;
        activeSpsId_ = sh.spsId;
        bool newPicture = sh.firstSliceSegmentInPic;
        if (!newPicture && pending_ && pending_->hasVcl) {
          // robustness: a different POC lsb or nal type class means the first slice was lost
          const HevcSliceHeader& f = pending_->firstSlice;
          if (!sh.dependentSliceSegment && (sh.slicePicOrderCntLsb != f.slicePicOrderCntLsb || sh.ppsId != f.ppsId)) newPicture = true;
        }
        if (!pending_ || !pending_->hasVcl) newPicture = true;
        if (newPicture) {
          if (pending_ && pending_->hasVcl) finishPicture();
          startNewPicture(nal, sh);
        }
        pending_->addNal(nal);
        pending_->pic.slices.push_back(sh);
        if (!sh.dependentSliceSegment) {
          pending_->qpMin = std::min(pending_->qpMin, sh.sliceQpY);
          pending_->qpMax = std::max(pending_->qpMax, sh.sliceQpY);
          pending_->qpSum += sh.sliceQpY;
          pending_->qpCount++;
        }
        lastSlice_ = sh;
        haveLastSlice_ = true;
      } else {
        // reserved / unspecified non-VCL
        if (pending_) pending_->addNal(nal);
        else addPendingNonVcl(nal);
      }
      break;
    }
  }
}

void HevcParser::flush() {
  if (pending_) finishPicture();
  if (prefix_ && prefix_->pic.info.nalCount > 0) {
    if (!ready_.empty() && readyPos_ < ready_.size()) {
      ready_.back().info.sizeBytes += prefix_->pic.info.sizeBytes;
      ready_.back().info.nalCount += prefix_->pic.info.nalCount;
    }
    prefix_.reset();
  }
  lastFieldPending_ = false;
}

bool HevcParser::popPicture(HevcPicture* out) {
  size_t avail = ready_.size();
  if (lastFieldPending_ && avail > 0) --avail;
  if (readyPos_ >= avail) {
    if (!lastFieldPending_ && readyPos_ >= ready_.size() && !ready_.empty()) {
      ready_.clear();
      readyPos_ = 0;
    }
    return false;
  }
  if (out) *out = std::move(ready_[readyPos_]);
  ++readyPos_;
  if (readyPos_ >= ready_.size() && !lastFieldPending_) {
    ready_.clear();
    readyPos_ = 0;
  } else if (readyPos_ > 64 && !lastFieldPending_) {
    ready_.erase(ready_.begin(), ready_.begin() + long(readyPos_));
    readyPos_ = 0;
  }
  return true;
}

// ---------------------------------------------------------------- summaries

double HevcParser::frameRate() const {
  const HevcSps* s = activeSps();
  if (s && s->frameRate() > 0) return s->frameRate();
  const HevcVps* v = activeVps();
  return v ? v->frameRate() : 0.0;
}
int HevcParser::width() const {
  const HevcSps* s = activeSps();
  return s ? s->width() : 0;
}
int HevcParser::height() const {
  const HevcSps* s = activeSps();
  return s ? s->height() : 0;
}

Json HevcParser::headersJson() const {
  Json j = Json::object();
  Json a = Json::array();
  for (const auto& kv : vps_) a.push_back(kv.second.toJson());
  j.set("vps", a);
  Json b = Json::array();
  for (const auto& kv : sps_) b.push_back(kv.second.toJson());
  j.set("sps", b);
  Json c = Json::array();
  for (const auto& kv : pps_) c.push_back(kv.second.toJson());
  j.set("pps", c);
  if (!lastSei_.messages.empty()) j.set("sei", lastSei_.toJson());
  if (haveLastSlice_) j.set("last_slice_header", lastSlice_.toJson());
  if (encoderInfo_.present) j.set("encoder", encoderInfo_.toJson());
  return j;
}

void HevcParser::encoderParameters(NameValueList* out) const {
  if (!out) return;
  const HevcSps* s = activeSps();
  const HevcPps* p = activePps();
  const HevcVps* v = activeVps();
  if (!s) {
    addParam(*out, "SPS", "not found");
    return;
  }
  addParam(*out, "Profile", strf("%s (general_profile_idc %d)", s->ptl.profileName().c_str(), s->ptl.generalProfileIdc));
  addParam(*out, "Tier / Level", strf("%s @ L%s", s->ptl.tierName().c_str(), s->ptl.levelName().c_str()));
  addParam(*out, "Resolution", strf("%dx%d (coded %dx%d)", s->width(), s->height(), s->picWidthInLumaSamples, s->picHeightInLumaSamples));
  addParam(*out, "Chroma format", chromaFormatName(s->chromaFormatIdc));
  addParam(*out, "Bit depth", strf("%d (luma) / %d (chroma)", s->bitDepthLuma, s->bitDepthChroma));
  double fps = frameRate();
  if (fps > 0) addParam(*out, "Frame rate", strf("%s fps (%s timing)", fpsString(fps).c_str(), s->frameRate() > 0 ? "VUI" : "VPS"));
  else addParam(*out, "Frame rate", "not signalled");
  std::string scan = s->ptl.progressiveSource && !s->ptl.interlacedSource ? "progressive" : (s->ptl.interlacedSource && !s->ptl.progressiveSource ? "interlaced" : "unspecified");
  if (s->vuiPresent && s->vui.fieldSeq) scan += " (field_seq_flag=1: field coded)";
  addParam(*out, "Source scan", scan);
  if (s->vuiPresent) {
    Rational sar = s->vui.sar();
    if (sar.valid()) {
      Rational dar = reduceRational(uint64_t(s->width()) * sar.num, uint64_t(s->height()) * sar.den);
      addParam(*out, "Sample aspect ratio", strf("%u:%u (DAR %u:%u)", sar.num, sar.den, dar.num, dar.den));
    }
    if (s->vui.videoSignalTypePresent) {
      addParam(*out, "Video format", videoFormatName(s->vui.videoFormat));
      addParam(*out, "Colour", s->vui.colour.summary());
    }
    if (s->vui.chromaLocInfoPresent) addParam(*out, "Chroma sample location", chromaSampleLocName(s->vui.chromaSampleLocTypeTopField));
    if (s->vui.defaultDisplayWindow) addParam(*out, "Default display window", strf("L%d R%d T%d B%d", s->vui.defDispWinLeft, s->vui.defDispWinRight, s->vui.defDispWinTop, s->vui.defDispWinBottom));
    if (s->vui.hrdParametersPresent && s->vui.hrd.present && (s->vui.hrd.nalHrdPresent || s->vui.hrd.vclHrdPresent)) {
      addParam(*out, "HRD", strf("%s, max bitrate %.0f kbit/s, CPB %.0f kbit%s", s->vui.hrd.isCbr() ? "CBR" : "VBR", double(s->vui.hrd.bitRateBps()) / 1000.0, double(s->vui.hrd.cpbSizeBits()) / 1000.0, s->vui.hrd.subPicHrdParamsPresent ? ", sub-picture HRD" : ""));
      if (!s->vui.hrd.subLayers.empty()) addParam(*out, "Low delay HRD", s->vui.hrd.subLayers[0].lowDelayHrd ? "yes" : "no");
    }
    if (s->vui.bitstreamRestriction) addParam(*out, "Min spatial segmentation idc", strf("%d", s->vui.minSpatialSegmentationIdc));
  } else {
    addParam(*out, "VUI", "absent");
  }
  if (lastSei_.mdcv.present) addParam(*out, "Mastering display (SMPTE ST 2086)", lastSei_.mdcv.summary());
  if (lastSei_.cll.present) addParam(*out, "Content light level", strf("MaxCLL %d cd/m2, MaxFALL %d cd/m2", lastSei_.cll.maxContentLightLevel, lastSei_.cll.maxPicAverageLightLevel));
  if (lastSei_.hasHdr10Plus()) addParam(*out, "Dynamic HDR metadata", "present (ST 2094 T.35 SEI)");
  if (!s->ordering.empty()) {
    const HevcSubLayerOrderingInfo& o = s->ordering.back();
    addParam(*out, "DPB", strf("max_dec_pic_buffering %d, max_num_reorder_pics %d, max_latency_increase_plus1 %d", o.maxDecPicBufferingMinus1 + 1, o.maxNumReorderPics, o.maxLatencyIncreasePlus1));
  }
  addParam(*out, "CTB size", strf("%dx%d (min CB %d)", s->ctbSize(), s->ctbSize(), s->minCbSize()));
  addParam(*out, "Transform block size", strf("min %d, max %d, hierarchy depth inter %d / intra %d", s->minTbSize(), s->maxTbSize(), s->maxTransformHierarchyDepthInter, s->maxTransformHierarchyDepthIntra));
  addParam(*out, "AMP", s->ampEnabled ? "enabled" : "disabled");
  addParam(*out, "SAO", s->sampleAdaptiveOffsetEnabled ? "enabled" : "disabled");
  addParam(*out, "PCM", s->pcmEnabled ? "enabled" : "disabled");
  addParam(*out, "Scaling lists", s->scalingListEnabled ? (s->scalingListDataPresent ? "custom" : "default") : "flat (disabled)");
  addParam(*out, "Temporal MVP", s->temporalMvpEnabled ? "enabled" : "disabled");
  addParam(*out, "Strong intra smoothing", s->strongIntraSmoothingEnabled ? "enabled" : "disabled");
  addParam(*out, "Short-term RPS in SPS", strf("%d", int(s->shortTermRps.size())));
  addParam(*out, "Long-term reference pictures", s->longTermRefPicsPresent ? "enabled" : "disabled");
  addParam(*out, "Sub-layers (temporal)", strf("%d", s->maxSubLayers));
  if (p) {
    if (p->tilesEnabled) {
      std::vector<int> cw, rh;
      p->tileGrid(*s, &cw, &rh);
      std::string grid;
      for (size_t i = 0; i < cw.size(); ++i) grid += strf("%s%d", i ? "," : "", cw[i]);
      grid += " x ";
      for (size_t i = 0; i < rh.size(); ++i) grid += strf("%s%d", i ? "," : "", rh[i]);
      addParam(*out, "Tiles", strf("%dx%d (%s CTBs, %s)", p->numTileColumns, p->numTileRows, grid.c_str(), p->uniformSpacing ? "uniform" : "explicit"));
    } else {
      addParam(*out, "Tiles", "disabled");
    }
    addParam(*out, "Wavefront parallel processing (WPP)", p->entropyCodingSyncEnabled ? "enabled" : "disabled");
    addParam(*out, "Dependent slice segments", p->dependentSliceSegmentsEnabled ? "enabled" : "disabled");
    addParam(*out, "Sign data hiding", p->signDataHidingEnabled ? "enabled" : "disabled");
    addParam(*out, "Transform skip", p->transformSkipEnabled ? "enabled" : "disabled");
    addParam(*out, "CU QP delta", p->cuQpDeltaEnabled ? strf("enabled (depth %d)", p->diffCuQpDeltaDepth) : "disabled");
    addParam(*out, "init_qp", strf("%d", p->initQp));
    addParam(*out, "Chroma QP offsets", strf("cb %d / cr %d", p->cbQpOffset, p->crQpOffset));
    addParam(*out, "Weighted prediction", strf("P: %s, B: %s", p->weightedPred ? "on" : "off", p->weightedBipred ? "on" : "off"));
    addParam(*out, "Default ref idx active", strf("L0 %d / L1 %d", p->numRefIdxL0DefaultActive, p->numRefIdxL1DefaultActive));
    std::string dbf = !p->deblockingFilterControlPresent ? "enabled (default)" : (p->ppsDeblockingFilterDisabled ? "disabled in PPS" : strf("enabled (beta %d, tc %d)", p->betaOffsetDiv2 * 2, p->tcOffsetDiv2 * 2));
    if (p->deblockingFilterOverrideEnabled) dbf += ", slice override allowed";
    addParam(*out, "Deblocking", dbf);
    addParam(*out, "Loop filter across tiles/slices", strf("%s / %s", p->loopFilterAcrossTilesEnabled ? "yes" : "no", p->loopFilterAcrossSlicesEnabled ? "yes" : "no"));
    addParam(*out, "Constrained intra prediction", p->constrainedIntraPred ? "yes" : "no");
    addParam(*out, "Transquant bypass", p->transquantBypassEnabled ? "enabled" : "disabled");
    addParam(*out, "Parallel merge level", strf("%d", p->log2ParallelMergeLevel));
    addParam(*out, "Lists modification", p->listsModificationPresent ? "present" : "no");
  }
  addParam(*out, "Parameter sets", strf("%d VPS, %d SPS, %d PPS", int(vps_.size()), int(sps_.size()), int(pps_.size())));
  (void)v;
}

}  // namespace codec
}  // namespace mats
