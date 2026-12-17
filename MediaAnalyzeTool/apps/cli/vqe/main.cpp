// mats-vqe: full-reference video quality estimation (PSNR, SSIM, MS-SSIM, MSE, MSAD, VQM, NQI, VMAF) of a
// distorted sequence against a reference. Raw YUV / Y4M inputs are read with mats_yuv; any FFmpeg readable
// input (when built with mats_media) is decoded and, if needed, scaled to the reference geometry.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "common/CliArgs.h"
#include "common/CliCommon.h"
#include "mats/core/FileUtil.h"
#include "mats/core/FrameSource.h"
#include "mats/core/Json.h"
#include "mats/core/StringUtil.h"
#include "mats/quality/FrameMetrics.h"
#include "mats/quality/QualityComparer.h"
#include "mats/quality/Vmaf.h"
#include "mats/yuv/YuvFormat.h"
#include "mats/yuv/YuvFrameSource.h"

#ifdef MATS_CLI_HAVE_MEDIA
#include "mats/media/FfmpegLog.h"
#include "mats/media/QualityRunner.h"
#endif

namespace {

using mats::FrameSource;
using mats::Json;
using mats::MediaDescriptor;
using mats::Status;
using mats::strf;
using mats::quality::MetricSet;

const char* const kProg = "mats-vqe";

bool isRawPath(const std::string& path) {
  const std::string ext = mats::fileExtension(path);
  return ext == "yuv" || ext == "raw" || ext == "y4m" || ext == "rgb" || ext == "nv12" || ext == "i420" || ext == "yuv420p" ||
         ext == "yuyv";
}

// Drops the first `skip` video frames of another source.
class SkipFrameSource : public FrameSource {
 public:
  SkipFrameSource(std::unique_ptr<FrameSource> inner, int64_t skip) : inner_(std::move(inner)), skip_(skip) {
    descriptor_ = inner_->descriptor();
    for (auto& s : descriptor_.streams)
      if (s.isVideo() && s.frameCount > 0) s.frameCount = std::max<int64_t>(0, s.frameCount - skip_);
  }
  const MediaDescriptor& descriptor() const override { return descriptor_; }
  bool nextVideo(mats::VideoFrame* frame) override {
    if (!skipped_) {
      skipped_ = true;
      for (int64_t i = 0; i < skip_; ++i)
        if (!inner_->nextVideo(frame)) return false;
    }
    return inner_->nextVideo(frame);
  }
  bool nextAudio(mats::AudioFrame*) override { return false; }
  mats::StreamDescriptor::Kind next(mats::VideoFrame* video, mats::AudioFrame*) override {
    return nextVideo(video) ? mats::StreamDescriptor::Kind::Video : mats::StreamDescriptor::Kind::Unknown;
  }
  int64_t decodeErrors() const override { return inner_->decodeErrors(); }
  Status lastError() const override { return inner_->lastError(); }
  double progress() const override { return inner_->progress(); }

 private:
  std::unique_ptr<FrameSource> inner_;
  MediaDescriptor descriptor_;
  int64_t skip_;
  bool skipped_ = false;
};

Status openSource(const std::string& path, const mats::yuv::YuvFormat* fmt, std::unique_ptr<FrameSource>* out) {
  const bool raw = isRawPath(path);
#ifdef MATS_CLI_HAVE_MEDIA
  mats::media::ReaderOptions ro;
  ro.decodeAudio = false;
  return mats::media::openQualitySource(path, raw ? fmt : nullptr, ro, out);
#else
  if (!raw && !(fmt && fmt->valid())) {
    return Status::Error("only raw YUV / Y4M inputs are supported (built without FFmpeg); use --size/--pix-fmt for raw files");
  }
  std::unique_ptr<mats::yuv::YuvFrameSource> src(new mats::yuv::YuvFrameSource);
  Status s = (fmt && fmt->valid()) ? src->open(path, *fmt) : src->open(path);
  if (!s.ok()) return s;
  *out = std::move(src);
  return Status::Ok();
#endif
}

std::string describeSource(const MediaDescriptor& d) {
  const mats::StreamDescriptor* v = d.firstVideo();
  if (!v) return d.container;
  std::string s = strf("%s, %dx%d", v->codec.empty() ? d.container.c_str() : v->codec.c_str(), v->width, v->height);
  if (v->pixelFormat != mats::PixelFormat::Unknown) s += std::string(" ") + mats::pixelFormatInfo(v->pixelFormat).name;
  if (v->frameRate > 0) s += strf(" %.3g fps", v->frameRate);
  if (v->frameCount > 0) s += strf(", %lld frames", static_cast<long long>(v->frameCount));
  return s;
}

bool parseMetrics(const std::string& list, MetricSet* out, std::string* bad) {
  static const char* const kKnown[] = {"psnr", "ssim", "msssim", "ms-ssim", "ms_ssim", "mse", "msad", "vqm", "nqi",
                                       "uqi",  "vmaf", "delta",  "all",     "default"};
  std::vector<std::string> names;
  for (const std::string& raw : mats::split(list, ',')) {
    const std::string n = mats::toLower(mats::trim(raw));
    if (n.empty()) continue;
    bool known = false;
    for (const char* k : kKnown) known = known || n == k;
    if (!known) {
      *bad = n;
      return false;
    }
    names.push_back(n);
  }
  *out = mats::quality::metricSetFromNames(names);
  return *out != MetricSet::None;
}

// Builds a raw format description from --size/--pix-fmt/--fps (invalid when no size was given).
bool buildYuvFormat(const std::string& size, const std::string& pixFmt, double fps, mats::yuv::YuvFormat* out, std::string* err) {
  mats::yuv::YuvFormat f;
  if (!size.empty() && !mats::cli::parseSize(size, &f.width, &f.height)) {
    *err = "invalid size '" + size + "' (expected WxH)";
    return false;
  }
  if (!pixFmt.empty()) {
    f.format = mats::pixelFormatFromName(pixFmt);
    if (f.format == mats::PixelFormat::Unknown) {
      *err = "unknown pixel format '" + pixFmt + "' (see --list-pix-fmts)";
      return false;
    }
  }
  if (fps > 0) f.fps = fps;
  if (size.empty()) f.width = f.height = 0;
  *out = f;
  return true;
}

// ------------------------------------------------------------------------------------------ averages table
void printRow(const char* name, const mats::RunningStats* planes, int planeCount, const mats::RunningStats* combined,
              const mats::RunningStats& range, int prec) {
  std::printf("%-12s", name);
  for (int p = 0; p < 3; ++p) {
    if (planes && p < planeCount && planes[p].count()) std::printf(" %10s", mats::cli::fmtNumber(planes[p].mean(), prec).c_str());
    else std::printf(" %10s", "-");
  }
  std::printf(" %10s", combined && combined->count() ? mats::cli::fmtNumber(combined->mean(), prec).c_str() : "-");
  std::printf(" %10s %10s %10s\n", range.count() ? mats::cli::fmtNumber(range.min(), prec).c_str() : "-",
              range.count() ? mats::cli::fmtNumber(range.max(), prec).c_str() : "-",
              range.count() > 1 ? mats::cli::fmtNumber(range.stddev(), prec).c_str() : "-");
}

void printTable(const mats::quality::SequenceMetrics& s, MetricSet set, int planes) {
  std::printf("\n%-12s %10s %10s %10s %10s %10s %10s %10s\n", "Metric", "Y", "U", "V", "Avg", "Min", "Max", "StdDev");
  std::printf("%s\n", std::string(12 + 8 * 11, '-').c_str());
  using mats::quality::has;
  if (has(set, MetricSet::Psnr)) {
    printRow("PSNR (dB)", s.psnr, planes, &s.psnrAvg, s.psnrAvg.count() ? s.psnrAvg : s.psnr[0], 3);
    std::printf("%-12s", "APSNR (dB)");
    for (int p = 0; p < 3; ++p) std::printf(" %10s", p < planes ? mats::cli::fmtNumber(s.sequencePsnr[p], 3).c_str() : "-");
    std::printf(" %10s\n", mats::cli::fmtNumber(s.sequencePsnrAvg, 3).c_str());
  }
  if (has(set, MetricSet::Ssim)) printRow("SSIM", s.ssim, planes, &s.ssimAvg, s.ssimAvg.count() ? s.ssimAvg : s.ssim[0], 5);
  if (has(set, MetricSet::MsSsim)) printRow("MS-SSIM", nullptr, 0, &s.msSsim, s.msSsim, 5);
  if (has(set, MetricSet::Mse)) printRow("MSE", s.mse, planes, &s.mseAvg, s.mseAvg.count() ? s.mseAvg : s.mse[0], 4);
  if (has(set, MetricSet::Msad)) printRow("MSAD", s.msad, planes, nullptr, s.msad[0], 4);
  if (has(set, MetricSet::Nqi)) printRow("NQI/UQI", nullptr, 0, &s.nqi, s.nqi, 5);
  if (has(set, MetricSet::Vqm)) printRow("VQM", nullptr, 0, &s.vqm, s.vqm, 4);
  if (has(set, MetricSet::Delta)) printRow("Delta", nullptr, 0, &s.delta, s.delta, 4);
  if (has(set, MetricSet::Vmaf) && s.vmaf.count()) {
    printRow("VMAF", nullptr, 0, &s.vmaf, s.vmaf, 3);
    std::printf("%-12s pooled mean %s, harmonic mean %s\n", "", mats::cli::fmtNumber(s.vmafPooledMean, 3).c_str(),
                mats::cli::fmtNumber(s.vmafHarmonicMean, 3).c_str());
  }
  std::printf("(Min/Max/StdDev refer to the Avg column, or to Y when no average exists; MS-SSIM/NQI/VQM are luma only)\n");
  if (s.identicalFrames > 0) {
    std::printf("Identical frames: %lld of %lld (PSNR statistics use 100 dB for identical frames)\n",
                static_cast<long long>(s.identicalFrames), static_cast<long long>(s.count));
  }
}

}  // namespace

int main(int argc, char** argv) {
  mats::cli::Args args(kProg, "full-reference video quality estimation (reference vs distorted)");
  args.positional("reference", "reference: raw .yuv/.y4m or any FFmpeg readable file");
  args.positional("distorted", "distorted/processed sequence");
  args.option("size", 's', "WxH", "raw YUV frame size (both inputs unless --dist-size)");
  args.option("pix-fmt", 'p', "fmt", "raw pixel format: i420|yuv420p|nv12|yuv420p10le|yuyv422|yuv422p|yuv444p|... (default yuv420p)");
  args.option("dist-size", 0, "WxH", "raw frame size of the distorted input (default: --size)");
  args.option("dist-pix-fmt", 0, "fmt", "raw pixel format of the distorted input (default: --pix-fmt)");
  args.option("fps", 0, "rate", "frame rate of raw inputs (time column)", "25");
  args.option("metrics", 'm', "list", "comma separated: psnr,ssim,msssim,mse,msad,vqm,nqi,vmaf,delta | all | default", "psnr,ssim,mse");
  args.option("frames", 'n', "N", "compare at most N frame pairs (0 = all)", "0");
  args.option("skip-ref", 0, "N", "skip the first N reference frames", "0");
  args.option("skip-dist", 0, "N", "skip the first N distorted frames", "0");
  args.option("align", 0, "R", "automatic temporal alignment: search offsets -R..+R (after the skips)");
  args.option("csv", 'c', "file", "per-frame metrics as CSV ('-' = stdout)");
  args.flag("json", 'j', "print the JSON summary on stdout instead of the table");
  args.flag("json-frames", 0, "include per-frame metrics in the JSON output");
  args.option("worst", 0, "N", "list the N worst frames (0 = none)", "5");
  args.option("vmaf-model", 0, "model", "VMAF model name or .json path", "vmaf_v0.6.1");
  args.option("threads", 't', "N", "worker threads (0 = auto)", "0");
  args.flag("no-scale", 0, "fail instead of scaling when the resolutions differ");
  args.flag("list-pix-fmts", 0, "list supported raw pixel formats and exit");
  args.flag("verbose", 'v', "verbose diagnostics");
  args.flag("quiet", 'q', "no progress bar, only errors on stderr");

  for (int i = 1; i < argc; ++i) {
    if (std::string(argv[i]) == "--list-pix-fmts") {
      for (mats::PixelFormat f : mats::allPixelFormats()) {
        const mats::PixelFormatInfo& info = mats::pixelFormatInfo(f);
        std::printf("%-14s %d-bit %s\n", info.name, info.bitDepth, info.packed ? "packed" : (info.semiPlanar ? "semi-planar" : "planar"));
      }
      return mats::cli::kExitOk;
    }
  }
  if (!args.parse(argc, argv)) {
    for (int i = 1; i < argc; ++i)
      if (std::string(argv[i]) == "-h" || std::string(argv[i]) == "--help") return mats::cli::kExitOk;
    return mats::cli::kExitError;
  }
  const bool quiet = args.getFlag("quiet");
  const bool verbose = args.getFlag("verbose");
  mats::cli::setupLogging(verbose, quiet);
#ifdef MATS_CLI_HAVE_MEDIA
  mats::media::installFfmpegLogRouting(verbose ? mats::LogLevel::Warning : mats::LogLevel::Error);
#endif

  const std::string refPath = args.positional(0), distPath = args.positional(1);
  for (const std::string& p : {refPath, distPath})
    if (!mats::isUrl(p) && !mats::fileExists(p)) return mats::cli::fail(kProg, "input not found: " + p);

  // numeric options
  long long frames = 0, skipRef = 0, skipDist = 0, worst = 0, threads = 0;
  if (!mats::cli::parseNonNegative(args.get("frames"), &frames)) return mats::cli::fail(kProg, "invalid --frames value");
  if (!mats::cli::parseNonNegative(args.get("skip-ref"), &skipRef)) return mats::cli::fail(kProg, "invalid --skip-ref value");
  if (!mats::cli::parseNonNegative(args.get("skip-dist"), &skipDist)) return mats::cli::fail(kProg, "invalid --skip-dist value");
  if (!mats::cli::parseNonNegative(args.get("worst"), &worst)) return mats::cli::fail(kProg, "invalid --worst value");
  if (!mats::cli::parseNonNegative(args.get("threads"), &threads)) return mats::cli::fail(kProg, "invalid --threads value");
  long long alignRange = 0;
  if (args.has("align") && (!mats::cli::parseNonNegative(args.get("align"), &alignRange) || alignRange > 1000))
    return mats::cli::fail(kProg, "invalid --align value");
  const double fps = args.getDouble("fps", 25.0);
  if (!(fps > 0)) return mats::cli::fail(kProg, "invalid --fps value");

  // metrics
  MetricSet metrics = MetricSet::None;
  std::string badMetric;
  if (!parseMetrics(args.get("metrics"), &metrics, &badMetric))
    return mats::cli::fail(kProg, badMetric.empty() ? "no metric selected" : "unknown metric '" + badMetric + "'");
  bool vmafRequested = mats::quality::has(metrics, MetricSet::Vmaf);
  std::string vmafInfo;
  if (vmafRequested) {
    vmafInfo = mats::quality::VmafScorer::availabilityInfo();
    if (!mats::quality::VmafScorer::isAvailable()) {
      mats::cli::warn(kProg, "VMAF is not available in this build (" + vmafInfo +
                                 "); build with libvmaf (MATS_WITH_VMAF) or install an ffmpeg with the libvmaf filter");
      metrics = metrics & ~MetricSet::Vmaf;
      if (metrics == MetricSet::None) return mats::cli::fail(kProg, "VMAF was the only requested metric and it is unavailable");
    } else if (verbose) {
      std::fprintf(stderr, "%s: VMAF backend: %s\n", kProg, vmafInfo.c_str());
    }
  }

  // raw formats
  mats::yuv::YuvFormat refFmt, distFmt;
  std::string err;
  if (!buildYuvFormat(args.get("size"), args.get("pix-fmt"), fps, &refFmt, &err)) return mats::cli::fail(kProg, err);
  if (!buildYuvFormat(args.get("dist-size", args.get("size")), args.get("dist-pix-fmt", args.get("pix-fmt")), fps, &distFmt, &err))
    return mats::cli::fail(kProg, err);
  // --pix-fmt without --size: take the geometry from the file name ("clip_1920x1080.yuv")
  auto completeFromName = [&](const std::string& path, const std::string& pixFmt, mats::yuv::YuvFormat* f) {
    if (f->valid() || pixFmt.empty() || !isRawPath(path)) return;
    mats::yuv::YuvFormat guess;
    if (mats::yuv::guessFormatFromFileName(path, &guess) && !guess.y4m) {
      f->width = guess.width;
      f->height = guess.height;
    }
  };
  completeFromName(refPath, args.get("pix-fmt"), &refFmt);
  completeFromName(distPath, args.get("dist-pix-fmt", args.get("pix-fmt")), &distFmt);

  // open inputs
  std::unique_ptr<FrameSource> ref, dist;
  Status s = openSource(refPath, refFmt.valid() ? &refFmt : nullptr, &ref);
  if (!s.ok()) return mats::cli::fail(kProg, "reference " + refPath + ": " + s.message());
  s = openSource(distPath, distFmt.valid() ? &distFmt : nullptr, &dist);
  if (!s.ok()) return mats::cli::fail(kProg, "distorted " + distPath + ": " + s.message());
  const MediaDescriptor refDesc = ref->descriptor();
  const MediaDescriptor distDesc = dist->descriptor();
  const mats::StreamDescriptor* rv = refDesc.firstVideo();
  const mats::StreamDescriptor* dv = distDesc.firstVideo();
  if (!rv || !dv) return mats::cli::fail(kProg, "both inputs need a video stream");

  if (skipRef > 0) ref.reset(new SkipFrameSource(std::move(ref), skipRef));
  if (skipDist > 0) dist.reset(new SkipFrameSource(std::move(dist), skipDist));

  bool scaled = false;
  if (rv->width > 0 && dv->width > 0 && (rv->width != dv->width || rv->height != dv->height)) {
    const std::string mismatch = strf("resolution mismatch: reference %dx%d, distorted %dx%d", rv->width, rv->height, dv->width, dv->height);
#ifdef MATS_CLI_HAVE_MEDIA
    if (args.getFlag("no-scale")) return mats::cli::fail(kProg, mismatch);
    const mats::PixelFormat pf = rv->pixelFormat != mats::PixelFormat::Unknown ? rv->pixelFormat : dv->pixelFormat;
    dist.reset(new mats::media::ScalingFrameSource(std::move(dist), rv->width, rv->height, pf));
    scaled = true;
    if (!quiet) mats::cli::warn(kProg, mismatch + " - distorted frames are scaled to the reference size");
#else
    return mats::cli::fail(kProg, mismatch + " (scaling needs FFmpeg)");
#endif
  }

  mats::quality::ComparerOptions copt;
  // MSE is needed for the sequence PSNR (APSNR, PSNR of the mean MSE): computed whenever PSNR is selected,
  // but only reported when requested.
  copt.metrics = mats::quality::has(metrics, MetricSet::Psnr) ? (metrics | MetricSet::Mse) : metrics;
  copt.maxFrames = frames;
  copt.threads = int(threads);
  copt.worstN = int(worst);
  copt.vmaf.model = args.get("vmaf-model");
  if (args.has("align")) {
    copt.autoAlign = true;
    copt.alignSearchRange = int(alignRange);
  }

  mats::cli::ProgressBar bar(!quiet);
  int64_t pairs = 0;
  mats::quality::QualityComparer comparer;
  s = comparer.run(*ref, *dist, copt, [&](int64_t, int64_t total, const mats::quality::FrameMetrics& fm) {
    ++pairs;
    const double frac = total > 0 ? std::min(1.0, double(pairs) / double(total)) : 0.0;
    std::string suffix = strf("frame %lld", static_cast<long long>(pairs));
    if (total > 0) suffix += strf("/%lld", static_cast<long long>(total));
    if (mats::quality::hasValue(fm.psnrAvg)) suffix += " PSNR " + mats::cli::fmtNumber(fm.psnrAvg, 2);
    bar.update(frac, suffix);
  });
  if (pairs > 0) bar.finish();
  if (!s.ok()) return mats::cli::fail(kProg, s.message());

  const auto& results = comparer.results();
  const mats::quality::SequenceMetrics& seq = comparer.sequence();
  if (results.empty()) return mats::cli::fail(kProg, "no frame pairs compared (empty input or skips beyond the end)");
  bool vmafOk = vmafRequested && mats::quality::has(metrics, MetricSet::Vmaf) && comparer.vmafStatus().ok();
  if (vmafRequested && mats::quality::has(metrics, MetricSet::Vmaf) && !comparer.vmafStatus().ok())
    mats::cli::warn(kProg, "VMAF failed: " + comparer.vmafStatus().message());

  // CSV
  if (args.has("csv")) {
    const std::string csvPath = args.get("csv");
    if (csvPath == "-") mats::cli::writeTextOutput("-", mats::quality::toCsvString(results, metrics));
    else {
      Status cs = mats::quality::exportCsv(results, csvPath, metrics);
      if (!cs.ok()) return mats::cli::fail(kProg, "cannot write " + csvPath + ": " + cs.message());
    }
  }
  const bool csvOnStdout = args.has("csv") && args.get("csv") == "-";

  int planes = 3;
  if (!results.empty()) planes = std::max(1, std::min(3, results.front().planes));

  if (args.getFlag("json")) {
    Json root = Json::object();
    root.set("tool", kProg);
    Json r = Json::object();
    r.set("path", refPath);
    r.set("skipped", static_cast<long long>(skipRef));
    r.set("descriptor", refDesc.toJson());
    root.set("reference", r);
    Json d = Json::object();
    d.set("path", distPath);
    d.set("skipped", static_cast<long long>(skipDist));
    d.set("scaled", scaled);
    d.set("descriptor", distDesc.toJson());
    root.set("distorted", d);
    Json ml = Json::array();
    for (MetricSet m : {MetricSet::Psnr, MetricSet::Ssim, MetricSet::MsSsim, MetricSet::Mse, MetricSet::Msad, MetricSet::Nqi,
                        MetricSet::Vqm, MetricSet::Vmaf, MetricSet::Delta})
      if (mats::quality::has(metrics, m)) ml.push_back(mats::quality::metricName(m));
    root.set("metrics", ml);
    root.set("framesCompared", static_cast<long long>(results.size()));
    root.set("appliedOffset", comparer.appliedOffset());
    if (vmafRequested) {
      Json v = Json::object();
      v.set("available", mats::quality::VmafScorer::isAvailable());
      v.set("info", vmafInfo);
      v.set("computed", vmafOk);
      if (!comparer.vmafStatus().ok()) v.set("error", comparer.vmafStatus().message());
      root.set("vmaf", v);
    }
    root.set("sequence", seq.toJson(metrics));
    if (args.getFlag("json-frames")) root.set("frames", mats::quality::toJson(results, metrics));
    std::FILE* out = csvOnStdout ? stderr : stdout;
    std::fprintf(out, "%s\n", root.dump(2).c_str());
    return mats::cli::kExitOk;
  }
  if (csvOnStdout) return mats::cli::kExitOk;

  std::printf("Reference : %s (%s)%s\n", refPath.c_str(), describeSource(refDesc).c_str(),
              skipRef ? strf(", %lld frames skipped", skipRef).c_str() : "");
  std::printf("Distorted : %s (%s)%s%s\n", distPath.c_str(), describeSource(distDesc).c_str(),
              skipDist ? strf(", %lld frames skipped", skipDist).c_str() : "", scaled ? ", scaled to reference" : "");
  std::printf("Compared  : %zu frame pairs", results.size());
  if (comparer.appliedOffset() != 0 || copt.autoAlign) std::printf(", temporal offset %d", comparer.appliedOffset());
  std::printf("\n");
  if (vmafRequested && !vmafOk) std::printf("VMAF      : not computed (%s)\n", vmafInfo.c_str());
  printTable(seq, metrics, planes);
  if (worst > 0 && seq.identicalFrames < seq.count && !seq.worstFrames.empty()) {
    std::printf("\nWorst frames:\n");
    for (const auto& fm : seq.worstFrames) {
      if (fm.identical) continue;
      std::printf("  #%-6lld", static_cast<long long>(fm.index));
      if (mats::quality::hasValue(fm.psnrAvg)) std::printf(" PSNR %8s dB", mats::cli::fmtNumber(fm.psnrAvg, 3).c_str());
      if (mats::quality::hasValue(fm.ssimAvg)) std::printf("  SSIM %s", mats::cli::fmtNumber(fm.ssimAvg, 5).c_str());
      if (mats::quality::hasValue(fm.vmaf)) std::printf("  VMAF %s", mats::cli::fmtNumber(fm.vmaf, 2).c_str());
      std::printf("\n");
    }
  }
  return mats::cli::kExitOk;
}
