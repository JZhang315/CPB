// VideoEsAnalyzer extension: stream viewer units / syntax trees, DPB snapshots, CPB simulation inputs and
// picture level statistics. Fed by hooks in VideoEsAnalyzer.cpp (backend feed / pop, onPicture, flush).
#include <algorithm>
#include <iterator>

#include "AnalyzerExtras.h"
#include "mats/codec/Av1Parser.h"
#include "mats/codec/H264Parser.h"
#include "mats/codec/HevcParser.h"
#include "mats/codec/Mpeg2VideoParser.h"
#include "mats/codec/VideoEsAnalyzer.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

namespace {

bool unitCodec(CodecId c) {
  return c == CodecId::H264 || c == CodecId::HEVC || c == CodecId::VVC || c == CodecId::MPEG2Video ||
         c == CodecId::MPEG1Video || c == CodecId::AV1;
}

}  // namespace

// ------------------------------------------------------------------------------------------ AnalyzerExtras

AnalyzerExtras::AnalyzerExtras(const VideoEsAnalyzer* o, CodecId c, StreamFormat f) : owner(o), codec(c), format(f) {}
AnalyzerExtras::~AnalyzerExtras() = default;

void AnalyzerExtras::addUnits(std::vector<SyntaxUnitScanner::Output>& out) {
  for (auto& o : out) {
    if (!o.bytes.empty()) contextUnits.emplace_back(o.unit, std::move(o.bytes));
    units.push_back(o.unit);
  }
  out.clear();
  if (maxUnits > 0 && units.size() > maxUnits + 4096) {
    size_t drop = units.size() - maxUnits;
    units.erase(units.begin(), units.begin() + std::ptrdiff_t(drop));
  }
}

void AnalyzerExtras::scan(const uint8_t* data, size_t size) {
  if (!collectUnits || !unitCodec(codec)) return;
  if (!scanner) {
    StreamFormat f = format;
    if (codec == CodecId::AV1 && f != StreamFormat::Ivf && f != StreamFormat::Av1AnnexB &&
        f != StreamFormat::Av1LowOverhead) {
      f = owner->av1() ? owner->av1()->format() : StreamFormat::Unknown;
      if (f == StreamFormat::Unknown) {
        if (scanPending.size() < (size_t(16) << 20)) scanPending.insert(scanPending.end(), data, data + size);
        return;
      }
    }
    scanner.reset(new SyntaxUnitScanner(codec, f));
    if (!scanPending.empty()) {
      std::vector<uint8_t> pending = std::move(scanPending);
      scanPending.clear();
      std::vector<SyntaxUnitScanner::Output> out;
      scanner->feed(pending.data(), pending.size(), &out);
      addUnits(out);
    }
  }
  std::vector<SyntaxUnitScanner::Output> out;
  scanner->feed(data, size, &out);
  addUnits(out);
}

void AnalyzerExtras::onBytes(const uint8_t* data, size_t size) {
  if (retainBytes && !retainedTruncated) {
    if (retained.size() + size <= maxRetainedBytes) retained.insert(retained.end(), data, data + size);
    else retainedTruncated = true;
  }
  bytesSeen += int64_t(size);
  scan(data, size);
}

void AnalyzerExtras::onH264(const H264Picture& pic, PictureInfo* info) {
  const H264Parser* parser = owner->h264();
  const H264Sps* sps = parser ? parser->sps(pic.spsId) : nullptr;
  if (sps) {
    bitDepth = sps->bitDepthLuma;
    chromaFormatIdc = sps->chromaFormatIdc;
  }
  CpbPictureInput in;
  const H264BufferingPeriod& bp = pic.sei.bufferingPeriod;
  if (bp.present) {
    const auto& v = !bp.nal.empty() ? bp.nal : bp.vcl;
    if (!v.empty()) {
      in.hasBufferingPeriod = true;
      in.initialCpbRemovalDelay = v[0].initialCpbRemovalDelay;
      in.initialCpbRemovalDelayOffset = v[0].initialCpbRemovalDelayOffset;
    }
  }
  if (pic.sei.picTiming.present && pic.sei.picTiming.hasDelays) {
    in.hasCpbRemovalDelay = true;
    in.cpbRemovalDelay = pic.sei.picTiming.cpbRemovalDelay;
  }
  pendingCpb = in;
  havePendingCpb = true;
  if (collectDpb) {
    pendingSnapshot = h264Dpb.process(pic, sps, hookCounter);
    havePendingSnapshot = true;
  }
  (void)info;
  ++hookCounter;
}

void AnalyzerExtras::onHevc(const HevcPicture& pic, PictureInfo* info) {
  const HevcParser* parser = owner->hevc();
  const HevcSps* sps = parser ? parser->sps(pic.spsId) : nullptr;
  if (sps) {
    bitDepth = sps->bitDepthLuma;
    chromaFormatIdc = sps->chromaFormatIdc;
  }
  CpbPictureInput in;
  const HevcBufferingPeriod& bp = pic.sei.bufferingPeriod;
  if (bp.present) {
    const auto& v = !bp.nal.empty() ? bp.nal : bp.vcl;
    if (!v.empty()) {
      in.hasBufferingPeriod = true;
      in.initialCpbRemovalDelay = v[0].initialCpbRemovalDelay;
      in.initialCpbRemovalDelayOffset = v[0].initialCpbRemovalDelayOffset;
    }
  }
  if (pic.sei.picTiming.present && pic.sei.picTiming.hasDelays) {
    in.hasCpbRemovalDelay = true;
    in.cpbRemovalDelay = pic.sei.picTiming.auCpbRemovalDelayMinus1 + 1;
  }
  pendingCpb = in;
  havePendingCpb = true;
  if (collectDpb) {
    pendingSnapshot = hevcDpb.process(pic, sps, hookCounter);
    havePendingSnapshot = true;
  }
  (void)info;
  ++hookCounter;
}

void AnalyzerExtras::onMpeg2(const Mpeg2Picture& pic, PictureInfo* info) {
  if (pic.quantiserScaleAvg >= 0) info->qp = pic.quantiserScaleAvg;
  const Mpeg2VideoParser* parser = owner->mpeg2();
  if (parser && parser->sequenceExtension()) chromaFormatIdc = parser->sequenceExtension()->chromaFormat;
  bitDepth = 8;
  CpbPictureInput in;
  if (pic.header.valid) {
    in.vbvDelay = pic.header.vbvDelay;
    if (firstVbvDelay < 0) firstVbvDelay = pic.header.vbvDelay;
  }
  pendingCpb = in;
  havePendingCpb = true;
  if (collectDpb) {
    pendingSnapshot = mpeg2Dpb.process(pic, hookCounter);
    havePendingSnapshot = true;
  }
  ++hookCounter;
}

void AnalyzerExtras::onAv1(const Av1Picture& pic, PictureInfo* info) {
  const Av1Parser* parser = owner->av1();
  if (parser && parser->sequenceHeader()) {
    const Av1ColorConfig& cc = parser->sequenceHeader()->colorConfig;
    bitDepth = cc.bitDepth;
    chromaFormatIdc = cc.monoChrome ? 0 : (cc.subsamplingX && cc.subsamplingY ? 1 : (cc.subsamplingX ? 2 : 3));
  }
  if (collectUnits && pic.frameHeaderOffset >= 0) av1Headers[pic.frameHeaderOffset] = pic.frameHeader;
  if (collectDpb) {
    pendingSnapshot = av1Dpb.process(pic, hookCounter);
    havePendingSnapshot = true;
  }
  (void)info;
  ++hookCounter;
}

void AnalyzerExtras::storeSnapshot(DpbSnapshot&& s) {
  snapshots.push_back(std::move(s));
  if (maxSnapshots > 0 && snapshots.size() > maxSnapshots) snapshots.erase(snapshots.begin());
}

void AnalyzerExtras::onPicture(PictureInfo& pic) {
  if (pic.qp < 0 && pic.qpAvg >= 0 && !(pic.flags & kPicShowExisting)) pic.qp = pic.qpAvg;
  stats.setFrameRate(owner->frameRate());
  int w = pic.width > 0 ? pic.width : owner->width();
  int h = pic.height > 0 ? pic.height : owner->height();
  stats.setPictureFormat(w, h, bitDepth, chromaFormatIdc);
  stats.add(pic);
  pictureOffsets.emplace_back(pic.byteOffset, pic.decodeIndex);
  CpbPictureInput in = havePendingCpb ? pendingCpb : CpbPictureInput();
  havePendingCpb = false;
  in.decodeIndex = pic.decodeIndex;
  in.bits = pic.sizeBytes * 8;
  in.type = (pic.flags & kPicShowExisting) ? mats::PictureType::Unknown : pic.type;
  in.shown = pic.isShown && !(pic.flags & kPicHidden);
  cpbInputs.push_back(in);
  if (havePendingSnapshot) {
    havePendingSnapshot = false;
    DpbSnapshot s = std::move(pendingSnapshot);
    s.decodeIndex = pic.decodeIndex;
    if (s.displayIndex < 0) s.displayIndex = pic.displayIndex;
    if (s.type == mats::PictureType::Unknown) s.type = pic.type;
    if (dpbCallback) dpbCallback(s);
    storeSnapshot(std::move(s));
  }
}

void AnalyzerExtras::flush() {
  if (scanner) {
    std::vector<SyntaxUnitScanner::Output> out;
    scanner->flush(&out);
    addUnits(out);
  } else if (!scanPending.empty() && codec == CodecId::AV1) {
    StreamFormat f = owner->av1() ? owner->av1()->format() : StreamFormat::Unknown;
    if (f != StreamFormat::Unknown) {
      format = f;
      std::vector<uint8_t> pending = std::move(scanPending);
      scanPending.clear();
      scan(pending.data(), pending.size());
      if (scanner) {
        std::vector<SyntaxUnitScanner::Output> out;
        scanner->flush(&out);
        addUnits(out);
      }
    }
  }
  if (!collectDpb) return;
  std::vector<int64_t> out;
  switch (codec) {
    case CodecId::H264: out = h264Dpb.flush(); break;
    case CodecId::HEVC: out = hevcDpb.flush(); break;
    case CodecId::AV1: out = av1Dpb.flush(); break;
    case CodecId::MPEG2Video:
    case CodecId::MPEG1Video: out = mpeg2Dpb.flush(); break;
    default: break;
  }
  finalOutputs.insert(finalOutputs.end(), out.begin(), out.end());
}

// ------------------------------------------------------------------------------------------ VideoEsAnalyzer

void VideoEsAnalyzer::createExtras() {
  extras_.reset(new AnalyzerExtras(this, codec_, format_));
  AnalyzerExtras& x = *extras_;
  x.collectUnits = options_.collectSyntaxUnits;
  x.maxUnits = options_.maxStoredUnits;
  x.retainBytes = options_.retainStreamBytes;
  x.maxRetainedBytes = options_.maxRetainedBytes;
  x.collectDpb = options_.collectDpb;
  x.maxSnapshots = options_.maxStoredSnapshots;
  x.dpbCallback = [this](const DpbSnapshot& s) {
    if (dpbCb_) dpbCb_(s);
  };
}

void VideoEsAnalyzer::setDpbCallback(std::function<void(const DpbSnapshot&)> cb) { dpbCb_ = std::move(cb); }

StreamStats VideoEsAnalyzer::streamStats(bool includeSeries) const {
  if (!extras_) return StreamStats();
  StreamStats s = extras_->stats.result();
  s.frameRate = frameRate();
  if (s.frameRate > 0) {
    // duration / average bitrate with the final frame rate (the accumulator may have started without one)
    double shown = 0;
    for (const auto& in : extras_->cpbInputs) shown += in.shown ? 1.0 : 0.0;
    s.durationSec = shown / s.frameRate;
    s.avgBitrateBps = s.durationSec > 0 ? double(s.all.bytes) * 8.0 / s.durationSec : 0.0;
  }
  if (!includeSeries) {
    s.series.clear();
  } else {
    // display indices are assigned after the pictures were added (GOP close): refresh them
    for (auto& pt : s.series) {
      if (pt.displayIndex >= 0) continue;
      auto it = std::lower_bound(pictures_.begin(), pictures_.end(), pt.decodeIndex,
                                 [](const PictureInfo& p, int64_t d) { return p.decodeIndex < d; });
      if (it != pictures_.end() && it->decodeIndex == pt.decodeIndex) pt.displayIndex = it->displayIndex;
    }
  }
  return s;
}

bool VideoEsAnalyzer::dpbSupported() const {
  return codec_ == CodecId::H264 || codec_ == CodecId::HEVC || codec_ == CodecId::AV1 ||
         codec_ == CodecId::MPEG2Video || codec_ == CodecId::MPEG1Video;
}

const std::vector<DpbSnapshot>& VideoEsAnalyzer::dpbSnapshots() const {
  static const std::vector<DpbSnapshot> kEmpty;
  return extras_ ? extras_->snapshots : kEmpty;
}

const std::vector<int64_t>& VideoEsAnalyzer::dpbFinalOutputs() const {
  static const std::vector<int64_t> kEmpty;
  return extras_ ? extras_->finalOutputs : kEmpty;
}

bool VideoEsAnalyzer::dpbSnapshot(int64_t decodeIndex, DpbSnapshot* out) const {
  if (!extras_ || !out) return false;
  const auto& v = extras_->snapshots;
  auto it = std::lower_bound(v.begin(), v.end(), decodeIndex,
                             [](const DpbSnapshot& s, int64_t d) { return s.decodeIndex < d; });
  if (it == v.end() || it->decodeIndex != decodeIndex) return false;
  *out = *it;
  auto display = [this](int64_t di) -> int64_t {
    if (di < 0) return -1;
    auto p = std::lower_bound(pictures_.begin(), pictures_.end(), di,
                              [](const PictureInfo& x, int64_t d) { return x.decodeIndex < d; });
    return (p != pictures_.end() && p->decodeIndex == di) ? p->displayIndex : -1;
  };
  out->displayIndex = display(out->decodeIndex);
  for (auto& e : out->entries) e.displayIndex = display(e.decodeIndex);
  for (auto& e : out->refList0) e.displayIndex = display(e.decodeIndex);
  for (auto& e : out->refList1) e.displayIndex = display(e.decodeIndex);
  return true;
}

CpbConfig VideoEsAnalyzer::cpbConfig() const {
  CpbConfig c;
  c.frameRate = frameRate();
  if (h264_) {
    const H264Sps* sps = h264_->activeSps();
    if (sps && sps->vuiPresent && (sps->vui.nalHrdPresent || sps->vui.vclHrdPresent)) {
      const HrdParameters& hrd = sps->vui.nalHrdPresent ? sps->vui.nalHrd : sps->vui.vclHrd;
      c.source = CpbTimingSource::Hrd;
      c.bitRateBps = double(hrd.bitRateBps(0));
      c.bufferSizeBits = double(hrd.cpbSizeBits(0));
      c.arrival = hrd.isCbr(0) ? CpbArrival::Cbr : CpbArrival::HrdVbr;
      if (sps->vui.timingInfoPresent && sps->vui.timeScale)
        c.clockTickSec = double(sps->vui.numUnitsInTick) / double(sps->vui.timeScale);
      c.description = strf("%s HRD, %s, %.0f kbit/s, CPB %.0f kbit", sps->vui.nalHrdPresent ? "NAL" : "VCL",
                           hrd.isCbr(0) ? "CBR" : "VBR", c.bitRateBps / 1000.0, c.bufferSizeBits / 1000.0);
    }
  } else if (hevc_) {
    const HevcSps* sps = hevc_->activeSps();
    if (sps && sps->vuiPresent && sps->vui.hrdParametersPresent &&
        (sps->vui.hrd.nalHrdPresent || sps->vui.hrd.vclHrdPresent)) {
      const HevcHrd& hrd = sps->vui.hrd;
      c.source = CpbTimingSource::Hrd;
      c.bitRateBps = double(hrd.bitRateBps());
      c.bufferSizeBits = double(hrd.cpbSizeBits());
      c.arrival = hrd.isCbr() ? CpbArrival::Cbr : CpbArrival::HrdVbr;
      if (sps->vui.timingInfoPresent && sps->vui.timeScale)
        c.clockTickSec = double(sps->vui.numUnitsInTick) / double(sps->vui.timeScale);
      c.description = strf("%s HRD, %s, %.0f kbit/s, CPB %.0f kbit", hrd.nalHrdPresent ? "NAL" : "VCL",
                           hrd.isCbr() ? "CBR" : "VBR", c.bitRateBps / 1000.0, c.bufferSizeBits / 1000.0);
    }
  } else if (mpeg2_) {
    c.source = CpbTimingSource::Vbv;
    c.bufferSizeBits = double(mpeg2_->vbvBufferSizeBits());
    c.bitRateBps = double(mpeg2_->bitRateBps());
    int firstVbv = extras_ ? extras_->firstVbvDelay : -1;
    bool vbr = mpeg2_->bitRateVariable() || firstVbv == 0xFFFF || firstVbv < 0;
    c.arrival = vbr ? CpbArrival::FillUntilFull : CpbArrival::Cbr;
    c.description = strf("VBV, %s, %.0f kbit/s, buffer %.0f kbit", vbr ? "VBR (vbv_delay = 0xFFFF)" : "CBR",
                         c.bitRateBps / 1000.0, c.bufferSizeBits / 1000.0);
  }
  return c;
}

const std::vector<CpbPictureInput>& VideoEsAnalyzer::cpbInputs() const {
  static const std::vector<CpbPictureInput> kEmpty;
  return extras_ ? extras_->cpbInputs : kEmpty;
}

CpbSimulation VideoEsAnalyzer::simulateCpb(bool emitEvents) const { return simulateCpb(cpbConfig(), emitEvents); }

CpbSimulation VideoEsAnalyzer::simulateCpb(const CpbConfig& config, bool emitEvents) const {
  CpbConfig c = config;
  if (c.frameRate <= 0) c.frameRate = frameRate();
  return mats::codec::simulateCpb(cpbInputs(), c, emitEvents ? events_.sink() : nullptr, events_.source());
}

const std::vector<SyntaxUnit>& VideoEsAnalyzer::syntaxUnits() const {
  static const std::vector<SyntaxUnit> kEmpty;
  return extras_ ? extras_->units : kEmpty;
}

const SyntaxUnit* VideoEsAnalyzer::syntaxUnit(int64_t unitIndex) const {
  if (!extras_ || extras_->units.empty()) return nullptr;
  const auto& v = extras_->units;
  int64_t pos = unitIndex - v.front().index;
  if (pos < 0 || pos >= int64_t(v.size())) return nullptr;
  return &v[size_t(pos)];
}

bool VideoEsAnalyzer::unitBytes(int64_t unitIndex, std::vector<uint8_t>* out) const {
  const SyntaxUnit* u = syntaxUnit(unitIndex);
  if (!u || !out) return false;
  const auto& r = extras_->retained;
  if (u->offset < 0 || u->endOffset() > int64_t(r.size())) return false;
  out->assign(r.begin() + std::ptrdiff_t(u->offset), r.begin() + std::ptrdiff_t(u->endOffset()));
  return true;
}

mats::Status VideoEsAnalyzer::syntaxTree(int64_t unitIndex, SyntaxElement* root) const {
  const SyntaxUnit* u = syntaxUnit(unitIndex);
  if (!u) return mats::Status::Error("unknown unit index");
  const auto& r = extras_->retained;
  if (u->endOffset() > int64_t(r.size()))
    return mats::Status::Error("unit bytes not retained (enable Options::retainStreamBytes or pass the bytes)");
  return syntaxTree(unitIndex, r.data() + u->offset, u->size, root);
}

mats::Status VideoEsAnalyzer::syntaxTree(int64_t unitIndex, const uint8_t* unitData, size_t unitSize,
                                         SyntaxElement* root) const {
  const SyntaxUnit* u = syntaxUnit(unitIndex);
  if (!u) return mats::Status::Error("unknown unit index");
  if (!unitData || unitSize < u->size) return mats::Status::Error("unit bytes missing or too short");
  SyntaxTracer tracer(codec_);
  for (const auto& cu : extras_->contextUnits) {
    if (cu.first.index >= unitIndex) break;
    tracer.observe(cu.first, cu.second.data(), cu.second.size());
  }
  const Av1FrameHeader* oracle = nullptr;
  if (codec_ == CodecId::AV1) {
    auto it = extras_->av1Headers.find(u->payloadOffset());
    if (it != extras_->av1Headers.end()) oracle = &it->second;
  }
  return tracer.trace(*u, unitData, u->size, root, oracle);
}

int64_t VideoEsAnalyzer::pictureIndexOfUnit(int64_t unitIndex) const {
  const SyntaxUnit* u = syntaxUnit(unitIndex);
  if (!u) return -1;
  const auto& v = extras_->pictureOffsets;
  auto it = std::upper_bound(v.begin(), v.end(), u->payloadOffset(),
                             [](int64_t off, const std::pair<int64_t, int64_t>& p) { return off < p.first; });
  if (it == v.begin()) return -1;
  return std::prev(it)->second;
}

}  // namespace codec
}  // namespace mats
