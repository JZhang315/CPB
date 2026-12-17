#include "mats/core/FrameSource.h"

namespace mats {

const char* streamKindName(StreamDescriptor::Kind k) {
  switch (k) {
    case StreamDescriptor::Kind::Video: return "video";
    case StreamDescriptor::Kind::Audio: return "audio";
    case StreamDescriptor::Kind::Subtitle: return "subtitle";
    case StreamDescriptor::Kind::Data: return "data";
    default: return "unknown";
  }
}

Json StreamDescriptor::toJson() const {
  Json j = Json::object();
  j["index"] = index;
  if (id >= 0) j["id"] = id;
  j["kind"] = streamKindName(kind);
  j["codec"] = codec;
  if (!codecLong.empty()) j["codecLong"] = codecLong;
  if (!profile.empty()) j["profile"] = profile;
  if (level >= 0) j["level"] = level;
  if (kind == Kind::Video) {
    j["width"] = width;
    j["height"] = height;
    if (codedWidth) j["codedWidth"] = codedWidth;
    if (codedHeight) j["codedHeight"] = codedHeight;
    j["frameRate"] = frameRate;
    j["pixelFormat"] = pixelFormatInfo(pixelFormat).name;
    j["bitDepth"] = bitDepth;
    j["interlaced"] = interlaced;
    if (interlaced) j["topFieldFirst"] = topFieldFirst;
    if (sarNum && sarDen) j["sar"] = std::to_string(sarNum) + ":" + std::to_string(sarDen);
    j["colorPrimaries"] = colorPrimaries;
    j["colorTrc"] = colorTrc;
    j["colorSpace"] = colorSpace;
    j["colorRange"] = colorRange;
    if (!chromaFormat.empty()) j["chromaFormat"] = chromaFormat;
    j["hasBFrames"] = hasBFrames;
    if (gopSize) j["gopSize"] = gopSize;
  } else if (kind == Kind::Audio) {
    j["sampleRate"] = sampleRate;
    j["channels"] = channels;
    if (!channelLayout.empty()) j["channelLayout"] = channelLayout;
    if (audioBitDepth) j["bitDepth"] = audioBitDepth;
  }
  if (bitrate) j["bitrate"] = static_cast<long long>(bitrate);
  if (!language.empty()) j["language"] = language;
  if (!title.empty()) j["title"] = title;
  if (durationSec > 0) j["duration"] = durationSec;
  if (frameCount) j["frameCount"] = static_cast<long long>(frameCount);
  if (startTimeSec1000) j["startTimeMs"] = static_cast<long long>(startTimeSec1000);
  j["default"] = isDefault;
  if (!extra.isNull()) j["extra"] = extra;
  return j;
}

const StreamDescriptor* MediaDescriptor::firstVideo() const {
  for (const auto& s : streams)
    if (s.isVideo()) return &s;
  return nullptr;
}
const StreamDescriptor* MediaDescriptor::firstAudio() const {
  for (const auto& s : streams)
    if (s.isAudio()) return &s;
  return nullptr;
}
int MediaDescriptor::videoCount() const {
  int n = 0;
  for (const auto& s : streams) n += s.isVideo();
  return n;
}
int MediaDescriptor::audioCount() const {
  int n = 0;
  for (const auto& s : streams) n += s.isAudio();
  return n;
}

Json MediaDescriptor::toJson() const {
  Json j = Json::object();
  j["path"] = path;
  j["container"] = container;
  if (!containerLong.empty()) j["containerLong"] = containerLong;
  j["duration"] = durationSec;
  j["bitrate"] = static_cast<long long>(bitrate);
  j["size"] = static_cast<long long>(sizeBytes);
  if (startTimeSec != 0.0) j["startTime"] = startTimeSec;
  Json arr = Json::array();
  for (const auto& s : streams) arr.push_back(s.toJson());
  j["streams"] = arr;
  if (!metadata.isNull()) j["metadata"] = metadata;
  return j;
}

}  // namespace mats
