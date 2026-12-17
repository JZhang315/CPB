#include "modules/vq_estimator/model/VqInput.h"

#include <QFileInfo>
#include <QStringList>
#include <algorithm>
#include <cmath>
#include <deque>
#include <utility>

#include "mats/yuv/YuvReader.h"
#if defined(MATS_GUI_HAVE_MEDIA)
#include "mats/media/MediaReader.h"
#endif

namespace mats::gui::vq {

QString InputSpec::describe() const {
  if (!isSet()) return QString();
  QString s = raw ? QString::fromStdString(yuv.describe()) : QStringLiteral("decoded (FFmpeg)");
  if (frameOffset > 0) s += QStringLiteral(", offset %1").arg(frameOffset);
  return s;
}

bool looksLikeRawVideo(const QString& path) {
  static const QStringList ext = {QStringLiteral("yuv"), QStringLiteral("y4m"), QStringLiteral("raw"), QStringLiteral("rgb"),
                                  QStringLiteral("nv12"), QStringLiteral("nv21"), QStringLiteral("i420"), QStringLiteral("yv12"),
                                  QStringLiteral("yuyv"), QStringLiteral("uyvy"), QStringLiteral("p010"), QStringLiteral("bgr"),
                                  QStringLiteral("rgba"), QStringLiteral("bgra"), QStringLiteral("gray")};
  return ext.contains(QFileInfo(path).suffix().toLower());
}

InputSpec makeInputSpec(const QString& path, const mats::yuv::YuvFormat* fallback) {
  InputSpec s;
  s.path = path;
  s.raw = looksLikeRawVideo(path);
  if (s.raw) {
    mats::yuv::YuvFormat f;
    if (fallback && fallback->valid()) f = *fallback;
    mats::yuv::YuvFormat guess = f;
    if (mats::yuv::guessFormatFromFileName(path.toStdString(), &guess)) f = guess;
    if (!f.valid()) {
      f.width = 1920;
      f.height = 1080;
      f.format = mats::PixelFormat::YUV420P;
    }
    if (path.endsWith(QLatin1String(".y4m"), Qt::CaseInsensitive)) f.y4m = true;
    s.yuv = f;
  }
  return s;
}

bool mediaDecodingAvailable() {
#if defined(MATS_GUI_HAVE_MEDIA)
  return true;
#else
  return false;
#endif
}

namespace {
constexpr size_t kCacheFrames = 12;
constexpr size_t kCacheBytes = size_t(96) << 20;
}  // namespace

struct FrameReader::Impl {
  InputSpec spec;
  mats::MediaDescriptor desc;
  std::unique_ptr<mats::yuv::YuvReader> yuv;
#if defined(MATS_GUI_HAVE_MEDIA)
  std::unique_ptr<mats::media::MediaReader> media;
#endif
  int64_t nextIndex = 0;      // absolute (incl. offset) index of the next decoded frame (media)
  int64_t seqIndex = 0;       // sequential read position (after offset)
  double firstTime = -1.0;    // timeSec of decoded frame 0
  double fps = 25.0;
  int width = 0, height = 0;
  mats::PixelFormat format = mats::PixelFormat::Unknown;
  int64_t frames = -1;
  std::deque<std::pair<int64_t, mats::VideoFrame>> cache;  // absolute index -> frame
  size_t cacheBytes = 0;

  void cachePut(int64_t abs, const mats::VideoFrame& f) {
    for (const auto& e : cache)
      if (e.first == abs) return;
    cache.emplace_back(abs, f);
    cacheBytes += f.totalBytes();
    while (!cache.empty() && (cache.size() > kCacheFrames || cacheBytes > kCacheBytes)) {
      cacheBytes -= cache.front().second.totalBytes();
      cache.pop_front();
    }
  }
  const mats::VideoFrame* cacheGet(int64_t abs) const {
    for (const auto& e : cache)
      if (e.first == abs) return &e.second;
    return nullptr;
  }

#if defined(MATS_GUI_HAVE_MEDIA)
  mats::Status openMedia() {
    media = std::make_unique<mats::media::MediaReader>();
    mats::media::ReaderOptions ro;
    ro.decodeAudio = false;
    mats::Status s = media->open(spec.path.toStdString(), ro);
    if (!s.ok()) {
      media.reset();
      return s;
    }
    nextIndex = 0;
    return mats::Status::Ok();
  }
  bool decodeNext(mats::VideoFrame* f) {
    if (!media) return false;
    if (!media->nextVideo(f)) return false;
    if (nextIndex == 0) firstTime = f->timeSec;
    ++nextIndex;
    return true;
  }
  // Positions the decoder so that the next decoded frame is `abs` (or earlier).
  void reposition(int64_t abs) {
    const bool backward = abs < nextIndex;
    const bool farForward = abs > nextIndex + 150;
    if (!backward && !farForward) return;
    if (abs > 50 && firstTime >= 0 && fps > 0) {
      const double t = firstTime + (double(abs) - 0.5) / fps;
      if (media->seek(t)) {
        mats::VideoFrame probe;
        if (media->nextVideo(&probe) && probe.timeSec >= 0) {
          const int64_t got = int64_t(std::llround((probe.timeSec - firstTime) * fps));
          if (got >= 0 && got <= abs) {
            nextIndex = got + 1;
            cachePut(got, probe);
            return;
          }
        }
      }
    }
    if (backward) {
      media.reset();
      openMedia();
    }
  }
#endif
};

FrameReader::FrameReader() : d(std::make_unique<Impl>()) {}
FrameReader::~FrameReader() = default;

void FrameReader::close() {
  d->yuv.reset();
#if defined(MATS_GUI_HAVE_MEDIA)
  d->media.reset();
#endif
  d->cache.clear();
  d->cacheBytes = 0;
  d->desc = mats::MediaDescriptor();
}

bool FrameReader::isOpen() const {
#if defined(MATS_GUI_HAVE_MEDIA)
  if (d->media) return true;
#endif
  return d->yuv != nullptr;
}

const InputSpec& FrameReader::spec() const { return d->spec; }
const mats::MediaDescriptor& FrameReader::descriptor() const { return d->desc; }
int FrameReader::width() const { return d->width; }
int FrameReader::height() const { return d->height; }
mats::PixelFormat FrameReader::pixelFormat() const { return d->format; }
double FrameReader::fps() const { return d->fps; }
int64_t FrameReader::frameCount() const { return d->frames; }

mats::Status FrameReader::open(const InputSpec& spec) {
  close();
  d->spec = spec;
  d->nextIndex = 0;
  d->seqIndex = 0;
  d->firstTime = -1.0;
  if (!spec.isSet()) return mats::Status::Error("no input");
  if (spec.raw) {
    d->yuv = std::make_unique<mats::yuv::YuvReader>();
    const mats::yuv::YuvFormat fmt = spec.yuv;
    mats::Status s = d->yuv->openAuto(spec.path.toStdString(), fmt.valid() ? &fmt : nullptr);
    if (!s.ok()) {
      d->yuv.reset();
      return s;
    }
    const mats::yuv::YuvFormat& f = d->yuv->format();
    d->width = f.width;
    d->height = f.height;
    d->format = f.format;
    d->fps = f.fps > 0 ? f.fps : 25.0;
    d->frames = std::max<int64_t>(0, d->yuv->frameCount() - spec.frameOffset);
    d->desc.path = spec.path.toStdString();
    d->desc.container = f.y4m ? "yuv4mpegpipe" : "rawvideo";
    mats::StreamDescriptor sd;
    sd.index = 0;
    sd.kind = mats::StreamDescriptor::Kind::Video;
    sd.codec = "rawvideo";
    sd.codecLong = "raw video";
    sd.width = f.width;
    sd.height = f.height;
    sd.frameRate = d->fps;
    sd.pixelFormat = f.format;
    sd.bitDepth = mats::pixelFormatInfo(f.format).bitDepth;
    sd.frameCount = d->frames;
    sd.durationSec = double(d->frames) / d->fps;
    d->desc.durationSec = sd.durationSec;
    d->desc.streams.push_back(sd);
    return mats::Status::Ok();
  }
#if defined(MATS_GUI_HAVE_MEDIA)
  mats::Status s = d->openMedia();
  if (!s.ok()) return s;
  d->desc = d->media->descriptor();
  const mats::StreamDescriptor* v = d->desc.firstVideo();
  if (!v) {
    close();
    return mats::Status::Error("no video stream");
  }
  d->fps = v->frameRate > 0 ? v->frameRate : 25.0;
  d->width = v->width;
  d->height = v->height;
  d->format = v->pixelFormat;
  if (v->frameCount > 0)
    d->frames = v->frameCount;
  else if (v->durationSec > 0)
    d->frames = int64_t(std::llround(v->durationSec * d->fps));
  else if (d->desc.durationSec > 0)
    d->frames = int64_t(std::llround(d->desc.durationSec * d->fps));
  else
    d->frames = -1;
  if (d->frames > 0) d->frames = std::max<int64_t>(0, d->frames - spec.frameOffset);
  // decode the first frame: real geometry / format and the time origin used for seeking
  mats::VideoFrame first;
  if (!d->decodeNext(&first)) {
    const mats::Status le = d->media->lastError();
    close();
    return le.ok() ? mats::Status::Error("cannot decode the first frame") : le;
  }
  d->width = first.width;
  d->height = first.height;
  d->format = first.format;
  d->cachePut(0, first);
  return mats::Status::Ok();
#else
  return mats::Status::Error("FFmpeg decoding (mats_media) is not available in this build: use raw YUV inputs");
#endif
}

mats::Status FrameReader::readFrame(int64_t index, mats::VideoFrame* out) {
  if (index < 0) return mats::Status::Error("negative frame index");
  const int64_t abs = index + d->spec.frameOffset;
  if (d->yuv) {
    if (const mats::VideoFrame* c = d->cacheGet(abs)) {
      *out = *c;
      return mats::Status::Ok();
    }
    mats::Status s = d->yuv->readFrame(abs, out);
    if (s.ok()) d->cachePut(abs, *out);
    return s;
  }
#if defined(MATS_GUI_HAVE_MEDIA)
  if (!d->media) return mats::Status::Error("input not open");
  if (const mats::VideoFrame* c = d->cacheGet(abs)) {
    *out = *c;
    return mats::Status::Ok();
  }
  d->reposition(abs);
  if (const mats::VideoFrame* c = d->cacheGet(abs)) {
    *out = *c;
    return mats::Status::Ok();
  }
  mats::VideoFrame f;
  while (d->nextIndex <= abs) {
    if (!d->decodeNext(&f)) return mats::Status::Error("frame " + std::to_string(index) + " beyond the end of the stream");
    if (d->nextIndex - 1 >= abs - 2) d->cachePut(d->nextIndex - 1, f);
  }
  if (const mats::VideoFrame* c = d->cacheGet(abs)) {
    *out = *c;
    return mats::Status::Ok();
  }
  return mats::Status::Error("frame not available");
#else
  (void)out;
  return mats::Status::Error("input not open");
#endif
}

bool FrameReader::next(mats::VideoFrame* out) {
  const int64_t abs = d->seqIndex + d->spec.frameOffset;
  if (d->yuv) {
    if (!d->yuv->readFrame(abs, out).ok()) return false;
    ++d->seqIndex;
    return true;
  }
#if defined(MATS_GUI_HAVE_MEDIA)
  if (!d->media) return false;
  if (const mats::VideoFrame* c = d->cacheGet(abs)) {
    *out = *c;
    ++d->seqIndex;
    return true;
  }
  if (abs < d->nextIndex) d->reposition(abs);
  while (d->nextIndex <= abs) {
    if (!d->decodeNext(out)) return false;
  }
  ++d->seqIndex;
  return true;
#else
  return false;
#endif
}

}  // namespace mats::gui::vq
