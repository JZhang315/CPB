#include "mats/yuv/YuvFrameSource.h"

#include <cmath>

#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace yuv {

Status YuvFrameSource::open(const std::string& path, const YuvFormat& format) {
  Status s = format.y4m ? reader_.openY4m(path) : reader_.openAuto(path, &format);
  lastError_ = s;
  if (!s.ok()) return s;
  buildDescriptor();
  return Status::Ok();
}

Status YuvFrameSource::open(const std::string& path) {
  Status s = reader_.openAuto(path, nullptr);
  lastError_ = s;
  if (!s.ok()) return s;
  buildDescriptor();
  return Status::Ok();
}

void YuvFrameSource::close() {
  reader_.close();
  descriptor_ = MediaDescriptor();
}

void YuvFrameSource::buildDescriptor() {
  const YuvFormat& f = reader_.format();
  descriptor_ = MediaDescriptor();
  descriptor_.path = reader_.path();
  descriptor_.container = f.y4m ? "yuv4mpegpipe" : "rawvideo";
  descriptor_.containerLong = f.y4m ? "YUV4MPEG pipe" : "raw video";
  descriptor_.sizeBytes = int64_t(fileSize(reader_.path()));
  descriptor_.durationSec = f.fps > 0 ? double(reader_.frameCount()) / f.fps : 0.0;
  if (descriptor_.durationSec > 0) descriptor_.bitrate = int64_t(double(descriptor_.sizeBytes) * 8.0 / descriptor_.durationSec);
  StreamDescriptor sd;
  sd.index = 0;
  sd.kind = StreamDescriptor::Kind::Video;
  sd.codec = "rawvideo";
  sd.codecLong = "raw video";
  sd.width = f.width;
  sd.height = f.height;
  sd.codedWidth = f.width;
  sd.codedHeight = f.height;
  sd.frameRate = f.fps;
  sd.pixelFormat = f.format;
  sd.bitDepth = pixelFormatInfo(f.format).bitDepth;
  sd.interlaced = f.interlaced;
  sd.topFieldFirst = f.topFieldFirst;
  sd.sarNum = f.sarNum;
  sd.sarDen = f.sarDen;
  const PixelFormatInfo& info = pixelFormatInfo(f.format);
  if (info.isRgb) sd.chromaFormat = "RGB";
  else if (!info.hasChroma) sd.chromaFormat = "4:0:0";
  else if (info.chromaShiftX == 1 && info.chromaShiftY == 1) sd.chromaFormat = "4:2:0";
  else if (info.chromaShiftX == 1) sd.chromaFormat = "4:2:2";
  else sd.chromaFormat = "4:4:4";
  sd.frameCount = reader_.frameCount();
  sd.durationSec = descriptor_.durationSec;
  sd.bitrate = descriptor_.bitrate;
  sd.isDefault = true;
  sd.extra = Json::object();
  sd.extra["pixelFormat"] = info.name;
  sd.extra["frameBytes"] = static_cast<long long>(reader_.frameBytes());
  descriptor_.streams.push_back(sd);
}

bool YuvFrameSource::nextVideo(VideoFrame* frame) {
  if (!reader_.isOpen() || !frame) return false;
  return reader_.next(frame);
}

bool YuvFrameSource::nextAudio(AudioFrame* frame) {
  (void)frame;
  return false;
}

StreamDescriptor::Kind YuvFrameSource::next(VideoFrame* video, AudioFrame* audio) {
  (void)audio;
  if (video && nextVideo(video)) return StreamDescriptor::Kind::Video;
  return StreamDescriptor::Kind::Unknown;
}

bool YuvFrameSource::seek(double seconds) {
  const YuvFormat& f = reader_.format();
  if (!reader_.isOpen() || f.fps <= 0) return false;
  return seekFrame(int64_t(std::floor(seconds * f.fps + 1e-6)));
}

bool YuvFrameSource::seekFrame(int64_t index) {
  if (!reader_.isOpen() || index < 0 || index > reader_.frameCount()) return false;
  reader_.seek(index);
  return true;
}

double YuvFrameSource::progress() const {
  if (!reader_.isOpen() || reader_.frameCount() <= 0) return -1.0;
  return double(reader_.position()) / double(reader_.frameCount());
}

}  // namespace yuv
}  // namespace mats
