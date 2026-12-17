#include "mats/codec/VideoEsAnalyzer.h"

#include <algorithm>
#include <deque>

#include "AnalyzerExtras.h"
#include "mats/codec/Av1Parser.h"
#include "mats/codec/Avs3Parser.h"
#include "mats/codec/H264Parser.h"
#include "mats/codec/HevcParser.h"
#include "mats/codec/Mpeg2VideoParser.h"
#include "mats/codec/Nal.h"
#include "mats/codec/Vp9Parser.h"
#include "mats/codec/VvcParser.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

namespace {

constexpr size_t kDetectBufferMax = 256 * 1024;
constexpr size_t kGopPatternMax = 512;

// Uniform view over the codec specific parsers.
class Backend {
 public:
  virtual ~Backend() = default;
  virtual void feed(const uint8_t* data, size_t size) = 0;
  virtual void flush() = 0;
  virtual bool pop(PictureInfo* out) = 0;
  virtual Json headersJson() const = 0;
  virtual void encoderParameters(NameValueList* out) const = 0;
  virtual double frameRate() const = 0;
  virtual int width() const = 0;
  virtual int height() const = 0;
  virtual const EncoderInfo& encoderInfo() const = 0;
  virtual int64_t parseErrorCount() const = 0;
  PictureHook* hook = nullptr;  // stream viewer / DPB / CPB extension (AnalyzerExtras)
};

template <typename Parser, typename Picture>
class NalBackend : public Backend {
 public:
  NalBackend(Parser* parser, NalCodec codec) : parser_(parser), codec_(codec) {}
  void feed(const uint8_t* data, size_t size) override {
    splitter_.feed(data, size, [this](const AnnexBSplitter::Output& o) { onNal(o); });
    if (hook) hook->onBytes(data, size);
  }
  void flush() override {
    splitter_.flush([this](const AnnexBSplitter::Output& o) { onNal(o); });
    parser_->flush();
  }
  bool pop(PictureInfo* out) override {
    Picture p;
    if (!parser_->popPicture(&p)) return false;
    *out = p.info;
    if (hook) callPictureHook(*hook, p, out);
    return true;
  }
  Json headersJson() const override { return parser_->headersJson(); }
  void encoderParameters(NameValueList* out) const override { parser_->encoderParameters(out); }
  double frameRate() const override { return parser_->frameRate(); }
  int width() const override { return parser_->width(); }
  int height() const override { return parser_->height(); }
  const EncoderInfo& encoderInfo() const override { return parser_->encoderInfo(); }
  int64_t parseErrorCount() const override { return parser_->parseErrorCount(); }

 private:
  void onNal(const AnnexBSplitter::Output& o) {
    NalUnit nal;
    parseNalUnit(codec_, o.data.data(), o.data.size(), &nal);
    nal.streamOffset = o.offset;
    nal.startCodeLen = o.startCodeLen;
    parser_->feedNal(nal);
  }
  Parser* parser_;
  NalCodec codec_;
  AnnexBSplitter splitter_;
};

template <typename Parser, typename Picture>
class ByteBackend : public Backend {
 public:
  explicit ByteBackend(Parser* parser) : parser_(parser) {}
  void feed(const uint8_t* data, size_t size) override {
    parser_->feed(data, size);
    if (hook) hook->onBytes(data, size);
  }
  void flush() override { parser_->flush(); }
  bool pop(PictureInfo* out) override {
    Picture p;
    if (!parser_->popPicture(&p)) return false;
    *out = p.info;
    if (hook) callPictureHook(*hook, p, out);
    return true;
  }
  Json headersJson() const override { return parser_->headersJson(); }
  void encoderParameters(NameValueList* out) const override { parser_->encoderParameters(out); }
  double frameRate() const override { return parser_->frameRate(); }
  int width() const override { return parser_->width(); }
  int height() const override { return parser_->height(); }
  const EncoderInfo& encoderInfo() const override { return parser_->encoderInfo(); }
  int64_t parseErrorCount() const override { return parser_->parseErrorCount(); }

 private:
  Parser* parser_;
};

char patternChar(const PictureInfo& p) {
  if (p.flags & kPicShowExisting) return 'x';
  char c = p.type == mats::PictureType::Unknown ? '?' : p.typeChar();
  if ((p.flags & kPicHidden) && c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
  return c;
}

void addTypeStat(PictureTypeStats& s, int64_t bytes) {
  if (s.count == 0) {
    s.sizeMin = s.sizeMax = bytes;
  } else {
    s.sizeMin = std::min(s.sizeMin, bytes);
    s.sizeMax = std::max(s.sizeMax, bytes);
  }
  ++s.count;
  s.bytes += bytes;
  s.sizeAvg = double(s.bytes) / double(s.count);
}

}  // namespace

// ---------------------------------------------------------------- stats structs

Json PictureTypeStats::toJson() const {
  Json j = Json::object();
  j.set("count", Json(double(count)));
  j.set("bytes", Json(double(bytes)));
  j.set("size_min", Json(double(sizeMin)));
  j.set("size_max", Json(double(sizeMax)));
  j.set("size_avg", sizeAvg);
  j.set("bits_share", bitsShare);
  return j;
}

Json GopInfo::toJson() const {
  Json j = Json::object();
  j.set("index", Json(double(index)));
  j.set("start_decode_index", Json(double(startDecodeIndex)));
  j.set("pictures", Json(double(pictureCount)));
  j.set("bytes", Json(double(bytes)));
  j.set("i", iCount);
  j.set("p", pCount);
  j.set("b", bCount);
  j.set("starts_with_idr", startsWithIdr);
  j.set("closed", closed);
  j.set("broken_link", hasBrokenLink);
  j.set("bitrate_bps", bitrateBps);
  j.set("duration_sec", durationSec);
  j.set("pattern", pattern);
  return j;
}

Json GopStats::toJson() const {
  Json j = Json::object();
  j.set("pictures", Json(double(pictureCount)));
  j.set("gops", Json(double(gopCount)));
  j.set("gop_length_min", gopLengthMin);
  j.set("gop_length_max", gopLengthMax);
  j.set("gop_length_avg", gopLengthAvg);
  j.set("idr_count", Json(double(idrCount)));
  j.set("key_frame_count", Json(double(keyFrameCount)));
  j.set("idr_interval_min", idrIntervalMin);
  j.set("idr_interval_max", idrIntervalMax);
  j.set("idr_interval_avg", idrIntervalAvg);
  j.set("open_gops", Json(double(openGopCount)));
  j.set("closed_gops", Json(double(closedGopCount)));
  j.set("pattern", pattern);
  j.set("max_consecutive_b", maxConsecutiveB);
  j.set("b_pyramid", bPyramid);
  j.set("has_b_frames", hasBFrames);
  j.set("i_frames", iStats.toJson());
  j.set("p_frames", pStats.toJson());
  j.set("b_frames", bStats.toJson());
  j.set("other_frames", otherStats.toJson());
  j.set("largest_picture_index", Json(double(largestPictureIndex)));
  j.set("largest_picture_size", Json(double(largestPictureSize)));
  j.set("smallest_picture_index", Json(double(smallestPictureIndex)));
  j.set("smallest_picture_size", Json(double(smallestPictureSize)));
  j.set("total_bytes", Json(double(totalBytes)));
  j.set("frame_rate", frameRate);
  j.set("duration_sec", durationSec);
  j.set("avg_bitrate_bps", avgBitrateBps);
  j.set("gop_bitrate_min_bps", gopBitrateMinBps);
  j.set("gop_bitrate_max_bps", gopBitrateMaxBps);
  j.set("reference_pictures", Json(double(referenceCount)));
  j.set("non_reference_pictures", Json(double(nonReferenceCount)));
  j.set("hidden_frames", Json(double(hiddenCount)));
  j.set("field_pictures", Json(double(fieldCount)));
  j.set("pictures_with_parse_errors", Json(double(parseErrorPictures)));
  Json g = Json::array();
  for (const auto& x : gops) g.push_back(x.toJson());
  j.set("gop_list", g);
  return j;
}

// ---------------------------------------------------------------- Impl

struct VideoEsAnalyzer::Impl {
  std::unique_ptr<Backend> backend;
  // GOP accumulation
  GopStats stats;
  GopInfo gop;
  bool gopOpen = false;
  bool gopHasLeading = false;      // picture with POC/display index before the GOP start picture
  bool gopHasRasl = false;
  int32_t gopStartPoc = 0;
  bool gopStartPocValid = false;
  int64_t gopStartDisplayIndex = -1;
  int64_t gopShown = 0;
  int consecutiveB = 0;
  int64_t lastIdrIndex = -1;
  int64_t idrIntervalSum = 0;
  int64_t idrIntervalCount = 0;
  int64_t gopLengthSum = 0;
  int64_t shownCount = 0;
  std::string pattern;
  // display index assignment for POC based codecs
  struct DispEntry {
    int64_t decodeIndex;
    int32_t poc;
  };
  std::vector<DispEntry> dispChunk;
  int64_t dispChunkStart = 0;
  bool dispChunkOpen = false;
  // timing tags
  std::deque<TimingTag> tags;
  int64_t firstStoredDecodeIndex = 0;
};

VideoEsAnalyzer::VideoEsAnalyzer(CodecId codec) : VideoEsAnalyzer(codec, Options()) {}

VideoEsAnalyzer::VideoEsAnalyzer(CodecId codec, const Options& options)
    : codec_(codec), options_(options), impl_(new Impl()) {
  events_.setCategory("Video");
}

VideoEsAnalyzer::~VideoEsAnalyzer() = default;

void VideoEsAnalyzer::setEventSink(mats::EventSink* sink, const std::string& source, int pid) {
  events_.setSink(sink);
  events_.setSource(source);
  pid_ = pid;
}

void VideoEsAnalyzer::reset() {
  CodecId c = codec_;
  Options o = options_;
  double fps = externalFps_;
  auto cb = pictureCb_;
  mats::EventEmitter ev = events_;
  int pid = pid_;
  h264_.reset();
  hevc_.reset();
  vvc_.reset();
  mpeg2_.reset();
  av1_.reset();
  vp9_.reset();
  avs3_.reset();
  impl_.reset(new Impl());
  extras_.reset();
  pictures_.clear();
  timingTags_.clear();
  detectBuffer_.clear();
  pictureCounter_ = 0;
  bytesFed_ = 0;
  parseErrors_ = 0;
  format_ = StreamFormat::Unknown;
  codec_ = c;
  options_ = o;
  externalFps_ = fps;
  pictureCb_ = cb;
  events_ = ev;
  pid_ = pid;
}

void VideoEsAnalyzer::setCodec(CodecId codec) {
  if (impl_->backend) {
    if (codec == codec_) return;
    reset();
  }
  codec_ = codec;
}

void VideoEsAnalyzer::ensureBackend(const uint8_t* data, size_t size) {
  if (impl_->backend) return;
  if (codec_ == CodecId::Unknown) {
    detectBuffer_.insert(detectBuffer_.end(), data, data + size);
    StreamFormat fmt = StreamFormat::Unknown;
    CodecId id = detectVideoCodec(detectBuffer_.data(), detectBuffer_.size(), &fmt);
    if (id == CodecId::Unknown) {
      if (detectBuffer_.size() >= kDetectBufferMax) {
        // give up: drop the oldest half, keep trying on later data (sync may be found later)
        events_.emit(mats::Severity::Warning, "video_codec_unknown", "unable to detect the video codec from the first 256 KiB", pid_);
        detectBuffer_.erase(detectBuffer_.begin(), detectBuffer_.begin() + long(detectBuffer_.size() / 2));
      }
      return;
    }
    codec_ = id;
    format_ = fmt;
  } else if (data && size > 0) {
    // codec given up front: the first chunk goes through detectBuffer_ so that it is fed to the new backend below
    detectBuffer_.insert(detectBuffer_.end(), data, data + size);
  }
  switch (codec_) {
    case CodecId::H264:
      h264_.reset(new H264Parser());
      impl_->backend.reset(new NalBackend<H264Parser, H264Picture>(h264_.get(), NalCodec::AVC));
      if (format_ == StreamFormat::Unknown) format_ = StreamFormat::AnnexB;
      break;
    case CodecId::HEVC:
      hevc_.reset(new HevcParser());
      impl_->backend.reset(new NalBackend<HevcParser, HevcPicture>(hevc_.get(), NalCodec::HEVC));
      if (format_ == StreamFormat::Unknown) format_ = StreamFormat::AnnexB;
      break;
    case CodecId::VVC:
      vvc_.reset(new VvcParser());
      impl_->backend.reset(new NalBackend<VvcParser, VvcPicture>(vvc_.get(), NalCodec::VVC));
      if (format_ == StreamFormat::Unknown) format_ = StreamFormat::AnnexB;
      break;
    case CodecId::MPEG2Video:
    case CodecId::MPEG1Video:
      mpeg2_.reset(new Mpeg2VideoParser());
      impl_->backend.reset(new ByteBackend<Mpeg2VideoParser, Mpeg2Picture>(mpeg2_.get()));
      if (format_ == StreamFormat::Unknown) format_ = StreamFormat::MpegVideoEs;
      break;
    case CodecId::AV1:
      av1_.reset(new Av1Parser());
      if (format_ != StreamFormat::Unknown) av1_->setFormat(format_);
      impl_->backend.reset(new ByteBackend<Av1Parser, Av1Picture>(av1_.get()));
      break;
    case CodecId::VP9:
      // IVF or raw packets (one frame / superframe per feed / feedAccessUnit call)
      vp9_.reset(new Vp9Parser());
      if (format_ == StreamFormat::Ivf || format_ == StreamFormat::Vp9Raw) vp9_->setFormat(format_);
      impl_->backend.reset(new ByteBackend<Vp9Parser, Vp9Picture>(vp9_.get()));
      break;
    case CodecId::AVS3:
      avs3_.reset(new Avs3Parser());
      impl_->backend.reset(new ByteBackend<Avs3Parser, Avs3Picture>(avs3_.get()));
      if (format_ == StreamFormat::Unknown) format_ = StreamFormat::Avs3Es;
      break;
    default:
      events_.emit(mats::Severity::Error, "video_codec_unsupported",
                   strf("codec %s is not a supported video elementary stream", codecIdName(codec_)), pid_);
      codec_ = CodecId::Unknown;
      detectBuffer_.clear();
      return;
  }
  createExtras();
  impl_->backend->hook = extras_.get();
  if (!detectBuffer_.empty()) {
    std::vector<uint8_t> buf = std::move(detectBuffer_);
    detectBuffer_.clear();
    impl_->backend->feed(buf.data(), buf.size());
  }
}

void VideoEsAnalyzer::feed(const uint8_t* data, size_t size) {
  if (!data || size == 0) return;
  if (!impl_->backend) {
    bytesFed_ += int64_t(size);
    ensureBackend(data, size);
    if (!impl_->backend) return;
    // detection buffer (incl. this chunk) was fed by ensureBackend
  } else {
    bytesFed_ += int64_t(size);
    impl_->backend->feed(data, size);
  }
  PictureInfo pic;
  while (impl_->backend->pop(&pic)) onPicture(std::move(pic));
}

void VideoEsAnalyzer::feedAccessUnit(const uint8_t* data, size_t size, int64_t pts, int64_t dts, int64_t byteOffset) {
  (void)byteOffset;
  if (!data || size == 0) return;
  if (pts != INT64_MIN || dts != INT64_MIN) {
    TimingTag tag;
    tag.streamOffset = bytesFed_;
    tag.pts = pts;
    tag.dts = dts;
    impl_->tags.push_back(tag);
    if (impl_->tags.size() > 4096) impl_->tags.pop_front();
  }
  feed(data, size);
}

void VideoEsAnalyzer::flush() {
  if (!impl_->backend) {
    if (!detectBuffer_.empty() && codec_ == CodecId::Unknown) {
      // last attempt with whatever we have
      StreamFormat fmt = StreamFormat::Unknown;
      CodecId id = detectVideoCodec(detectBuffer_.data(), detectBuffer_.size(), &fmt);
      if (id != CodecId::Unknown) {
        codec_ = id;
        format_ = fmt;
        std::vector<uint8_t> buf = std::move(detectBuffer_);
        detectBuffer_.clear();
        ensureBackend(buf.data(), 0);
        if (impl_->backend) impl_->backend->feed(buf.data(), buf.size());
      }
    }
    if (!impl_->backend) return;
  }
  impl_->backend->flush();
  PictureInfo pic;
  while (impl_->backend->pop(&pic)) onPicture(std::move(pic));
  if (extras_) extras_->flush();
  // close the running GOP and display-order chunk
  Impl& im = *impl_;
  if (im.dispChunkOpen) {
    std::vector<Impl::DispEntry> chunk = im.dispChunk;
    std::stable_sort(chunk.begin(), chunk.end(), [](const Impl::DispEntry& a, const Impl::DispEntry& b) { return a.poc < b.poc; });
    for (size_t r = 0; r < chunk.size(); ++r) {
      int64_t di = chunk[r].decodeIndex;
      int64_t pos = di - im.firstStoredDecodeIndex;
      if (pos >= 0 && pos < int64_t(pictures_.size())) pictures_[size_t(pos)].displayIndex = im.dispChunkStart + int64_t(r);
    }
    im.dispChunk.clear();
    im.dispChunkOpen = false;
  }
  if (im.gopOpen) {
    GopInfo g = im.gop;
    bool open = im.gopHasRasl || im.gopHasLeading;
    if (g.startsWithIdr) open = false;
    g.closed = !open;
    double fps = frameRate();
    g.durationSec = fps > 0 ? double(im.gopShown) / fps : 0.0;
    g.bitrateBps = g.durationSec > 0 ? double(g.bytes) * 8.0 / g.durationSec : 0.0;
    if (g.closed) ++im.stats.closedGopCount;
    else ++im.stats.openGopCount;
    if (im.stats.gopCount == 1 || int(g.pictureCount) < im.stats.gopLengthMin) im.stats.gopLengthMin = int(g.pictureCount);
    if (int(g.pictureCount) > im.stats.gopLengthMax) im.stats.gopLengthMax = int(g.pictureCount);
    im.gopLengthSum += g.pictureCount;
    if (g.bitrateBps > 0) {
      if (im.stats.gopBitrateMinBps == 0 || g.bitrateBps < im.stats.gopBitrateMinBps) im.stats.gopBitrateMinBps = g.bitrateBps;
      if (g.bitrateBps > im.stats.gopBitrateMaxBps) im.stats.gopBitrateMaxBps = g.bitrateBps;
    }
    if (im.stats.gops.size() < options_.maxGopInfos) im.stats.gops.push_back(g);
    im.gopOpen = false;
  }
}

void VideoEsAnalyzer::onPicture(PictureInfo pic) {
  Impl& im = *impl_;
  pic.decodeIndex = pictureCounter_++;
  // timing tags: the first picture whose first byte lies in a PES chunk gets its pts/dts
  if (!im.tags.empty() && pic.byteOffset >= 0) {
    while (im.tags.size() >= 2 && im.tags[1].streamOffset <= pic.byteOffset) im.tags.pop_front();
    if (!im.tags.empty() && im.tags.front().streamOffset <= pic.byteOffset) {
      pic.pts = im.tags.front().pts;
      pic.dts = im.tags.front().dts;
      im.tags.pop_front();
    }
  }
  if (pic.parseErrors > 0) {
    ++parseErrors_;
    events_.emit(mats::Severity::Warning, "video_parse_error",
                 strf("picture %lld: %s", static_cast<long long>(pic.decodeIndex), pic.lastError.empty() ? "syntax error" : pic.lastError.c_str()), pid_);
  }
  if (extras_) extras_->onPicture(pic);
  updateGopStats(pic);
  // display order assignment (POC based codecs leave displayIndex at -1)
  bool gopStart = (pic.type == mats::PictureType::I && !(pic.flags & kPicIntraOnly) && !(pic.flags & kPicShowExisting)) ||
                  (pic.isKeyFrame && !(pic.flags & kPicShowExisting));
  if (pic.displayIndex < 0 && pic.pocValid) {
    if (gopStart && im.dispChunkOpen) {
      std::vector<Impl::DispEntry> chunk = im.dispChunk;
      std::stable_sort(chunk.begin(), chunk.end(), [](const Impl::DispEntry& a, const Impl::DispEntry& b) { return a.poc < b.poc; });
      for (size_t r = 0; r < chunk.size(); ++r) {
        int64_t di = chunk[r].decodeIndex;
        int64_t pos = di - im.firstStoredDecodeIndex;
        if (pos >= 0 && pos < int64_t(pictures_.size())) pictures_[size_t(pos)].displayIndex = im.dispChunkStart + int64_t(r);
      }
      im.dispChunk.clear();
      im.dispChunkOpen = false;
    }
    if (!im.dispChunkOpen) {
      im.dispChunkOpen = true;
      im.dispChunkStart = pic.decodeIndex;
    }
    im.dispChunk.push_back(Impl::DispEntry{pic.decodeIndex, pic.poc});
  }
  if (options_.maxStoredPictures > 0 && pictures_.size() >= options_.maxStoredPictures) {
    size_t drop = pictures_.size() - options_.maxStoredPictures + 1;
    pictures_.erase(pictures_.begin(), pictures_.begin() + long(drop));
    im.firstStoredDecodeIndex += int64_t(drop);
  }
  if (pictures_.empty()) im.firstStoredDecodeIndex = pic.decodeIndex;
  pictures_.push_back(pic);
  if (pictureCb_) pictureCb_(pic);
}

void VideoEsAnalyzer::updateGopStats(const PictureInfo& pic) {
  Impl& im = *impl_;
  GopStats& s = im.stats;
  ++s.pictureCount;
  s.totalBytes += pic.sizeBytes;
  if (pic.isShown) ++im.shownCount;
  if (pic.flags & kPicHidden) ++s.hiddenCount;
  if (pic.fieldStructure != FieldStructure::Frame) ++s.fieldCount;
  if (pic.parseErrors > 0) ++s.parseErrorPictures;
  if (pic.isReference) ++s.referenceCount;
  else ++s.nonReferenceCount;
  if (s.largestPictureIndex < 0 || pic.sizeBytes > s.largestPictureSize) {
    s.largestPictureIndex = pic.decodeIndex;
    s.largestPictureSize = pic.sizeBytes;
  }
  if (s.smallestPictureIndex < 0 || pic.sizeBytes < s.smallestPictureSize) {
    s.smallestPictureIndex = pic.decodeIndex;
    s.smallestPictureSize = pic.sizeBytes;
  }
  bool showExisting = (pic.flags & kPicShowExisting) != 0;
  if (!showExisting) {
    switch (pic.type) {
      case mats::PictureType::I:
      case mats::PictureType::SI: addTypeStat(s.iStats, pic.sizeBytes); break;
      case mats::PictureType::P:
      case mats::PictureType::SP: addTypeStat(s.pStats, pic.sizeBytes); break;
      case mats::PictureType::B:
      case mats::PictureType::BI: addTypeStat(s.bStats, pic.sizeBytes); break;
      default: addTypeStat(s.otherStats, pic.sizeBytes); break;
    }
  }
  if (pic.type == mats::PictureType::B && !showExisting) {
    s.hasBFrames = true;
    if (pic.isReference) s.bPyramid = true;
    ++im.consecutiveB;
    if (im.consecutiveB > s.maxConsecutiveB) s.maxConsecutiveB = im.consecutiveB;
  } else if (!showExisting) {
    im.consecutiveB = 0;
  }
  char pc = patternChar(pic);
  if (im.pattern.size() < options_.patternMaxLength) im.pattern.push_back(pc);
  if (pic.isKeyFrame && !showExisting) ++s.keyFrameCount;
  bool idrLike = (pic.flags & (kPicIdr | kPicKeyFrame)) != 0 && !showExisting;
  if (idrLike) {
    ++s.idrCount;
    if (im.lastIdrIndex >= 0) {
      int interval = int(pic.decodeIndex - im.lastIdrIndex);
      if (im.idrIntervalCount == 0 || interval < s.idrIntervalMin) s.idrIntervalMin = interval;
      if (interval > s.idrIntervalMax) s.idrIntervalMax = interval;
      im.idrIntervalSum += interval;
      ++im.idrIntervalCount;
    }
    im.lastIdrIndex = pic.decodeIndex;
  }
  // GOP boundaries (decode order): I pictures (not AV1 INTRA_ONLY) and key frames
  bool gopStart = (pic.type == mats::PictureType::I && !(pic.flags & kPicIntraOnly) && !showExisting) ||
                  (pic.isKeyFrame && !showExisting);
  double fps = frameRate();
  if (gopStart) {
    if (im.gopOpen) {
      GopInfo g = im.gop;
      bool open = im.gopHasRasl || im.gopHasLeading;
      if (g.startsWithIdr) open = false;
      if (pic.flags & kPicOpenGopStart && g.pattern.size() == 1) open = open;  // (no-op; open-gop flag concerns the new GOP)
      g.closed = !open;
      g.durationSec = fps > 0 ? double(im.gopShown) / fps : 0.0;
      g.bitrateBps = g.durationSec > 0 ? double(g.bytes) * 8.0 / g.durationSec : 0.0;
      if (g.closed) ++s.closedGopCount;
      else ++s.openGopCount;
      if (s.gopCount == 1 || int(g.pictureCount) < s.gopLengthMin) s.gopLengthMin = int(g.pictureCount);
      if (int(g.pictureCount) > s.gopLengthMax) s.gopLengthMax = int(g.pictureCount);
      im.gopLengthSum += g.pictureCount;
      if (g.bitrateBps > 0) {
        if (s.gopBitrateMinBps == 0 || g.bitrateBps < s.gopBitrateMinBps) s.gopBitrateMinBps = g.bitrateBps;
        if (g.bitrateBps > s.gopBitrateMaxBps) s.gopBitrateMaxBps = g.bitrateBps;
      }
      if (s.gops.size() < options_.maxGopInfos) s.gops.push_back(g);
    }
    im.gop = GopInfo();
    im.gop.index = s.gopCount++;
    im.gop.startDecodeIndex = pic.decodeIndex;
    im.gop.startsWithIdr = (pic.flags & (kPicIdr | kPicKeyFrame | kPicClosedGopStart)) != 0 && !(pic.flags & kPicOpenGopStart);
    im.gop.hasBrokenLink = (pic.flags & kPicBrokenLink) != 0;
    im.gopOpen = true;
    im.gopHasLeading = false;
    im.gopHasRasl = false;
    im.gopStartPoc = pic.poc;
    im.gopStartPocValid = pic.pocValid;
    im.gopStartDisplayIndex = pic.displayIndex;
    im.gopShown = 0;
    // MPEG-2 style explicit open GOP flag: the GOP header says closed_gop = 0
    if (pic.flags & kPicOpenGopStart) im.gopHasLeading = false;  // decided by leading pictures below
  }
  if (im.gopOpen) {
    im.gop.pictureCount++;
    im.gop.bytes += pic.sizeBytes;
    if (pic.isShown) ++im.gopShown;
    if (!showExisting) {
      if (pic.type == mats::PictureType::I) im.gop.iCount++;
      else if (pic.type == mats::PictureType::P) im.gop.pCount++;
      else if (pic.type == mats::PictureType::B) im.gop.bCount++;
    }
    if (im.gop.pattern.size() < kGopPatternMax) im.gop.pattern.push_back(pc);
    if (pic.flags & kPicRasl) im.gopHasRasl = true;
    if (!gopStart) {
      if (im.gopStartPocValid && pic.pocValid && pic.poc < im.gopStartPoc) im.gopHasLeading = true;
      if (im.gopStartDisplayIndex >= 0 && pic.displayIndex >= 0 && pic.displayIndex < im.gopStartDisplayIndex) im.gopHasLeading = true;
    }
  }
}

// ---------------------------------------------------------------- results

double VideoEsAnalyzer::frameRate() const {
  if (impl_->backend) {
    double f = impl_->backend->frameRate();
    if (f > 0) return f;
  }
  return externalFps_;
}

int VideoEsAnalyzer::width() const { return impl_->backend ? impl_->backend->width() : 0; }
int VideoEsAnalyzer::height() const { return impl_->backend ? impl_->backend->height() : 0; }

const EncoderInfo& VideoEsAnalyzer::encoderInfo() const {
  static const EncoderInfo kNone;
  return impl_->backend ? impl_->backend->encoderInfo() : kNone;
}

GopStats VideoEsAnalyzer::gopStats() const {
  const Impl& im = *impl_;
  GopStats s = im.stats;
  s.pattern = im.pattern;
  s.frameRate = frameRate();
  if (s.gopCount > 0) {
    int64_t finished = int64_t(s.closedGopCount + s.openGopCount);
    s.gopLengthAvg = finished > 0 ? double(im.gopLengthSum) / double(finished) : 0.0;
  }
  s.idrIntervalAvg = im.idrIntervalCount > 0 ? double(im.idrIntervalSum) / double(im.idrIntervalCount) : 0.0;
  s.durationSec = s.frameRate > 0 ? double(im.shownCount) / s.frameRate : 0.0;
  s.avgBitrateBps = s.durationSec > 0 ? double(s.totalBytes) * 8.0 / s.durationSec : 0.0;
  if (s.totalBytes > 0) {
    s.iStats.bitsShare = double(s.iStats.bytes) / double(s.totalBytes);
    s.pStats.bitsShare = double(s.pStats.bytes) / double(s.totalBytes);
    s.bStats.bitsShare = double(s.bStats.bytes) / double(s.totalBytes);
    s.otherStats.bitsShare = double(s.otherStats.bytes) / double(s.totalBytes);
  }
  return s;
}

Json VideoEsAnalyzer::headersJson() const {
  Json j = Json::object();
  j.set("codec", codecIdName(codec_));
  j.set("codec_long", codecIdLongName(codec_));
  j.set("format", streamFormatName(format_));
  if (impl_->backend) {
    Json h = impl_->backend->headersJson();
    if (h.isObject()) {
      for (const auto& kv : h.asObject()) j.set(kv.first, kv.second);
    }
  }
  return j;
}

static std::string idrSummary(const GopStats& s) {
  if (s.idrIntervalMax == 0) return strf("%lld key frame(s)", static_cast<long long>(s.idrCount));
  return strf("%lld key frames, interval avg %.1f, min %d, max %d pictures", static_cast<long long>(s.idrCount), s.idrIntervalAvg, s.idrIntervalMin, s.idrIntervalMax);
}

NameValueList VideoEsAnalyzer::encoderParameters() const {
  NameValueList out;
  addParam(out, "Codec", strf("%s (%s)", codecIdLongName(codec_), codecIdName(codec_)));
  addParam(out, "Stream format", streamFormatName(format_));
  if (!impl_->backend) {
    addParam(out, "Status", "no data / codec not detected");
    return out;
  }
  impl_->backend->encoderParameters(&out);
  GopStats s = gopStats();
  if (s.frameRate > 0 && impl_->backend->frameRate() <= 0) addParam(out, "Frame rate (external)", fpsString(s.frameRate) + " fps");
  if (s.pictureCount > 0) {
    addParam(out, "Pictures analysed", strf("%lld (%lld I, %lld P, %lld B%s)", static_cast<long long>(s.pictureCount), static_cast<long long>(s.iStats.count), static_cast<long long>(s.pStats.count), static_cast<long long>(s.bStats.count), s.hiddenCount ? strf(", %lld hidden", static_cast<long long>(s.hiddenCount)).c_str() : ""));
    int64_t finished = int64_t(s.closedGopCount + s.openGopCount);
    if (finished > 0) addParam(out, "GOP length", strf("avg %.1f, min %d, max %d pictures (%lld GOPs)", s.gopLengthAvg, s.gopLengthMin, s.gopLengthMax, static_cast<long long>(finished)));
    if (finished > 0) addParam(out, "GOP structure", s.openGopCount == 0 ? "closed GOP" : (s.closedGopCount == 0 ? "open GOP" : strf("mixed (%lld open, %lld closed)", static_cast<long long>(s.openGopCount), static_cast<long long>(s.closedGopCount))));
    if (s.idrCount > 0) addParam(out, "Key frame interval", idrSummary(s));
    addParam(out, "B-frames", s.hasBFrames ? strf("yes, max %d consecutive%s", s.maxConsecutiveB, s.bPyramid ? ", B-pyramid (B used as reference)" : "") : "no");
    addParam(out, "Picture pattern", s.pattern);
    if (s.avgBitrateBps > 0) addParam(out, "Average bitrate", humanBitrate(s.avgBitrateBps));
    if (s.durationSec > 0) addParam(out, "Duration", formatHms(s.durationSec));
    if (s.iStats.count) addParam(out, "I picture size", strf("avg %.0f B, min %lld, max %lld (%.1f%% of bits)", s.iStats.sizeAvg, static_cast<long long>(s.iStats.sizeMin), static_cast<long long>(s.iStats.sizeMax), s.iStats.bitsShare * 100));
    if (s.pStats.count) addParam(out, "P picture size", strf("avg %.0f B, min %lld, max %lld (%.1f%% of bits)", s.pStats.sizeAvg, static_cast<long long>(s.pStats.sizeMin), static_cast<long long>(s.pStats.sizeMax), s.pStats.bitsShare * 100));
    if (s.bStats.count) addParam(out, "B picture size", strf("avg %.0f B, min %lld, max %lld (%.1f%% of bits)", s.bStats.sizeAvg, static_cast<long long>(s.bStats.sizeMin), static_cast<long long>(s.bStats.sizeMax), s.bStats.bitsShare * 100));
    if (s.parseErrorPictures) addParam(out, "Pictures with syntax errors", strf("%lld", static_cast<long long>(s.parseErrorPictures)));
  }
  const EncoderInfo& enc = encoderInfo();
  if (enc.present) {
    addParam(out, "Encoder", enc.name.empty() ? enc.text.substr(0, 64) : enc.name + (enc.version.empty() ? "" : " " + enc.version));
    if (!enc.options.empty()) {
      std::string optText;
      for (const auto& kv : enc.options) optText += (optText.empty() ? "" : " ") + kv.first + "=" + kv.second;
      addParam(out, "Encoder options", optText);
      for (const auto& kv : enc.options) addParam(out, "option." + kv.first, kv.second);
    } else if (!enc.text.empty()) {
      addParam(out, "Encoder text", enc.text.substr(0, 256));
    }
  }
  return out;
}


Json VideoEsAnalyzer::summary() const {
  Json j = Json::object();
  j.set("codec", codecIdName(codec_));
  j.set("codec_long", codecIdLongName(codec_));
  j.set("format", streamFormatName(format_));
  j.set("width", width());
  j.set("height", height());
  j.set("frame_rate", frameRate());
  j.set("bytes", Json(double(bytesFed_)));
  j.set("pictures", Json(double(pictureCounter_)));
  j.set("parse_errors", Json(double(impl_->backend ? impl_->backend->parseErrorCount() : 0)));
  j.set("gop", gopStats().toJson());
  j.set("stream_stats", streamStats(false).toJson(false));
  Json params = Json::object();
  for (const auto& kv : encoderParameters()) params.set(kv.first, kv.second);
  j.set("encoder_parameters", params);
  const EncoderInfo& enc = encoderInfo();
  if (enc.present) j.set("encoder", enc.toJson());
  return j;
}

}  // namespace codec
}  // namespace mats
