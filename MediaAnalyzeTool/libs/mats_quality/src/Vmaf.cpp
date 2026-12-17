#include "mats/quality/Vmaf.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>

#include "Process.h"
#include "mats/core/FileUtil.h"
#include "mats/core/Json.h"
#include "mats/core/Log.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/yuv/YuvConvert.h"
#include "mats/yuv/YuvWriter.h"

#if defined(MATS_WITH_VMAF)
extern "C" {
#include <libvmaf/libvmaf.h>
}
#endif

namespace mats {
namespace quality {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

std::mutex gDetectMutex;
bool gDetected = false;
std::string gDetectedFfmpeg;
std::string gDetectedExplicit;

bool ffmpegHasLibvmaf(const std::string& exe) {
  ProcessResult r = runProcess({exe, "-hide_banner", "-filters"}, 20000);
  if (!r.started) return false;
  // the filter list line looks like " ..C libvmaf           VV->V      Calculate the VMAF ..."
  std::vector<std::string> lines = split(r.output, '\n');
  for (const std::string& l : lines) {
    std::vector<std::string> toks = split(trim(l), ' ');
    for (const std::string& t : toks)
      if (t == "libvmaf") return true;
  }
  return false;
}

// Chooses the libvmaf-compatible pixel format for a frame pair (yuv420p/422p/444p at 8/10/12/16 bit).
PixelFormat vmafFormatFor(const VideoFrame& f) {
  switch (f.format) {
    case PixelFormat::YUV420P: case PixelFormat::YUV422P: case PixelFormat::YUV444P:
    case PixelFormat::YUV420P10: case PixelFormat::YUV422P10: case PixelFormat::YUV444P10:
    case PixelFormat::YUV420P12: case PixelFormat::YUV422P12: case PixelFormat::YUV444P12:
    case PixelFormat::YUV420P16:
      return f.format;
    case PixelFormat::NV12: case PixelFormat::NV21: case PixelFormat::YUYV422: case PixelFormat::UYVY422:
    case PixelFormat::GRAY8: case PixelFormat::RGB24: case PixelFormat::BGR24: case PixelFormat::RGBA: case PixelFormat::BGRA:
      return PixelFormat::YUV420P;
    case PixelFormat::P010: case PixelFormat::GRAY10:
      return PixelFormat::YUV420P10;
    case PixelFormat::GRAY16:
      return PixelFormat::YUV420P16;
    default:
      return PixelFormat::YUV420P;
  }
}

const char* ffmpegPixFmtName(PixelFormat f) { return pixelFormatInfo(f).name; }

// Escapes a file path for use as a filter option value inside an ffmpeg -lavfi graph. The value is
// unescaped twice (graph level, then filter-option level), so option separators (':', '=', '\'')
// get a double escape and graph separators ('[', ']', ',', ';') a single one. Backslashes become
// '/' (accepted by ffmpeg on Windows) so "C:\Temp\x.json" -> "C\\:/Temp/x.json".
std::string escapeFilterPath(const std::string& path) {
  std::string out;
  out.reserve(path.size() + 8);
  for (char c : path) {
    if (c == '\\') out += '/';
    else if (c == ':' || c == '=' || c == '\'') { out += "\\\\"; out += c; }
    else if (c == '[' || c == ']' || c == ',' || c == ';') { out += '\\'; out += c; }
    else out += c;
  }
  return out;
}

}  // namespace

// ------------------------------------------------------------------------------------------------- Impl

struct VmafScorer::Impl {
  VmafOptions options;
  bool open = false;
  bool finished = false;
  std::string backend;
  std::vector<int64_t> indices;
  std::vector<double> scores;  // in push order (filled by finish)
  std::map<int64_t, double> byIndex;
  double pooledMean = kNaN, pooledHarmonic = kNaN, pooledMin = kNaN;
  int width = 0, height = 0;
  PixelFormat format = PixelFormat::Unknown;

  // ffmpeg fallback
  bool useFfmpeg = false;
  std::string ffmpegExe;
  std::string refPath, distPath, logPath;
  yuv::YuvWriter refWriter, distWriter;

#if defined(MATS_WITH_VMAF)
  VmafContext* vmaf = nullptr;
  VmafModel* model = nullptr;
  unsigned pictureIndex = 0;
#endif

  Status pushFfmpeg(const VideoFrame& ref, const VideoFrame& dist);
  Status finishFfmpeg();
  void cleanupTemp();
#if defined(MATS_WITH_VMAF)
  Status openLib();
  Status pushLib(const VideoFrame& ref, const VideoFrame& dist);
  Status finishLib();
  void closeLib();
#endif
};

#if defined(MATS_WITH_VMAF)

Status VmafScorer::Impl::openLib() {
  VmafConfiguration cfg;
  std::memset(&cfg, 0, sizeof(cfg));
  cfg.log_level = VMAF_LOG_LEVEL_WARNING;
  cfg.n_threads = options.threads > 0 ? unsigned(options.threads) : 0;
  cfg.n_subsample = options.subsample > 0 ? unsigned(options.subsample) : 1;
  cfg.cpumask = 0;
  int err = vmaf_init(&vmaf, cfg);
  if (err) return Status::Error(strf("libvmaf: vmaf_init failed (%d)", err));
  VmafModelConfig mcfg;
  std::memset(&mcfg, 0, sizeof(mcfg));
  mcfg.name = "vmaf";
  mcfg.flags = VMAF_MODEL_FLAGS_DEFAULT;
  bool isPath = options.model.find('/') != std::string::npos || options.model.find('\\') != std::string::npos || endsWith(toLower(options.model), ".json");
  if (isPath) err = vmaf_model_load_from_path(&model, &mcfg, options.model.c_str());
  else err = vmaf_model_load(&model, &mcfg, options.model.c_str());
  if (err) {
    vmaf_close(vmaf);
    vmaf = nullptr;
    return Status::Error("libvmaf: cannot load model '" + options.model + strf("' (%d)", err));
  }
  err = vmaf_use_features_from_model(vmaf, model);
  if (err) {
    closeLib();
    return Status::Error(strf("libvmaf: vmaf_use_features_from_model failed (%d)", err));
  }
  backend = std::string("libvmaf ") + vmaf_version() + " (built in), model " + options.model;
  return Status::Ok();
}

Status VmafScorer::Impl::pushLib(const VideoFrame& refIn, const VideoFrame& distIn) {
  const PixelFormatInfo& info = pixelFormatInfo(refIn.format);
  VmafPixelFormat pf = VMAF_PIX_FMT_YUV420P;
  if (info.chromaShiftX == 1 && info.chromaShiftY == 0) pf = VMAF_PIX_FMT_YUV422P;
  else if (info.chromaShiftX == 0) pf = VMAF_PIX_FMT_YUV444P;
  unsigned depth = unsigned(info.bitDepth);
  VmafPicture refPic, distPic;
  int err = vmaf_picture_alloc(&refPic, pf, depth, unsigned(refIn.width), unsigned(refIn.height));
  if (err) return Status::Error("libvmaf: picture alloc failed");
  err = vmaf_picture_alloc(&distPic, pf, depth, unsigned(distIn.width), unsigned(distIn.height));
  if (err) {
    vmaf_picture_unref(&refPic);
    return Status::Error("libvmaf: picture alloc failed");
  }
  auto copyPlanes = [&](const VideoFrame& src, VmafPicture* pic) {
    for (int p = 0; p < 3; ++p) {
      int rows = src.planeHeight(p);
      size_t rowBytes = size_t(src.planeWidth(p)) * size_t(info.bytesPerSample);
      for (int y = 0; y < rows; ++y)
        std::memcpy(static_cast<uint8_t*>(pic->data[p]) + size_t(y) * size_t(pic->stride[p]), src.row(p, y), std::min(rowBytes, size_t(pic->stride[p])));
    }
  };
  copyPlanes(refIn, &refPic);
  copyPlanes(distIn, &distPic);
  err = vmaf_read_pictures(vmaf, &refPic, &distPic, pictureIndex++);
  if (err) return Status::Error(strf("libvmaf: vmaf_read_pictures failed (%d)", err));
  return Status::Ok();
}

Status VmafScorer::Impl::finishLib() {
  int err = vmaf_read_pictures(vmaf, nullptr, nullptr, 0);
  if (err) return Status::Error(strf("libvmaf: flush failed (%d)", err));
  scores.assign(indices.size(), kNaN);
  for (unsigned i = 0; i < indices.size(); ++i) {
    double s = kNaN;
    if (vmaf_score_at_index(vmaf, model, &s, i) == 0) {
      scores[i] = s;
      byIndex[indices[i]] = s;
    }
  }
  double pooled = 0;
  if (!indices.empty()) {
    if (vmaf_score_pooled(vmaf, model, VMAF_POOL_METHOD_MEAN, &pooled, 0, unsigned(indices.size() - 1)) == 0) pooledMean = pooled;
    if (vmaf_score_pooled(vmaf, model, VMAF_POOL_METHOD_HARMONIC_MEAN, &pooled, 0, unsigned(indices.size() - 1)) == 0) pooledHarmonic = pooled;
    if (vmaf_score_pooled(vmaf, model, VMAF_POOL_METHOD_MIN, &pooled, 0, unsigned(indices.size() - 1)) == 0) pooledMin = pooled;
  }
  return Status::Ok();
}

void VmafScorer::Impl::closeLib() {
  if (model) vmaf_model_destroy(model);
  model = nullptr;
  if (vmaf) vmaf_close(vmaf);
  vmaf = nullptr;
}

#endif  // MATS_WITH_VMAF

Status VmafScorer::Impl::pushFfmpeg(const VideoFrame& ref, const VideoFrame& dist) {
  if (!refWriter.isOpen()) {
    std::string dir = options.tempDirectory.empty() ? tempDirectory() : options.tempDirectory;
    std::string base = strf("mats_vmaf_%lld_%p", static_cast<long long>(nowWallNs() / 1000000), static_cast<const void*>(this));
    refPath = joinPath(dir, base + "_ref.yuv");
    distPath = joinPath(dir, base + "_dist.yuv");
    logPath = joinPath(dir, base + "_vmaf.json");
    yuv::YuvFormat fmt;
    fmt.width = ref.width;
    fmt.height = ref.height;
    fmt.format = ref.format;
    fmt.fps = 25.0;
    Status s = refWriter.open(refPath, fmt);
    if (!s.ok()) return s;
    s = distWriter.open(distPath, fmt);
    if (!s.ok()) return s;
  }
  Status s = refWriter.write(ref);
  if (!s.ok()) return s;
  return distWriter.write(dist);
}

void VmafScorer::Impl::cleanupTemp() {
  refWriter.close();
  distWriter.close();
  if (!refPath.empty()) std::remove(refPath.c_str());
  if (!distPath.empty()) std::remove(distPath.c_str());
  if (!logPath.empty()) std::remove(logPath.c_str());
  refPath.clear();
  distPath.clear();
  logPath.clear();
}

Status VmafScorer::Impl::finishFfmpeg() {
  refWriter.close();
  distWriter.close();
  if (indices.empty()) return Status::Ok();
  std::string size = strf("%dx%d", width, height);
  std::string pix = ffmpegPixFmtName(format);
  std::string filter = "libvmaf=log_fmt=json:log_path=" + escapeFilterPath(logPath);
  bool isPath = options.model.find('/') != std::string::npos || options.model.find('\\') != std::string::npos || endsWith(toLower(options.model), ".json");
  if (isPath) filter += ":model=path=" + options.model;
  else if (options.model != "vmaf_v0.6.1") filter += ":model=version=" + options.model;
  if (options.threads > 0) filter += strf(":n_threads=%d", options.threads);
  if (options.subsample > 1) filter += strf(":n_subsample=%d", options.subsample);
  std::vector<std::string> argv = {ffmpegExe, "-hide_banner", "-nostdin", "-loglevel", "error", "-y",
                                   "-f", "rawvideo", "-pix_fmt", pix, "-s", size, "-r", "25", "-i", distPath,
                                   "-f", "rawvideo", "-pix_fmt", pix, "-s", size, "-r", "25", "-i", refPath,
                                   "-lavfi", filter, "-f", "null", "-"};
  ProcessResult pr = runProcess(argv, options.ffmpegTimeoutSec > 0 ? options.ffmpegTimeoutSec * 1000 : 0);
  if (!pr.started) return Status::Error("vmaf: cannot start " + ffmpegExe);
  if (pr.timedOut) return Status::Error("vmaf: ffmpeg timed out");
  if (pr.exitCode != 0) return Status::Error("vmaf: ffmpeg failed: " + trim(pr.output));
  Json log;
  std::string err;
  if (!Json::parseFile(logPath, &log, &err)) return Status::Error("vmaf: cannot parse ffmpeg log: " + err);
  const Json& frames = log["frames"];
  scores.assign(indices.size(), kNaN);
  double sum = 0, invSum = 0, mn = std::numeric_limits<double>::infinity();
  int64_t n = 0;
  for (size_t i = 0; i < frames.size(); ++i) {
    const Json& fr = frames[i];
    int fnum = fr.get("frameNum", int(i));
    const Json& metrics = fr["metrics"];
    const Json* v = metrics.find("vmaf");
    if (!v) continue;
    double s = v->asDouble(kNaN);
    if (fnum >= 0 && size_t(fnum) < scores.size()) {
      scores[size_t(fnum)] = s;
      byIndex[indices[size_t(fnum)]] = s;
    }
    sum += s;
    invSum += 1.0 / (s + 1.0);
    mn = std::min(mn, s);
    ++n;
  }
  const Json& pooled = log["pooled_metrics"]["vmaf"];
  if (pooled.isObject()) {
    pooledMean = pooled.get("mean", kNaN);
    pooledHarmonic = pooled.get("harmonic_mean", kNaN);
    pooledMin = pooled.get("min", kNaN);
  }
  if (n > 0) {
    if (std::isnan(pooledMean)) pooledMean = sum / double(n);
    if (std::isnan(pooledHarmonic)) pooledHarmonic = double(n) / invSum - 1.0;
    if (std::isnan(pooledMin)) pooledMin = mn;
  }
  return Status::Ok();
}

// ------------------------------------------------------------------------------------------------- VmafScorer

VmafScorer::VmafScorer() : impl_(new Impl) {}
VmafScorer::~VmafScorer() { close(); }

bool VmafScorer::builtInLibvmaf() {
#if defined(MATS_WITH_VMAF)
  return true;
#else
  return false;
#endif
}

std::string VmafScorer::findFfmpegWithLibvmaf(const std::string& explicitPath) {
  std::lock_guard<std::mutex> lock(gDetectMutex);
  if (gDetected && gDetectedExplicit == explicitPath) return gDetectedFfmpeg;
  gDetected = true;
  gDetectedExplicit = explicitPath;
  gDetectedFfmpeg.clear();
  std::vector<std::string> candidates;
  if (!explicitPath.empty()) candidates.push_back(explicitPath);
  std::vector<std::string> extra = {executableDirectory()};
  std::string inPath = findExecutable("ffmpeg", extra);
  if (!inPath.empty()) candidates.push_back(inPath);
  for (const std::string& c : candidates) {
    if (ffmpegHasLibvmaf(c)) {
      gDetectedFfmpeg = c;
      break;
    }
  }
  return gDetectedFfmpeg;
}

bool VmafScorer::isAvailable() {
  if (builtInLibvmaf()) return true;
  return !findFfmpegWithLibvmaf().empty();
}

std::string VmafScorer::availabilityInfo() {
#if defined(MATS_WITH_VMAF)
  return std::string("libvmaf ") + vmaf_version() + " (built in)";
#else
  std::string ff = findFfmpegWithLibvmaf();
  if (!ff.empty()) return "ffmpeg libvmaf filter via " + ff;
  return "unavailable: MATS was built without libvmaf and no ffmpeg executable with the libvmaf filter was found in PATH";
#endif
}

Status VmafScorer::open(const VmafOptions& options) {
  close();
  impl_->options = options;
#if defined(MATS_WITH_VMAF)
  Status s = impl_->openLib();
  if (s.ok()) {
    impl_->open = true;
    return s;
  }
  MATS_LOG_WARN("vmaf", "%s - trying the ffmpeg fallback", s.message().c_str());
#endif
  std::string ff = findFfmpegWithLibvmaf(options.ffmpegPath);
  if (ff.empty()) {
    return Status::Error(builtInLibvmaf() ? "VMAF unavailable: libvmaf model could not be loaded and no ffmpeg with libvmaf found"
                                          : "VMAF unavailable: " + availabilityInfo());
  }
  impl_->useFfmpeg = true;
  impl_->ffmpegExe = ff;
  impl_->backend = "ffmpeg libvmaf filter via " + ff + ", model " + options.model;
  impl_->open = true;
  return Status::Ok();
}

Status VmafScorer::pushPair(const VideoFrame& refIn, const VideoFrame& distIn, int64_t index) {
  if (!impl_->open) return Status::Error("vmaf: not open");
  if (impl_->finished) return Status::Error("vmaf: already finished");
  if (!refIn.valid() || !distIn.valid()) return Status::Error("vmaf: invalid frame");
  if (refIn.width != distIn.width || refIn.height != distIn.height) return Status::Error("vmaf: frame size mismatch");
  PixelFormat target = vmafFormatFor(refIn);
  VideoFrame refConv, distConv;
  const VideoFrame* ref = &refIn;
  const VideoFrame* dist = &distIn;
  if (refIn.format != target) {
    Status s = yuv::convertFormat(refIn, target, &refConv);
    if (!s.ok()) return s;
    ref = &refConv;
  }
  if (distIn.format != target) {
    Status s = yuv::convertFormat(distIn, target, &distConv);
    if (!s.ok()) return s;
    dist = &distConv;
  }
  if (impl_->indices.empty()) {
    impl_->width = ref->width;
    impl_->height = ref->height;
    impl_->format = target;
  } else if (ref->width != impl_->width || ref->height != impl_->height || target != impl_->format) {
    return Status::Error("vmaf: frame geometry changed mid-stream");
  }
  Status s;
#if defined(MATS_WITH_VMAF)
  if (!impl_->useFfmpeg) s = impl_->pushLib(*ref, *dist);
  else
#endif
    s = impl_->pushFfmpeg(*ref, *dist);
  if (!s.ok()) return s;
  impl_->indices.push_back(index);
  return Status::Ok();
}

Status VmafScorer::finish() {
  if (!impl_->open) return Status::Error("vmaf: not open");
  if (impl_->finished) return Status::Ok();
  impl_->finished = true;
  Status s;
#if defined(MATS_WITH_VMAF)
  if (!impl_->useFfmpeg) s = impl_->finishLib();
  else
#endif
  {
    s = impl_->finishFfmpeg();
    impl_->cleanupTemp();
  }
  return s;
}

void VmafScorer::close() {
#if defined(MATS_WITH_VMAF)
  impl_->closeLib();
#endif
  impl_->cleanupTemp();
  VmafOptions keep = impl_->options;
  impl_.reset(new Impl);
  impl_->options = keep;
}

bool VmafScorer::isOpen() const { return impl_->open; }
int64_t VmafScorer::framesPushed() const { return int64_t(impl_->indices.size()); }
double VmafScorer::scoreAt(int64_t index) const {
  auto it = impl_->byIndex.find(index);
  return it == impl_->byIndex.end() ? kNaN : it->second;
}
double VmafScorer::pooledMean() const { return impl_->pooledMean; }
double VmafScorer::pooledHarmonicMean() const { return impl_->pooledHarmonic; }
double VmafScorer::pooledMin() const { return impl_->pooledMin; }
std::vector<double> VmafScorer::allScores() const { return impl_->scores; }
std::string VmafScorer::backendInfo() const { return impl_->backend; }

}  // namespace quality
}  // namespace mats
