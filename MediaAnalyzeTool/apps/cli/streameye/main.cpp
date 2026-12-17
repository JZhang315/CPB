// mats-streameye: video elementary stream / container codec analysis (picture types, GOP structure,
// parameter sets, encoder parameters, bitrate) built on mats::codec::VideoEsAnalyzer.
//
// Raw elementary streams (.264/.265/.266/.m2v/.obu/.ivf ...) are parsed natively. Containers and transport
// streams are demultiplexed with mats_media (FFmpeg) when available; length-prefixed (MP4/MKV) H.264/HEVC
// packets are converted to Annex B using the avcC/hvcC record found by mats_container.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "common/CliArgs.h"
#include "common/CliCommon.h"
#include "mats/codec/CodecId.h"
#include "mats/codec/PictureInfo.h"
#include "mats/codec/VideoEsAnalyzer.h"
#include "mats/core/Csv.h"
#include "mats/core/FileUtil.h"
#include "mats/core/Json.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

#ifdef MATS_CLI_HAVE_MEDIA
#include "mats/media/Demuxer.h"
#include "mats/media/FfmpegLog.h"
#include "mats/media/MediaProbe.h"
#endif
#ifdef MATS_CLI_HAVE_CONTAINER
#include "mats/container/ContainerInspector.h"
#endif

namespace {

using mats::Json;
using mats::strf;
using mats::codec::CodecId;
using mats::codec::PictureInfo;
using mats::codec::VideoEsAnalyzer;

const char* const kProg = "mats-streameye";

bool isEsExtension(const std::string& ext) {
  static const char* const kExt[] = {"264", "h264", "avc", "26l", "jsv", "jvt", "265", "h265", "hevc", "266", "h266", "vvc",
                                     "m2v", "m1v", "mpv", "obu", "ivf", "av1", "annexb", "avs3"};
  for (const char* e : kExt)
    if (ext == e) return true;
  return false;
}

std::string tsString(int64_t v) { return v == INT64_MIN ? std::string() : std::to_string(v); }
std::string secString(int64_t v) { return v == INT64_MIN ? std::string() : strf("%.6f", double(v) / 90000.0); }

// ------------------------------------------------------------------------------------------ CSV output
class PictureCsv {
 public:
  bool open(const std::string& path) {
    if (path == "-") {
      toStdout_ = true;
    } else {
      file_.open(path, std::ios::binary | std::ios::trunc);
      if (!file_) return false;
    }
    writer_.reset(new mats::CsvWriter(toStdout_ ? static_cast<std::ostream&>(buffer_) : static_cast<std::ostream&>(file_)));
    writer_->row({"decode_index", "display_index", "poc", "type", "type_detail", "codec_type", "key_frame", "idr", "reference", "shown",
                  "temporal_id", "structure", "byte_offset", "size_bytes", "nal_count", "slices", "tiles", "width", "height",
                  "qp_min", "qp_max", "qp_avg", "pts", "dts", "pts_sec", "dts_sec", "sei", "cc_pairs", "hdr", "parse_errors", "last_error"});
    return true;
  }
  void add(const PictureInfo& p) {
    if (!writer_) return;
    writer_->row({std::to_string(p.decodeIndex), std::to_string(p.displayIndex), p.pocValid ? std::to_string(p.poc) : std::string(),
                  std::string(1, p.type == mats::PictureType::Unknown ? '?' : p.typeChar()), p.typeString(), p.codecTypeName,
                  p.isKeyFrame ? "1" : "0", (p.flags & mats::codec::kPicIdr) ? "1" : "0", p.isReference ? "1" : "0",
                  p.isShown ? "1" : "0", std::to_string(p.temporalId), mats::codec::fieldStructureName(p.fieldStructure),
                  p.byteOffset >= 0 ? std::to_string(p.byteOffset) : std::string(), std::to_string(p.sizeBytes),
                  std::to_string(p.nalCount), std::to_string(p.sliceCount), std::to_string(p.tileCount), std::to_string(p.width),
                  std::to_string(p.height), p.qpMin >= 0 ? std::to_string(p.qpMin) : std::string(),
                  p.qpMax >= 0 ? std::to_string(p.qpMax) : std::string(), p.qpAvg >= 0 ? strf("%.2f", p.qpAvg) : std::string(),
                  tsString(p.pts), tsString(p.dts), secString(p.pts), secString(p.dts), p.hasSei ? "1" : "0",
                  std::to_string(p.ccPairCount), p.hasHdrMetadata ? "1" : "0", std::to_string(p.parseErrors), p.lastError});
  }
  bool finish() {
    if (toStdout_) return mats::cli::writeTextOutput("-", buffer_.str());
    file_.flush();
    return bool(file_);
  }

 private:
  bool toStdout_ = false;
  std::ofstream file_;
  std::ostringstream buffer_;
  std::unique_ptr<mats::CsvWriter> writer_;
};

#ifdef MATS_CLI_HAVE_MEDIA
// ------------------------------------------------------------------------------------------ AVCC -> Annex B
struct NalConfig {
  int lengthSize = 0;                 // 0 = packets are Annex B already / unknown
  std::vector<uint8_t> parameterSets; // Annex B encoded VPS/SPS/PPS(/SEI) from the configuration record
};

void appendNal(std::vector<uint8_t>* out, const uint8_t* d, size_t n) {
  static const uint8_t kStart[4] = {0, 0, 0, 1};
  out->insert(out->end(), kStart, kStart + 4);
  out->insert(out->end(), d, d + n);
}

#ifdef MATS_CLI_HAVE_CONTAINER
uint16_t rd16(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }

// ISO/IEC 14496-15 AVCDecoderConfigurationRecord.
bool parseAvcC(const std::vector<uint8_t>& d, NalConfig* out) {
  if (d.size() < 7 || d[0] != 1) return false;
  NalConfig cfg;
  cfg.lengthSize = (d[4] & 3) + 1;
  size_t pos = 5;
  int numSps = d[pos++] & 0x1F;
  bool haveSps = false;
  for (int i = 0; i < numSps; ++i) {
    if (pos + 2 > d.size()) return false;
    size_t len = rd16(&d[pos]);
    pos += 2;
    if (len == 0 || pos + len > d.size()) return false;
    if ((d[pos] & 0x1F) == 7) haveSps = true;
    appendNal(&cfg.parameterSets, &d[pos], len);
    pos += len;
  }
  if (pos < d.size()) {
    int numPps = d[pos++];
    for (int i = 0; i < numPps; ++i) {
      if (pos + 2 > d.size()) return false;
      size_t len = rd16(&d[pos]);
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
  int numArrays = d[pos++];
  bool haveSps = false;
  for (int a = 0; a < numArrays; ++a) {
    if (pos + 3 > d.size()) return false;
    pos += 1;  // array_completeness + NAL_unit_type
    int numNalus = rd16(&d[pos]);
    pos += 2;
    for (int i = 0; i < numNalus; ++i) {
      if (pos + 2 > d.size()) return false;
      size_t len = rd16(&d[pos]);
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

#endif  // MATS_CLI_HAVE_CONTAINER

bool looksAnnexB(const uint8_t* d, size_t n) {
  return n >= 4 && d[0] == 0 && d[1] == 0 && (d[2] == 1 || (d[2] == 0 && d[3] == 1));
}

// Converts length-prefixed NAL units to Annex B. Fails when the lengths do not tile the packet exactly.
bool lengthPrefixedToAnnexB(const uint8_t* d, size_t n, int lengthSize, std::vector<uint8_t>* out) {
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

#endif  // MATS_CLI_HAVE_MEDIA

#if defined(MATS_CLI_HAVE_MEDIA) && defined(MATS_CLI_HAVE_CONTAINER)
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

// Locates the avcC / hvcC record (ISOBMFF box or Matroska CodecPrivate) with the native container parser.
bool findNalConfig(const std::string& path, CodecId codec, NalConfig* out) {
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
    if (codec == CodecId::H264 && parseAvcC(payload, out)) return true;
    if (codec == CodecId::HEVC && parseHvcC(payload, out)) return true;
  }
  return false;
}
#endif

// ------------------------------------------------------------------------------------------ inputs
struct RunConfig {
  std::string path;
  int64_t maxFrames = 0;
  int streamIndex = -1;
  CodecId forcedCodec = CodecId::Unknown;
  Json inputInfo = Json::object();
};

// Applies a forced codec. VideoEsAnalyzer currently drops the first fed chunk when the codec is preset instead of
// auto-detected (the chunk is only kept in the detection buffer for CodecId::Unknown), so the analyser is primed
// with four zero bytes, which are legal leading zero bytes for Annex B and MPEG-1/2 video byte streams. AV1 is
// never forced this way (zero bytes are not a valid OBU): its detection is reliable.
void applyForcedCodec(VideoEsAnalyzer& a, CodecId codec) {
  if (codec == CodecId::Unknown || codec == CodecId::AV1) return;
  a.setCodec(codec);
  static const uint8_t kZeros[4] = {0, 0, 0, 0};
  a.feed(kZeros, sizeof(kZeros));
}

bool reachedLimit(const VideoEsAnalyzer& a, const RunConfig& rc) { return rc.maxFrames > 0 && a.pictureCount() >= rc.maxFrames; }

int analyzeNative(VideoEsAnalyzer& analyzer, RunConfig& rc) {
  std::ifstream f(rc.path, std::ios::binary);
  if (!f) return mats::cli::fail(kProg, "cannot open " + rc.path);
  applyForcedCodec(analyzer, rc.forcedCodec);
  // Small chunks when a picture limit is set, so that the analysis stops close to the limit.
  std::vector<uint8_t> buf(rc.maxFrames > 0 ? 2048 : (size_t(1) << 20));
  while (f && !reachedLimit(analyzer, rc)) {
    f.read(reinterpret_cast<char*>(buf.data()), std::streamsize(buf.size()));
    std::streamsize got = f.gcount();
    if (got <= 0) break;
    analyzer.feed(buf.data(), size_t(got));
  }
  if (!reachedLimit(analyzer, rc)) analyzer.flush();
  rc.inputInfo.set("mode", "elementary stream (native parser)");
  return mats::cli::kExitOk;
}

#ifdef MATS_CLI_HAVE_MEDIA
int analyzeContainer(VideoEsAnalyzer& analyzer, RunConfig& rc, bool verbose) {
  mats::media::Demuxer demuxer;
  mats::Status s = demuxer.open(rc.path);
  if (!s.ok()) return mats::cli::fail(kProg, "cannot open " + rc.path + ": " + s.message());
  const mats::MediaDescriptor& desc = demuxer.descriptor();
  const mats::StreamDescriptor* vs = nullptr;
  if (rc.streamIndex >= 0) {
    for (const auto& st : desc.streams)
      if (st.index == rc.streamIndex) vs = &st;
    if (!vs) return mats::cli::fail(kProg, strf("no stream %d in %s", rc.streamIndex, rc.path.c_str()));
    if (vs->isAudio()) return mats::cli::fail(kProg, strf("stream %d of %s is an audio stream", rc.streamIndex, rc.path.c_str()));
  } else {
    for (const auto& st : desc.streams) {
      if (st.isVideo()) {
        vs = &st;
        break;
      }
    }
    if (!vs) {
      // e.g. AV1 in MPEG-TS on older FFmpeg versions ("bin_data"): try the first data stream with auto detection
      for (const auto& st : desc.streams) {
        if (st.kind == mats::StreamDescriptor::Kind::Data || st.kind == mats::StreamDescriptor::Kind::Unknown) {
          vs = &st;
          break;
        }
      }
      if (!vs) return mats::cli::fail(kProg, "no video stream in " + rc.path);
      mats::cli::warn(kProg, strf("no video stream recognised by the demuxer; trying stream #%d (%s) with codec auto-detection", vs->index,
                                  vs->codec.c_str()));
    }
  }
  const int index = vs->index;
  for (const auto& st : desc.streams) demuxer.setStreamEnabled(st.index, st.index == index);

  // Codec of the stream according to the container; the analyser itself auto-detects the codec from the bytes.
  const CodecId containerCodec = mats::codec::codecIdFromName(vs->codec);
  if (rc.forcedCodec == CodecId::Unknown && containerCodec != CodecId::Unknown && containerCodec != CodecId::H264 &&
      containerCodec != CodecId::HEVC && containerCodec != CodecId::VVC && containerCodec != CodecId::MPEG2Video &&
      containerCodec != CodecId::MPEG1Video && containerCodec != CodecId::AV1 && containerCodec != CodecId::VP9 &&
      containerCodec != CodecId::AVS3) {
    return mats::cli::fail(kProg, strf("stream %d codec '%s' is not supported by the elementary stream analyser "
                                       "(supported: h264, hevc, vvc, mpeg1/2 video, av1, vp9, avs3)", index, vs->codec.c_str()));
  }
  if (rc.forcedCodec == CodecId::Unknown && containerCodec == CodecId::Unknown && vs->isVideo()) {
    return mats::cli::fail(kProg, strf("stream %d codec '%s' is not supported by the elementary stream analyser "
                                       "(supported: h264, hevc, vvc, mpeg1/2 video, av1, vp9, avs3)", index, vs->codec.c_str()));
  }
  const CodecId codec = rc.forcedCodec != CodecId::Unknown ? rc.forcedCodec : containerCodec;
  applyForcedCodec(analyzer, rc.forcedCodec);
  if (vs->frameRate > 0) analyzer.setFrameRate(vs->frameRate);

  rc.inputInfo.set("mode", "container demux (FFmpeg)");
  rc.inputInfo.set("container", desc.container);
  rc.inputInfo.set("stream_index", index);
  if (vs->id >= 0) rc.inputInfo.set("stream_id", vs->id);
  rc.inputInfo.set("stream_codec", vs->codec);
  if (!vs->profile.empty()) rc.inputInfo.set("stream_profile", vs->profile);
  if (vs->bitrate > 0) rc.inputInfo.set("stream_bitrate_bps", Json(double(vs->bitrate)));
  if (desc.durationSec > 0) rc.inputInfo.set("container_duration_sec", desc.durationSec);

  NalConfig nalCfg;
  bool nalCfgLoaded = false;
  bool warnedNoConfig = false;
  bool firstPacket = true;
  int64_t packets = 0, convertedPackets = 0;
  std::vector<uint8_t> conv;
  mats::media::MediaPacket pkt;
  while (!reachedLimit(analyzer, rc) && demuxer.readPacket(&pkt)) {
    if (pkt.streamIndex != index || pkt.data.empty()) continue;
    ++packets;
    const uint8_t* data = pkt.data.data();
    size_t size = pkt.data.size();
    conv.clear();
    if ((codec == CodecId::H264 || codec == CodecId::HEVC || codec == CodecId::VVC) && !looksAnnexB(data, size)) {
      if (!nalCfgLoaded) {
        nalCfgLoaded = true;
#ifdef MATS_CLI_HAVE_CONTAINER
        if (codec != CodecId::VVC && !findNalConfig(rc.path, codec, &nalCfg)) nalCfg = NalConfig();
#endif
        if (nalCfg.lengthSize == 0) nalCfg.lengthSize = 4;  // ISOBMFF/Matroska default
        if (nalCfg.parameterSets.empty() && !warnedNoConfig) {
          warnedNoConfig = true;
          mats::cli::warn(kProg, "length-prefixed packets without a usable avcC/hvcC record: parameter sets must be in-band");
        }
      }
      if (firstPacket) conv = nalCfg.parameterSets;
      if (!lengthPrefixedToAnnexB(data, size, nalCfg.lengthSize, &conv)) {
        if (verbose) mats::cli::warn(kProg, strf("packet %lld: malformed NAL length prefixes, fed as is", static_cast<long long>(packets)));
        conv.assign(data, data + size);
      } else {
        ++convertedPackets;
      }
      data = conv.data();
      size = conv.size();
    } else if (codec == CodecId::AV1 && size > 0 && ((data[0] >> 3) & 0x0F) != 2) {
      // Section 5 packets from MP4/MKV/WebM carry no temporal delimiter: add one per temporal unit.
      conv = {0x12, 0x00};
      conv.insert(conv.end(), data, data + size);
      data = conv.data();
      size = conv.size();
    }
    firstPacket = false;
    const int64_t pts = pkt.hasPts() ? demuxer.rescalePtsTo90k(index, pkt.pts) : INT64_MIN;
    const int64_t dts = pkt.dts != INT64_MIN ? demuxer.rescalePtsTo90k(index, pkt.dts) : INT64_MIN;
    analyzer.feedAccessUnit(data, size, pts, dts, pkt.pos);
  }
  const mats::Status le = demuxer.lastError();
  if (!demuxer.eof() && !le.ok() && !reachedLimit(analyzer, rc)) mats::cli::warn(kProg, "demuxer: " + le.message());
  if (!reachedLimit(analyzer, rc)) analyzer.flush();
  rc.inputInfo.set("packets", Json(double(packets)));
  if (containerCodec != CodecId::Unknown && analyzer.codec() != CodecId::Unknown && analyzer.codec() != containerCodec &&
      !(containerCodec == CodecId::MPEG2Video && analyzer.codec() == CodecId::MPEG1Video)) {
    mats::cli::warn(kProg, strf("container signals %s but the stream was detected as %s", mats::codec::codecIdName(containerCodec),
                                mats::codec::codecIdName(analyzer.codec())));
  }
  if (convertedPackets > 0) {
    rc.inputInfo.set("annexb_conversion", true);
    rc.inputInfo.set("nal_length_size", nalCfg.lengthSize);
  }
  return mats::cli::kExitOk;
}
#endif

// ------------------------------------------------------------------------------------------ text output
void printSummaryText(const VideoEsAnalyzer& a, const RunConfig& rc, bool showOptions) {
  std::printf("File                    : %s\n", rc.path.c_str());
  std::printf("Input                   : %s\n", rc.inputInfo.get("mode", "").c_str());
  if (rc.inputInfo.contains("container")) {
    std::printf("Container               : %s, stream #%d (%s)\n", rc.inputInfo.get("container", "").c_str(),
                rc.inputInfo.get("stream_index", -1), rc.inputInfo.get("stream_codec", "").c_str());
  }
  std::printf("Bytes analysed          : %s\n", mats::humanBytes(uint64_t(std::max<int64_t>(0, a.bytesFed()))).c_str());
  for (const auto& kv : a.encoderParameters()) {
    if (!showOptions && mats::startsWith(kv.first, "option.")) continue;
    std::string value = kv.second;
    if (!showOptions && kv.first == "Encoder options" && value.size() > 240) value = value.substr(0, 237) + "... (--options for all)";
    std::printf("%-24s: %s\n", kv.first.c_str(), value.c_str());
  }
  if (a.parseErrorCount() > 0) std::printf("%-24s: %lld\n", "Parse errors", static_cast<long long>(a.parseErrorCount()));
}

void printGopTable(const mats::codec::GopStats& s) {
  std::printf("\nGOP list (%zu)\n", s.gops.size());
  std::printf("%6s %8s %6s %4s %4s %4s %10s %11s %-6s %s\n", "GOP", "start", "pics", "I", "P", "B", "bytes", "kbit/s", "type", "pattern");
  for (const auto& g : s.gops) {
    std::string pattern = g.pattern;
    if (pattern.size() > 48) pattern = pattern.substr(0, 45) + "...";
    std::string type = g.startsWithIdr ? "IDR" : (g.closed ? "closed" : "open");
    if (g.hasBrokenLink) type += "*";
    std::printf("%6lld %8lld %6lld %4d %4d %4d %10lld %11s %-6s %s\n", static_cast<long long>(g.index),
                static_cast<long long>(g.startDecodeIndex), static_cast<long long>(g.pictureCount), g.iCount, g.pCount, g.bCount,
                static_cast<long long>(g.bytes), g.bitrateBps > 0 ? strf("%.1f", g.bitrateBps / 1000.0).c_str() : "-", type.c_str(),
                pattern.c_str());
  }
}

}  // namespace

int main(int argc, char** argv) {
  mats::cli::Args args(kProg, "video elementary stream / container codec analysis (picture types, GOP, headers, encoder parameters)");
  args.positional("input", "raw ES (.264 .265 .266 .m2v .obu .ivf ...) or container/TS file");
  args.flag("json", 'j', "print the summary as JSON on stdout");
  args.option("csv", 'c', "file", "write the per-picture table as CSV ('-' = stdout)");
  args.flag("headers", 'H', "dump parameter sets / sequence headers (VPS/SPS/PPS/sequence header/SEI) as JSON");
  args.flag("gop", 'g', "print the GOP list");
  args.option("max-frames", 'n', "N", "stop after N pictures (0 = all)", "0");
  args.option("codec", 0, "name", "force the codec: h264|hevc|vvc|mpeg2video|mpeg1video|av1 (default: auto)");
  args.option("stream", 's', "index", "video stream index for container input (default: first video stream)");
  args.flag("demux", 0, "force container demultiplexing (FFmpeg) even for ES file extensions");
  args.flag("native", 0, "force the native elementary stream parser (no demultiplexing)");
  args.flag("options", 0, "list individual encoder options (option.*) in the text summary");
  args.flag("verbose", 'v', "verbose diagnostics");
  args.flag("quiet", 'q', "only print errors on stderr");
  if (!args.parse(argc, argv)) {
    for (int i = 1; i < argc; ++i)
      if (std::string(argv[i]) == "-h" || std::string(argv[i]) == "--help") return mats::cli::kExitOk;
    return mats::cli::kExitError;
  }
  const bool verbose = args.getFlag("verbose");
  mats::cli::setupLogging(verbose, args.getFlag("quiet"));

  RunConfig rc;
  rc.path = args.positional(0);
  long long maxFrames = 0;
  if (!mats::cli::parseNonNegative(args.get("max-frames", "0"), &maxFrames)) return mats::cli::fail(kProg, "invalid --max-frames value");
  rc.maxFrames = maxFrames;
  if (args.has("stream")) {
    long long si = 0;
    if (!mats::cli::parseNonNegative(args.get("stream"), &si)) return mats::cli::fail(kProg, "invalid --stream value");
    rc.streamIndex = int(si);
  }
  if (args.has("codec")) {
    rc.forcedCodec = mats::codec::codecIdFromName(args.get("codec"));
    if (!mats::codec::isVideoCodec(rc.forcedCodec)) return mats::cli::fail(kProg, "unsupported --codec '" + args.get("codec") + "'");
  }
  if (!mats::fileExists(rc.path)) return mats::cli::fail(kProg, "input not found: " + rc.path);
  if (args.getFlag("demux") && args.getFlag("native")) return mats::cli::fail(kProg, "--demux and --native are mutually exclusive");

  // Input kind: ES extensions (or --native) -> native parser; everything else -> demux when available.
  bool native = isEsExtension(mats::fileExtension(rc.path));
  if (args.getFlag("native")) native = true;
  if (args.getFlag("demux")) native = false;
#ifndef MATS_CLI_HAVE_MEDIA
  if (!native) {
    if (args.getFlag("demux")) return mats::cli::fail(kProg, "container demultiplexing is not available (built without FFmpeg)");
    if (!args.getFlag("quiet")) mats::cli::warn(kProg, "built without FFmpeg: treating the input as a raw elementary stream");
    native = true;
  }
#else
  mats::media::installFfmpegLogRouting(verbose ? mats::LogLevel::Warning : mats::LogLevel::Error);
#endif

  VideoEsAnalyzer::Options aopt;
  aopt.maxStoredPictures = 1;  // pictures are streamed to the CSV callback
  VideoEsAnalyzer analyzer(CodecId::Unknown, aopt);  // forced codecs: applyForcedCodec()

  PictureCsv csv;
  const bool wantCsv = args.has("csv");
  if (wantCsv && !csv.open(args.get("csv"))) return mats::cli::fail(kProg, "cannot write " + args.get("csv"));
  int64_t csvRows = 0;
  if (wantCsv) {
    analyzer.setPictureCallback([&](const PictureInfo& p) {
      if (rc.maxFrames > 0 && csvRows >= rc.maxFrames) return;
      csv.add(p);
      ++csvRows;
    });
  }

  int rcode = mats::cli::kExitOk;
  if (native) {
    rcode = analyzeNative(analyzer, rc);
  } else {
#ifdef MATS_CLI_HAVE_MEDIA
    rcode = analyzeContainer(analyzer, rc, verbose);
#endif
  }
  if (rcode != mats::cli::kExitOk) return rcode;
  if (wantCsv && !csv.finish()) return mats::cli::fail(kProg, "error writing " + args.get("csv"));

  if (analyzer.pictureCount() == 0) {
    return mats::cli::fail(kProg, analyzer.codec() == CodecId::Unknown ? "no supported video elementary stream detected in " + rc.path
                                                                       : strf("no pictures found (%s)", mats::codec::codecIdName(analyzer.codec())));
  }

  const bool csvOnStdout = wantCsv && args.get("csv") == "-";
  if (args.getFlag("json")) {
    Json root = Json::object();
    root.set("tool", kProg);
    root.set("file", rc.path);
    root.set("input", rc.inputInfo);
    Json summary = analyzer.summary();
    if (!args.getFlag("gop")) {
      Json* gop = summary.find("gop");
      if (gop) gop->erase("gop_list");
    }
    root.set("summary", summary);
    if (args.getFlag("headers")) root.set("headers", analyzer.headersJson());
    if (csvOnStdout) {
      // keep stdout parseable: JSON goes to stderr when the CSV occupies stdout
      std::fprintf(stderr, "%s\n", root.dump(2).c_str());
    } else {
      std::printf("%s\n", root.dump(2).c_str());
    }
    return mats::cli::kExitOk;
  }
  if (csvOnStdout) return mats::cli::kExitOk;  // only the CSV on stdout

  printSummaryText(analyzer, rc, args.getFlag("options"));
  if (args.getFlag("gop")) printGopTable(analyzer.gopStats());
  if (args.getFlag("headers")) std::printf("\nHeaders\n%s\n", analyzer.headersJson().dump(2).c_str());
  return mats::cli::kExitOk;
}
