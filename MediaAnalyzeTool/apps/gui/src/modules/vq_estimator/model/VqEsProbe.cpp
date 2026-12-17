#include "modules/vq_estimator/model/VqEsProbe.h"

#include <QFileInfo>
#include <QStringList>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

#include "mats/codec/CodecId.h"
#include "mats/quality/ContentFeatures.h"

#if defined(__has_include)
#if __has_include("mats/codec/HevcBlockParser.h")
#include "mats/codec/HevcBlockParser.h"
#define MATS_VQ_HAVE_HEVC_BLOCKS 1
#endif
#if __has_include("mats/codec/H264BlockInfo.h")
#include "mats/codec/H264BlockInfo.h"
#include "mats/codec/Nal.h"
#define MATS_VQ_HAVE_H264_BLOCKS 1
#endif
#endif

#if defined(MATS_GUI_HAVE_MEDIA)
#include "mats/media/Demuxer.h"
#endif
#if defined(MATS_GUI_HAVE_CONTAINER)
#include "mats/container/ContainerInspector.h"
#endif

namespace mats::gui::vq {

namespace {

constexpr int kDistributionMaxPictures = 240;  // block parsing is CABAC-heavy: bounded for large streams

QString paramValue(const mats::codec::NameValueList& params, const char* name) {
  for (const auto& kv : params)
    if (kv.first == name) return QString::fromStdString(kv.second);
  return QString();
}

QString beforeParen(const QString& s) {
  const auto i = s.indexOf(QLatin1String(" ("));
  return (i > 0 ? s.left(i) : s).trimmed();
}

void appendNal(std::vector<uint8_t>* out, const uint8_t* d, size_t n) {
  static const uint8_t kStart[4] = {0, 0, 0, 1};
  out->insert(out->end(), kStart, kStart + 4);
  out->insert(out->end(), d, d + n);
}

[[maybe_unused]] bool looksAnnexB(const uint8_t* d, size_t n) { return n >= 4 && d[0] == 0 && d[1] == 0 && (d[2] == 1 || (d[2] == 0 && d[3] == 1)); }

[[maybe_unused]] bool lengthPrefixedToAnnexB(const uint8_t* d, size_t n, int lengthSize, std::vector<uint8_t>* out) {
  size_t pos = 0;
  while (pos < n) {
    if (pos + size_t(lengthSize) > n) return false;
    size_t len = 0;
    for (int i = 0; i < lengthSize; ++i) len = (len << 8) | d[pos + size_t(i)];
    pos += size_t(lengthSize);
    if (len > n - pos) return false;
    if (len > 0) appendNal(out, d + pos, len);
    pos += len;
  }
  return true;
}

struct NalConfig {
  int lengthSize = 0;
  std::vector<uint8_t> parameterSets;
};

#if defined(MATS_GUI_HAVE_MEDIA) && defined(MATS_GUI_HAVE_CONTAINER)
uint16_t rd16(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }

// ISO/IEC 14496-15 AVCDecoderConfigurationRecord.
bool parseAvcC(const std::vector<uint8_t>& d, NalConfig* out) {
  if (d.size() < 7 || d[0] != 1) return false;
  NalConfig cfg;
  cfg.lengthSize = (d[4] & 3) + 1;
  size_t pos = 5;
  const int numSps = d[pos++] & 0x1F;
  bool haveSps = false;
  for (int i = 0; i < numSps; ++i) {
    if (pos + 2 > d.size()) return false;
    const size_t len = rd16(&d[pos]);
    pos += 2;
    if (len == 0 || pos + len > d.size()) return false;
    if ((d[pos] & 0x1F) == 7) haveSps = true;
    appendNal(&cfg.parameterSets, &d[pos], len);
    pos += len;
  }
  if (pos < d.size()) {
    const int numPps = d[pos++];
    for (int i = 0; i < numPps; ++i) {
      if (pos + 2 > d.size()) return false;
      const size_t len = rd16(&d[pos]);
      pos += 2;
      if (len == 0 || pos + len > d.size()) return false;
      appendNal(&cfg.parameterSets, &d[pos], len);
      pos += len;
    }
  }
  if (!haveSps) return false;
  *out = std::move(cfg);
  return true;
}

// ISO/IEC 14496-15 HEVCDecoderConfigurationRecord.
bool parseHvcC(const std::vector<uint8_t>& d, NalConfig* out) {
  if (d.size() < 23 || d[0] != 1) return false;
  NalConfig cfg;
  cfg.lengthSize = (d[21] & 3) + 1;
  size_t pos = 22;
  const int numArrays = d[pos++];
  bool haveSps = false;
  for (int a = 0; a < numArrays; ++a) {
    if (pos + 3 > d.size()) return false;
    pos += 1;
    const int numNalus = rd16(&d[pos]);
    pos += 2;
    for (int i = 0; i < numNalus; ++i) {
      if (pos + 2 > d.size()) return false;
      const size_t len = rd16(&d[pos]);
      pos += 2;
      if (len < 2 || pos + len > d.size()) return false;
      if (((d[pos] >> 1) & 0x3F) == 33) haveSps = true;
      appendNal(&cfg.parameterSets, &d[pos], len);
      pos += len;
    }
  }
  if (!haveSps) return false;
  *out = std::move(cfg);
  return true;
}

bool readFileRange(const std::string& path, uint64_t offset, uint64_t size, std::vector<uint8_t>* out) {
  if (size == 0 || size > (uint64_t(1) << 20)) return false;
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  f.seekg(std::streamoff(offset));
  out->resize(size_t(size));
  f.read(reinterpret_cast<char*>(out->data()), std::streamsize(size));
  return f.gcount() == std::streamsize(size);
}

void collectConfigNodes(const mats::container::Node& n, std::vector<const mats::container::Node*>* out) {
  if (n.type == "avcC" || n.type == "hvcC" || n.type == "CodecPrivate") out->push_back(&n);
  for (const auto& c : n.children) collectConfigNodes(c, out);
}

bool findNalConfig(const std::string& path, mats::codec::CodecId codec, NalConfig* out) {
  mats::container::ContainerInspector inspector;
  mats::container::InspectorOptions opt;
  opt.maxClusters = 1;
  opt.maxChunks = 1;
  opt.maxTreeClusters = 0;
  opt.maxTreeFragments = 0;
  opt.parseFragments = false;
  opt.verifyCrc = false;
  mats::container::ContainerReport report;
  if (!inspector.analyze(path, opt, &report).ok()) return false;
  std::vector<const mats::container::Node*> nodes;
  collectConfigNodes(report.root, &nodes);
  for (const auto* n : nodes) {
    std::vector<uint8_t> payload;
    if (!readFileRange(path, n->payloadOffset(), n->payloadSize(), &payload)) continue;
    if (codec == mats::codec::CodecId::H264 && parseAvcC(payload, out)) return true;
    if (codec == mats::codec::CodecId::HEVC && parseHvcC(payload, out)) return true;
  }
  return false;
}
#endif

// Feeds Annex B / OBU bytes to the analyser and (HEVC) the block parser.
class Feeder {
 public:
  explicit Feeder(mats::codec::VideoEsAnalyzer* a) : analyzer_(a) {}
  ~Feeder() = default;
  void feedRaw(const uint8_t* d, size_t n) {
    analyzer_->feed(d, n);
    feedBlocks(d, n);
  }
  void feedAu(const uint8_t* d, size_t n, int64_t pts, int64_t dts, int64_t pos) {
    analyzer_->feedAccessUnit(d, n, pts, dts, pos);
    feedBlocks(d, n);
  }
  void finish(EsProbeResult* r) {
#if defined(MATS_VQ_HAVE_H264_BLOCKS)
    if (h264_) {
      if (!h264Done_) {
        h264Split_.flush([this](const mats::codec::AnnexBSplitter::Output& o) { h264_->feedNal(o.data.data(), o.data.size(), o.offset); });
        h264_->flush();
      }
      const mats::codec::H264BlockStats& st = h264_->streamStats().total();
      r->distributionPictures = int(st.pictures);
      double total = 0.0;
      for (int c = 0; c < mats::codec::kH264SyntaxClassCount; ++c) {
        const double bits = st.classBits[size_t(c)];
        if (bits <= 0.0) continue;
        total += bits;
        r->distribution.push_back({QString::fromLatin1(mats::codec::h264SyntaxClassName(mats::codec::H264SyntaxClass(c))), bits});
      }
      r->distributionTotalBits = total;
      r->distributionNote = QStringLiteral("%1 over %2 pictures (H.264 macroblock parser)")
                                .arg(st.pictures >= uint64_t(kDistributionMaxPictures) ? QStringLiteral("estimated over the first") : QStringLiteral("estimated"))
                                .arg(st.pictures);
      return;
    }
#endif
#if defined(MATS_VQ_HAVE_HEVC_BLOCKS)
    if (!hevc_) return;
    if (!hevcDone_) hevc_->flush();
    const mats::codec::HevcBlockStats& st = hevc_->streamStats();
    r->distributionPictures = int(st.pictures);
    double total = 0.0;
    for (int e = 0; e < mats::codec::kHevcSyntaxElementCount; ++e) {
      const double bits = st.syntax.bits[size_t(e)];
      if (bits <= 0.0) continue;
      total += bits;
      r->distribution.push_back({QString::fromLatin1(mats::codec::hevcSyntaxElementName(mats::codec::HevcSyntaxElement(e))), bits});
    }
    r->distributionTotalBits = total;
    r->distributionNote = st.pictures >= uint64_t(kDistributionMaxPictures)
                              ? QStringLiteral("estimated over the first %1 pictures (HEVC block parser)").arg(st.pictures)
                              : QStringLiteral("estimated over %1 pictures (HEVC block parser)").arg(st.pictures);
#else
    (void)r;
#endif
  }

 private:
  void feedBlocks(const uint8_t* d, size_t n) {
#if defined(MATS_VQ_HAVE_H264_BLOCKS)
    if (analyzer_->codec() == mats::codec::CodecId::H264 && !h264Done_) {
      if (!h264_) {
        mats::codec::H264BlockParserOptions o;
        o.estimateCabacBits = true;
        o.computeStats = true;
        o.maxQueuedPictures = 1;
        o.maxErrors = 100;
        h264_ = std::make_unique<mats::codec::H264BlockParser>(o);
        h264_->setPictureCallback([](const mats::codec::H264PictureBlocks&) {});
      }
      // NAL units may straddle chunk boundaries: split first, then feed whole NAL units
      h264Split_.feed(d, n, [this](const mats::codec::AnnexBSplitter::Output& o) {
        if (!h264Done_) h264_->feedNal(o.data.data(), o.data.size(), o.offset);
      });
      if (h264_->counters().pictures >= kDistributionMaxPictures) {
        h264_->flush();
        h264Done_ = true;
      }
    }
#endif
#if defined(MATS_VQ_HAVE_HEVC_BLOCKS)
    if (analyzer_->codec() == mats::codec::CodecId::HEVC && !hevcDone_) {
      if (!hevc_) {
        mats::codec::HevcBlockParserOptions o;
        o.keepCandidates = false;
        o.accumulateStats = true;
        o.maxQueuedPictures = 2;
        hevc_ = std::make_unique<mats::codec::HevcBlockParser>(o);
        hevc_->setPictureCallback([](mats::codec::HevcPictureBlocks&) {});
      }
      hevc_->feedAnnexB(d, n);
      if (hevc_->counters().pictures >= kDistributionMaxPictures) {
        hevc_->flush();
        hevcDone_ = true;
      }
    }
#else
    (void)d;
    (void)n;
#endif
  }
  mats::codec::VideoEsAnalyzer* analyzer_;
#if defined(MATS_VQ_HAVE_H264_BLOCKS)
  std::unique_ptr<mats::codec::H264BlockParser> h264_;
  mats::codec::AnnexBSplitter h264Split_;
  bool h264Done_ = false;
#endif
#if defined(MATS_VQ_HAVE_HEVC_BLOCKS)
  std::unique_ptr<mats::codec::HevcBlockParser> hevc_;
  bool hevcDone_ = false;
#endif
};

bool isCancelled(const std::atomic<bool>* c) { return c && c->load(); }

bool isEsExtension(const QString& path) {
  static const QStringList ext = {QStringLiteral("264"), QStringLiteral("h264"), QStringLiteral("avc"), QStringLiteral("26l"),
                                  QStringLiteral("jsv"), QStringLiteral("265"), QStringLiteral("h265"), QStringLiteral("hevc"),
                                  QStringLiteral("266"), QStringLiteral("h266"), QStringLiteral("vvc"), QStringLiteral("ivf"),
                                  QStringLiteral("obu"), QStringLiteral("av1"), QStringLiteral("m2v"), QStringLiteral("mpv"),
                                  QStringLiteral("m1v"), QStringLiteral("avs3"), QStringLiteral("vp9")};
  return ext.contains(QFileInfo(path).suffix().toLower());
}

// ISOBMFF / Matroska / RIFF / MPEG-TS / M2TS / MPEG-PS / FLV signatures.
bool looksLikeContainer(const std::vector<uint8_t>& h) {
  auto at = [&h](size_t off, const char* sig) {
    const size_t n = std::char_traits<char>::length(sig);
    return h.size() >= off + n && std::equal(sig, sig + n, h.begin() + std::ptrdiff_t(off), [](char a, uint8_t b) { return uint8_t(a) == b; });
  };
  if (at(4, "ftyp") || at(4, "moov") || at(4, "mdat") || at(4, "free") || at(4, "wide") || at(4, "skip") || at(4, "styp")) return true;
  if (h.size() >= 4 && h[0] == 0x1A && h[1] == 0x45 && h[2] == 0xDF && h[3] == 0xA3) return true;
  if (at(0, "RIFF") || at(0, "FLV")) return true;
  if (h.size() > 376 && h[0] == 0x47 && h[188] == 0x47) return true;
  if (h.size() > 388 && h[4] == 0x47 && h[196] == 0x47) return true;
  if (h.size() >= 4 && h[0] == 0 && h[1] == 0 && h[2] == 1 && h[3] == 0xBA) return true;
  return false;
}

}  // namespace

bool blockDistributionAvailable() {
#if defined(MATS_VQ_HAVE_HEVC_BLOCKS) || defined(MATS_VQ_HAVE_H264_BLOCKS)
  return true;
#else
  return false;
#endif
}

QString codecDisplayName(const QString& s) {
  if (s == QLatin1String("h264")) return QStringLiteral("AVC/H.264");
  if (s == QLatin1String("hevc")) return QStringLiteral("HEVC/H.265");
  if (s == QLatin1String("vvc")) return QStringLiteral("VVC/H.266");
  if (s == QLatin1String("av1")) return QStringLiteral("AV1");
  if (s == QLatin1String("vp9")) return QStringLiteral("VP9");
  if (s == QLatin1String("avs3")) return QStringLiteral("AVS3");
  if (s == QLatin1String("mpeg2video")) return QStringLiteral("MPEG-2 Video");
  if (s == QLatin1String("mpeg1video")) return QStringLiteral("MPEG-1 Video");
  return s.toUpper();
}

QString EsProbeResult::summaryLine() const {
  QStringList parts;
  parts << codecDisplay;
  if (!profile.isEmpty()) parts << QStringLiteral("\"%1\"").arg(profile);
  if (!chroma.isEmpty()) parts << chroma;
  if (width > 0) parts << QStringLiteral("%1 x %2").arg(width).arg(height);
  if (fps > 0) parts << QStringLiteral("%1fps").arg(fps, 0, 'f', 2);
  return QLatin1Char('[') + parts.join(QLatin1Char(' ')) + QLatin1Char(']');
}

EsProbeResult probeEncodedStream(const QString& path, const std::atomic<bool>* cancel, const ProbeProgress& progress) {
  EsProbeResult r;
  r.path = path;
  const std::string p = path.toStdString();
  std::ifstream f(p, std::ios::binary);
  if (!f) {
    r.error = QStringLiteral("cannot open %1").arg(path);
    return r;
  }
  const qint64 fileSize = QFileInfo(path).size();
  std::vector<uint8_t> head(size_t(256) * 1024);
  f.read(reinterpret_cast<char*>(head.data()), std::streamsize(head.size()));
  head.resize(size_t(f.gcount()));
  mats::codec::StreamFormat sf = mats::codec::StreamFormat::Unknown;
  mats::codec::CodecId detected = mats::codec::detectVideoCodec(head.data(), head.size(), &sf);
  // Containers first (AVCC length prefixes inside MP4/MKV can look like Annex B start codes), then the ES
  // extensions, then content sniffing.
  const bool native = !looksLikeContainer(head) && (isEsExtension(path) || detected != mats::codec::CodecId::Unknown);

  mats::codec::VideoEsAnalyzer::Options ao;
  ao.collectSyntaxUnits = false;
  ao.collectDpb = false;
  ao.retainStreamBytes = false;
  mats::codec::VideoEsAnalyzer analyzer(mats::codec::CodecId::Unknown, ao);
  Feeder feeder(&analyzer);

  if (native) {
    r.inputMode = QStringLiteral("elementary stream (native parser)");
    f.clear();
    f.seekg(0);
    std::vector<uint8_t> buf(size_t(1) << 20);
    qint64 done = 0;
    while (f && !isCancelled(cancel)) {
      f.read(reinterpret_cast<char*>(buf.data()), std::streamsize(buf.size()));
      const std::streamsize got = f.gcount();
      if (got <= 0) break;
      feeder.feedRaw(buf.data(), size_t(got));
      done += got;
      if (progress && fileSize > 0) progress(double(done) / double(fileSize));
    }
    analyzer.flush();
  } else {
#if defined(MATS_GUI_HAVE_MEDIA)
    r.inputMode = QStringLiteral("container demux (FFmpeg)");
    mats::media::Demuxer demuxer;
    const mats::Status s = demuxer.open(p);
    if (!s.ok()) {
      r.error = QStringLiteral("cannot open %1: %2").arg(path, QString::fromStdString(s.message()));
      return r;
    }
    const mats::MediaDescriptor& desc = demuxer.descriptor();
    r.container = QString::fromStdString(desc.container);
    r.containerDurationSec = desc.durationSec;
    const mats::StreamDescriptor* vs = desc.firstVideo();
    if (!vs) {
      r.error = QStringLiteral("no video stream in %1").arg(path);
      return r;
    }
    const int index = vs->index;
    for (const auto& st : desc.streams) demuxer.setStreamEnabled(st.index, st.index == index);
    const mats::codec::CodecId codec = mats::codec::codecIdFromName(vs->codec);
    if (codec == mats::codec::CodecId::Unknown || !mats::codec::isVideoCodec(codec)) {
      r.error = QStringLiteral("codec '%1' is not supported by the elementary stream analyser").arg(QString::fromStdString(vs->codec));
      return r;
    }
    if (vs->frameRate > 0) analyzer.setFrameRate(vs->frameRate);
    if (vs->bitrate > 0) r.declaredBitrate = QStringLiteral("%1 kbit/s").arg(double(vs->bitrate) / 1000.0, 0, 'f', 1);
    NalConfig nalCfg;
    bool nalCfgLoaded = false, firstPacket = true;
    std::vector<uint8_t> conv;
    mats::media::MediaPacket pkt;
    int packets = 0;
    while (!isCancelled(cancel) && demuxer.readPacket(&pkt)) {
      if (pkt.streamIndex != index || pkt.data.empty()) continue;
      const uint8_t* data = pkt.data.data();
      size_t size = pkt.data.size();
      conv.clear();
      if ((codec == mats::codec::CodecId::H264 || codec == mats::codec::CodecId::HEVC || codec == mats::codec::CodecId::VVC) && !looksAnnexB(data, size)) {
        if (!nalCfgLoaded) {
          nalCfgLoaded = true;
#if defined(MATS_GUI_HAVE_CONTAINER)
          if (codec != mats::codec::CodecId::VVC && !findNalConfig(p, codec, &nalCfg)) nalCfg = NalConfig();
#endif
          if (nalCfg.lengthSize == 0) nalCfg.lengthSize = 4;
        }
        if (firstPacket) conv = nalCfg.parameterSets;
        if (!lengthPrefixedToAnnexB(data, size, nalCfg.lengthSize, &conv)) conv.assign(data, data + size);
        data = conv.data();
        size = conv.size();
      } else if (codec == mats::codec::CodecId::AV1 && size > 0 && ((data[0] >> 3) & 0x0F) != 2) {
        conv = {0x12, 0x00};  // temporal delimiter per temporal unit (MP4/MKV carry none)
        conv.insert(conv.end(), data, data + size);
        data = conv.data();
        size = conv.size();
      }
      firstPacket = false;
      const int64_t pts = pkt.hasPts() ? demuxer.rescalePtsTo90k(index, pkt.pts) : INT64_MIN;
      const int64_t dts = pkt.dts != INT64_MIN ? demuxer.rescalePtsTo90k(index, pkt.dts) : INT64_MIN;
      feeder.feedAu(data, size, pts, dts, pkt.pos);
      if (progress && (++packets % 64) == 0) progress(std::max(0.0, demuxer.progress()));
    }
    analyzer.flush();
#else
    r.error = QStringLiteral("not an elementary stream and container demuxing (mats_media) is not available");
    return r;
#endif
  }
  if (isCancelled(cancel)) {
    r.error = QStringLiteral("cancelled");
    return r;
  }
  if (analyzer.pictureCount() == 0) {
    r.error = QStringLiteral("no pictures found (unsupported or corrupt stream)");
    return r;
  }
  feeder.finish(&r);

  r.codec = QString::fromLatin1(mats::codec::codecIdName(analyzer.codec()));
  r.codecLong = QString::fromLatin1(mats::codec::codecIdLongName(analyzer.codec()));
  r.codecDisplay = codecDisplayName(r.codec);
  r.params = analyzer.encoderParameters();
  r.headers = analyzer.headersJson();
  r.gop = analyzer.gopStats();
  r.stats = analyzer.streamStats(false);
  r.width = analyzer.width() > 0 ? analyzer.width() : r.stats.width;
  r.height = analyzer.height() > 0 ? analyzer.height() : r.stats.height;
  r.fps = analyzer.frameRate() > 0 ? analyzer.frameRate() : (r.stats.frameRate > 0 ? r.stats.frameRate : 25.0);
  r.bitDepth = r.stats.bitDepth > 0 ? r.stats.bitDepth : 8;
  static const char* kChroma[] = {"4:0:0", "4:2:0", "4:2:2", "4:4:4"};
  r.chroma = QString::fromLatin1(kChroma[qBound(0, r.stats.chromaFormatIdc, 3)]);
  const QString chromaParam = paramValue(r.params, "Chroma format");
  if (!chromaParam.isEmpty()) r.chroma = beforeParen(chromaParam);
  r.profile = beforeParen(paramValue(r.params, "Profile"));
  r.level = paramValue(r.params, "Level");
  if (r.level.isEmpty()) r.level = paramValue(r.params, "Tier / Level");
  r.level = beforeParen(r.level);
  r.codingMode = beforeParen(paramValue(r.params, "Entropy coding"));
  r.durationSec = r.stats.durationSec > 0 ? r.stats.durationSec : double(analyzer.pictureCount()) / r.fps;

  // shown pictures in display order
  const std::vector<mats::codec::PictureInfo>& pics = analyzer.pictures();
  r.pictures.reserve(pics.size());
  bool haveDisplay = true;
  for (const auto& pi : pics) {
    if (!pi.isShown) continue;
    EsPicture e;
    e.decodeIndex = pi.decodeIndex;
    e.displayIndex = pi.displayIndex;
    e.type = pi.typeChar();
    e.bytes = pi.sizeBytes;
    e.qp = pi.qp;
    if (pi.displayIndex < 0) haveDisplay = false;
    r.pictures.push_back(e);
  }
  if (haveDisplay)
    std::stable_sort(r.pictures.begin(), r.pictures.end(), [](const EsPicture& a, const EsPicture& b) { return a.displayIndex < b.displayIndex; });
  for (size_t i = 0; i < r.pictures.size(); ++i) r.pictures[i].displayIndex = int64_t(i);

  if (r.stats.qpAvg >= 0)
    r.ePsnr = mats::quality::estimatePsnrFromQp(r.codec.toStdString(), r.stats.qpAvg, r.bitDepth);
  r.ok = true;
  if (progress) progress(1.0);
  return r;
}

}  // namespace mats::gui::vq
