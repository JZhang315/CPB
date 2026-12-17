#include "mats/media/QualityRunner.h"

#include "mats/core/FileUtil.h"
#include "mats/core/Log.h"
#include "mats/core/StringUtil.h"
#include "mats/yuv/YuvFrameSource.h"

namespace mats {
namespace media {

// ------------------------------------------------------------------------------------------------- ScalingFrameSource

ScalingFrameSource::ScalingFrameSource(std::unique_ptr<FrameSource> inner, int width, int height, PixelFormat format, ScaleAlgo algo)
    : inner_(std::move(inner)), width_(width), height_(height), format_(format), algo_(algo) {
  descriptor_ = inner_->descriptor();
  for (StreamDescriptor& s : descriptor_.streams) {
    if (!s.isVideo()) continue;
    s.extra["sourceWidth"] = s.width;
    s.extra["sourceHeight"] = s.height;
    s.extra["sourcePixelFormat"] = pixelFormatInfo(s.pixelFormat).name;
    s.width = width_;
    s.height = height_;
    s.pixelFormat = format_;
    s.bitDepth = pixelFormatInfo(format_).bitDepth;
  }
}

ScalingFrameSource::~ScalingFrameSource() = default;

bool ScalingFrameSource::nextVideo(VideoFrame* frame) {
  VideoFrame in;
  if (!inner_->nextVideo(&in)) return false;
  if (in.width == width_ && in.height == height_ && in.format == format_) {
    *frame = std::move(in);
    return true;
  }
  Status s = scaler_.convert(in, format_, width_, height_, frame, algo_);
  if (!s.ok()) {
    lastError_ = s;
    return false;
  }
  return true;
}

StreamDescriptor::Kind ScalingFrameSource::next(VideoFrame* video, AudioFrame* audio) {
  StreamDescriptor::Kind k = inner_->next(video, audio);
  if (k == StreamDescriptor::Kind::Video && video && !(video->width == width_ && video->height == height_ && video->format == format_)) {
    VideoFrame scaled;
    Status s = scaler_.convert(*video, format_, width_, height_, &scaled, algo_);
    if (!s.ok()) {
      lastError_ = s;
      return StreamDescriptor::Kind::Unknown;
    }
    *video = std::move(scaled);
  }
  return k;
}

// ------------------------------------------------------------------------------------------------- openQualitySource

Status openQualitySource(const std::string& path, const yuv::YuvFormat* yuvFormat, const ReaderOptions& readerOptions, std::unique_ptr<FrameSource>* out) {
  if (!out) return Status::Error("openQualitySource: null output");
  std::string ext = fileExtension(path);
  bool rawLike = ext == "yuv" || ext == "raw" || ext == "y4m" || ext == "rgb" || ext == "nv12" || ext == "i420" || ext == "yuv420p" || ext == "yuyv";
  if (!rawLike && yuvFormat && yuvFormat->valid() && !isUrl(path)) rawLike = true;
  if (rawLike) {
    std::unique_ptr<yuv::YuvFrameSource> src(new yuv::YuvFrameSource);
    Status s = (yuvFormat && (yuvFormat->valid() || yuvFormat->y4m)) ? src->open(path, *yuvFormat) : src->open(path);
    if (!s.ok()) return s;
    *out = std::move(src);
    return Status::Ok();
  }
  ReaderOptions ro = readerOptions;
  ro.decodeAudio = false;
  std::unique_ptr<MediaReader> reader(new MediaReader);
  Status s = reader->open(path, ro);
  if (!s.ok()) return s;
  if (!reader->descriptor().firstVideo()) return Status::Error("openQualitySource: no video stream in " + path);
  *out = std::move(reader);
  return Status::Ok();
}

// ------------------------------------------------------------------------------------------------- QualityRunner

Status QualityRunner::run(const std::string& referencePath, const std::string& distortedPath, const QualityRunnerOptions& options,
                          const quality::ProgressFn& progress, std::atomic<bool>* cancel) {
  scaled_ = false;
  std::unique_ptr<FrameSource> ref, dist;
  Status s = openQualitySource(referencePath, &options.referenceYuv, options.reader, &ref);
  if (!s.ok()) return Status::Error("reference: " + s.message());
  s = openQualitySource(distortedPath, &options.distortedYuv, options.reader, &dist);
  if (!s.ok()) return Status::Error("distorted: " + s.message());
  refDesc_ = ref->descriptor();
  distDesc_ = dist->descriptor();
  const StreamDescriptor* rv = refDesc_.firstVideo();
  const StreamDescriptor* dv = distDesc_.firstVideo();
  if (!rv || !dv) return Status::Error("QualityRunner: both inputs need a video stream");
  if (rv->width > 0 && dv->width > 0 && (rv->width != dv->width || rv->height != dv->height)) {
    if (!options.scaleToReference)
      return Status::Error(strf("QualityRunner: resolution mismatch %dx%d vs %dx%d", rv->width, rv->height, dv->width, dv->height));
    MATS_LOG_INFO("media", "QualityRunner: scaling distorted %dx%d -> %dx%d", dv->width, dv->height, rv->width, rv->height);
    PixelFormat fmt = rv->pixelFormat != PixelFormat::Unknown ? rv->pixelFormat : dv->pixelFormat;
    dist.reset(new ScalingFrameSource(std::move(dist), rv->width, rv->height, fmt, options.scaleAlgo));
    scaled_ = true;
  }
  return comparer_.run(*ref, *dist, options.comparer, progress, cancel);
}

}  // namespace media
}  // namespace mats
