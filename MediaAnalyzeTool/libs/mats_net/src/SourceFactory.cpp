#include "mats/core/StringUtil.h"
#include "mats/net/DashSource.h"
#include "mats/net/DvbSource.h"
#include "mats/net/FfmpegSource.h"
#include "mats/net/FileSource.h"
#include "mats/net/HlsSource.h"
#include "mats/net/HttpSource.h"
#include "mats/net/InputSource.h"
#include "mats/net/NdiSource.h"
#include "mats/net/RtpSource.h"
#include "mats/net/SdiSource.h"
#include "mats/net/SrtSource.h"
#include "mats/net/UdpSource.h"

namespace mats {
namespace net {

namespace {
const char* const kFfmpegSchemes[] = {"rtmp", "rtmps", "rtmpt", "rtmpe", "rtsp", "rtsps", "rist", "mms", "mmsh",
                                      "mmst", "ffmpeg", "zmq", "tcp", "unix"};

bool isFfmpegScheme(const std::string& s) {
  for (const char* k : kFfmpegSchemes)
    if (s == k) return true;
  return false;
}
}  // namespace

std::string SourceFactory::schemeOf(const std::string& url) {
  ParsedUrl p;
  if (!parseUrl(url, &p)) return "";
  return p.scheme;
}

std::vector<std::string> SourceFactory::supportedSchemes() {
  std::vector<std::string> v = {"file", "udp", "rtp", "srt", "http", "https", "dvb", "ndi", "sdi"};
  for (const char* k : kFfmpegSchemes) v.push_back(k);
  return v;
}

bool SourceFactory::supportsScheme(const std::string& scheme) {
  std::string s = toLower(scheme);
  for (const std::string& k : supportedSchemes())
    if (k == s) return true;
  return false;
}

std::unique_ptr<InputSource> SourceFactory::create(const std::string& url, const SourceOptions& options, Status* status) {
  ParsedUrl p;
  std::string err;
  if (!parseUrl(url, &p, &err)) {
    if (status) *status = Status::Error("invalid URL '" + url + "': " + err);
    return nullptr;
  }
  if (status) *status = Status::Ok();
  const std::string& s = p.scheme;
  std::string forced = toLower(p.param("type"));
  if (s == "file") {
    if (forced == "ffmpeg") return std::unique_ptr<InputSource>(new FfmpegSource(url, options));
    return std::unique_ptr<InputSource>(new FileSource(url, options));
  }
  if (s == "udp") return std::unique_ptr<InputSource>(new UdpSource(url, options));
  if (s == "rtp") return std::unique_ptr<InputSource>(new RtpSource(url, options));
  if (s == "srt") return std::unique_ptr<InputSource>(new SrtSource(url, options));
  if (s == "http" || s == "https") {
    std::string ext = urlPathExtension(url);
    if (forced == "hls" || (forced.empty() && (ext == "m3u8" || ext == "m3u")))
      return std::unique_ptr<InputSource>(new HlsSource(url, options));
    if (forced == "dash" || (forced.empty() && ext == "mpd"))
      return std::unique_ptr<InputSource>(new DashSource(url, options));
    if (forced == "ffmpeg") return std::unique_ptr<InputSource>(new FfmpegSource(url, options));
    return std::unique_ptr<InputSource>(new HttpSource(url, options));
  }
  if (isFfmpegScheme(s)) return std::unique_ptr<InputSource>(new FfmpegSource(url, options));
  if (s == "dvb") return std::unique_ptr<InputSource>(new DvbSource(url, options));
  if (s == "ndi") return std::unique_ptr<InputSource>(new NdiSource(url, options));
  if (s == "sdi" || s == "decklink") return std::unique_ptr<InputSource>(new SdiSource(url, options));
  if (status) *status = Status::Error("unsupported URL scheme '" + s + "://'");
  return nullptr;
}

}  // namespace net
}  // namespace mats
