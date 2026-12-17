// H.266 / VVC parser tests.
//
// No VVC encoder is available in the build environment, so the streams below are synthetic: VPS/SPS/PPS/APS/PH/
// slice headers/SEI are written field by field with BitWriter following the H.266 (v2) syntax tables, followed by a
// few dummy slice data bytes. The writer is independent from the parser code; the same streams were additionally
// cross-checked during development with FFmpeg's CBS based H.266 parser (see the comment at writeDumpIfRequested()).
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "mats/codec/CodecId.h"
#include "mats/codec/Nal.h"
#include "mats/codec/SyntaxTrace.h"
#include "mats/codec/VideoEsAnalyzer.h"
#include "mats/codec/VvcParser.h"
#include "mats/core/BitReader.h"

using namespace mats;
using namespace mats::codec;

namespace {

// ================================================================== bitstream writer

std::vector<uint8_t> withEmulationPrevention(const std::vector<uint8_t>& rbsp) {
  std::vector<uint8_t> out;
  int zeros = 0;
  for (uint8_t b : rbsp) {
    if (zeros >= 2 && b <= 3) {
      out.push_back(3);
      zeros = 0;
    }
    out.push_back(b);
    zeros = (b == 0) ? zeros + 1 : 0;
  }
  return out;
}

void trailingBits(BitWriter& w) {
  w.u(1, 1);
  w.byteAlign(0);
}

struct Stream {
  std::vector<uint8_t> es;
  void add(int type, const std::vector<uint8_t>& rbsp, int tid = 0, int layer = 0) {
    static const uint8_t sc[4] = {0, 0, 0, 1};
    es.insert(es.end(), sc, sc + 4);
    es.push_back(uint8_t(layer & 0x3f));
    es.push_back(uint8_t((type << 3) | ((tid + 1) & 7)));
    std::vector<uint8_t> p = withEmulationPrevention(rbsp);
    es.insert(es.end(), p.begin(), p.end());
  }
};

// Builds a NalUnit the way the analyzer does (header + EP removal). `storage` keeps the raw bytes alive.
NalUnit makeNal(int type, const std::vector<uint8_t>& rbsp, std::vector<uint8_t>* storage, int tid = 0, int layer = 0) {
  storage->clear();
  storage->push_back(uint8_t(layer & 0x3f));
  storage->push_back(uint8_t((type << 3) | ((tid + 1) & 7)));
  std::vector<uint8_t> p = withEmulationPrevention(rbsp);
  storage->insert(storage->end(), p.begin(), p.end());
  NalUnit nal;
  parseNalUnit(NalCodec::VVC, storage->data(), storage->size(), &nal);
  nal.streamOffset = 4;
  nal.startCodeLen = 4;
  return nal;
}

// ---------------------------------------------------------------- configuration of the synthetic streams

struct RplEntry {
  int delta = -1;     // st: signalled DeltaPocValSt; ignored for LT
  bool lt = false;    // long-term entry
  int ltLsb = 0;      // rpls_poc_lsb_lt (only when !ltrp_in_header)
};
using Rpl = std::vector<RplEntry>;

struct SpsCfg {
  int spsId = 0, vpsId = 0, maxSubMinus1 = 0, chroma = 1, ctuMinus5 = 2;
  bool ptl = true;
  int profile = 1, level = 83;
  bool tier = false, frameOnly = true, gci = false;
  std::vector<int> subLevels;          // index = sublayer, -1 = not present (size maxSubMinus1)
  std::vector<uint32_t> subProfiles;
  bool gdr = false, rpr = false, resChange = false;
  uint32_t width = 1920, height = 1088;
  bool confWin = true;
  uint32_t confL = 0, confR = 0, confT = 0, confB = 4;
  // subpictures (rect = x, y, w, h in CTUs as signalled for i where the syntax carries them)
  bool subpicInfo = false;
  int numSubpicsMinus1 = 0;
  bool independent = true, sameSize = false;
  std::vector<std::array<int, 4>> subpicRects;
  int subpicIdLenMinus1 = 3;
  bool idExplicit = false, idPresent = false;
  std::vector<int> subpicIds;
  int bitDepthMinus8 = 2;
  bool wpp = false, entryPoints = true;
  int pocLsbMinus4 = 4;
  bool pocMsb = false;
  int pocMsbLenMinus1 = 0;
  std::vector<bool> extraPh, extraSh;  // sps_extra_*_bit_present_flag (size multiple of 8)
  bool sublayerDpb = false;
  int dpbMaxDecMinus1 = 4, dpbReorder = 2, dpbLatency = 0;
  int log2MinCbMinus2 = 1;
  bool partOverride = true;
  int qtIntra = 1, mttIntra = 2, btIntra = 2, ttIntra = 1;
  bool dualTree = true;
  int qtIntraC = 2, mttIntraC = 1, btIntraC = 1, ttIntraC = 1;
  int qtInter = 1, mttInter = 3, btInter = 2, ttInter = 2;
  bool tb64 = true, ts = true, bdpcm = true, mts = true, mtsIntra = true, mtsInter = false, lfnst = true;
  int tsMaxMinus2 = 3;
  bool jcbcr = true, sameQpTable = true;
  bool sao = true, alf = true, ccalf = true, lmcs = true, wp = false, wbp = false, lt = false, ilp = false;
  bool idrRpl = false, rpl1Same = false;
  std::vector<Rpl> rpls[2];
  bool wrap = false, tmvp = true, sbtmvp = true, amvr = true, bdof = true, bdofPh = true, smvd = true, dmvr = true,
       dmvrPh = true, mmvd = true, mmvdFullpel = true;
  int sixMinusMerge = 0;
  bool sbt = true, affine = true;
  int fiveMinusSubblock = 0;
  bool sixParam = true, affineAmvr = true, prof = true, profPh = true, bcw = true, ciip = true, gpm = true;
  int mergeMinusGpm = 1, pmlMinus2 = 0;
  bool isp = true, mrl = true, mip = true, cclm = true, chHor = true, chVer = true, palette = false, act = false;
  int minQpTs = 2;
  bool ibc = false, ladf = false, scalingList = false, depQuant = true, sdh = false, vb = false;
  bool timing = true;
  uint32_t numUnitsInTick = 1, timeScale = 50;
  bool nalHrd = true;
  uint32_t bitRateMinus1 = 15624, cpbSizeMinus1 = 31249;  // 1 Mbit/s with scale 0 (x64), 0.5 Mbit (x16)
  bool cbr = false;
  bool fixedRate = true;
  int elemDurMinus1 = 0;
  bool fieldSeq = false, vui = true;
  int colourPrimaries = 9, transfer = 16, matrix = 9;
  bool fullRange = false;
  bool rangeExt = false, tsRiceInSh = false, reverseLast = false;
};

struct PpsCfg {
  int ppsId = 0, spsId = 0;
  bool mixed = false;
  uint32_t width = 1920, height = 1088;
  bool confWin = false, scalingWin = false, outputFlag = false;
  bool noPartition = true;
  bool subpicMap = false;
  int numSubpicsMinus1 = 0, idLenMinus1 = 3;
  std::vector<int> subpicIds;
  // writes pps_log2_ctu_size_minus5 .. pps_loop_filter_across_slices_enabled_flag (when !noPartition)
  std::function<void(BitWriter&)> partition;
  bool cabacInit = true;
  int refIdxMinus1[2] = {1, 1};
  bool rpl1Idx = false, wp = false, wbp = false, wrap = false;
  int initQpMinus26 = 6;
  bool cuQpDelta = true, chromaTool = true;
  int cbOff = 1, crOff = -1;
  bool jcbcrOffPresent = false, sliceChromaQp = true, cuChromaList = false;
  bool dbfCtrl = true, dbfOverride = true, dbfDisabled = false, dbfInPh = false;
  int beta = 1, tc = -1;
  bool rplInPh = false, saoInPh = false, alfInPh = false, wpInPh = false, qpInPh = false;
  bool phExt = false, shExt = false;
};

struct SliceCfg {
  int type = 2;                 // 0 B, 1 P, 2 I
  int subpicId = 0;
  int address = 0;
  int numTilesMinus1 = 0;
  int qpDelta = 0;
  bool overrideRefIdx = false;
  int refIdxMinus1[2] = {0, 0};
  int colRefIdx = 0;
  bool colFromL0 = true;
  int numEntryPoints = 0;       // must match what the spec derives
  int offsetLenMinus1 = 3;
  bool alf = true, alfCb = true, alfCr = false, ccCb = true, ccCr = false;
  bool lmcs = true;
  bool saoLuma = true, saoChroma = false;
  bool dbfParams = false, dbfDisabled = false;
  int cbQp = 0, crQp = 0, jcQp = 0;
  bool depQuant = true;
  std::vector<std::array<int, 2>> pwtL0;  // {delta_luma_weight, luma_offset} per weight when weighted prediction is used
};

struct PicCfg {
  int nalType = kVvcNalTrail;
  int tid = 0;
  bool gdrOrIrap = false, nonRef = false, gdr = false, inter = true, intra = true;
  int ppsId = 0;
  int pocLsb = 0;
  int recovery = 0;
  int pocMsbCycle = -1;         // >=0: ph_poc_msb_cycle_present_flag = 1 with this value
  bool phInSh = false;
  // ref_pic_lists(): rplIdx >= 0 -> rpl_sps_flag = 1 with this index, else explicit list
  int rplIdx[2] = {0, 0};
  Rpl explicitRpl[2];
  std::vector<int> ltLsbInHeader[2];  // poc_lsb_lt for LT entries when ltrp_in_header_flag
  bool tmvp = true;
  bool colFromL0 = true;
  int phQpDelta = 0;
  bool alf = true, lmcs = true;
  std::vector<SliceCfg> slices;
};

// ---------------------------------------------------------------- syntax writers

void writeGci(BitWriter& w, bool present) {
  w.u(1, present ? 1 : 0);
  if (present) {
    w.u(1, 0);  // gci_intra_only_constraint_flag
    w.u(1, 1);  // gci_all_layers_independent_constraint_flag
    w.u(1, 0);  // gci_one_au_only_constraint_flag
    w.u(4, 6);  // gci_sixteen_minus_max_bitdepth_constraint_idc -> 10 bit
    w.u(2, 2);  // gci_three_minus_max_chroma_format_constraint_idc -> 4:2:0
    // NAL unit type related (10): no_mixed, no_trail, no_stsa, no_rasl, no_radl, no_idr, no_cra, no_gdr, no_aps, no_idr_rpl
    const int nalFlags[10] = {1, 0, 1, 0, 0, 0, 0, 1, 0, 0};
    for (int f : nalFlags) w.u(1, uint64_t(f));
    // partitioning (6): one_tile, ph_in_sh, one_slice, no_rect_slice, one_slice_per_subpic, no_subpic_info
    const int partFlags[6] = {0, 0, 0, 0, 0, 1};
    for (int f : partFlags) w.u(1, uint64_t(f));
    w.u(2, 0);  // gci_three_minus_max_log2_ctu_size_constraint_idc
    w.u(1, 0);  // no_partition_constraints_override
    w.u(1, 0);  // no_mtt
    w.u(1, 0);  // no_qtbtt_dual_tree_intra
    const int intraFlags[6] = {1, 1, 0, 0, 0, 0};  // no_palette, no_ibc, no_isp, no_mrl, no_mip, no_cclm
    for (int f : intraFlags) w.u(1, uint64_t(f));
    // inter (16): rpr, res_change, wp, wraparound, tmvp, sbtmvp, amvr, bdof, smvd, dmvr, mmvd, affine, prof, bcw, ciip, gpm
    const int interFlags[16] = {0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    for (int f : interFlags) w.u(1, uint64_t(f));
    // transform (13): tb64, ts, bdpcm, mts, lfnst, jcbcr, sbt, act, explicit_scaling, dep_quant, sdh, cu_qp_delta, chroma_qp_offset
    const int tfFlags[13] = {0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0};
    for (int f : tfFlags) w.u(1, uint64_t(f));
    const int lfFlags[6] = {0, 0, 0, 0, 1, 1};  // sao, alf, ccalf, lmcs, ladf, virtual_boundaries
    for (int f : lfFlags) w.u(1, uint64_t(f));
    w.u(8, 8);  // gci_num_additional_bits: 6 v2 flags + 2 reserved
    const int v2Flags[6] = {0, 1, 0, 0, 1, 0};
    for (int f : v2Flags) w.u(1, uint64_t(f));
    w.u(2, 0);  // gci_reserved_bit
  }
  w.byteAlign(0);
}

void writePtl(BitWriter& w, bool ptPresent, int maxSubMinus1, int profile, bool tier, int level, bool frameOnly, bool gci,
              const std::vector<int>& subLevels, const std::vector<uint32_t>& subProfiles) {
  if (ptPresent) {
    w.u(7, uint64_t(profile));
    w.u(1, tier ? 1 : 0);
  }
  w.u(8, uint64_t(level));
  w.u(1, frameOnly ? 1 : 0);
  w.u(1, 0);  // ptl_multilayer_enabled_flag
  if (ptPresent) writeGci(w, gci);
  for (int i = maxSubMinus1 - 1; i >= 0; --i) w.u(1, (size_t(i) < subLevels.size() && subLevels[size_t(i)] >= 0) ? 1 : 0);
  w.byteAlign(0);
  for (int i = maxSubMinus1 - 1; i >= 0; --i)
    if (size_t(i) < subLevels.size() && subLevels[size_t(i)] >= 0) w.u(8, uint64_t(subLevels[size_t(i)]));
  if (ptPresent) {
    w.u(8, subProfiles.size());
    for (uint32_t s : subProfiles) w.u(32, s);
  }
}

int ceilLog2(int v) {
  int n = 0;
  while ((1 << n) < v) ++n;
  return n;
}

void writeRplStruct(BitWriter& w, const SpsCfg& s, int rplsIdx, int numRplsInSps, const Rpl& rpl, bool ltrpInHeader) {
  w.ue(uint32_t(rpl.size()));
  if (s.lt && rplsIdx < numRplsInSps && !rpl.empty()) w.u(1, ltrpInHeader ? 1 : 0);
  bool ltrpHdr = (s.lt && rplsIdx < numRplsInSps && !rpl.empty()) ? ltrpInHeader : (s.lt && rplsIdx == numRplsInSps);
  for (size_t i = 0; i < rpl.size(); ++i) {
    const RplEntry& e = rpl[i];
    if (s.ilp) w.u(1, 0);  // inter_layer_ref_pic_flag
    if (s.lt) w.u(1, e.lt ? 0 : 1);  // st_ref_pic_flag
    if (!e.lt) {
      int absDelta = e.delta < 0 ? -e.delta : e.delta;
      bool wpAny = s.wp || s.wbp;
      int coded = (wpAny && i != 0) ? absDelta : absDelta - 1;
      w.ue(uint32_t(coded));
      if (absDelta > 0) w.u(1, e.delta < 0 ? 1 : 0);  // strp_entry_sign_flag
    } else if (!ltrpHdr) {
      w.u(s.pocLsbMinus4 + 4, uint64_t(e.ltLsb));
    }
  }
}

std::vector<uint8_t> writeSps(const SpsCfg& s) {
  BitWriter w;
  w.u(4, uint64_t(s.spsId));
  w.u(4, uint64_t(s.vpsId));
  w.u(3, uint64_t(s.maxSubMinus1));
  w.u(2, uint64_t(s.chroma));
  w.u(2, uint64_t(s.ctuMinus5));
  w.u(1, s.ptl ? 1 : 0);
  if (s.ptl) writePtl(w, true, s.maxSubMinus1, s.profile, s.tier, s.level, s.frameOnly, s.gci, s.subLevels, s.subProfiles);
  w.u(1, s.gdr ? 1 : 0);
  w.u(1, s.rpr ? 1 : 0);
  if (s.rpr) w.u(1, s.resChange ? 1 : 0);
  w.ue(s.width);
  w.ue(s.height);
  w.u(1, s.confWin ? 1 : 0);
  if (s.confWin) {
    w.ue(s.confL);
    w.ue(s.confR);
    w.ue(s.confT);
    w.ue(s.confB);
  }
  const int ctb = 1 << (s.ctuMinus5 + 5);
  const int wCtbs = int((s.width + uint32_t(ctb) - 1) / uint32_t(ctb));
  const int hCtbs = int((s.height + uint32_t(ctb) - 1) / uint32_t(ctb));
  w.u(1, s.subpicInfo ? 1 : 0);
  if (s.subpicInfo) {
    w.ue(uint32_t(s.numSubpicsMinus1));
    if (s.numSubpicsMinus1 > 0) {
      w.u(1, s.independent ? 1 : 0);
      w.u(1, s.sameSize ? 1 : 0);
    }
    for (int i = 0; s.numSubpicsMinus1 > 0 && i <= s.numSubpicsMinus1; ++i) {
      if (!s.sameSize || i == 0) {
        const std::array<int, 4>& r = s.subpicRects[size_t(i)];
        if (i > 0 && int(s.width) > ctb) w.u(ceilLog2(wCtbs), uint64_t(r[0]));
        if (i > 0 && int(s.height) > ctb) w.u(ceilLog2(hCtbs), uint64_t(r[1]));
        if (i < s.numSubpicsMinus1 && int(s.width) > ctb) w.u(ceilLog2(wCtbs), uint64_t(r[2] - 1));
        if (i < s.numSubpicsMinus1 && int(s.height) > ctb) w.u(ceilLog2(hCtbs), uint64_t(r[3] - 1));
      }
      if (!s.independent) {
        w.u(1, 1);  // sps_subpic_treated_as_pic_flag
        w.u(1, 0);  // sps_loop_filter_across_subpic_enabled_flag
      }
    }
    w.ue(uint32_t(s.subpicIdLenMinus1));
    w.u(1, s.idExplicit ? 1 : 0);
    if (s.idExplicit) {
      w.u(1, s.idPresent ? 1 : 0);
      if (s.idPresent)
        for (int id : s.subpicIds) w.u(s.subpicIdLenMinus1 + 1, uint64_t(id));
    }
  }
  w.ue(uint32_t(s.bitDepthMinus8));
  w.u(1, s.wpp ? 1 : 0);
  w.u(1, s.entryPoints ? 1 : 0);
  w.u(4, uint64_t(s.pocLsbMinus4));
  w.u(1, s.pocMsb ? 1 : 0);
  if (s.pocMsb) w.ue(uint32_t(s.pocMsbLenMinus1));
  w.u(2, s.extraPh.size() / 8);
  for (bool b : s.extraPh) w.u(1, b ? 1 : 0);
  w.u(2, s.extraSh.size() / 8);
  for (bool b : s.extraSh) w.u(1, b ? 1 : 0);
  if (s.ptl) {
    if (s.maxSubMinus1 > 0) w.u(1, s.sublayerDpb ? 1 : 0);
    for (int i = s.sublayerDpb ? 0 : s.maxSubMinus1; i <= s.maxSubMinus1; ++i) {
      w.ue(uint32_t(s.dpbMaxDecMinus1));
      w.ue(uint32_t(s.dpbReorder));
      w.ue(uint32_t(s.dpbLatency));
    }
  }
  w.ue(uint32_t(s.log2MinCbMinus2));
  w.u(1, s.partOverride ? 1 : 0);
  w.ue(uint32_t(s.qtIntra));
  w.ue(uint32_t(s.mttIntra));
  if (s.mttIntra != 0) {
    w.ue(uint32_t(s.btIntra));
    w.ue(uint32_t(s.ttIntra));
  }
  if (s.chroma != 0) w.u(1, s.dualTree ? 1 : 0);
  if (s.chroma != 0 && s.dualTree) {
    w.ue(uint32_t(s.qtIntraC));
    w.ue(uint32_t(s.mttIntraC));
    if (s.mttIntraC != 0) {
      w.ue(uint32_t(s.btIntraC));
      w.ue(uint32_t(s.ttIntraC));
    }
  }
  w.ue(uint32_t(s.qtInter));
  w.ue(uint32_t(s.mttInter));
  if (s.mttInter != 0) {
    w.ue(uint32_t(s.btInter));
    w.ue(uint32_t(s.ttInter));
  }
  if (ctb > 32) w.u(1, s.tb64 ? 1 : 0);
  w.u(1, s.ts ? 1 : 0);
  if (s.ts) {
    w.ue(uint32_t(s.tsMaxMinus2));
    w.u(1, s.bdpcm ? 1 : 0);
  }
  w.u(1, s.mts ? 1 : 0);
  if (s.mts) {
    w.u(1, s.mtsIntra ? 1 : 0);
    w.u(1, s.mtsInter ? 1 : 0);
  }
  w.u(1, s.lfnst ? 1 : 0);
  if (s.chroma != 0) {
    w.u(1, s.jcbcr ? 1 : 0);
    w.u(1, s.sameQpTable ? 1 : 0);
    int numTables = s.sameQpTable ? 1 : (s.jcbcr ? 3 : 2);
    for (int i = 0; i < numTables; ++i) {
      w.se(-9 + i);  // sps_qp_table_start_minus26
      w.ue(1);       // sps_num_points_in_qp_table_minus1
      for (int j = 0; j <= 1; ++j) {
        w.ue(uint32_t(10 + j));  // sps_delta_qp_in_val_minus1
        w.ue(uint32_t(1 + j));   // sps_delta_qp_diff_val
      }
    }
  }
  w.u(1, s.sao ? 1 : 0);
  w.u(1, s.alf ? 1 : 0);
  if (s.alf && s.chroma != 0) w.u(1, s.ccalf ? 1 : 0);
  w.u(1, s.lmcs ? 1 : 0);
  w.u(1, s.wp ? 1 : 0);
  w.u(1, s.wbp ? 1 : 0);
  w.u(1, s.lt ? 1 : 0);
  if (s.vpsId > 0) w.u(1, s.ilp ? 1 : 0);
  w.u(1, s.idrRpl ? 1 : 0);
  w.u(1, s.rpl1Same ? 1 : 0);
  for (int l = 0; l < (s.rpl1Same ? 1 : 2); ++l) {
    w.ue(uint32_t(s.rpls[l].size()));
    for (size_t j = 0; j < s.rpls[l].size(); ++j) writeRplStruct(w, s, int(j), int(s.rpls[l].size()), s.rpls[l][j], false);
  }
  w.u(1, s.wrap ? 1 : 0);
  w.u(1, s.tmvp ? 1 : 0);
  if (s.tmvp) w.u(1, s.sbtmvp ? 1 : 0);
  w.u(1, s.amvr ? 1 : 0);
  w.u(1, s.bdof ? 1 : 0);
  if (s.bdof) w.u(1, s.bdofPh ? 1 : 0);
  w.u(1, s.smvd ? 1 : 0);
  w.u(1, s.dmvr ? 1 : 0);
  if (s.dmvr) w.u(1, s.dmvrPh ? 1 : 0);
  w.u(1, s.mmvd ? 1 : 0);
  if (s.mmvd) w.u(1, s.mmvdFullpel ? 1 : 0);
  w.ue(uint32_t(s.sixMinusMerge));
  w.u(1, s.sbt ? 1 : 0);
  w.u(1, s.affine ? 1 : 0);
  if (s.affine) {
    w.ue(uint32_t(s.fiveMinusSubblock));
    w.u(1, s.sixParam ? 1 : 0);
    if (s.amvr) w.u(1, s.affineAmvr ? 1 : 0);
    w.u(1, s.prof ? 1 : 0);
    if (s.prof) w.u(1, s.profPh ? 1 : 0);
  }
  w.u(1, s.bcw ? 1 : 0);
  w.u(1, s.ciip ? 1 : 0);
  int maxMerge = 6 - s.sixMinusMerge;
  if (maxMerge >= 2) {
    w.u(1, s.gpm ? 1 : 0);
    if (s.gpm && maxMerge >= 3) w.ue(uint32_t(s.mergeMinusGpm));
  }
  w.ue(uint32_t(s.pmlMinus2));
  w.u(1, s.isp ? 1 : 0);
  w.u(1, s.mrl ? 1 : 0);
  w.u(1, s.mip ? 1 : 0);
  if (s.chroma != 0) w.u(1, s.cclm ? 1 : 0);
  if (s.chroma == 1) {
    w.u(1, s.chHor ? 1 : 0);
    w.u(1, s.chVer ? 1 : 0);
  }
  w.u(1, s.palette ? 1 : 0);
  if (s.chroma == 3 && !(ctb > 32 && s.tb64)) w.u(1, s.act ? 1 : 0);
  if (s.ts || s.palette) w.ue(uint32_t(s.minQpTs));
  w.u(1, s.ibc ? 1 : 0);
  if (s.ibc) w.ue(1);
  w.u(1, s.ladf ? 1 : 0);
  if (s.ladf) {
    w.u(2, 1);  // sps_num_ladf_intervals_minus2
    w.se(-3);
    for (int i = 0; i < 2; ++i) {
      w.se(i + 1);
      w.ue(uint32_t(100 * (i + 1)));
    }
  }
  w.u(1, s.scalingList ? 1 : 0);
  if (s.lfnst && s.scalingList) w.u(1, 1);
  if (s.act && s.scalingList) w.u(1, 0);
  w.u(1, s.depQuant ? 1 : 0);
  w.u(1, s.sdh ? 1 : 0);
  w.u(1, s.vb ? 1 : 0);
  if (s.vb) {
    w.u(1, 1);  // sps_virtual_boundaries_present_flag
    w.ue(1);    // sps_num_ver_virtual_boundaries
    w.ue(63);
    w.ue(2);    // sps_num_hor_virtual_boundaries
    w.ue(31);
    w.ue(95);
  }
  if (s.ptl) {
    w.u(1, s.timing ? 1 : 0);
    if (s.timing) {
      w.u(32, s.numUnitsInTick);
      w.u(32, s.timeScale);
      w.u(1, s.nalHrd ? 1 : 0);
      w.u(1, 0);  // general_vcl_hrd_params_present_flag
      if (s.nalHrd) {
        w.u(1, 1);  // general_same_pic_timing_in_all_ols_flag
        w.u(1, 0);  // general_du_hrd_params_present_flag
        w.u(4, 0);  // bit_rate_scale
        w.u(4, 0);  // cpb_size_scale
        w.ue(0);    // hrd_cpb_cnt_minus1
      }
      if (s.maxSubMinus1 > 0) w.u(1, 0);  // sps_sublayer_cpb_params_present_flag
      // ols_timing_hrd_parameters(maxSub, maxSub)
      w.u(1, s.fixedRate ? 1 : 0);
      if (!s.fixedRate) w.u(1, 0);
      if (s.fixedRate) w.ue(uint32_t(s.elemDurMinus1));
      else if (s.nalHrd) w.u(1, 0);  // low_delay_hrd_flag
      if (s.nalHrd) {
        w.ue(s.bitRateMinus1);
        w.ue(s.cpbSizeMinus1);
        w.u(1, s.cbr ? 1 : 0);
      }
    }
  }
  w.u(1, s.fieldSeq ? 1 : 0);
  w.u(1, s.vui ? 1 : 0);
  if (s.vui) {
    BitWriter v;
    v.u(1, 1);  // vui_progressive_source_flag
    v.u(1, 0);  // vui_interlaced_source_flag
    v.u(1, 0);
    v.u(1, 0);
    v.u(1, 1);  // vui_aspect_ratio_info_present_flag
    v.u(1, 0);
    v.u(8, 1);  // 1:1
    v.u(1, 0);  // overscan
    v.u(1, 1);  // colour description
    v.u(8, uint64_t(s.colourPrimaries));
    v.u(8, uint64_t(s.transfer));
    v.u(8, uint64_t(s.matrix));
    v.u(1, s.fullRange ? 1 : 0);
    v.u(1, 1);  // vui_chroma_loc_info_present_flag
    v.ue(2);    // vui_chroma_sample_loc_type_frame
    // vui_payload: payload_extension not used -> vui_payload_bit_equal_to_one + alignment
    v.u(1, 1);
    v.byteAlign(0);
    std::vector<uint8_t> vb = v.take();
    w.ue(uint32_t(vb.size() - 1));
    w.byteAlign(0);  // sps_vui_alignment_zero_bit
    for (uint8_t b : vb) w.u(8, b);
  }
  w.u(1, s.rangeExt ? 1 : 0);  // sps_extension_flag
  if (s.rangeExt) {
    w.u(1, 1);  // sps_range_extension_flag
    w.u(7, 0);
    w.u(1, 0);  // sps_extended_precision_flag
    if (s.ts) w.u(1, s.tsRiceInSh ? 1 : 0);
    w.u(1, 1);  // sps_rrc_rice_extension_flag
    w.u(1, 0);  // sps_persistent_rice_adaptation_enabled_flag
    w.u(1, s.reverseLast ? 1 : 0);
  }
  trailingBits(w);
  return w.take();
}

std::vector<uint8_t> writePps(const PpsCfg& p) {
  BitWriter w;
  w.u(6, uint64_t(p.ppsId));
  w.u(4, uint64_t(p.spsId));
  w.u(1, p.mixed ? 1 : 0);
  w.ue(p.width);
  w.ue(p.height);
  w.u(1, p.confWin ? 1 : 0);
  if (p.confWin) {
    w.ue(0);
    w.ue(8);
    w.ue(0);
    w.ue(4);
  }
  w.u(1, p.scalingWin ? 1 : 0);
  if (p.scalingWin) {
    w.se(0);
    w.se(-2);
    w.se(0);
    w.se(3);
  }
  w.u(1, p.outputFlag ? 1 : 0);
  w.u(1, p.noPartition ? 1 : 0);
  w.u(1, p.subpicMap ? 1 : 0);
  if (p.subpicMap) {
    if (!p.noPartition) w.ue(uint32_t(p.numSubpicsMinus1));
    w.ue(uint32_t(p.idLenMinus1));
    for (int id : p.subpicIds) w.u(p.idLenMinus1 + 1, uint64_t(id));
  }
  if (!p.noPartition) p.partition(w);
  w.u(1, p.cabacInit ? 1 : 0);
  w.ue(uint32_t(p.refIdxMinus1[0]));
  w.ue(uint32_t(p.refIdxMinus1[1]));
  w.u(1, p.rpl1Idx ? 1 : 0);
  w.u(1, p.wp ? 1 : 0);
  w.u(1, p.wbp ? 1 : 0);
  w.u(1, p.wrap ? 1 : 0);
  if (p.wrap) w.ue(10);
  w.se(p.initQpMinus26);
  w.u(1, p.cuQpDelta ? 1 : 0);
  w.u(1, p.chromaTool ? 1 : 0);
  if (p.chromaTool) {
    w.se(p.cbOff);
    w.se(p.crOff);
    w.u(1, p.jcbcrOffPresent ? 1 : 0);
    if (p.jcbcrOffPresent) w.se(-2);
    w.u(1, p.sliceChromaQp ? 1 : 0);
    w.u(1, p.cuChromaList ? 1 : 0);
    if (p.cuChromaList) {
      w.ue(1);
      for (int i = 0; i < 2; ++i) {
        w.se(i);
        w.se(-i);
        if (p.jcbcrOffPresent) w.se(1);
      }
    }
  }
  w.u(1, p.dbfCtrl ? 1 : 0);
  if (p.dbfCtrl) {
    w.u(1, p.dbfOverride ? 1 : 0);
    w.u(1, p.dbfDisabled ? 1 : 0);
    if (!p.noPartition && p.dbfOverride) w.u(1, p.dbfInPh ? 1 : 0);
    if (!p.dbfDisabled) {
      w.se(p.beta);
      w.se(p.tc);
      if (p.chromaTool) {
        w.se(p.beta);
        w.se(p.tc);
        w.se(p.beta);
        w.se(p.tc);
      }
    }
  }
  if (!p.noPartition) {
    w.u(1, p.rplInPh ? 1 : 0);
    w.u(1, p.saoInPh ? 1 : 0);
    w.u(1, p.alfInPh ? 1 : 0);
    if ((p.wp || p.wbp) && p.rplInPh) w.u(1, p.wpInPh ? 1 : 0);
    w.u(1, p.qpInPh ? 1 : 0);
  }
  w.u(1, p.phExt ? 1 : 0);
  w.u(1, p.shExt ? 1 : 0);
  w.u(1, 0);  // pps_extension_flag
  trailingBits(w);
  return w.take();
}

const Rpl& rplFor(const SpsCfg& s, const PicCfg& pic, int l) {
  return pic.rplIdx[l] >= 0 ? s.rpls[l][size_t(pic.rplIdx[l])] : pic.explicitRpl[l];
}

void writeRefPicLists(BitWriter& w, const SpsCfg& s, const PpsCfg& p, const PicCfg& pic) {
  for (int i = 0; i < 2; ++i) {
    int num = int(s.rpls[i].size());
    bool useSps = pic.rplIdx[i] >= 0;
    if (num > 0 && (i == 0 || p.rpl1Idx)) w.u(1, useSps ? 1 : 0);
    if (useSps) {
      if (num > 1 && (i == 0 || p.rpl1Idx)) w.u(ceilLog2(num), uint64_t(pic.rplIdx[i]));
    } else {
      writeRplStruct(w, s, num, num, pic.explicitRpl[i], true);
    }
    const Rpl& r = rplFor(s, pic, i);
    size_t k = 0;
    for (const auto& e : r) {
      if (!e.lt) continue;
      bool ltrpInHeader = !useSps;  // inline structure: inferred 1; SPS structures here are written with 0
      if (ltrpInHeader) w.u(s.pocLsbMinus4 + 4, uint64_t(k < pic.ltLsbInHeader[i].size() ? pic.ltLsbInHeader[i][k] : 0));
      w.u(1, 0);  // delta_poc_msb_cycle_present_flag
      ++k;
    }
  }
}

void writePhStructure(BitWriter& w, const SpsCfg& s, const PpsCfg& p, const PicCfg& pic) {
  w.u(1, pic.gdrOrIrap ? 1 : 0);
  w.u(1, pic.nonRef ? 1 : 0);
  if (pic.gdrOrIrap) w.u(1, pic.gdr ? 1 : 0);
  w.u(1, pic.inter ? 1 : 0);
  if (pic.inter) w.u(1, pic.intra ? 1 : 0);
  w.ue(uint32_t(pic.ppsId));
  w.u(s.pocLsbMinus4 + 4, uint64_t(pic.pocLsb));
  if (pic.gdr) w.ue(uint32_t(pic.recovery));
  for (size_t i = 0; i < s.extraPh.size(); ++i)
    if (s.extraPh[i]) w.u(1, i & 1);
  if (s.pocMsb) {
    w.u(1, pic.pocMsbCycle >= 0 ? 1 : 0);
    if (pic.pocMsbCycle >= 0) w.u(s.pocMsbLenMinus1 + 1, uint64_t(pic.pocMsbCycle));
  }
  if (s.alf && p.alfInPh) {
    w.u(1, pic.alf ? 1 : 0);
    if (pic.alf) {
      w.u(3, 2);  // ph_num_alf_aps_ids_luma
      w.u(3, 0);
      w.u(3, 1);
      w.u(1, 1);  // cb
      w.u(1, 0);  // cr
      w.u(3, 2);  // ph_alf_aps_id_chroma
      if (s.ccalf) {
        w.u(1, 1);
        w.u(3, 3);
        w.u(1, 0);
      }
    }
  }
  if (s.lmcs) {
    w.u(1, pic.lmcs ? 1 : 0);
    if (pic.lmcs) {
      w.u(2, 1);  // ph_lmcs_aps_id
      w.u(1, 1);  // ph_chroma_residual_scale_flag
    }
  }
  if (s.scalingList) {
    w.u(1, 1);
    w.u(3, 4);
  }
  if (p.outputFlag && !pic.nonRef) w.u(1, 1);
  if (p.rplInPh) writeRefPicLists(w, s, p, pic);
  if (s.partOverride) w.u(1, 0);  // ph_partition_constraints_override_flag
  if (pic.intra || !pic.inter) {
    if (p.cuQpDelta) w.ue(2);  // ph_cu_qp_delta_subdiv_intra_slice
    if (p.cuChromaList) w.ue(0);
  }
  if (pic.inter) {
    if (p.cuQpDelta) w.ue(4);  // ph_cu_qp_delta_subdiv_inter_slice
    if (p.cuChromaList) w.ue(0);
    if (s.tmvp) {
      w.u(1, pic.tmvp ? 1 : 0);
      if (pic.tmvp && p.rplInPh) {
        const Rpl& l0 = rplFor(s, pic, 0);
        const Rpl& l1 = rplFor(s, pic, 1);
        if (!l1.empty()) w.u(1, pic.colFromL0 ? 1 : 0);
        bool fromL0 = l1.empty() ? true : pic.colFromL0;
        if ((fromL0 && l0.size() > 1) || (!fromL0 && l1.size() > 1)) w.ue(0);
      }
    }
    if (s.mmvd && s.mmvdFullpel) w.u(1, 0);
    bool presence = !p.rplInPh || !rplFor(s, pic, 1).empty();
    if (presence) {
      w.u(1, 0);  // ph_mvd_l1_zero_flag
      if (s.bdof && s.bdofPh) w.u(1, 0);
      if (s.dmvr && s.dmvrPh) w.u(1, 1);  // ph_dmvr_disabled_flag
    }
    if (s.affine && s.prof && s.profPh) w.u(1, 0);
    if ((p.wp || p.wbp) && p.wpInPh) {
      w.ue(3);  // luma_log2_weight_denom
      w.se(0);  // delta_chroma_log2_weight_denom
      w.ue(1);  // num_l0_weights
      w.u(1, 1);  // luma_weight_l0_flag[0]
      w.u(1, 0);  // chroma_weight_l0_flag[0]
      w.se(5);
      w.se(-3);
      if (p.wbp && !rplFor(s, pic, 1).empty()) w.ue(0);  // num_l1_weights
    }
  }
  if (p.qpInPh) w.se(pic.phQpDelta);
  if (s.jcbcr) w.u(1, 0);
  if (s.sao && p.saoInPh) {
    w.u(1, 1);
    w.u(1, 0);
  }
  if (p.dbfInPh) w.u(1, 0);  // ph_deblocking_params_present_flag
  if (p.phExt) {
    w.ue(2);
    w.u(8, 0xAB);
    w.u(8, 0xCD);
  }
}

std::vector<uint8_t> writePhNal(const SpsCfg& s, const PpsCfg& p, const PicCfg& pic) {
  BitWriter w;
  writePhStructure(w, s, p, pic);
  trailingBits(w);
  return w.take();
}

// Slice NAL payload (header + byte_alignment + dummy slice data). `numSlicesInSubpic` / `numTiles` are what the
// spec derives for the stream under test.
std::vector<uint8_t> writeSlice(const SpsCfg& s, const PpsCfg& p, const PicCfg& pic, const SliceCfg& sl,
                                int numSlicesInSubpic, int numTiles, bool rectSlices) {
  BitWriter w;
  w.u(1, pic.phInSh ? 1 : 0);
  if (pic.phInSh) writePhStructure(w, s, p, pic);
  if (s.subpicInfo) w.u(s.subpicIdLenMinus1 + 1, uint64_t(sl.subpicId));
  if ((rectSlices && numSlicesInSubpic > 1) || (!rectSlices && numTiles > 1))
    w.u(ceilLog2(rectSlices ? numSlicesInSubpic : numTiles), uint64_t(sl.address));
  for (size_t i = 0; i < s.extraSh.size(); ++i)
    if (s.extraSh[i]) w.u(1, 1);
  if (!rectSlices && numTiles - sl.address > 1) w.ue(uint32_t(sl.numTilesMinus1));
  if (pic.inter) w.ue(uint32_t(sl.type));
  const int t = pic.nalType;
  if (t == kVvcNalIdrWRadl || t == kVvcNalIdrNLp || t == kVvcNalCra || t == kVvcNalGdr) w.u(1, 0);
  if (s.alf && !p.alfInPh) {
    w.u(1, sl.alf ? 1 : 0);
    if (sl.alf) {
      w.u(3, 1);
      w.u(3, 5);
      w.u(1, sl.alfCb ? 1 : 0);
      w.u(1, sl.alfCr ? 1 : 0);
      if (sl.alfCb || sl.alfCr) w.u(3, 6);
      if (s.ccalf) {
        w.u(1, sl.ccCb ? 1 : 0);
        if (sl.ccCb) w.u(3, 7);
        w.u(1, sl.ccCr ? 1 : 0);
        if (sl.ccCr) w.u(3, 0);
      }
    }
  }
  bool phLmcs = s.lmcs && pic.lmcs;
  if (phLmcs && !pic.phInSh) w.u(1, sl.lmcs ? 1 : 0);
  if (s.scalingList && !pic.phInSh) w.u(1, 1);
  const bool idr = t == kVvcNalIdrWRadl || t == kVvcNalIdrNLp;
  if (!p.rplInPh && (!idr || s.idrRpl)) writeRefPicLists(w, s, p, pic);
  size_t e0 = 0, e1 = 0;
  if (p.rplInPh || !idr || s.idrRpl) {
    e0 = rplFor(s, pic, 0).size();
    e1 = rplFor(s, pic, 1).size();
  }
  const bool isB = sl.type == 0, isP = sl.type == 1, isI = sl.type == 2;
  int active[2] = {0, 0};
  bool overrideFlag = true;
  if ((!isI && e0 > 1) || (isB && e1 > 1)) {
    w.u(1, sl.overrideRefIdx ? 1 : 0);
    overrideFlag = sl.overrideRefIdx;
    if (sl.overrideRefIdx)
      for (int i = 0; i < (isB ? 2 : 1); ++i)
        if ((i == 0 ? e0 : e1) > 1) w.ue(uint32_t(sl.refIdxMinus1[i]));
  }
  for (int i = 0; i < 2; ++i) {
    size_t e = i == 0 ? e0 : e1;
    if (isB || (isP && i == 0)) {
      if (overrideFlag) active[i] = (e > 1 ? sl.refIdxMinus1[i] : 0) + 1;
      else active[i] = int(std::min<size_t>(e, size_t(p.refIdxMinus1[i] + 1)));
    }
  }
  if (!isI) {
    if (p.cabacInit) w.u(1, 0);
    if (s.tmvp && pic.tmvp && !p.rplInPh) {
      if (isB) w.u(1, sl.colFromL0 ? 1 : 0);
      bool fromL0 = isB ? sl.colFromL0 : true;
      if ((fromL0 && active[0] > 1) || (!fromL0 && active[1] > 1)) w.ue(uint32_t(sl.colRefIdx));
    }
    if (!p.wpInPh && ((p.wp && isP) || (p.wbp && isB))) {
      w.ue(2);  // luma_log2_weight_denom
      w.se(1);  // delta_chroma_log2_weight_denom
      for (int i = 0; i < active[0]; ++i) w.u(1, i < int(sl.pwtL0.size()) ? 1 : 0);
      for (int i = 0; i < active[0]; ++i) w.u(1, 0);  // chroma_weight_l0_flag
      for (int i = 0; i < active[0] && i < int(sl.pwtL0.size()); ++i) {
        w.se(sl.pwtL0[size_t(i)][0]);
        w.se(sl.pwtL0[size_t(i)][1]);
      }
      if (isB) {
        for (int i = 0; i < active[1]; ++i) w.u(1, 0);
        for (int i = 0; i < active[1]; ++i) w.u(1, 0);
      }
    }
  }
  if (!p.qpInPh) w.se(sl.qpDelta);
  if (p.sliceChromaQp) {
    w.se(sl.cbQp);
    w.se(sl.crQp);
    if (s.jcbcr) w.se(sl.jcQp);
  }
  if (p.cuChromaList) w.u(1, 0);
  if (s.sao && !p.saoInPh) {
    w.u(1, sl.saoLuma ? 1 : 0);
    w.u(1, sl.saoChroma ? 1 : 0);
  }
  if (p.dbfOverride && !p.dbfInPh) w.u(1, sl.dbfParams ? 1 : 0);
  if (sl.dbfParams) {
    if (!p.dbfDisabled) w.u(1, sl.dbfDisabled ? 1 : 0);
    if (!sl.dbfDisabled) {
      w.se(2);
      w.se(-2);
      if (p.chromaTool) {
        w.se(0);
        w.se(0);
        w.se(1);
        w.se(1);
      }
    }
  }
  if (s.depQuant) w.u(1, sl.depQuant ? 1 : 0);
  if (s.sdh && !(s.depQuant && sl.depQuant)) w.u(1, 1);
  bool sdhUsed = s.sdh && !(s.depQuant && sl.depQuant);
  bool tsDisabled = false;
  if (s.ts && !(s.depQuant && sl.depQuant) && !sdhUsed) w.u(1, 0);
  if (!tsDisabled && s.tsRiceInSh) w.u(3, 5);
  if (s.reverseLast) w.u(1, 1);
  if (p.shExt) {
    w.ue(1);
    w.u(8, 0x5A);
  }
  if (sl.numEntryPoints > 0) {
    w.ue(uint32_t(sl.offsetLenMinus1));
    for (int i = 0; i < sl.numEntryPoints; ++i) w.u(sl.offsetLenMinus1 + 1, 0);  // each substream 1 byte
  }
  w.u(1, 1);  // byte_alignment()
  w.byteAlign(0);
  std::vector<uint8_t> out = w.take();
  // dummy slice data: one byte per substream + a non-zero tail
  for (int i = 0; i <= sl.numEntryPoints; ++i) out.push_back(uint8_t(0x40 + (i & 0x3f)));
  out.push_back(0x81);
  return out;
}

// Emits a complete picture (optional AUD/PH NAL + slices).
void addPicture(Stream& st, const SpsCfg& s, const PpsCfg& p, const PicCfg& pic, int numSlicesInSubpic, int numTiles,
                bool rectSlices = true, bool aud = false) {
  if (aud) {
    BitWriter a;
    a.u(1, pic.gdrOrIrap ? 1 : 0);
    a.u(3, pic.inter ? 2 : 0);
    trailingBits(a);
    st.add(kVvcNalAud, a.take(), pic.tid);
  }
  if (!pic.phInSh) st.add(kVvcNalPh, writePhNal(s, p, pic), pic.tid);
  for (const auto& sl : pic.slices) st.add(pic.nalType, writeSlice(s, p, pic, sl, numSlicesInSubpic, numTiles, rectSlices), pic.tid);
}

// SEI message helper
void seiMessage(BitWriter& w, int type, const std::vector<uint8_t>& payload) {
  int t = type;
  while (t >= 255) {
    w.u(8, 255);
    t -= 255;
  }
  w.u(8, uint64_t(t));
  size_t n = payload.size();
  while (n >= 255) {
    w.u(8, 255);
    n -= 255;
  }
  w.u(8, n);
  for (uint8_t b : payload) w.u(8, b);
}

// Development cross-check hook: when MATS_VVC_DUMP_DIR is set, the synthetic streams are written there so they can
// be inspected with an independent H.266 implementation, e.g.
//   ffmpeg -f vvc -i ra.266 -c copy -bsf:v trace_headers -f null -   (FFmpeg >= 7 with CBS H.266)
void writeDumpIfRequested(const char* name, const std::vector<uint8_t>& es) {
  const char* dir = std::getenv("MATS_VVC_DUMP_DIR");
  if (!dir || !*dir) return;
  std::ofstream f(std::string(dir) + "/" + name, std::ios::binary);
  f.write(reinterpret_cast<const char*>(es.data()), std::streamsize(es.size()));
}

std::vector<VvcPicture> parseStream(const std::vector<uint8_t>& es, VvcParser* parser, size_t chunk = 0) {
  std::vector<VvcPicture> pics;
  AnnexBSplitter splitter;
  auto onNal = [&](const AnnexBSplitter::Output& o) {
    NalUnit nal;
    parseNalUnit(NalCodec::VVC, o.data.data(), o.data.size(), &nal);
    nal.streamOffset = o.offset;
    nal.startCodeLen = o.startCodeLen;
    parser->feedNal(nal);
    VvcPicture p;
    while (parser->popPicture(&p)) pics.push_back(std::move(p));
  };
  if (chunk == 0) chunk = es.size();
  for (size_t pos = 0; pos < es.size(); pos += chunk) splitter.feed(es.data() + pos, std::min(chunk, es.size() - pos), onNal);
  splitter.flush(onNal);
  parser->flush();
  VvcPicture p;
  while (parser->popPicture(&p)) pics.push_back(std::move(p));
  return pics;
}

// ================================================================== reference configurations

// "Random access" style: 1920x1080 (coded 1088), CTU 128, 10 bit, 2 tile columns (8 + 7 CTBs) x 1 row,
// 2 rectangular slices (one per tile), WPP + entry points, PH in a PH NAL unit, RPLs in the SPS.
SpsCfg raSps() {
  SpsCfg s;
  s.wpp = true;
  s.gci = true;
  s.subProfiles = {0x12345678u};
  // list 0 / list 1 candidates (signalled DeltaPocValSt, cumulative per entry)
  s.rpls[0] = {Rpl{RplEntry{-4}}, Rpl{RplEntry{-2}, RplEntry{-2}}, Rpl{RplEntry{-1}, RplEntry{-2}}, Rpl{RplEntry{-8}}};
  s.rpls[1] = {Rpl{RplEntry{4}}, Rpl{RplEntry{2}, RplEntry{4}}, Rpl{RplEntry{1}, RplEntry{2}}, Rpl{}};
  return s;
}

void raPartition(BitWriter& w) {
  w.u(2, 2);  // pps_log2_ctu_size_minus5 (128)
  w.ue(0);    // pps_num_exp_tile_columns_minus1
  w.ue(0);    // pps_num_exp_tile_rows_minus1
  w.ue(7);    // pps_tile_column_width_minus1[0] -> 8, remaining 7 < 8 -> second column of 7
  w.ue(8);    // pps_tile_row_height_minus1[0] -> 9 rows (whole picture)
  w.u(1, 1);  // pps_loop_filter_across_tiles_enabled_flag
  w.u(1, 1);  // pps_rect_slice_flag
  w.u(1, 0);  // pps_single_slice_per_subpic_flag
  w.ue(1);    // pps_num_slices_in_pic_minus1
  // slice 0: tile 0, tileX 0 != NumTileColumns-1 -> width signalled; tileY == NumTileRows-1 -> height inferred 0
  w.ue(0);    // pps_slice_width_in_tiles_minus1[0]
  w.ue(0);    // pps_num_exp_slices_in_tile[0] (RowHeight 9 > 1)
  w.u(1, 1);  // pps_loop_filter_across_slices_enabled_flag
}

PpsCfg raPps() {
  PpsCfg p;
  p.noPartition = false;
  p.partition = raPartition;
  return p;
}

// one picture of the RA stream: two slices with 8 entry points each (9 CTU rows per slice, WPP)
PicCfg raPic(int nalType, int poc, int sliceType, int rpl0, int rpl1, int tid, bool nonRef = false) {
  PicCfg pic;
  pic.nalType = nalType;
  pic.tid = tid;
  pic.pocLsb = poc & 0xff;
  pic.gdrOrIrap = nalType >= kVvcNalIdrWRadl && nalType <= kVvcNalGdr;
  pic.inter = sliceType != 2;
  pic.nonRef = nonRef;
  pic.rplIdx[0] = rpl0;
  pic.rplIdx[1] = rpl1;
  for (int i = 0; i < 2; ++i) {
    SliceCfg sl;
    sl.type = sliceType;
    sl.address = i;
    sl.qpDelta = sliceType == 2 ? -3 : (sliceType == 1 ? 1 : 3 + i);
    sl.numEntryPoints = 8;
    sl.colFromL0 = false;
    pic.slices.push_back(sl);
  }
  return pic;
}

std::vector<uint8_t> buildRaStream() {
  SpsCfg s = raSps();
  PpsCfg p = raPps();
  Stream st;
  st.add(kVvcNalSps, writeSps(s));
  st.add(kVvcNalPps, writePps(p));
  // decode order: IDR0 P8 B4 B2 b1 b3 B6 b5 b7 CRA16 RASL12 TRAIL24
  struct P {
    int nal, poc, type, r0, r1, tid;
    bool nonRef;
  };
  const P seq[] = {
      {kVvcNalIdrNLp, 0, 2, 0, 0, 0, false},   {kVvcNalTrail, 8, 1, 3, 3, 0, false},
      {kVvcNalTrail, 4, 0, 0, 0, 1, false},    {kVvcNalTrail, 2, 0, 1, 1, 2, false},
      {kVvcNalTrail, 1, 0, 2, 2, 3, true},     {kVvcNalTrail, 3, 0, 2, 2, 3, true},
      {kVvcNalTrail, 6, 0, 1, 1, 2, false},    {kVvcNalTrail, 5, 0, 2, 2, 3, true},
      {kVvcNalTrail, 7, 0, 2, 2, 3, true},     {kVvcNalCra, 16, 2, 0, 0, 0, false},
      {kVvcNalRasl, 12, 0, 0, 0, 1, false},    {kVvcNalTrail, 24, 1, 3, 3, 0, false},
  };
  for (const P& e : seq) {
    PicCfg pic = raPic(e.nal, e.poc, e.type, e.r0, e.r1, e.tid, e.nonRef);
    addPicture(st, s, p, pic, 2, 2);
  }
  return st.es;
}

std::vector<uint8_t> buildPhInShStream() {
  // log2_max_pic_order_cnt_lsb = 4: lsb wraps every 16 pictures; 40 pictures IDR + P, one slice each, PH in SH
  SpsCfg s;
  s.pocLsbMinus4 = 0;
  s.width = 416;
  s.height = 240;
  s.confWin = false;
  s.ctuMinus5 = 1;  // 64
  s.rpls[0] = {Rpl{RplEntry{-1}}};
  s.rpls[1] = {Rpl{}};
  s.timing = false;
  s.vui = false;
  PpsCfg p;
  p.width = 416;
  p.height = 240;
  Stream st;
  st.add(kVvcNalSps, writeSps(s));
  st.add(kVvcNalPps, writePps(p));
  for (int poc = 0; poc < 40; ++poc) {
    PicCfg pic;
    pic.phInSh = true;
    pic.nalType = poc == 0 ? kVvcNalIdrWRadl : kVvcNalTrail;
    pic.gdrOrIrap = poc == 0;
    pic.inter = poc != 0;
    pic.pocLsb = poc & 15;
    pic.tid = (poc % 2 == 1) ? 1 : 0;
    pic.nonRef = poc % 2 == 1;
    SliceCfg sl;
    sl.type = poc == 0 ? 2 : 1;
    sl.qpDelta = poc % 5;
    pic.slices.push_back(sl);
    addPicture(st, s, p, pic, 1, 1, true, poc % 10 == 0);
  }
  return st.es;
}

std::vector<uint8_t> buildCraGdrStream() {
  SpsCfg s;
  s.gdr = true;
  s.pocMsb = true;
  s.pocMsbLenMinus1 = 3;
  s.rpls[0] = {Rpl{RplEntry{-4}}};
  s.rpls[1] = {Rpl{RplEntry{4}}};
  PpsCfg p;
  Stream st;
  st.add(kVvcNalSps, writeSps(s));
  st.add(kVvcNalPps, writePps(p));
  auto pic = [&](int nal, int poc, int type, int msbCycle = -1) {
    PicCfg c;
    c.phInSh = true;
    c.nalType = nal;
    c.gdrOrIrap = nal >= kVvcNalIdrWRadl && nal <= kVvcNalGdr;
    c.gdr = nal == kVvcNalGdr;
    c.recovery = 3;
    c.inter = type != 2 || c.gdr;
    c.pocLsb = poc & 0xff;
    c.pocMsbCycle = msbCycle;
    SliceCfg sl;
    sl.type = type;
    c.slices.push_back(sl);
    addPicture(st, s, p, c, 1, 1, true, true);
  };
  pic(kVvcNalCra, 260, 2);           // first picture: CLVS start -> msb 0, POC = lsb = 4
  pic(kVvcNalRasl, 256, 0);          // lsb 0, prevTid0 lsb 4 -> POC 0
  pic(kVvcNalRadl, 258, 0);          // POC 2
  pic(kVvcNalTrail, 264, 1);         // POC 8
  st.add(kVvcNalEos, {});
  pic(kVvcNalCra, 300, 2);           // after EOS: CLVS start again, POC = lsb 44
  pic(kVvcNalGdr, 50, 1, 2);         // ph_poc_msb_cycle_val 2 -> POC 2*256 + 50 = 562
  pic(kVvcNalTrail, 51, 1);          // POC 563 (from prevTid0 562)
  return st.es;
}

std::vector<uint8_t> buildRasterStream() {
  // 1920x1088 CTU 128: tiles 2x2 (cols 8+7, rows 5+4). Raster scan slices: tiles {0,1} and {2,3}. No WPP:
  // entry points = tiles in slice - 1.
  SpsCfg s;
  s.rpls[0] = {Rpl{RplEntry{-1}}};
  s.rpls[1] = {Rpl{}};
  PpsCfg p;
  p.noPartition = false;
  p.partition = [](BitWriter& w) {
    w.u(2, 2);
    w.ue(0);
    w.ue(0);
    w.ue(7);
    w.ue(4);
    w.u(1, 0);  // loop filter across tiles
    w.u(1, 0);  // pps_rect_slice_flag = 0 -> raster scan
    w.u(1, 1);  // loop filter across slices
  };
  Stream st;
  st.add(kVvcNalSps, writeSps(s));
  st.add(kVvcNalPps, writePps(p));
  for (int k = 0; k < 3; ++k) {
    PicCfg pic;
    pic.nalType = k == 0 ? kVvcNalIdrNLp : kVvcNalTrail;
    pic.gdrOrIrap = k == 0;
    pic.inter = k != 0;
    pic.pocLsb = k;
    for (int a = 0; a < 2; ++a) {
      SliceCfg sl;
      sl.type = k == 0 ? 2 : 1;
      sl.address = 2 * a;
      sl.numTilesMinus1 = 1;
      sl.numEntryPoints = 1;
      pic.slices.push_back(sl);
    }
    addPicture(st, s, p, pic, 1, 4, false);
  }
  return st.es;
}

std::vector<uint8_t> buildSubpicStream() {
  // two subpictures (left 8 CTB columns / right 7) = two tile columns; ids 5 and 9 (PPS mapping)
  SpsCfg s;
  s.subpicInfo = true;
  s.numSubpicsMinus1 = 1;
  s.subpicRects = {{0, 0, 8, 9}, {8, 0, 7, 9}};
  s.subpicIdLenMinus1 = 3;
  s.idExplicit = true;
  s.idPresent = false;  // mapping in the PPS
  s.wpp = true;
  s.rpls[0] = {Rpl{RplEntry{-1}}};
  s.rpls[1] = {Rpl{}};
  PpsCfg p;
  p.noPartition = false;
  p.subpicMap = true;
  p.numSubpicsMinus1 = 1;
  p.idLenMinus1 = 3;
  p.subpicIds = {5, 9};
  p.partition = [](BitWriter& w) {
    w.u(2, 2);
    w.ue(0);
    w.ue(0);
    w.ue(7);
    w.ue(8);
    w.u(1, 0);
    w.u(1, 1);  // rect
    w.u(1, 1);  // pps_single_slice_per_subpic_flag
    w.u(1, 0);  // loop filter across slices
  };
  Stream st;
  st.add(kVvcNalSps, writeSps(s));
  st.add(kVvcNalPps, writePps(p));
  PicCfg pic;
  pic.nalType = kVvcNalIdrNLp;
  pic.gdrOrIrap = true;
  pic.inter = false;
  for (int id : {5, 9}) {
    SliceCfg sl;
    sl.subpicId = id;
    sl.numEntryPoints = 8;  // WPP: 9 CTU rows
    pic.slices.push_back(sl);
  }
  addPicture(st, s, p, pic, 1, 2);
  return st.es;
}

std::vector<uint8_t> buildRplInPhStream() {
  // PPS: rpl/sao/alf/wp/qp info in PH, weighted prediction (wp table in the PH), explicit RPL in the PH with a
  // long-term entry, PH extension + slice header extension bytes.
  SpsCfg s;
  s.lt = true;
  s.wp = true;
  s.rpls[0] = {Rpl{RplEntry{-1}}, Rpl{RplEntry{-2}}};
  s.rpls[1] = {Rpl{}};
  PpsCfg p;
  p.noPartition = false;
  p.partition = [](BitWriter& w) {
    w.u(2, 2);
    w.ue(0);
    w.ue(0);
    w.ue(14);
    w.ue(8);
    w.u(1, 1);  // rect (single tile: flags not present... see below)
  };
  // single tile: pps_loop_filter_across_tiles / pps_rect_slice_flag are not present; rect inferred 1
  p.partition = [](BitWriter& w) {
    w.u(2, 2);
    w.ue(0);
    w.ue(0);
    w.ue(14);
    w.ue(8);
    w.u(1, 0);  // pps_single_slice_per_subpic_flag
    w.ue(0);    // pps_num_slices_in_pic_minus1
    // pps_num_slices_in_pic_minus1 == 0 and !single_slice_per_subpic -> no loop filter across slices flag
  };
  p.wp = true;
  p.rplInPh = true;
  p.saoInPh = true;
  p.alfInPh = true;
  p.wpInPh = true;
  p.qpInPh = true;
  p.dbfInPh = true;
  p.phExt = true;
  p.shExt = true;
  Stream st;
  st.add(kVvcNalSps, writeSps(s));
  st.add(kVvcNalPps, writePps(p));
  PicCfg idr;
  idr.nalType = kVvcNalIdrNLp;
  idr.gdrOrIrap = true;
  idr.inter = false;
  idr.phQpDelta = -4;
  idr.slices.push_back(SliceCfg());
  addPicture(st, s, p, idr, 1, 1);
  PicCfg pp;
  pp.nalType = kVvcNalTrail;
  pp.pocLsb = 1;
  pp.rplIdx[0] = -1;
  pp.explicitRpl[0] = {RplEntry{-1}, RplEntry{0, true, 0}};
  pp.ltLsbInHeader[0] = {0};
  pp.rplIdx[1] = -1;
  pp.phQpDelta = 2;
  SliceCfg sl;
  sl.type = 1;
  pp.slices.push_back(sl);
  addPicture(st, s, p, pp, 1, 1);
  return st.es;
}

std::vector<uint8_t> buildWpStream() {
  SpsCfg s;
  s.wp = true;
  s.rpls[0] = {Rpl{RplEntry{-1}, RplEntry{-1}}};
  s.rpls[1] = {Rpl{}};
  PpsCfg p;
  p.wp = true;
  Stream st;
  st.add(kVvcNalSps, writeSps(s));
  st.add(kVvcNalPps, writePps(p));
  PicCfg idr;
  idr.nalType = kVvcNalIdrNLp;
  idr.gdrOrIrap = true;
  idr.inter = false;
  idr.phInSh = true;
  idr.slices.push_back(SliceCfg());
  addPicture(st, s, p, idr, 1, 1);
  PicCfg pp;
  pp.phInSh = true;
  pp.pocLsb = 2;
  SliceCfg sl;
  sl.type = 1;
  sl.overrideRefIdx = true;
  sl.refIdxMinus1[0] = 1;
  sl.pwtL0 = {{7, -2}, {-1, 4}};
  pp.slices.push_back(sl);
  addPicture(st, s, p, pp, 1, 1);
  return st.es;
}

}  // namespace

// ================================================================== names / helpers

TEST(VvcNames, ProfileLevelTier) {
  EXPECT_EQ(vvcProfileName(1), "Main 10");
  EXPECT_EQ(vvcProfileName(65), "Main 10 Still Picture");
  EXPECT_EQ(vvcProfileName(33), "Main 10 4:4:4");
  EXPECT_EQ(vvcProfileName(17), "Multilayer Main 10");
  EXPECT_EQ(vvcProfileName(2), "Main 12");
  EXPECT_EQ(vvcLevelString(16), "1.0");
  EXPECT_EQ(vvcLevelString(51), "3.1");
  EXPECT_EQ(vvcLevelString(83), "5.1");
  EXPECT_EQ(vvcLevelString(86), "5.2");
  EXPECT_EQ(vvcLevelString(102), "6.2");
  EXPECT_EQ(vvcLevelString(255), "15.5");
  EXPECT_STREQ(vvcTierName(true), "High");
  EXPECT_STREQ(vvcSliceTypeName(0), "B");
  EXPECT_STREQ(vvcSliceTypeName(2), "I");
  EXPECT_STREQ(vvcApsTypeName(1), "LMCS");
  EXPECT_STREQ(vvcSeiPayloadTypeName(132, false), "decoded_picture_hash");
  EXPECT_STREQ(vvcSeiPayloadTypeName(137, true), "mastering_display_colour_volume");
  EXPECT_EQ(vvcCeilLog2(1), 0);
  EXPECT_EQ(vvcCeilLog2(2), 1);
  EXPECT_EQ(vvcCeilLog2(5), 3);
  EXPECT_STREQ(nalTypeName(NalCodec::VVC, kVvcNalPh), "PH_NUT");
}

// ================================================================== SPS

TEST(VvcSps, RandomAccessSpsAllFields) {
  SpsCfg c = raSps();
  std::vector<uint8_t> rbsp = writeSps(c);
  VvcSps s;
  ASSERT_TRUE(parseVvcSps(rbsp.data(), rbsp.size(), &s));
  EXPECT_TRUE(s.valid);
  EXPECT_TRUE(s.trailingBitsOk);
  EXPECT_EQ(s.ptl.generalProfileIdc, 1);
  EXPECT_EQ(s.ptl.generalLevelIdc, 83);
  EXPECT_EQ(s.ptl.levelString(), "5.1");
  EXPECT_TRUE(s.ptl.frameOnlyConstraint);
  ASSERT_EQ(s.ptl.subProfiles.size(), 1u);
  EXPECT_EQ(s.ptl.subProfiles[0], 0x12345678u);
  // GCI
  const VvcGeneralConstraintsInfo& g = s.ptl.gci;
  EXPECT_TRUE(g.present);
  EXPECT_TRUE(g.allLayersIndependentConstraint);
  EXPECT_EQ(g.sixteenMinusMaxBitDepthIdc, 6);
  EXPECT_EQ(g.threeMinusMaxChromaFormatIdc, 2);
  EXPECT_TRUE(g.noMixedNaluTypesInPic);
  EXPECT_TRUE(g.noStsa);
  EXPECT_TRUE(g.noGdr);
  EXPECT_FALSE(g.noCra);
  EXPECT_TRUE(g.noSubpicInfo);
  EXPECT_TRUE(g.noPalette);
  EXPECT_TRUE(g.noIbc);
  EXPECT_TRUE(g.noResChangeInClvs);
  EXPECT_TRUE(g.noRefWraparound);
  EXPECT_TRUE(g.noAct);
  EXPECT_TRUE(g.noLadf);
  EXPECT_TRUE(g.noVirtualBoundaries);
  EXPECT_FALSE(g.noLmcs);
  EXPECT_EQ(g.numAdditionalBits, 8);
  EXPECT_TRUE(g.noExtendedPrecisionProcessing);
  EXPECT_TRUE(g.noPersistentRiceAdaptation);
  EXPECT_FALSE(g.allRapPicturesConstraint);
  // picture format
  EXPECT_EQ(s.chromaFormatIdc, 1);
  EXPECT_EQ(s.ctbSizeY(), 128);
  EXPECT_EQ(s.picWidthMaxInLumaSamples, 1920u);
  EXPECT_EQ(s.picHeightMaxInLumaSamples, 1088u);
  EXPECT_EQ(s.croppedWidth(), 1920);
  EXPECT_EQ(s.croppedHeight(), 1080);
  EXPECT_EQ(s.picWidthInCtbsY(), 15);
  EXPECT_EQ(s.picHeightInCtbsY(), 9);
  EXPECT_EQ(s.bitDepth(), 10);
  EXPECT_TRUE(s.entropyCodingSyncEnabled);
  EXPECT_TRUE(s.entryPointOffsetsPresent);
  EXPECT_EQ(s.log2MaxPicOrderCntLsb(), 8);
  ASSERT_EQ(s.dpb.maxDecPicBufferingMinus1.size(), 1u);
  EXPECT_EQ(s.dpb.maxDecPicBufferingMinus1[0], 4);
  EXPECT_EQ(s.dpb.maxNumReorderPics[0], 2);
  // partitioning
  EXPECT_EQ(s.minCbSizeY(), 8);
  EXPECT_TRUE(s.partitionConstraintsOverrideEnabled);
  EXPECT_EQ(s.maxMttHierarchyDepthIntraSliceLuma, 2);
  EXPECT_EQ(s.log2DiffMaxBtMinQtIntraSliceLuma, 2);
  EXPECT_TRUE(s.qtbttDualTreeIntra);
  EXPECT_EQ(s.maxMttHierarchyDepthIntraSliceChroma, 1);
  EXPECT_EQ(s.maxMttHierarchyDepthInterSlice, 3);
  EXPECT_EQ(s.log2DiffMaxTtMinQtInterSlice, 2);
  EXPECT_TRUE(s.maxLumaTransformSize64);
  EXPECT_TRUE(s.transformSkipEnabled);
  EXPECT_EQ(s.log2TransformSkipMaxSizeMinus2, 3);
  EXPECT_TRUE(s.bdpcmEnabled);
  EXPECT_TRUE(s.mtsEnabled);
  EXPECT_TRUE(s.explicitMtsIntraEnabled);
  EXPECT_FALSE(s.explicitMtsInterEnabled);
  EXPECT_TRUE(s.lfnstEnabled);
  EXPECT_TRUE(s.jointCbcrEnabled);
  ASSERT_EQ(s.chromaQpTables.size(), 1u);
  EXPECT_EQ(s.chromaQpTables[0].qpTableStartMinus26, -9);
  EXPECT_EQ(s.chromaQpTables[0].numPointsInQpTableMinus1, 1);
  EXPECT_EQ(s.chromaQpTables[0].deltaQpInValMinus1[1], 11);
  EXPECT_TRUE(s.saoEnabled);
  EXPECT_TRUE(s.alfEnabled);
  EXPECT_TRUE(s.ccalfEnabled);
  EXPECT_TRUE(s.lmcsEnabled);
  // RPLs
  EXPECT_EQ(s.numRefPicLists[0], 4);
  EXPECT_EQ(s.numRefPicLists[1], 4);
  ASSERT_EQ(s.refPicLists[0].size(), 4u);
  EXPECT_EQ(s.refPicLists[0][1].numRefEntries, 2);
  EXPECT_EQ(s.refPicLists[0][1].entries[0].deltaPocValSt, -2);
  EXPECT_EQ(s.refPicLists[0][1].entries[1].deltaPocValSt, -2);
  EXPECT_EQ(s.refPicLists[1][1].entries[1].deltaPocValSt, 4);
  EXPECT_EQ(s.refPicLists[1][3].numRefEntries, 0);
  // inter / intra tools
  EXPECT_TRUE(s.temporalMvpEnabled);
  EXPECT_TRUE(s.sbtmvpEnabled);
  EXPECT_TRUE(s.bdofControlPresentInPh);
  EXPECT_TRUE(s.dmvrControlPresentInPh);
  EXPECT_TRUE(s.mmvdFullpelOnlyEnabled);
  EXPECT_EQ(s.maxNumMergeCand(), 6);
  EXPECT_TRUE(s.sixParamAffineEnabled);
  EXPECT_TRUE(s.affineProfEnabled);
  EXPECT_TRUE(s.profControlPresentInPh);
  EXPECT_TRUE(s.gpmEnabled);
  EXPECT_EQ(s.maxNumMergeCandMinusMaxNumGpmCand, 1);
  EXPECT_TRUE(s.ispEnabled && s.mrlEnabled && s.mipEnabled && s.cclmEnabled);
  EXPECT_FALSE(s.paletteEnabled);
  EXPECT_EQ(s.minQpPrimeTs, 2);
  EXPECT_FALSE(s.ibcEnabled);
  EXPECT_TRUE(s.depQuantEnabled);
  EXPECT_FALSE(s.signDataHidingEnabled);
  // timing / HRD / VUI
  EXPECT_TRUE(s.timingHrdParamsPresent);
  EXPECT_EQ(s.timingHrd.timeScale, 50u);
  EXPECT_NEAR(s.frameRate(), 50.0, 1e-9);  // fixed_pic_rate, elemental duration 1
  EXPECT_TRUE(s.timingHrd.nalHrdParamsPresent);
  ASSERT_EQ(s.timingHrd.nalHrd.cpb.size(), 1u);
  EXPECT_EQ(s.timingHrd.nalHrd.bitRateBps(), uint64_t(15625) * 64);
  EXPECT_EQ(s.timingHrd.nalHrd.cpbSizeBits(), uint64_t(31250) * 16);
  EXPECT_TRUE(s.vuiParametersPresent);
  EXPECT_TRUE(s.vui.progressiveSource);
  EXPECT_EQ(s.vui.sar().toString(), "1:1");
  EXPECT_TRUE(s.vui.colourDescriptionPresent);
  EXPECT_EQ(s.vui.colour.primaries, 9);
  EXPECT_EQ(s.vui.colour.transfer, 16);
  EXPECT_EQ(s.vui.chromaSampleLocTypeFrame, 2);
  EXPECT_FALSE(s.vui.truncated);
  // Json contains spec names
  std::string js = s.toJson().dump();
  EXPECT_NE(js.find("sps_log2_ctu_size_minus5"), std::string::npos);
  EXPECT_NE(js.find("gci_no_gdr_constraint_flag"), std::string::npos);
}

TEST(VvcSps, SublayersDpbLevelsRangeExtensionAndLongTerm) {
  SpsCfg c;
  c.maxSubMinus1 = 2;
  c.subLevels = {51, -1};  // sublayer 0 level 3.1, sublayer 1 inferred from general
  c.sublayerDpb = true;
  c.lt = true;
  c.wp = true;  // AbsDeltaPocSt = abs_delta_poc_st for i != 0 (allows 0)
  c.rpls[0] = {Rpl{RplEntry{-1}, RplEntry{0, true, 5}, RplEntry{0}}};
  c.rpl1Same = true;
  c.rangeExt = true;
  c.tsRiceInSh = true;
  c.reverseLast = true;
  c.extraPh = {true, false, true, false, false, false, false, true};
  c.extraSh = {false, true, false, false, false, false, false, false};
  c.pocMsb = true;
  c.pocMsbLenMinus1 = 3;
  c.gdr = true;
  c.vb = true;
  c.ladf = true;
  std::vector<uint8_t> rbsp = writeSps(c);
  VvcSps s;
  ASSERT_TRUE(parseVvcSps(rbsp.data(), rbsp.size(), &s));
  EXPECT_TRUE(s.trailingBitsOk);
  EXPECT_EQ(s.maxSublayersMinus1, 2);
  ASSERT_EQ(s.ptl.sublayerLevelIdc.size(), 2u);
  EXPECT_EQ(s.ptl.sublayerLevelIdc[0], 51);
  EXPECT_EQ(s.ptl.sublayerLevelIdc[1], 83);  // inferred
  ASSERT_EQ(s.dpb.maxDecPicBufferingMinus1.size(), 3u);
  EXPECT_TRUE(s.longTermRefPics);
  ASSERT_EQ(s.refPicLists[0].size(), 1u);
  const VvcRefPicListStruct& r = s.refPicLists[0][0];
  EXPECT_EQ(r.numRefEntries, 3);
  EXPECT_FALSE(r.ltrpInHeader);
  EXPECT_TRUE(r.entries[0].stRefPic);
  EXPECT_FALSE(r.entries[1].stRefPic);
  EXPECT_EQ(r.entries[1].rplsPocLsbLt, 5);
  EXPECT_EQ(r.entries[2].deltaPocValSt, 0);  // weighted prediction: zero delta allowed for i != 0
  EXPECT_EQ(r.numLtrpEntries(), 1);
  EXPECT_TRUE(s.rpl1SameAsRpl0);
  EXPECT_EQ(s.numRefPicLists[1], 1);
  EXPECT_TRUE(s.rangeExtensionFlag);
  EXPECT_TRUE(s.tsResidualCodingRicePresentInSh);
  EXPECT_TRUE(s.rrcRiceExtension);
  EXPECT_TRUE(s.reverseLastSigCoeff);
  EXPECT_EQ(s.numExtraPhBits(), 3);
  EXPECT_EQ(s.numExtraShBits(), 1);
  EXPECT_TRUE(s.pocMsbCycleFlag);
  EXPECT_EQ(s.pocMsbCycleLenMinus1, 3);
  EXPECT_TRUE(s.gdrEnabled);
  EXPECT_EQ(s.virtualBoundaryPosXMinus1.size(), 1u);
  EXPECT_EQ(s.virtualBoundaryPosYMinus1.size(), 2u);
  EXPECT_EQ(s.virtualBoundaryPosYMinus1[1], 95);
  EXPECT_TRUE(s.ladfEnabled);
  EXPECT_EQ(s.ladfQpOffset.size(), 2u);
  EXPECT_EQ(s.ladfLowestIntervalQpOffset, -3);
}

TEST(VvcSps, SubpicturesExplicitAndUniform) {
  // 1920x1088, CTU 128 -> 15x9 CTBs. Three subpictures: left 8x9, right-top 7x4, right-bottom 7x5.
  SpsCfg c;
  c.subpicInfo = true;
  c.numSubpicsMinus1 = 2;
  c.independent = false;
  c.subpicRects = {{0, 0, 8, 9}, {8, 0, 7, 4}, {8, 4, 7, 5}};
  c.subpicIdLenMinus1 = 4;
  c.idExplicit = true;
  c.idPresent = true;
  c.subpicIds = {7, 3, 21};
  std::vector<uint8_t> rbsp = writeSps(c);
  VvcSps s;
  ASSERT_TRUE(parseVvcSps(rbsp.data(), rbsp.size(), &s));
  EXPECT_TRUE(s.trailingBitsOk);
  ASSERT_EQ(s.subpics.size(), 3u);
  EXPECT_FALSE(s.independentSubpics);
  EXPECT_EQ(s.subpics[0].widthInCtus, 8);
  EXPECT_EQ(s.subpics[0].heightInCtus, 9);
  EXPECT_EQ(s.subpics[1].ctuTopLeftX, 8);
  EXPECT_EQ(s.subpics[1].widthInCtus, 7);
  EXPECT_EQ(s.subpics[1].heightInCtus, 4);
  EXPECT_EQ(s.subpics[2].ctuTopLeftY, 4);
  EXPECT_EQ(s.subpics[2].widthInCtus, 7);   // last: inferred to the picture edge
  EXPECT_EQ(s.subpics[2].heightInCtus, 5);
  EXPECT_EQ(s.subpics[2].subpicId, 21);
  EXPECT_TRUE(s.subpics[1].treatedAsPic);

  // same size: 4 subpictures of 8x5 CTBs on a 15x9 grid -> 2 columns (8 + 7 clipped)
  SpsCfg u;
  u.subpicInfo = true;
  u.numSubpicsMinus1 = 3;
  u.sameSize = true;
  u.subpicRects = {{0, 0, 8, 5}};
  rbsp = writeSps(u);
  VvcSps t;
  ASSERT_TRUE(parseVvcSps(rbsp.data(), rbsp.size(), &t));
  EXPECT_TRUE(t.trailingBitsOk);
  ASSERT_EQ(t.subpics.size(), 4u);
  EXPECT_EQ(t.subpics[1].ctuTopLeftX, 0);  // 15 / 8 = 1 column
  EXPECT_EQ(t.subpics[1].ctuTopLeftY, 5);
  EXPECT_EQ(t.subpics[3].subpicId, 3);
  EXPECT_FALSE(t.subpics[1].loopFilterAcrossEnabled);
}

TEST(VvcSps, EmulationPreventionAndTruncation) {
  SpsCfg c = raSps();
  std::vector<uint8_t> rbsp = writeSps(c);
  std::vector<uint8_t> storage;
  NalUnit nal = makeNal(kVvcNalSps, rbsp, &storage);
  EXPECT_EQ(nal.type, kVvcNalSps);
  ASSERT_EQ(nal.rbsp, rbsp);  // EP bytes inserted by the writer are removed again
  // truncated SPS at every length: never crashes, short ones fail
  for (size_t n = 0; n < rbsp.size(); ++n) {
    VvcSps s;
    bool ok = parseVvcSps(rbsp.data(), n, &s);
    if (n < rbsp.size() / 2) {
      EXPECT_FALSE(ok) << n;
    }
  }
}

// ================================================================== PPS / tiles / slices

TEST(VvcPps, TwoTileColumnsTwoRectSlices) {
  PpsCfg c = raPps();
  std::vector<uint8_t> rbsp = writePps(c);
  VvcPps p;
  ASSERT_TRUE(parseVvcPps(rbsp.data(), rbsp.size(), &p));
  EXPECT_EQ(p.numTileColumns, 2);
  EXPECT_EQ(p.numTileRows, 1);
  EXPECT_EQ(p.colWidth, (std::vector<int>{8, 7}));
  EXPECT_EQ(p.rowHeight, (std::vector<int>{9}));
  EXPECT_TRUE(p.rectSliceFlag);
  EXPECT_EQ(p.numSlicesInPic(), 2);
  ASSERT_TRUE(p.sliceLayoutValid);
  ASSERT_EQ(p.slices.size(), 2u);
  EXPECT_EQ(p.slices[0].numCtus, 72);
  EXPECT_EQ(p.slices[1].topLeftTileIdx, 1);
  EXPECT_EQ(p.slices[1].ctbX, 8);
  EXPECT_EQ(p.slices[1].numCtus, 63);
  EXPECT_EQ(p.initQp(), 32);
  EXPECT_EQ(p.cbQpOffset, 1);
  EXPECT_EQ(p.crQpOffset, -1);
  EXPECT_TRUE(p.deblockingFilterOverrideEnabled);
  EXPECT_EQ(p.cbBetaOffsetDiv2, 1);
  EXPECT_EQ(p.numRefIdxDefaultActiveMinus1[0], 1);
  // SPS dependent derivation: conformance window inherited from the SPS (same size), one subpicture
  SpsCfg sc = raSps();
  std::vector<uint8_t> sr = writeSps(sc);
  VvcSps s;
  ASSERT_TRUE(parseVvcSps(sr.data(), sr.size(), &s));
  deriveVvcPpsWithSps(&p, s);
  EXPECT_TRUE(p.confWinInferredFromSps);
  EXPECT_EQ(p.croppedWidth(s), 1920);
  EXPECT_EQ(p.croppedHeight(s), 1080);
  ASSERT_EQ(p.numSlicesInSubpic.size(), 1u);
  EXPECT_EQ(p.numSlicesInSubpic[0], 2);
}

TEST(VvcPps, SlicesInsideTileAndTileIdxDelta) {
  // 1920x1088 CTU 64 -> 30x17 CTBs. Tile columns: explicit 10, 10 -> uniform 10 -> 3 columns.
  // Tile rows: explicit 8 -> uniform 8, remainder 1 -> rows 8, 8, 1.
  PpsCfg c;
  c.noPartition = false;
  c.partition = [](BitWriter& w) {
    w.u(2, 1);  // CTU 64
    w.ue(1);    // pps_num_exp_tile_columns_minus1
    w.ue(0);    // rows
    w.ue(9);
    w.ue(9);
    w.ue(7);
    w.u(1, 0);  // loop filter across tiles
    w.u(1, 1);  // rect
    w.u(1, 0);  // single slice per subpic
    w.ue(5);    // 6 slices
    w.u(1, 1);  // pps_tile_idx_delta_present_flag
    // slice 0 @ tile 0: 1x1 tile, 3 slices inside (exp heights 2, 3 -> uniform 3 -> 2+3+3 = 8)
    w.ue(0);    // width_minus1
    w.ue(0);    // height_minus1 (tileY 0 != last row, delta present)
    w.ue(2);    // pps_num_exp_slices_in_tile
    w.ue(1);    // exp height 2
    w.ue(2);    // exp height 3
    // i += 2 -> i = 2; tile_idx_delta_val[2]
    w.se(1);    // -> tile 1
    // slice 3 @ tile 1: 2 tiles wide, 1 high
    w.ue(1);
    w.ue(0);
    w.se(2);    // -> tile 3 (row 1, col 0)
    // slice 4 @ tile 3: 3 wide 1 high
    w.ue(2);
    w.ue(0);
    w.se(3);    // -> tile 6 (row 2)
    // slice 5: last, remaining tiles 6..8
    w.u(1, 1);  // loop filter across slices
  };
  std::vector<uint8_t> rbsp = writePps(c);
  VvcPps p;
  ASSERT_TRUE(parseVvcPps(rbsp.data(), rbsp.size(), &p));
  EXPECT_EQ(p.colWidth, (std::vector<int>{10, 10, 10}));
  EXPECT_EQ(p.rowHeight, (std::vector<int>{8, 8, 1}));
  ASSERT_TRUE(p.sliceLayoutValid);
  ASSERT_EQ(p.slices.size(), 6u);
  EXPECT_EQ(p.slices[0].heightInCtus, 2);
  EXPECT_EQ(p.slices[1].heightInCtus, 3);
  EXPECT_EQ(p.slices[1].ctbY, 2);
  EXPECT_EQ(p.slices[2].heightInCtus, 3);
  EXPECT_EQ(p.slices[2].ctbY, 5);
  EXPECT_EQ(p.slices[2].numCtus, 30);
  EXPECT_EQ(p.slices[3].topLeftTileIdx, 1);
  EXPECT_EQ(p.slices[3].widthInTiles, 2);
  EXPECT_EQ(p.slices[3].numCtus, 160);
  EXPECT_EQ(p.slices[4].topLeftTileIdx, 3);
  EXPECT_EQ(p.slices[4].numCtus, 240);
  EXPECT_EQ(p.slices[5].topLeftTileIdx, 6);
  EXPECT_EQ(p.slices[5].numCtus, 30);
  int total = 0;
  for (const auto& s : p.slices) total += s.numCtus;
  EXPECT_EQ(total, 30 * 17);
}

TEST(VvcPps, NoPartitionNeedsSpsForGrid) {
  PpsCfg c;
  c.width = 1280;
  c.height = 720;
  c.confWin = true;
  std::vector<uint8_t> rbsp = writePps(c);
  VvcPps p;
  ASSERT_TRUE(parseVvcPps(rbsp.data(), rbsp.size(), &p));
  EXPECT_TRUE(p.noPicPartition);
  EXPECT_EQ(p.numTilesInPic(), 1);
  SpsCfg sc;
  sc.width = 1280;
  sc.height = 720;
  sc.confWin = false;
  sc.ctuMinus5 = 1;
  std::vector<uint8_t> sr = writeSps(sc);
  VvcSps s;
  ASSERT_TRUE(parseVvcSps(sr.data(), sr.size(), &s));
  deriveVvcPpsWithSps(&p, s);
  EXPECT_EQ(p.picWidthInCtbsY, 20);
  EXPECT_EQ(p.picHeightInCtbsY, 12);
  EXPECT_EQ(p.croppedWidth(s), 1280 - 16);  // explicit PPS window (right 8 chroma samples)
  EXPECT_EQ(p.croppedHeight(s), 720 - 8);
  ASSERT_EQ(p.slices.size(), 1u);
  EXPECT_EQ(p.slices[0].numCtus, 240);
}

// ================================================================== access units / POC / picture types

TEST(VvcParser, RandomAccessStreamWithPhNalAndTwoSlices) {
  std::vector<uint8_t> es = buildRaStream();
  writeDumpIfRequested("ra.266", es);
  VvcParser parser;
  std::vector<VvcPicture> pics = parseStream(es, &parser);
  EXPECT_EQ(parser.parseErrorCount(), 0) << parser.lastError();
  ASSERT_EQ(pics.size(), 12u);
  const int expectPoc[] = {0, 8, 4, 2, 1, 3, 6, 5, 7, 16, 12, 24};
  const char expectType[] = {'I', 'P', 'B', 'B', 'B', 'B', 'B', 'B', 'B', 'I', 'B', 'P'};
  for (size_t i = 0; i < pics.size(); ++i) {
    SCOPED_TRACE(i);
    const VvcPicture& p = pics[i];
    EXPECT_EQ(p.poc, expectPoc[i]);
    EXPECT_TRUE(p.info.pocValid);
    EXPECT_EQ(p.info.typeChar(), expectType[i]);
    ASSERT_EQ(p.slices.size(), 2u);
    EXPECT_EQ(p.info.sliceCount, 2);
    EXPECT_EQ(p.info.tileCount, 2);
    EXPECT_TRUE(p.hasPhNal);
    EXPECT_EQ(p.info.width, 1920);
    EXPECT_EQ(p.info.height, 1080);
    for (const auto& sl : p.slices) {
      EXPECT_TRUE(sl.valid);
      EXPECT_EQ(sl.numEntryPoints, 8);
      EXPECT_EQ(int(sl.entryPointOffsetMinus1.size()), 8);
      EXPECT_EQ(sl.numCtusInSlice, sl.sliceAddress == 0 ? 72 : 63);
      EXPECT_EQ(sl.sliceIdx, sl.sliceAddress);
      EXPECT_GT(sl.headerBits, 0u);
      EXPECT_EQ(sl.headerBits % 8, 0u);
    }
  }
  // IDR
  EXPECT_TRUE(pics[0].info.flags & kPicIdr);
  EXPECT_TRUE(pics[0].info.isIrap);
  EXPECT_TRUE(pics[0].clvsStart);
  EXPECT_EQ(pics[0].info.codecTypeName, "IDR_N_LP");
  // slice QP: init 32 + delta
  EXPECT_EQ(pics[0].slices[0].sliceQpY, 29);
  EXPECT_EQ(pics[0].info.qpMin, 29);
  EXPECT_EQ(pics[2].info.qpMin, 35);
  EXPECT_EQ(pics[2].info.qpMax, 36);
  // RPL of the P picture (SPS list 3: {-8}); B picture lists 0 {-4} / 0 {+4}
  EXPECT_TRUE(pics[1].slices[0].rpl.rplSpsFlag[0]);
  EXPECT_EQ(pics[1].slices[0].rpl.rplIdx[0], 3);
  EXPECT_EQ(pics[1].slices[0].rpl.rpl[0].entries[0].deltaPocValSt, -8);
  EXPECT_EQ(pics[1].slices[0].numRefIdxActive[0], 1);
  EXPECT_EQ(pics[2].slices[0].rpl.rpl[1].entries[0].deltaPocValSt, 4);
  EXPECT_EQ(pics[3].slices[0].numRefIdxActive[0], 2);
  EXPECT_EQ(pics[3].slices[0].numRefIdxActive[1], 2);
  EXPECT_FALSE(pics[3].slices[0].collocatedFromL0);
  // non-reference pictures (ph_non_ref_pic_flag)
  EXPECT_FALSE(pics[4].info.isReference);
  EXPECT_TRUE(pics[4].info.flags & kPicSubLayerNonRef);
  EXPECT_TRUE(pics[3].info.isReference);
  EXPECT_EQ(pics[4].info.temporalId, 3);
  // CRA (not a CLVS start: an IRAP was already decoded) + RASL
  EXPECT_TRUE(pics[9].info.flags & kPicCra);
  EXPECT_FALSE(pics[9].clvsStart);
  EXPECT_TRUE(pics[10].info.flags & kPicRasl);
  EXPECT_FALSE(pics[10].info.isKeyFrame);
  // byte accounting: pictures tile the stream (parameter sets belong to the first picture)
  int64_t total = 0;
  for (const auto& p : pics) total += p.info.sizeBytes;
  EXPECT_EQ(total, int64_t(es.size()));
  EXPECT_EQ(pics[0].info.byteOffset, 0);
  for (size_t i = 1; i < pics.size(); ++i) EXPECT_EQ(pics[i].info.byteOffset, pics[i - 1].info.byteOffset + pics[i - 1].info.sizeBytes);
  // summaries
  EXPECT_EQ(parser.width(), 1920);
  EXPECT_EQ(parser.height(), 1080);
  EXPECT_NEAR(parser.frameRate(), 50.0, 1e-9);
  Json h = parser.headersJson();
  EXPECT_EQ(h["sps"].size(), 1u);
  EXPECT_EQ(h["pps"].size(), 1u);
  EXPECT_TRUE(h.contains("last_picture_header"));
  EXPECT_TRUE(h.contains("last_slice_header"));
  NameValueList params;
  parser.encoderParameters(&params);
  bool haveProfile = false, haveTiles = false;
  for (const auto& kv : params) {
    if (kv.first == "Profile") haveProfile = kv.second.find("Main 10") != std::string::npos;
    if (kv.first == "Tiles") haveTiles = kv.second.find("2x1") != std::string::npos;
  }
  EXPECT_TRUE(haveProfile);
  EXPECT_TRUE(haveTiles);
}

TEST(VvcParser, ChunkedFeedingGivesIdenticalPictures) {
  std::vector<uint8_t> es = buildRaStream();
  VvcParser a;
  std::vector<VvcPicture> whole = parseStream(es, &a);
  for (size_t chunk : {1u, 3u, 17u, 1000u}) {
    VvcParser b;
    std::vector<VvcPicture> part = parseStream(es, &b, chunk);
    ASSERT_EQ(whole.size(), part.size());
    for (size_t i = 0; i < whole.size(); ++i) {
      EXPECT_EQ(whole[i].toJson().dump(), part[i].toJson().dump()) << "chunk " << chunk << " picture " << i;
    }
  }
}

TEST(VvcParser, PictureHeaderInSliceHeaderPocWrapAndTemporalLayers) {
  Stream st;
  st.es = buildPhInShStream();
  writeDumpIfRequested("phinsh.266", st.es);
  VvcParser parser;
  std::vector<VvcPicture> pics = parseStream(st.es, &parser);
  EXPECT_EQ(parser.parseErrorCount(), 0) << parser.lastError();
  ASSERT_EQ(pics.size(), 40u);
  for (int i = 0; i < 40; ++i) {
    SCOPED_TRACE(i);
    const VvcPicture& pic = pics[size_t(i)];
    EXPECT_EQ(pic.poc, i);
    EXPECT_FALSE(pic.hasPhNal);
    ASSERT_EQ(pic.slices.size(), 1u);
    EXPECT_TRUE(pic.slices[0].pictureHeaderInSliceHeader);
    EXPECT_EQ(pic.info.typeChar(), i == 0 ? 'I' : 'P');
    EXPECT_EQ(pic.info.temporalId, i % 2);
    EXPECT_EQ(pic.info.qpMin, 32 + i % 5);
    EXPECT_EQ(pic.hasAud, i % 10 == 0);
    EXPECT_EQ(pic.info.width, 416);
  }
  EXPECT_EQ(pics[0].info.codecTypeName, "IDR_W_RADL");
}

TEST(VvcParser, CraRaslRadlGdrEosAndPocMsbCycle) {
  Stream st;
  st.es = buildCraGdrStream();
  writeDumpIfRequested("cra_gdr.266", st.es);
  VvcParser parser;
  std::vector<VvcPicture> pics = parseStream(st.es, &parser);
  EXPECT_EQ(parser.parseErrorCount(), 0) << parser.lastError();
  ASSERT_EQ(pics.size(), 7u);
  EXPECT_EQ(pics[0].poc, 4);
  EXPECT_TRUE(pics[0].clvsStart);
  EXPECT_TRUE(pics[0].noOutputBeforeRecovery);
  EXPECT_TRUE(pics[0].info.flags & kPicCra);
  EXPECT_EQ(pics[1].poc, 0);
  EXPECT_TRUE(pics[1].info.flags & kPicRasl);
  EXPECT_EQ(pics[2].poc, 2);
  EXPECT_TRUE(pics[2].info.flags & kPicRadl);
  EXPECT_EQ(pics[3].poc, 8);
  EXPECT_TRUE(pics[3].hasEos);
  EXPECT_EQ(pics[4].poc, 44);
  EXPECT_TRUE(pics[4].clvsStart);
  EXPECT_EQ(pics[5].poc, 562);
  EXPECT_TRUE(pics[5].gdr);
  EXPECT_TRUE(pics[5].info.flags & kPicGdr);
  EXPECT_TRUE(pics[5].info.isKeyFrame);
  EXPECT_EQ(pics[5].ph.recoveryPocCnt, 3);
  EXPECT_NE(pics[5].info.codecTypeName.find("GDR_NUT"), std::string::npos);
  EXPECT_EQ(pics[5].info.typeChar(), 'P');
  EXPECT_EQ(pics[6].poc, 563);
  for (const auto& pc : pics) EXPECT_TRUE(pc.hasAud);
}

TEST(VvcParser, RasterScanSlicesWithTiles) {
  Stream st;
  st.es = buildRasterStream();
  writeDumpIfRequested("raster.266", st.es);
  VvcParser parser;
  std::vector<VvcPicture> pics = parseStream(st.es, &parser);
  EXPECT_EQ(parser.parseErrorCount(), 0) << parser.lastError();
  ASSERT_EQ(pics.size(), 3u);
  for (const auto& pic : pics) {
    ASSERT_EQ(pic.slices.size(), 2u);
    EXPECT_EQ(pic.info.tileCount, 4);
    EXPECT_EQ(pic.slices[1].sliceAddress, 2);
    EXPECT_EQ(pic.slices[1].numTilesInSliceMinus1, 1);
    EXPECT_EQ(pic.slices[0].numEntryPoints, 1);
    EXPECT_EQ(pic.slices[0].numCtusInSlice, 8 * 5 + 7 * 5);
    EXPECT_EQ(pic.slices[1].numCtusInSlice, 8 * 4 + 7 * 4);
    EXPECT_EQ(pic.slices[0].sliceIdx, -1);
  }
  const VvcPps* pp = parser.pps(0);
  ASSERT_NE(pp, nullptr);
  EXPECT_FALSE(pp->rectSliceFlag);
  EXPECT_EQ(pp->numSlicesInPic(), 0);
}

TEST(VvcParser, SubpicturesOneSlicePerSubpicture) {
  Stream st;
  st.es = buildSubpicStream();
  writeDumpIfRequested("subpic.266", st.es);
  VvcParser parser;
  std::vector<VvcPicture> pics = parseStream(st.es, &parser);
  EXPECT_EQ(parser.parseErrorCount(), 0) << parser.lastError();
  ASSERT_EQ(pics.size(), 1u);
  ASSERT_EQ(pics[0].slices.size(), 2u);
  EXPECT_EQ(pics[0].slices[0].subpicIdx, 0);
  EXPECT_EQ(pics[0].slices[1].subpicId, 9);
  EXPECT_EQ(pics[0].slices[1].subpicIdx, 1);
  EXPECT_EQ(pics[0].slices[1].sliceIdx, 1);
  EXPECT_EQ(pics[0].slices[1].numCtusInSlice, 63);
  EXPECT_EQ(pics[0].slices[1].numEntryPoints, 8);
  const VvcPps* pp = parser.pps(0);
  ASSERT_NE(pp, nullptr);
  ASSERT_EQ(pp->numSlicesInSubpic.size(), 2u);
  EXPECT_EQ(pp->numSlicesInSubpic[1], 1);
}

TEST(VvcParser, RplAndWeightsInPictureHeader) {
  Stream st;
  st.es = buildRplInPhStream();
  writeDumpIfRequested("rplinph.266", st.es);
  VvcParser parser;
  std::vector<VvcPicture> pics = parseStream(st.es, &parser);
  EXPECT_EQ(parser.parseErrorCount(), 0) << parser.lastError();
  ASSERT_EQ(pics.size(), 2u);
  const VvcPictureHeader& ph = pics[1].ph;
  EXPECT_TRUE(ph.rpl.present);
  EXPECT_FALSE(ph.rpl.rplSpsFlag[0]);
  EXPECT_EQ(ph.rpl.rpl[0].numRefEntries, 2);
  EXPECT_TRUE(ph.rpl.rpl[0].ltrpInHeader);
  ASSERT_EQ(ph.rpl.ltrp[0].size(), 1u);
  EXPECT_EQ(ph.rpl.ltrp[0][0].pocLsbLt, 0);
  EXPECT_TRUE(ph.predWeightTable.present);
  EXPECT_EQ(ph.predWeightTable.lumaLog2WeightDenom, 3);
  EXPECT_EQ(ph.predWeightTable.numL0Weights, 1);
  ASSERT_EQ(ph.predWeightTable.l0.size(), 1u);
  EXPECT_EQ(ph.predWeightTable.l0[0].deltaLumaWeight, 5);
  EXPECT_EQ(ph.predWeightTable.l0[0].lumaOffset, -3);
  EXPECT_TRUE(ph.alfEnabled);
  EXPECT_EQ(ph.numAlfApsIdsLuma, 2);
  EXPECT_EQ(ph.alfApsIdChroma, 2);
  EXPECT_TRUE(ph.alfCcCbEnabled);
  EXPECT_EQ(ph.alfCcCbApsId, 3);
  EXPECT_TRUE(ph.saoLumaEnabled);
  EXPECT_EQ(ph.extensionLength, 2);
  EXPECT_EQ(pics[0].slices[0].sliceQpY, 28);
  EXPECT_EQ(pics[1].slices[0].sliceQpY, 34);
  EXPECT_EQ(pics[1].slices[0].rpl.rpl[0].numRefEntries, 2);  // copied from the PH
  EXPECT_EQ(pics[1].slices[0].numRefIdxActive[0], 2);        // min(entries, default 2)
  EXPECT_TRUE(pics[1].slices[0].alfEnabled);                 // inherited from the PH
  EXPECT_EQ(pics[1].slices[0].sliceHeaderExtensionLength, 1);
}

TEST(VvcParser, WeightedPredictionInSliceHeader) {
  Stream st;
  st.es = buildWpStream();
  writeDumpIfRequested("wp.266", st.es);
  VvcParser parser;
  std::vector<VvcPicture> pics = parseStream(st.es, &parser);
  EXPECT_EQ(parser.parseErrorCount(), 0) << parser.lastError();
  ASSERT_EQ(pics.size(), 2u);
  const VvcSliceHeader& sh = pics[1].slices[0];
  EXPECT_TRUE(sh.numRefIdxActiveOverride);
  EXPECT_EQ(sh.numRefIdxActive[0], 2);
  ASSERT_TRUE(sh.predWeightTable.present);
  EXPECT_EQ(sh.predWeightTable.lumaLog2WeightDenom, 2);
  EXPECT_EQ(sh.predWeightTable.deltaChromaLog2WeightDenom, 1);
  ASSERT_EQ(sh.predWeightTable.l0.size(), 2u);
  EXPECT_EQ(sh.predWeightTable.l0[1].deltaLumaWeight, -1);
  EXPECT_EQ(sh.predWeightTable.l0[1].lumaOffset, 4);
}

TEST(VvcParser, MultiLayerNalUnitsAttachedToBaseLayerPicture) {
  SpsCfg s;
  s.rpls[0] = {Rpl{RplEntry{-1}}};
  s.rpls[1] = {Rpl{}};
  PpsCfg p;
  Stream st;
  st.add(kVvcNalSps, writeSps(s));
  st.add(kVvcNalPps, writePps(p));
  for (int k = 0; k < 3; ++k) {
    PicCfg pic;
    pic.phInSh = true;
    pic.nalType = k == 0 ? kVvcNalIdrNLp : kVvcNalTrail;
    pic.gdrOrIrap = k == 0;
    pic.inter = k != 0;
    pic.pocLsb = k;
    SliceCfg sl;
    sl.type = k == 0 ? 2 : 1;
    pic.slices.push_back(sl);
    addPicture(st, s, p, pic, 1, 1);
    st.add(kVvcNalTrail, {0x80, 0x11, 0x22}, 0, 1);  // enhancement layer slice (layer 1): not parsed
  }
  VvcParser parser;
  std::vector<VvcPicture> pics = parseStream(st.es, &parser);
  ASSERT_EQ(pics.size(), 3u);
  for (const auto& pic : pics) {
    EXPECT_EQ(pic.layerId, 0);
    EXPECT_EQ(pic.otherLayerNalCount, 1);
  }
  int64_t total = 0;
  for (const auto& pic : pics) total += pic.info.sizeBytes;
  EXPECT_EQ(total, int64_t(st.es.size()));
}

// ================================================================== VPS / DCI / OPI / APS / AUD

TEST(VvcParamSets, SingleAndMultiLayerVps) {
  BitWriter w;
  w.u(4, 1);  // vps_video_parameter_set_id
  w.u(6, 0);  // vps_max_layers_minus1
  w.u(3, 1);  // vps_max_sublayers_minus1
  w.u(6, 0);  // vps_layer_id[0]
  // vps_max_layers_minus1 == 0: no each_layer_is_an_ols / num_ptls; PTL 0 (vps_pt_present inferred 1)
  w.byteAlign(0);
  writePtl(w, true, 1, 1, false, 67, true, false, {48}, {});
  w.u(1, 1);  // vps_timing_hrd_params_present_flag
  w.u(32, 1001);
  w.u(32, 60000);
  w.u(1, 0);
  w.u(1, 0);
  w.u(1, 0);  // vps_sublayer_cpb_params_present_flag
  w.ue(0);    // vps_num_ols_timing_hrd_params_minus1
  w.u(1, 1);  // fixed_pic_rate_general_flag (sublayer 1)
  w.ue(0);    // elemental_duration_in_tc_minus1
  w.u(1, 0);  // vps_extension_flag
  trailingBits(w);
  std::vector<uint8_t> rbsp = w.take();
  VvcVps v;
  ASSERT_TRUE(parseVvcVps(rbsp.data(), rbsp.size(), &v));
  EXPECT_FALSE(v.partial);
  EXPECT_EQ(v.vpsId, 1);
  EXPECT_EQ(v.maxSublayersMinus1, 1);
  ASSERT_EQ(v.ptl.size(), 1u);
  EXPECT_EQ(v.ptl[0].generalLevelIdc, 67);
  EXPECT_EQ(v.ptl[0].sublayerLevelIdc[0], 48);
  EXPECT_EQ(v.totalNumOlss, 1);
  EXPECT_NEAR(v.timingHrd.frameRate(), 60000.0 / 1001.0, 1e-9);

  // two layers, layer 1 depends on layer 0, vps_ols_mode_idc 0 -> OLS 1 = {0, 1}: NumMultiLayerOlss = 1
  BitWriter m;
  m.u(4, 2);
  m.u(6, 1);  // 2 layers
  m.u(3, 0);  // 1 sublayer (no default ptl flag)
  m.u(1, 0);  // vps_all_independent_layers_flag
  m.u(6, 0);  // layer id 0
  m.u(6, 1);  // layer id 1
  m.u(1, 0);  // vps_independent_layer_flag[1]
  m.u(1, 0);  // vps_max_tid_ref_present_flag[1]
  m.u(1, 1);  // vps_direct_ref_layer_flag[1][0]
  // vps_each_layer_is_an_ols_flag not present (inferred 0)
  m.u(2, 0);  // vps_ols_mode_idc
  m.u(8, 0);  // vps_num_ptls_minus1
  // vps_default_ptl_dpb_hrd_max_tid_flag inferred 1 -> no vps_ptl_max_tid
  m.byteAlign(0);
  writePtl(m, true, 0, 17, false, 83, true, false, {}, {});
  // vps_num_ptls_minus1 == 0: no vps_ols_ptl_idx
  m.ue(0);    // vps_num_dpb_params_minus1
  // vps_max_sublayers_minus1 == 0: no sublayer dpb flag; default max tid -> no vps_dpb_max_tid
  m.ue(5);    // dpb_max_dec_pic_buffering_minus1
  m.ue(1);    // dpb_max_num_reorder_pics
  m.ue(0);
  m.ue(1920);  // vps_ols_dpb_pic_width[0]
  m.ue(1080);
  m.u(2, 1);
  m.ue(2);
  // VpsNumDpbParams (1) == NumMultiLayerOlss (1): no vps_ols_dpb_params_idx
  m.u(1, 0);  // vps_timing_hrd_params_present_flag
  m.u(1, 0);  // vps_extension_flag
  trailingBits(m);
  rbsp = m.take();
  VvcVps mv;
  ASSERT_TRUE(parseVvcVps(rbsp.data(), rbsp.size(), &mv));
  EXPECT_FALSE(mv.partial);
  EXPECT_EQ(mv.maxLayersMinus1, 1);
  EXPECT_FALSE(mv.allIndependentLayers);
  EXPECT_FALSE(mv.eachLayerIsAnOls);
  EXPECT_EQ(mv.totalNumOlss, 2);
  EXPECT_EQ(mv.numMultiLayerOlss, 1);
  ASSERT_EQ(mv.dpb.size(), 1u);
  EXPECT_EQ(mv.dpb[0].maxDecPicBufferingMinus1[0], 5);
  EXPECT_EQ(mv.ptl[0].profileName(), "Multilayer Main 10");
}

TEST(VvcParamSets, DciOpiAud) {
  BitWriter d;
  d.u(4, 0);
  d.u(4, 1);  // dci_num_ptls_minus1
  writePtl(d, true, 0, 1, false, 83, true, false, {}, {});
  writePtl(d, true, 0, 33, true, 102, false, true, {}, {});
  d.u(1, 0);
  trailingBits(d);
  std::vector<uint8_t> rbsp = d.take();
  VvcDci dci;
  ASSERT_TRUE(parseVvcDci(rbsp.data(), rbsp.size(), &dci));
  ASSERT_EQ(dci.ptl.size(), 2u);
  EXPECT_EQ(dci.ptl[1].generalProfileIdc, 33);
  EXPECT_TRUE(dci.ptl[1].generalTierFlag);
  EXPECT_TRUE(dci.ptl[1].gci.present);

  BitWriter o;
  o.u(1, 1);
  o.u(1, 1);
  o.ue(3);
  o.u(3, 2);
  o.u(1, 0);
  trailingBits(o);
  rbsp = o.take();
  VvcOpi opi;
  ASSERT_TRUE(parseVvcOpi(rbsp.data(), rbsp.size(), &opi));
  EXPECT_EQ(opi.olsIdx, 3);
  EXPECT_EQ(opi.htidPlus1, 2);

  const std::vector<uint8_t> audRbsp = {0xA8};  // irap_or_gdr 1, pic_type 2 (010), stop bit
  VvcAud aud;
  ASSERT_TRUE(parseVvcAud(audRbsp.data(), audRbsp.size(), &aud));
  EXPECT_TRUE(aud.irapOrGdr);
  EXPECT_EQ(aud.picType, 2);
  EXPECT_STREQ(vvcAudPicTypeName(aud.picType), "B, P, I");
}

TEST(VvcParamSets, ApsAlfLmcsScaling) {
  // LMCS: min bin 1, delta max bin 2 (max bin 13), cw precision 4 bits
  BitWriter l;
  l.u(3, 1);
  l.u(5, 2);
  l.u(1, 1);  // chroma present
  l.ue(1);
  l.ue(2);
  l.ue(3);
  for (int i = 1; i <= 13; ++i) {
    int v = (i % 3) - 1;  // -1, 0, 1 pattern
    l.u(4, uint64_t(v < 0 ? -v : v));
    if (v != 0) l.u(1, v < 0 ? 1 : 0);
  }
  l.u(3, 2);
  l.u(1, 1);  // crs negative
  l.u(1, 0);  // aps_extension_flag
  trailingBits(l);
  std::vector<uint8_t> rbsp = l.take();
  VvcAps aps;
  ASSERT_TRUE(parseVvcAps(rbsp.data(), rbsp.size(), &aps));
  EXPECT_EQ(aps.apsParamsType, 1);
  EXPECT_EQ(aps.apsId, 2);
  EXPECT_TRUE(aps.payloadParsed);
  EXPECT_EQ(aps.lmcsMinBinIdx, 1);
  ASSERT_EQ(aps.lmcsDeltaCw.size(), 13u);
  EXPECT_EQ(aps.lmcsDeltaCw[0], 0);
  EXPECT_EQ(aps.lmcsDeltaCw[1], 1);
  EXPECT_EQ(aps.lmcsDeltaCw[2], -1);
  EXPECT_EQ(aps.lmcsDeltaCrs, -2);
  EXPECT_GT(aps.payloadBits, 50u);

  // ALF: only the header flags are parsed, the coefficient payload is reported by size
  BitWriter a;
  a.u(3, 0);
  a.u(5, 7);
  a.u(1, 1);
  a.u(1, 1);  // alf_luma_filter_signal_flag
  a.u(1, 0);
  a.u(1, 1);
  a.u(1, 0);
  for (int i = 0; i < 100; ++i) a.u(8, uint64_t(i * 7 + 1));  // opaque coefficients
  trailingBits(a);
  rbsp = a.take();
  VvcAps alf;
  ASSERT_TRUE(parseVvcAps(rbsp.data(), rbsp.size(), &alf));
  EXPECT_EQ(alf.apsId, 7);
  EXPECT_TRUE(alf.alfLumaFilterSignal);
  EXPECT_FALSE(alf.alfChromaFilterSignal);
  EXPECT_TRUE(alf.alfCcCbFilterSignal);
  EXPECT_FALSE(alf.payloadParsed);
  EXPECT_EQ(alf.payloadBits, size_t(4 + 800));
  EXPECT_EQ(alf.payloadBytes, size_t(101));

  // APS NAL units in a stream are stored by (type, id)
  VvcParser parser;
  std::vector<uint8_t> storage;
  parser.feedNal(makeNal(kVvcNalPrefixAps, rbsp, &storage));
  ASSERT_NE(parser.aps(0, 7), nullptr);
  EXPECT_TRUE(parser.aps(0, 7)->prefix);
}

// ================================================================== SEI

TEST(VvcSei, PrefixAndSuffixMessages) {
  BitWriter w;
  // mastering display colour volume (BT.2020 primaries, 1000 / 0.005 nits)
  std::vector<uint8_t> mdcv;
  auto be16 = [](std::vector<uint8_t>& v, int x) {
    v.push_back(uint8_t(x >> 8));
    v.push_back(uint8_t(x));
  };
  auto be32 = [](std::vector<uint8_t>& v, uint32_t x) {
    for (int k = 3; k >= 0; --k) v.push_back(uint8_t(x >> (8 * k)));
  };
  be16(mdcv, 8500);
  be16(mdcv, 39850);
  be16(mdcv, 6550);
  be16(mdcv, 2300);
  be16(mdcv, 35400);
  be16(mdcv, 14600);
  be16(mdcv, 15635);
  be16(mdcv, 16450);
  be32(mdcv, 10000000);
  be32(mdcv, 50);
  seiMessage(w, 137, mdcv);
  seiMessage(w, 144, {0x03, 0xE8, 0x01, 0x90});  // MaxCLL 1000, MaxFALL 400
  std::vector<uint8_t> ud(16, 0x11);
  const char* txt = "vvenc 1.9.0 options: preset=fast qp=32";
  ud.insert(ud.end(), txt, txt + strlen(txt));
  seiMessage(w, 5, ud);
  // A/53 cc_data in T.35
  seiMessage(w, 4, {0xB5, 0x00, 0x31, 0x47, 0x41, 0x39, 0x34, 0x03, 0xC2, 0xFF, 0xFC, 0x94, 0x2C, 0xFC, 0x80, 0x80, 0xFF});
  // frame_field_info: frame, display fields from frame, top field first, elemental periods 1, progressive, no dup
  {
    BitWriter f;
    f.u(1, 0);
    f.u(1, 1);
    f.u(1, 1);
    f.u(8, 1);
    f.u(2, 1);
    f.u(1, 0);
    f.byteAlign(0);
    seiMessage(w, 168, f.take());
  }
  seiMessage(w, 147, {18});
  // buffering period: NAL HRD, lengths 23/23/23, no DU, 1 sublayer, 1 CPB
  {
    BitWriter b;
    b.u(1, 1);
    b.u(1, 0);
    b.u(5, 23);
    b.u(5, 23);
    b.u(5, 23);
    b.u(1, 0);  // du
    b.u(1, 0);  // concatenation
    b.u(1, 0);  // additional concatenation info
    b.u(24, 0); // bp_cpb_removal_delay_delta_minus1
    b.u(3, 0);  // bp_max_sublayers_minus1
    b.ue(0);    // bp_cpb_cnt_minus1
    b.u(24, 90000);
    b.u(24, 1234);
    b.u(1, 0);  // bp_alt_cpb_params_present_flag
    b.byteAlign(0);
    seiMessage(w, 0, b.take());
  }
  // pic timing referring to the buffering period above
  {
    BitWriter t;
    t.u(24, 1);  // pt_cpb_removal_delay_minus1
    t.u(24, 2);  // pt_dpb_output_delay
    t.u(8, 0);   // pt_display_elemental_periods_minus1 etc. (not parsed)
    t.byteAlign(0);
    seiMessage(w, 1, t.take());
  }
  trailingBits(w);
  std::vector<uint8_t> rbsp = w.take();
  VvcSei sei;
  ASSERT_TRUE(parseVvcSei(rbsp.data(), rbsp.size(), true, &sei));
  ASSERT_EQ(sei.messages.size(), 8u);
  EXPECT_TRUE(sei.mdcv.present);
  EXPECT_EQ(sei.mdcv.primariesX[0], 8500);
  EXPECT_DOUBLE_EQ(sei.mdcv.maxLuminanceCdm2(), 1000.0);
  EXPECT_TRUE(sei.cll.present);
  EXPECT_EQ(sei.cll.maxContentLightLevel, 1000);
  EXPECT_EQ(sei.cll.maxPicAverageLightLevel, 400);
  EXPECT_TRUE(sei.hasHdrMetadata());
  EXPECT_TRUE(sei.userDataUnregistered);
  EXPECT_EQ(sei.userDataUnregisteredUuid, std::string(32, '1'));
  EXPECT_NE(sei.userDataUnregisteredText.find("vvenc"), std::string::npos);
  ASSERT_EQ(sei.t35.size(), 1u);
  EXPECT_TRUE(sei.hasCcData());
  EXPECT_EQ(sei.ccPairCount(), 2);
  EXPECT_TRUE(sei.frameFieldInfo.present);
  EXPECT_TRUE(sei.frameFieldInfo.topFieldFirst);
  EXPECT_EQ(sei.frameFieldInfo.sourceScanType, 1);
  EXPECT_TRUE(sei.alternativeTransferCharacteristicsPresent);
  EXPECT_EQ(sei.preferredTransferCharacteristics, 18);
  EXPECT_TRUE(sei.bufferingPeriod);
  EXPECT_TRUE(sei.bp.complete);
  ASSERT_EQ(sei.bp.nalInitialCpbRemovalDelay.size(), 1u);
  EXPECT_EQ(sei.bp.nalInitialCpbRemovalDelay[0], 90000u);
  EXPECT_EQ(sei.bp.nalInitialCpbRemovalOffset[0], 1234u);
  EXPECT_TRUE(sei.picTiming);
  EXPECT_TRUE(sei.pt.parsed);
  EXPECT_EQ(sei.pt.cpbRemovalDelayMinus1, 1u);
  EXPECT_EQ(sei.pt.dpbOutputDelay, 2u);
  EXPECT_EQ(sei.messages[0].name, "mastering_display_colour_volume");

  // suffix: decoded picture hash (MD5, 3 components)
  BitWriter s;
  std::vector<uint8_t> dph = {0, 0};
  for (int c = 0; c < 3; ++c)
    for (int k = 0; k < 16; ++k) dph.push_back(uint8_t(c * 16 + k));
  seiMessage(s, 132, dph);
  trailingBits(s);
  rbsp = s.take();
  VvcSei suffix;
  ASSERT_TRUE(parseVvcSei(rbsp.data(), rbsp.size(), false, &suffix));
  ASSERT_TRUE(suffix.decodedPictureHash.present);
  EXPECT_EQ(suffix.decodedPictureHash.hashType, 0);
  ASSERT_EQ(suffix.decodedPictureHash.values.size(), 3u);
  EXPECT_EQ(suffix.decodedPictureHash.values[0], "000102030405060708090a0b0c0d0e0f");
  EXPECT_STREQ(suffix.decodedPictureHash.hashTypeName(), "MD5");

  // truncated payload
  std::vector<uint8_t> bad = {137, 24, 0x01, 0x02};
  VvcSei t;
  EXPECT_FALSE(parseVvcSei(bad.data(), bad.size(), true, &t));
  ASSERT_EQ(t.messages.size(), 1u);
}

TEST(VvcSei, SeiNalUnitsAttachToPictures) {
  SpsCfg s;
  s.rpls[0] = {Rpl{RplEntry{-1}}};
  s.rpls[1] = {Rpl{}};
  PpsCfg p;
  Stream st;
  st.add(kVvcNalSps, writeSps(s));
  st.add(kVvcNalPps, writePps(p));
  for (int k = 0; k < 2; ++k) {
    BitWriter pre;
    std::vector<uint8_t> ud(16, uint8_t(0xA0 + k));
    const char* txt = "TestEnc 0.1 - options: foo=1 bar=2";
    ud.insert(ud.end(), txt, txt + strlen(txt));
    seiMessage(pre, 5, ud);
    trailingBits(pre);
    st.add(kVvcNalPrefixSei, pre.take());
    PicCfg pic;
    pic.phInSh = true;
    pic.nalType = k == 0 ? kVvcNalIdrNLp : kVvcNalTrail;
    pic.gdrOrIrap = k == 0;
    pic.inter = k != 0;
    pic.pocLsb = k;
    SliceCfg sl;
    sl.type = k == 0 ? 2 : 1;
    pic.slices.push_back(sl);
    addPicture(st, s, p, pic, 1, 1);
    BitWriter suf;
    std::vector<uint8_t> dph = {2, 0x80};  // checksum, single component
    dph.push_back(0xDE);
    dph.push_back(0xAD);
    dph.push_back(0xBE);
    dph.push_back(uint8_t(0xE0 + k));
    seiMessage(suf, 132, dph);
    trailingBits(suf);
    st.add(kVvcNalSuffixSei, suf.take());
  }
  VvcParser parser;
  std::vector<VvcPicture> pics = parseStream(st.es, &parser);
  EXPECT_EQ(parser.parseErrorCount(), 0) << parser.lastError();
  ASSERT_EQ(pics.size(), 2u);
  for (int k = 0; k < 2; ++k) {
    const VvcSei& sei = pics[size_t(k)].sei;
    EXPECT_TRUE(pics[size_t(k)].info.hasSei);
    EXPECT_EQ(sei.messages.size(), 2u);
    EXPECT_EQ(sei.userDataUnregisteredUuid.substr(0, 2), k == 0 ? "a0" : "a1");
    ASSERT_TRUE(sei.decodedPictureHash.present);
    EXPECT_TRUE(sei.decodedPictureHash.singleComponent);
    EXPECT_EQ(sei.decodedPictureHash.values[0], k == 0 ? "deadbee0" : "deadbee1");
  }
}

// ================================================================== robustness

TEST(VvcParser, SliceWithoutParameterSetsOrPictureHeader) {
  SpsCfg s;
  s.rpls[0] = {Rpl{RplEntry{-1}}};
  s.rpls[1] = {Rpl{}};
  PpsCfg p = PpsCfg();
  PicCfg pic;
  pic.nalType = kVvcNalIdrNLp;
  pic.gdrOrIrap = true;
  pic.inter = false;
  pic.slices.push_back(SliceCfg());
  Stream st;
  // slices without SPS/PPS and without the PH NAL
  for (const auto& sl : pic.slices) st.add(pic.nalType, writeSlice(s, p, pic, sl, 1, 1, true));
  VvcParser parser;
  std::vector<VvcPicture> pics = parseStream(st.es, &parser);
  EXPECT_GT(parser.parseErrorCount(), 0);
  ASSERT_EQ(pics.size(), 1u);
  EXPECT_EQ(pics[0].info.type, mats::PictureType::Unknown);
  EXPECT_TRUE(pics[0].info.flags & kPicParseError);
}

TEST(VvcParser, TruncatedAndCorruptedNalUnitsDoNotCrash) {
  std::vector<uint8_t> es = buildRaStream();
  std::mt19937 rng(42);
  for (int iter = 0; iter < 200; ++iter) {
    std::vector<uint8_t> c = es;
    int flips = 1 + int(rng() % 20);
    for (int k = 0; k < flips; ++k) c[rng() % c.size()] ^= uint8_t(1u << (rng() % 8));
    if (iter % 3 == 0) c.resize(rng() % c.size());
    VvcParser parser;
    std::vector<VvcPicture> pics = parseStream(c, &parser, 1 + rng() % 500);
    for (const auto& p : pics) {
      (void)p.toJson().dump();
    }
    (void)parser.headersJson().dump();
    NameValueList params;
    parser.encoderParameters(&params);
  }
  // pure noise
  std::vector<uint8_t> noise(20000);
  for (auto& b : noise) b = uint8_t(rng());
  VvcParser parser;
  parseStream(noise, &parser);
  SUCCEED();
}

// ================================================================== VideoEsAnalyzer integration

TEST(VvcAnalyzer, DetectsVvcAndBuildsGopStats) {
  std::vector<uint8_t> es = buildRaStream();
  StreamFormat fmt = StreamFormat::Unknown;
  EXPECT_EQ(detectVideoCodec(es.data(), es.size(), &fmt), CodecId::VVC);
  VideoEsAnalyzer a;
  a.feed(es.data(), es.size());
  a.flush();
  EXPECT_EQ(a.codec(), CodecId::VVC);
  ASSERT_NE(a.vvc(), nullptr);
  EXPECT_EQ(a.pictureCount(), 12);
  EXPECT_EQ(a.width(), 1920);
  EXPECT_EQ(a.height(), 1080);
  EXPECT_EQ(a.parseErrorCount(), 0);
  GopStats g = a.gopStats();
  EXPECT_EQ(g.idrCount, 1);
  EXPECT_EQ(g.keyFrameCount, 2);  // IDR + CRA
  EXPECT_EQ(g.gopCount, 2);
  EXPECT_TRUE(g.hasBFrames);
  EXPECT_EQ(g.pattern.substr(0, 4), "IPBB");
  // display order from POC
  const std::vector<PictureInfo>& pics = a.pictures();
  ASSERT_EQ(pics.size(), 12u);
  EXPECT_EQ(pics[4].poc, 1);
  // chunked feeding identical
  VideoEsAnalyzer b;
  for (size_t pos = 0; pos < es.size(); pos += 7) b.feed(es.data() + pos, std::min<size_t>(7, es.size() - pos));
  b.flush();
  ASSERT_EQ(b.pictures().size(), pics.size());
  for (size_t i = 0; i < pics.size(); ++i) {
    EXPECT_EQ(b.pictures()[i].toJson().dump(), pics[i].toJson().dump());
  }
  EXPECT_EQ(a.headersJson().dump(), b.headersJson().dump());
  NameValueList params = a.encoderParameters();
  EXPECT_FALSE(params.empty());
}

// ================================================================== syntax tracing (SyntaxTraceVvc.cpp)

namespace {

int countNamed(const SyntaxElement& e, const std::string& name) {
  int n = e.name == name ? 1 : 0;
  for (const auto& c : e.children) n += countNamed(c, name);
  return n;
}

int64_t lastLeafEnd(const SyntaxElement& e) {
  int64_t end = 0;
  for (const auto& c : e.children) {
    if (!c.isStructure && !c.derived) end = std::max(end, c.bitOffset + c.bitLength);
    end = std::max(end, lastLeafEnd(c));
  }
  return end;
}

int countUntraced(const SyntaxElement& e) {
  bool expected = e.name == "slice_data() (not traced)" || e.name.find("alf filter data") == 0;
  int n = (!expected && e.name.find("not traced") != std::string::npos) ? 1 : 0;
  for (const auto& c : e.children) n += countUntraced(c);
  return n;
}

void collectNamed(const SyntaxElement& e, const std::string& name, std::vector<const SyntaxElement*>* out) {
  if (e.name == name) out->push_back(&e);
  for (const auto& c : e.children) collectNamed(c, name, out);
}

// VPS + DCI + OPI + AUD + APS (LMCS, ALF) + prefix SEI (buffering period, pic timing, MDCV) + suffix SEI around
// the picture-header-in-slice-header stream configuration.
std::vector<uint8_t> buildMiscStream() {
  Stream st;
  {
    BitWriter o;
    o.u(1, 1);
    o.u(1, 0);
    o.ue(0);
    o.u(1, 0);
    trailingBits(o);
    st.add(kVvcNalOpi, o.take());
  }
  {
    BitWriter d;
    d.u(4, 0);
    d.u(4, 0);
    writePtl(d, true, 0, 1, false, 83, true, true, {}, {});
    d.u(1, 0);
    trailingBits(d);
    st.add(kVvcNalDci, d.take());
  }
  {
    BitWriter w;
    w.u(4, 1);
    w.u(6, 0);
    w.u(3, 0);
    w.u(6, 0);
    w.byteAlign(0);
    writePtl(w, true, 0, 1, false, 83, true, false, {}, {});
    w.u(1, 0);
    w.u(1, 0);
    trailingBits(w);
    st.add(kVvcNalVps, w.take());
  }
  SpsCfg s;
  s.vpsId = 1;
  s.rpls[0] = {Rpl{RplEntry{-1}}};
  s.rpls[1] = {Rpl{}};
  PpsCfg p;
  st.add(kVvcNalSps, writeSps(s));
  st.add(kVvcNalPps, writePps(p));
  {
    BitWriter l;  // LMCS APS id 1
    l.u(3, 1);
    l.u(5, 1);
    l.u(1, 1);
    l.ue(0);
    l.ue(0);
    l.ue(2);
    for (int i = 0; i <= 15; ++i) {
      l.u(3, uint64_t(i % 4));
      if (i % 4) l.u(1, i & 1);
    }
    l.u(3, 1);
    l.u(1, 0);
    l.u(1, 0);
    trailingBits(l);
    st.add(kVvcNalPrefixAps, l.take());
    BitWriter a;  // ALF APS id 0 (coefficients opaque)
    a.u(3, 0);
    a.u(5, 0);
    a.u(1, 1);
    a.u(1, 1);
    a.u(1, 0);
    a.u(1, 0);
    a.u(1, 0);
    for (int i = 0; i < 20; ++i) a.u(8, uint64_t(i + 1));
    trailingBits(a);
    st.add(kVvcNalPrefixAps, a.take());
  }
  for (int k = 0; k < 2; ++k) {
    BitWriter aud;
    aud.u(1, k == 0 ? 1 : 0);
    aud.u(3, k == 0 ? 0 : 1);
    trailingBits(aud);
    st.add(kVvcNalAud, aud.take());
    BitWriter sei;
    if (k == 0) {
      BitWriter b;
      b.u(1, 1);
      b.u(1, 0);
      b.u(5, 15);
      b.u(5, 15);
      b.u(5, 15);
      b.u(1, 0);
      b.u(1, 0);
      b.u(1, 0);
      b.u(16, 0);
      b.u(3, 0);
      b.ue(0);
      b.u(16, 4500);
      b.u(16, 0);
      b.u(1, 0);
      b.byteAlign(0);
      seiMessage(sei, 0, b.take());
    }
    BitWriter t;
    t.u(16, uint64_t(k));
    t.u(16, 3);
    t.byteAlign(0);
    seiMessage(sei, 1, t.take());
    seiMessage(sei, 144, {0x01, 0x00, 0x00, 0x80});
    trailingBits(sei);
    st.add(kVvcNalPrefixSei, sei.take());
    PicCfg pic;
    pic.phInSh = true;
    pic.nalType = k == 0 ? kVvcNalIdrNLp : kVvcNalTrail;
    pic.gdrOrIrap = k == 0;
    pic.inter = k != 0;
    pic.pocLsb = k;
    SliceCfg sl;
    sl.type = k == 0 ? 2 : 1;
    pic.slices.push_back(sl);
    addPicture(st, s, p, pic, 1, 1);
    BitWriter suf;
    seiMessage(suf, 132, {1, 0, 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC});
    trailingBits(suf);
    st.add(kVvcNalSuffixSei, suf.take());
  }
  st.add(kVvcNalEos, {});
  return st.es;
}

}  // namespace

TEST(VvcSyntaxTrace, AllSyntheticStreamsTraceCleanly) {
  const std::pair<const char*, std::vector<uint8_t>> streams[] = {
      {"ra", buildRaStream()},         {"phinsh", buildPhInShStream()}, {"cra_gdr", buildCraGdrStream()},
      {"raster", buildRasterStream()}, {"subpic", buildSubpicStream()}, {"rplinph", buildRplInPhStream()},
      {"wp", buildWpStream()},         {"misc", buildMiscStream()}};
  for (const auto& sp : streams) {
    SCOPED_TRACE(sp.first);
    const std::vector<uint8_t>& es = sp.second;
    // parser reference values (per slice, stream order)
    VvcParser parser;
    std::vector<VvcPicture> pics = parseStream(es, &parser);
    EXPECT_EQ(parser.parseErrorCount(), 0) << parser.lastError();
    std::vector<const VvcSliceHeader*> slices;
    for (const auto& pic : pics)
      for (const auto& sl : pic.slices) slices.push_back(&sl);
    std::vector<SyntaxUnit> units = scanSyntaxUnits(CodecId::VVC, StreamFormat::AnnexB, es.data(), es.size());
    ASSERT_FALSE(units.empty());
    SyntaxTracer tracer(CodecId::VVC);
    size_t sliceIdx = 0;
    for (const auto& u : units) {
      SCOPED_TRACE(syntaxUnitSyntaxName(CodecId::VVC, u));
      SyntaxElement root;
      Status st = tracer.trace(u, es.data() + u.offset, u.size, &root);
      EXPECT_TRUE(st.ok()) << st.message();
      const SyntaxElement* err = root.find("error");
      EXPECT_EQ(err, nullptr) << (err ? err->value : "");
      // every bit of the unit is covered by a traced element (ending with rbsp_trailing_bits / slice data)
      EXPECT_EQ(lastLeafEnd(root), int64_t(u.size) * 8);
      EXPECT_EQ(countUntraced(root), 0) << root.toJson().dump();
      if (u.isVcl) {
        ASSERT_LT(sliceIdx, slices.size());
        const VvcSliceHeader& sh = *slices[sliceIdx++];
        const SyntaxElement* one = root.find("alignment_bit_equal_to_one");
        ASSERT_NE(one, nullptr);
        EXPECT_EQ(one->numeric, 1);
        const SyntaxElement* nep = root.find("NumEntryPoints");
        ASSERT_NE(nep, nullptr);
        EXPECT_EQ(nep->value, std::to_string(sh.numEntryPoints));
        std::vector<const SyntaxElement*> offs;
        collectNamed(root, "sh_entry_point_offset_minus1[0]", &offs);
        EXPECT_EQ(offs.empty(), sh.numEntryPoints == 0);
        const SyntaxElement* qp = root.find("SliceQpY");
        ASSERT_NE(qp, nullptr);
        EXPECT_EQ(qp->value, std::to_string(sh.sliceQpY));
        ASSERT_NE(root.find("slice_data() (not traced)"), nullptr);
      } else if (u.type == kVvcNalSps) {
        ASSERT_NE(root.find("sps_log2_ctu_size_minus5"), nullptr);
        ASSERT_NE(root.find("rbsp_trailing_bits()"), nullptr);
        EXPECT_EQ(root.find("sps_pic_width_max_in_luma_samples")->numeric, int64_t(parser.sps(0)->picWidthMaxInLumaSamples));
      } else if (u.type == kVvcNalPps || u.type == kVvcNalVps || u.type == kVvcNalPh || u.type == kVvcNalDci ||
                 u.type == kVvcNalOpi || u.type == kVvcNalAud) {
        ASSERT_NE(root.find("rbsp_trailing_bits()"), nullptr);
      }
    }
    EXPECT_EQ(sliceIdx, slices.size());
  }
}
