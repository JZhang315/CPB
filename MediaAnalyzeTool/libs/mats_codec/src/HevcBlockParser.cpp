// HevcBlockParser: NAL handling, picture assembly, POC / RPS / reference lists, motion field store.
#include "mats/codec/HevcBlockParser.h"

#include <algorithm>
#include <utility>

#include "HevcMvDerivation.h"
#include "HevcSliceData.h"

namespace mats {
namespace codec {

namespace {

bool isIrap(int t) { return t >= kHevcNalBlaWLp && t <= 23; }
bool isIdr(int t) { return t == kHevcNalIdrWRadl || t == kHevcNalIdrNLp; }
bool isBla(int t) { return t >= kHevcNalBlaWLp && t <= kHevcNalBlaNLp; }
bool isSubLayerNonRef(int t) { return t <= 14 && (t % 2) == 0; }
bool isRaslOrRadl(int t) { return t >= kHevcNalRadlN && t <= kHevcNalRaslR; }

// Raw NAL positions (header included) of emulation prevention bytes removed by removeEmulationPrevention().
void findEpbPositions(const uint8_t* raw, size_t size, size_t headerSize, std::vector<size_t>* out) {
  out->clear();
  int zeros = 0;
  for (size_t i = headerSize; i < size; ++i) {
    uint8_t b = raw[i];
    if (zeros >= 2 && b == 0x03 && (i + 1 >= size || raw[i + 1] <= 0x03)) {
      out->push_back(i);
      zeros = 0;
      continue;
    }
    zeros = (b == 0) ? zeros + 1 : 0;
  }
}

// Range / SCC extension syntax is only interpreted for profiles that allow it (general_profile_idc >= 4 or a
// matching compatibility flag), like the reference decoders do; older streams carry reserved extension data there.
void sanitizeParameterSets(HevcSps* sps, HevcPps* pps) {
  const HevcProfileTierLevel& ptl = sps->ptl;
  bool ext = ptl.generalProfileIdc >= 4;
  for (int j = 4; j < 32 && !ext; ++j)
    if ((ptl.generalProfileCompatibilityFlags >> (31 - j)) & 1u) ext = true;
  if (ext) return;
  HevcSps def;
  sps->transformSkipRotationEnabled = def.transformSkipRotationEnabled;
  sps->transformSkipContextEnabled = def.transformSkipContextEnabled;
  sps->implicitRdpcmEnabled = def.implicitRdpcmEnabled;
  sps->explicitRdpcmEnabled = def.explicitRdpcmEnabled;
  sps->extendedPrecisionProcessing = def.extendedPrecisionProcessing;
  sps->intraSmoothingDisabled = def.intraSmoothingDisabled;
  sps->highPrecisionOffsetsEnabled = def.highPrecisionOffsetsEnabled;
  sps->persistentRiceAdaptationEnabled = def.persistentRiceAdaptationEnabled;
  sps->cabacBypassAlignmentEnabled = def.cabacBypassAlignmentEnabled;
  sps->sccCurrPicRefEnabled = def.sccCurrPicRefEnabled;
  sps->paletteModeEnabled = def.paletteModeEnabled;
  sps->motionVectorResolutionControlIdc = def.motionVectorResolutionControlIdc;
  sps->intraBoundaryFilteringDisabled = def.intraBoundaryFilteringDisabled;
  if (pps) {
    HevcPps pdef;
    pps->log2MaxTransformSkipBlockSize = pdef.log2MaxTransformSkipBlockSize;
    pps->crossComponentPredictionEnabled = pdef.crossComponentPredictionEnabled;
    pps->chromaQpOffsetListEnabled = pdef.chromaQpOffsetListEnabled;
    pps->diffCuChromaQpOffsetDepth = pdef.diffCuChromaQpOffsetDepth;
    pps->cbQpOffsetList.clear();
    pps->crQpOffsetList.clear();
    pps->log2SaoOffsetScaleLuma = pdef.log2SaoOffsetScaleLuma;
    pps->log2SaoOffsetScaleChroma = pdef.log2SaoOffsetScaleChroma;
    pps->ppsCurrPicRefEnabled = pdef.ppsCurrPicRefEnabled;
  }
}

}  // namespace

HevcBlockParser::HevcBlockParser() : HevcBlockParser(Options()) {}
HevcBlockParser::HevcBlockParser(const Options& options) : opt_(options) {}
HevcBlockParser::~HevcBlockParser() = default;

const HevcSps* HevcBlockParser::sps(int id) const {
  auto it = sps_.find(id);
  return it == sps_.end() ? nullptr : &it->second;
}
const HevcPps* HevcBlockParser::pps(int id) const {
  auto it = pps_.find(id);
  return it == pps_.end() ? nullptr : &it->second;
}

void HevcBlockParser::reset() {
  sps_.clear();
  pps_.clear();
  counters_ = Counters();
  streamStats_ = HevcBlockStats();
  lastError_.clear();
  ready_.clear();
  splitter_.reset();
  pic_.reset();
  cur_.reset();
  haveIndependent_ = false;
  prevTid0PocLsb_ = prevTid0PocMsb_ = 0;
  firstPicture_ = true;
  afterEos_ = false;
  decodeIndex_ = 0;
  dpbPocs_.clear();
  motion_.clear();
}

Status HevcBlockParser::feedNal(const uint8_t* data, size_t size, int64_t streamOffset) {
  NalUnit nal;
  if (!data || !parseNalUnit(NalCodec::HEVC, data, size, &nal)) {
    ++counters_.nalUnits;
    setError("NAL unit too short");
    return Status::Error(lastError_);
  }
  nal.streamOffset = streamOffset;
  return feedNal(nal);
}

Status HevcBlockParser::feedNal(const NalUnit& nal) {
  ++counters_.nalUnits;
  if (nal.layerId != 0) return Status::Ok();
  if (nal.forbiddenZeroBit) {
    setError("forbidden_zero_bit set");
    return Status::Error(lastError_);
  }
  switch (nal.type) {
    case kHevcNalSps: {
      HevcSps s;
      if (!HevcParser::parseSps(nal.rbsp.data(), nal.rbsp.size(), &s) || !s.valid) {
        setError("SPS parse error");
        return Status::Error(lastError_);
      }
      sps_[s.spsId] = s;
      return Status::Ok();
    }
    case kHevcNalPps: {
      HevcPps p;
      if (!HevcParser::parsePps(nal.rbsp.data(), nal.rbsp.size(), &p) || !p.valid) {
        setError("PPS parse error");
        return Status::Error(lastError_);
      }
      pps_[p.ppsId] = p;
      return Status::Ok();
    }
    case kHevcNalEos:
      finishPicture();
      afterEos_ = true;
      return Status::Ok();
    case kHevcNalEob:
      finishPicture();
      afterEos_ = true;
      return Status::Ok();
    case kHevcNalAud:
      finishPicture();
      return Status::Ok();
    default:
      break;
  }
  if (nal.isVcl()) {
    if (nal.type > 21) return Status::Ok();  // reserved VCL types
    return handleSlice(nal);
  }
  return Status::Ok();
}

void HevcBlockParser::feedAnnexB(const uint8_t* data, size_t size) {
  splitter_.feed(data, size, [this](const AnnexBSplitter::Output& o) {
    feedNal(o.data.data(), o.data.size(), o.offset);
  });
}

void HevcBlockParser::flush() {
  splitter_.flush([this](const AnnexBSplitter::Output& o) { feedNal(o.data.data(), o.data.size(), o.offset); });
  finishPicture();
}

bool HevcBlockParser::popPicture(HevcPictureBlocks* out) {
  if (ready_.empty()) return false;
  if (out) *out = std::move(ready_.front());
  ready_.pop_front();
  return true;
}

void HevcBlockParser::emitPicture(HevcPictureBlocks&& pic) {
  ++counters_.pictures;
  if (opt_.accumulateStats) streamStats_.addPicture(pic);
  if (callback_) {
    callback_(pic);
    return;
  }
  ready_.push_back(std::move(pic));
  while (opt_.maxQueuedPictures && ready_.size() > opt_.maxQueuedPictures) {
    ready_.pop_front();
    ++counters_.droppedPictures;
  }
}

void HevcBlockParser::finishPicture() {
  if (!cur_ || !pic_) {
    cur_.reset();
    return;
  }
  HevcPictureBlocks& p = *cur_;
  p.complete = !p.ctuIndexByRs.empty() &&
               std::find(p.ctuIndexByRs.begin(), p.ctuIndexByRs.end(), -1) == p.ctuIndexByRs.end();
  p.syncOk = !p.slices.empty();
  for (const HevcSliceBlockInfo& s : p.slices) p.syncOk = p.syncOk && s.syncOk;
  if (!p.complete) p.errors.push_back("picture incomplete: not every CTU was parsed");
  // store the motion field for TMVP of later pictures
  auto mf = std::make_shared<hevc::MotionField>();
  mf->poc = pic_->poc;
  mf->w16 = (pic_->width + 15) >> 4;
  mf->h16 = (pic_->height + 15) >> 4;
  mf->field = std::move(pic_->colField);
  for (auto it = motion_.begin(); it != motion_.end();)
    it = ((*it)->poc == mf->poc) ? motion_.erase(it) : it + 1;
  motion_.push_back(mf);
  if (std::find(dpbPocs_.begin(), dpbPocs_.end(), pic_->poc) == dpbPocs_.end()) dpbPocs_.push_back(pic_->poc);
  // keep only fields of pictures still in the DPB (RPS marking), bounded
  for (auto it = motion_.begin(); it != motion_.end();) {
    bool keep = std::find(dpbPocs_.begin(), dpbPocs_.end(), (*it)->poc) != dpbPocs_.end();
    it = keep ? it + 1 : motion_.erase(it);
  }
  while (motion_.size() > std::max<size_t>(opt_.maxMotionFields, 1)) motion_.pop_front();
  pic_.reset();
  HevcPictureBlocks out = std::move(*cur_);
  cur_.reset();
  haveIndependent_ = false;
  emitPicture(std::move(out));
}

Status HevcBlockParser::handleSlice(const NalUnit& nal) {
  ++counters_.slices;
  HevcSliceHeader sh;
  // Parameter sets as seen by this parser: extension syntax not allowed by the profile is ignored.
  HevcSps spsSan;
  HevcPps ppsSan;
  auto spsLookup = [this, &spsSan](int id) -> const HevcSps* {
    const HevcSps* s = sps(id);
    if (!s) return nullptr;
    spsSan = *s;
    sanitizeParameterSets(&spsSan, nullptr);
    return &spsSan;
  };
  auto ppsLookup = [this, &ppsSan](int id) -> const HevcPps* {
    const HevcPps* p = pps(id);
    if (!p) return nullptr;
    ppsSan = *p;
    const HevcSps* s = sps(p->spsId);
    if (s) {
      HevcSps tmp = *s;
      sanitizeParameterSets(&tmp, &ppsSan);
    }
    return &ppsSan;
  };
  if (!HevcParser::parseSliceHeader(nal, spsLookup, ppsLookup, &sh)) {
    ++counters_.slicesSkipped;
    setError("slice header parse error (or missing SPS/PPS)");
    if (cur_) cur_->errors.push_back(lastError_);
    return Status::Error(lastError_);
  }
  const HevcPps* ppsP = ppsLookup(sh.ppsId);
  const HevcSps* spsP = ppsP ? spsLookup(ppsP->spsId) : nullptr;
  if (!ppsP || !spsP) {
    ++counters_.slicesSkipped;
    setError("missing parameter sets");
    return Status::Error(lastError_);
  }
  if (sh.firstSliceSegmentInPic) finishPicture();
  if (!cur_) {
    if (!sh.firstSliceSegmentInPic || sh.dependentSliceSegment) {
      ++counters_.slicesSkipped;
      setError("slice segment without the first slice segment of its picture");
      return Status::Error(lastError_);
    }
    // ---- new picture: POC (8.3.1)
    const bool irap = isIrap(nal.type);
    const bool noRaslOutputFlag = irap && (isIdr(nal.type) || isBla(nal.type) || firstPicture_ || afterEos_);
    const int32_t maxLsb = int32_t(1) << spsP->log2MaxPicOrderCntLsb;
    int32_t lsb = int32_t(sh.slicePicOrderCntLsb);
    int32_t msb;
    if (irap && noRaslOutputFlag) {
      msb = 0;
    } else if (lsb < prevTid0PocLsb_ && (prevTid0PocLsb_ - lsb) >= maxLsb / 2) {
      msb = prevTid0PocMsb_ + maxLsb;
    } else if (lsb > prevTid0PocLsb_ && (lsb - prevTid0PocLsb_) > maxLsb / 2) {
      msb = prevTid0PocMsb_ - maxLsb;
    } else {
      msb = prevTid0PocMsb_;
    }
    const int32_t poc = msb + lsb;
    if (nal.temporalId == 0 && !isRaslOrRadl(nal.type) && !isSubLayerNonRef(nal.type)) {
      prevTid0PocLsb_ = lsb;
      prevTid0PocMsb_ = msb;
    }
    if (irap && noRaslOutputFlag) {
      dpbPocs_.clear();
      motion_.clear();
    }
    firstPicture_ = false;
    afterEos_ = false;
    // RPS marking (8.3.2): keep only referenced pictures
    {
      hevc::RpsResult rps;
      hevc::deriveRps(*spsP, sh, poc, dpbPocs_, &rps);
      std::vector<int32_t> keep;
      for (const auto* v : {&rps.stCurrBefore, &rps.stCurrAfter, &rps.stFoll, &rps.ltCurr, &rps.ltFoll})
        for (int32_t p : *v)
          if (std::find(dpbPocs_.begin(), dpbPocs_.end(), p) != dpbPocs_.end()) keep.push_back(p);
      if (!isIdr(nal.type)) dpbPocs_ = keep;
      else dpbPocs_.clear();
    }
    pic_.reset(new hevc::PicContext());
    std::string err;
    cur_.reset(new HevcPictureBlocks());
    HevcPictureBlocks& p = *cur_;
    p.decodeIndex = decodeIndex_++;
    p.poc = poc;
    p.nalType = nal.type;
    p.sliceType = sh.sliceType;
    if (!pic_->setup(*spsP, *ppsP, &err)) {
      p.errors.push_back(err);
      pic_.reset();
    } else {
      pic_->poc = poc;
      p.width = pic_->width;
      p.height = pic_->height;
      p.ctbLog2Size = pic_->ctbLog2;
      p.minCbLog2Size = pic_->minCbLog2;
      p.picWidthInCtbs = pic_->widthCtbs;
      p.picHeightInCtbs = pic_->heightCtbs;
      p.bitDepthLuma = spsP->bitDepthLuma;
      p.bitDepthChroma = spsP->bitDepthChroma;
      p.chromaFormatIdc = spsP->chromaFormatIdc;
      p.numTileColumns = int(pic_->colBd.size()) - 1;
      p.numTileRows = int(pic_->rowBd.size()) - 1;
      p.ctuIndexByRs.assign(size_t(pic_->sizeCtbs), -1);
      p.ctus.reserve(size_t(pic_->sizeCtbs));
      p.cus.reserve(size_t(pic_->sizeCtbs) * 8);
      p.pus.reserve(size_t(pic_->sizeCtbs) * 8);
      p.tus.reserve(size_t(pic_->sizeCtbs) * 8);
      if (opt_.keepCandidates) p.candidates.reserve(size_t(pic_->sizeCtbs) * 16);
    }
  }
  HevcPictureBlocks& p = *cur_;
  p.slices.emplace_back();
  HevcSliceBlockInfo& info = p.slices.back();
  info.segmentIdx = int(p.slices.size()) - 1;
  info.nalType = nal.type;
  info.dependent = sh.dependentSliceSegment;
  info.segmentAddress = sh.sliceSegmentAddress;
  info.streamOffset = nal.streamOffset;
  if (!pic_) {
    info.error = p.errors.empty() ? "picture setup failed" : p.errors.front();
    info.unsupported = true;
    ++counters_.slicesUnsupported;
    return Status::Error(info.error);
  }
  if (sh.ppsId != pic_->pps.ppsId || ppsP->spsId != pic_->sps.spsId) {
    // a different PPS within one picture is legal; geometry must match
    if (ppsP->tilesEnabled != pic_->pps.tilesEnabled || ppsP->entropyCodingSyncEnabled != pic_->pps.entropyCodingSyncEnabled) {
      info.error = "PPS change inside a picture is not supported";
      ++counters_.slicesUnsupported;
      info.unsupported = true;
      return Status::Error(info.error);
    }
  }
  // complete header of dependent slice segments
  if (sh.dependentSliceSegment) {
    if (!haveIndependent_) {
      info.error = "dependent slice segment without independent slice segment";
      ++counters_.slicesSkipped;
      return Status::Error(info.error);
    }
    HevcSliceHeader full = lastIndependent_;
    full.nalType = sh.nalType;
    full.temporalId = sh.temporalId;
    full.firstSliceSegmentInPic = sh.firstSliceSegmentInPic;
    full.dependentSliceSegment = true;
    full.sliceSegmentAddress = sh.sliceSegmentAddress;
    full.numEntryPointOffsets = sh.numEntryPointOffsets;
    full.offsetLenMinus1 = sh.offsetLenMinus1;
    full.entryPointOffsetMinus1 = sh.entryPointOffsetMinus1;
    full.sliceSegmentHeaderExtensionLength = sh.sliceSegmentHeaderExtensionLength;
    full.headerBits = sh.headerBits;
    sh = full;
  } else {
    lastIndependent_ = sh;
    haveIndependent_ = true;
    sliceAddrRs_ = sh.sliceSegmentAddress;
  }
  info.sliceType = sh.sliceType;
  info.sliceQpY = sh.sliceQpY;
  info.sliceAddrRs = sliceAddrRs_;

  // unsupported tools
  const HevcSps& s = pic_->sps;
  const HevcPps& pp = *ppsP;
  std::string unsupported;
  if (s.separateColourPlane) unsupported = "separate_colour_plane_flag";
  else if (s.paletteModeEnabled || s.sccCurrPicRefEnabled || pp.ppsCurrPicRefEnabled) unsupported = "SCC tools";
  else if (s.extendedPrecisionProcessing) unsupported = "extended_precision_processing_flag";
  else if (s.cabacBypassAlignmentEnabled) unsupported = "cabac_bypass_alignment_enabled_flag";
  else if (s.motionVectorResolutionControlIdc != 0) unsupported = "motion_vector_resolution_control_idc";
  if (!unsupported.empty()) {
    info.unsupported = true;
    info.error = "unsupported: " + unsupported;
    ++counters_.slicesUnsupported;
    return Status::Error(info.error);
  }
  // the slice data parser uses this slice's PPS (QP offsets, flags)
  pic_->pps = pp;

  // reference lists
  hevc::SliceContext sc;
  sc.sh = sh;
  sc.sliceAddrRs = sliceAddrRs_;
  if (sh.sliceType != 2) {
    HevcRefListOverride ov;
    if (refListProvider_ && refListProvider_(sh, pic_->poc, &ov)) {
      for (int X = 0; X < 2; ++X) {
        sc.refs.num[X] = int(std::min<size_t>(ov.poc[X].size(), hevc::kMaxRefs));
        for (int i = 0; i < sc.refs.num[X]; ++i) {
          sc.refs.poc[X][i] = ov.poc[X][size_t(i)];
          sc.refs.isLongTerm[X][i] = size_t(i) < ov.isLongTerm[X].size() && ov.isLongTerm[X][size_t(i)];
        }
      }
    } else {
      hevc::RpsResult rps;
      hevc::deriveRps(s, sh, pic_->poc, dpbPocs_, &rps);
      hevc::buildRefLists(sh, rps, &sc.refs);
      if (!rps.missing.empty()) {
        ++counters_.missingReferences;
        p.errors.push_back("slice references pictures that were not decoded (POC " + std::to_string(rps.missing.front()) + ")");
      }
    }
    for (int X = 0; X < 2; ++X)
      for (int i = 0; i < sc.refs.num[X]; ++i) {
        info.refPocList[X].push_back(sc.refs.poc[X][i]);
        info.refIsLongTerm[X].push_back(sc.refs.isLongTerm[X][i] ? 1 : 0);
      }
    sc.noBackwardPred = true;
    for (int X = 0; X < 2; ++X)
      for (int i = 0; i < sc.refs.num[X]; ++i)
        if (sc.refs.poc[X][i] > pic_->poc) sc.noBackwardPred = false;
    if (sh.sliceTemporalMvpEnabled) {
      const int X = (sh.sliceType == 0 && !sh.collocatedFromL0) ? 1 : 0;
      if (sh.collocatedRefIdx < sc.refs.num[X]) {
        sc.colPoc = sc.refs.poc[X][sh.collocatedRefIdx];
        info.collocatedPoc = sc.colPoc;
        for (const auto& mf : motion_)
          if (mf->poc == sc.colPoc && mf->w16 == ((pic_->width + 15) >> 4) && mf->h16 == ((pic_->height + 15) >> 4))
            sc.colPic = mf.get();
      }
      info.collocatedAvailable = sc.colPic != nullptr;
      if (!sc.colPic) {
        ++counters_.missingCollocated;
        p.errors.push_back("collocated picture motion field unavailable (temporal candidates treated as unavailable)");
      }
    }
  }

  // slice data
  const size_t dataStart = sh.headerBits / 8;
  std::vector<size_t> epb;
  const std::vector<size_t>* epbPtr = nullptr;
  if (nal.raw && nal.rawSize > size_t(nal.headerSize)) {
    findEpbPositions(nal.raw, nal.rawSize, size_t(nal.headerSize), &epb);
    epbPtr = &epb;
  }
  bool ok = hevc::decodeSliceData(*pic_, sc, nal.rbsp.data(), nal.rbsp.size(), dataStart, epbPtr, opt_.keepCandidates,
                                  &p, &info);
  if (info.parsed) ++counters_.slicesParsed;
  if (info.syncOk) ++counters_.slicesInSync;
  if (!ok) {
    ++counters_.slicesFailed;
    setError(info.error);
    return Status::Error(info.error);
  }
  if (!info.syncOk) {
    setError(info.error);
    return Status::Error(info.error);
  }
  return Status::Ok();
}

bool HevcBlockParser::parseAnnexB(const uint8_t* data, size_t size, std::vector<HevcPictureBlocks>* out,
                                  Counters* counters, const Options& options) {
  HevcBlockParser parser(options);
  parser.setPictureCallback([out](HevcPictureBlocks& p) {
    if (out) out->push_back(std::move(p));
  });
  parser.feedAnnexB(data, size);
  parser.flush();
  if (counters) *counters = parser.counters();
  return parser.counters().slices > 0 && parser.counters().slicesFailed == 0;
}

}  // namespace codec
}  // namespace mats
