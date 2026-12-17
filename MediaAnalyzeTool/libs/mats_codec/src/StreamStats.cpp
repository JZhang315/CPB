#include "mats/codec/StreamStats.h"

#include <algorithm>
#include <cmath>

namespace mats {
namespace codec {

namespace {

int typeSlot(mats::PictureType t) {
  switch (t) {
    case mats::PictureType::I:
    case mats::PictureType::SI: return 1;
    case mats::PictureType::P:
    case mats::PictureType::SP: return 2;
    case mats::PictureType::B:
    case mats::PictureType::BI: return 3;
    default: return 4;
  }
}

void addSize(FrameTypeStreamStats& s, int64_t bytes) {
  if (s.count == 0) {
    s.sizeMin = s.sizeMax = bytes;
  } else {
    s.sizeMin = std::min(s.sizeMin, bytes);
    s.sizeMax = std::max(s.sizeMax, bytes);
  }
  ++s.count;
  s.bytes += bytes;
}

void addQp(FrameTypeStreamStats& s, double qp, double* sum) {
  if (qp < 0) return;
  if (s.qpCount == 0) {
    s.qpMin = s.qpMax = qp;
  } else {
    s.qpMin = std::min(s.qpMin, qp);
    s.qpMax = std::max(s.qpMax, qp);
  }
  ++s.qpCount;
  *sum += qp;
}

void finish(FrameTypeStreamStats& s, double qpSum, int64_t totalCount, int64_t totalBytes, int64_t raw) {
  s.sizeAvg = s.count ? double(s.bytes) / double(s.count) : 0.0;
  s.avgBitsPerFrame = s.sizeAvg * 8.0;
  s.countShare = totalCount ? double(s.count) / double(totalCount) : 0.0;
  s.bitsShare = totalBytes ? double(s.bytes) / double(totalBytes) : 0.0;
  s.encodeRatio = (raw > 0 && s.sizeAvg > 0) ? double(raw) / s.sizeAvg : 0.0;
  s.qpAvg = s.qpCount ? qpSum / double(s.qpCount) : -1.0;
}

}  // namespace

int64_t rawPictureBytes(int width, int height, int bitDepth, int chromaFormatIdc) {
  if (width <= 0 || height <= 0) return 0;
  if (bitDepth <= 0) bitDepth = 8;
  double samples = double(width) * double(height);
  switch (chromaFormatIdc) {
    case 0: break;
    case 2: samples *= 2.0; break;
    case 3: samples *= 3.0; break;
    default: samples *= 1.5; break;
  }
  return int64_t(std::llround(samples * double(bitDepth) / 8.0));
}

Json FrameTypeStreamStats::toJson() const {
  Json j = Json::object();
  j.set("count", Json(static_cast<long long>(count)));
  j.set("count_share", countShare);
  j.set("bytes", Json(static_cast<long long>(bytes)));
  j.set("size_avg", sizeAvg);
  j.set("size_min", Json(static_cast<long long>(sizeMin)));
  j.set("size_max", Json(static_cast<long long>(sizeMax)));
  j.set("encode_ratio", encodeRatio);
  j.set("avg_bits_per_frame", avgBitsPerFrame);
  j.set("bits_share", bitsShare);
  j.set("qp_min", qpMin);
  j.set("qp_max", qpMax);
  j.set("qp_avg", qpAvg);
  return j;
}

Json StreamStats::toJson(bool includeSeries) const {
  Json j = Json::object();
  j.set("pictures", Json(static_cast<long long>(pictureCount)));
  j.set("frame_rate", frameRate);
  j.set("duration_sec", durationSec);
  j.set("avg_bitrate_bps", avgBitrateBps);
  j.set("width", width);
  j.set("height", height);
  j.set("bit_depth", bitDepth);
  j.set("chroma_format_idc", chromaFormatIdc);
  j.set("raw_picture_bytes", Json(static_cast<long long>(rawPictureBytes)));
  Json types = Json::object();
  types.set("all", all.toJson());
  types.set("I", i.toJson());
  types.set("P", p.toJson());
  types.set("B", b.toJson());
  types.set("other", other.toJson());
  j.set("frame_types", types);
  Json ba = Json::object();
  ba.set("max_bits", Json(static_cast<long long>(bitsMax)));
  ba.set("max_index", Json(static_cast<long long>(bitsMaxIndex)));
  ba.set("avg_bits", bitsAvg);
  ba.set("min_bits", Json(static_cast<long long>(bitsMin)));
  ba.set("min_index", Json(static_cast<long long>(bitsMinIndex)));
  j.set("bit_allocation", ba);
  Json ib = Json::object();
  ib.set("window_sec", instantWindowSec);
  ib.set("max_bps", instantBitrateMaxBps);
  ib.set("max_index", Json(static_cast<long long>(instantBitrateMaxIndex)));
  ib.set("min_bps", instantBitrateMinBps);
  ib.set("min_index", Json(static_cast<long long>(instantBitrateMinIndex)));
  j.set("instant_bitrate", ib);
  Json q = Json::object();
  q.set("min", qpMin);
  q.set("min_index", Json(static_cast<long long>(qpMinIndex)));
  q.set("max", qpMax);
  q.set("max_index", Json(static_cast<long long>(qpMaxIndex)));
  q.set("avg", qpAvg);
  j.set("qp", q);
  if (includeSeries) {
    Json arr = Json::array();
    for (const auto& pt : series) {
      Json e = Json::object();
      e.set("decode_index", Json(static_cast<long long>(pt.decodeIndex)));
      e.set("display_index", Json(static_cast<long long>(pt.displayIndex)));
      e.set("type", std::string(1, pt.type));
      e.set("bits", Json(static_cast<long long>(pt.bits)));
      e.set("qp", pt.qp);
      e.set("time_sec", pt.timeSec);
      e.set("instant_bitrate_bps", pt.instantBitrateBps);
      arr.push_back(e);
    }
    j.set("series", arr);
  }
  return j;
}

StreamStatsAccumulator::StreamStatsAccumulator(double windowSec, size_t maxSeries)
    : windowSec_(windowSec > 0 ? windowSec : 1.0), maxSeries_(maxSeries) {
  s_.instantWindowSec = windowSec_;
}

void StreamStatsAccumulator::reset() {
  double fps = fps_;
  int w = width_, h = height_, bd = bitDepth_, c = chroma_;
  bool keep = keepSeries_;
  *this = StreamStatsAccumulator(windowSec_, maxSeries_);
  fps_ = fps;
  width_ = w;
  height_ = h;
  bitDepth_ = bd;
  chroma_ = c;
  keepSeries_ = keep;
}

void StreamStatsAccumulator::setPictureFormat(int width, int height, int bitDepth, int chromaFormatIdc) {
  width_ = width;
  height_ = height;
  bitDepth_ = bitDepth > 0 ? bitDepth : 8;
  chroma_ = chromaFormatIdc >= 0 ? chromaFormatIdc : 1;
}

void StreamStatsAccumulator::add(const PictureInfo& pic) {
  bool showExisting = (pic.flags & kPicShowExisting) != 0;
  int64_t bits = pic.sizeBytes * 8;
  double qp = pic.qp >= 0 ? pic.qp : pic.qpAvg;
  if (showExisting) qp = -1.0;  // AV1 show_existing_frame carries no coded picture
  ++s_.pictureCount;
  if (width_ <= 0 && pic.width > 0) {
    width_ = pic.width;
    height_ = pic.height;
  }
  // per type
  addSize(s_.all, pic.sizeBytes);
  addQp(s_.all, qp, &typeQpSum_[0]);
  int slot = showExisting ? 4 : typeSlot(pic.type);
  FrameTypeStreamStats* t = slot == 1 ? &s_.i : slot == 2 ? &s_.p : slot == 3 ? &s_.b : &s_.other;
  addSize(*t, pic.sizeBytes);
  addQp(*t, qp, &typeQpSum_[slot]);
  // bit allocation
  if (s_.bitsMaxIndex < 0 || bits > s_.bitsMax) {
    s_.bitsMax = bits;
    s_.bitsMaxIndex = pic.decodeIndex;
  }
  if (s_.bitsMinIndex < 0 || bits < s_.bitsMin) {
    s_.bitsMin = bits;
    s_.bitsMinIndex = pic.decodeIndex;
  }
  // QP extremes
  if (qp >= 0) {
    if (qpCount_ == 0 || qp > s_.qpMax) {
      s_.qpMax = qp;
      s_.qpMaxIndex = pic.decodeIndex;
    }
    if (qpCount_ == 0 || qp < s_.qpMin) {
      s_.qpMin = qp;
      s_.qpMinIndex = pic.decodeIndex;
    }
    qpSum_ += qp;
    ++qpCount_;
  }
  // time slot
  double fps = fps_ > 0 ? fps_ : 0.0;
  double t0;
  double dur;
  if (fps > 0) {
    t0 = double(shown_) / fps;
    dur = 1.0 / fps;
  } else if (pic.dts != INT64_MIN || pic.pts != INT64_MIN) {
    int64_t ts = pic.dts != INT64_MIN ? pic.dts : pic.pts;
    if (firstDts_ == INT64_MIN) firstDts_ = ts;
    t0 = double(ts - firstDts_) / 90000.0;
    dur = 1.0 / 25.0;
  } else {
    t0 = double(shown_) / 25.0;
    dur = 1.0 / 25.0;
  }
  if (pic.isShown && !(pic.flags & kPicHidden)) ++shown_;
  window_.push_back(WinEntry{t0, bits});
  windowBits_ += bits;
  while (!window_.empty() && window_.front().t <= t0 - windowSec_ + 1e-9) {
    windowBits_ -= window_.front().bits;
    window_.pop_front();
  }
  double span = t0 + dur;  // time covered since the first picture (first picture at t = 0)
  bool full = span >= windowSec_ - 1e-9;
  double rate = full ? double(windowBits_) / windowSec_ : (span > 0 ? double(windowBits_) / span : 0.0);
  if (full && !haveFullWindow_) {
    // the first full window resets the extremes taken from partial windows
    haveFullWindow_ = true;
    haveAnyWindow_ = false;
  }
  if (full || !haveFullWindow_) {
    if (!haveAnyWindow_ || rate > s_.instantBitrateMaxBps) {
      s_.instantBitrateMaxBps = rate;
      s_.instantBitrateMaxIndex = pic.decodeIndex;
    }
    if (!haveAnyWindow_ || rate < s_.instantBitrateMinBps) {
      s_.instantBitrateMinBps = rate;
      s_.instantBitrateMinIndex = pic.decodeIndex;
    }
    haveAnyWindow_ = true;
  }
  if (keepSeries_) {
    PictureStatPoint pt;
    pt.decodeIndex = pic.decodeIndex;
    pt.displayIndex = pic.displayIndex;
    pt.type = showExisting ? 'x' : static_cast<char>(pic.type);
    pt.bits = bits;
    pt.qp = qp;
    pt.timeSec = t0;
    pt.instantBitrateBps = rate;
    pt.windowFull = full;
    s_.series.push_back(pt);
    if (maxSeries_ > 0 && s_.series.size() > maxSeries_) s_.series.erase(s_.series.begin());
  }
}

StreamStats StreamStatsAccumulator::result() const {
  StreamStats r = s_;
  r.frameRate = fps_;
  r.width = width_;
  r.height = height_;
  r.bitDepth = bitDepth_;
  r.chromaFormatIdc = chroma_;
  r.rawPictureBytes = rawPictureBytes(width_, height_, bitDepth_, chroma_);
  int64_t total = r.all.bytes;
  finish(r.all, typeQpSum_[0], r.pictureCount, total, r.rawPictureBytes);
  finish(r.i, typeQpSum_[1], r.pictureCount, total, r.rawPictureBytes);
  finish(r.p, typeQpSum_[2], r.pictureCount, total, r.rawPictureBytes);
  finish(r.b, typeQpSum_[3], r.pictureCount, total, r.rawPictureBytes);
  finish(r.other, typeQpSum_[4], r.pictureCount, total, r.rawPictureBytes);
  r.bitsAvg = r.pictureCount ? double(total) * 8.0 / double(r.pictureCount) : 0.0;
  r.qpAvg = qpCount_ ? qpSum_ / double(qpCount_) : -1.0;
  double fps = fps_ > 0 ? fps_ : 25.0;
  r.durationSec = double(shown_) / fps;
  r.avgBitrateBps = r.durationSec > 0 ? double(total) * 8.0 / r.durationSec : 0.0;
  return r;
}

}  // namespace codec
}  // namespace mats
