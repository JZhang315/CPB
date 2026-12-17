#include "mats/yuv/YuvReader.h"

#include <cstdlib>
#include <cstring>

#include "mats/core/FileUtil.h"
#include "mats/core/Log.h"
#include "mats/core/StringUtil.h"

#if defined(_WIN32)
#define MATS_FSEEK64 _fseeki64
#define MATS_FTELL64 _ftelli64
#else
#define MATS_FSEEK64 fseeko
#define MATS_FTELL64 ftello
#endif

namespace mats {
namespace yuv {

namespace {

std::FILE* openBinary(const std::string& path) {
#if defined(_WIN32)
  std::FILE* f = nullptr;
  if (fopen_s(&f, path.c_str(), "rb") != 0) return nullptr;
  return f;
#else
  return std::fopen(path.c_str(), "rb");
#endif
}

bool parseRatio(const std::string& s, int* num, int* den) {
  size_t colon = s.find(':');
  if (colon == std::string::npos) {
    *num = std::atoi(s.c_str());
    *den = 1;
    return *num > 0;
  }
  *num = std::atoi(s.substr(0, colon).c_str());
  *den = std::atoi(s.substr(colon + 1).c_str());
  return *num >= 0 && *den > 0;
}

}  // namespace

bool parseY4mHeaderLine(const std::string& lineIn, YuvFormat* out, std::string* error) {
  std::string line = trim(lineIn);
  if (!startsWith(line, "YUV4MPEG2")) {
    if (error) *error = "missing YUV4MPEG2 magic";
    return false;
  }
  YuvFormat f;
  f.y4m = true;
  f.format = PixelFormat::YUV420P;  // default colour space when no C tag
  std::vector<std::string> tokens = split(line, ' ');
  for (size_t i = 1; i < tokens.size(); ++i) {
    const std::string& t = tokens[i];
    if (t.empty()) continue;
    char tag = t[0];
    std::string val = t.substr(1);
    switch (tag) {
      case 'W': f.width = std::atoi(val.c_str()); break;
      case 'H': f.height = std::atoi(val.c_str()); break;
      case 'F': {
        int n = 0, d = 1;
        if (parseRatio(val, &n, &d) && d > 0 && n > 0) f.fps = double(n) / double(d);
        break;
      }
      case 'I':
        if (!val.empty()) {
          f.interlaced = (val[0] == 't' || val[0] == 'b' || val[0] == 'm');
          f.topFieldFirst = (val[0] == 't');
        }
        break;
      case 'A': {
        int n = 0, d = 1;
        if (parseRatio(val, &n, &d)) {
          f.sarNum = n;
          f.sarDen = d;
        }
        break;
      }
      case 'C': {
        PixelFormat pf = pixelFormatFromY4mTag(val);
        if (pf == PixelFormat::Unknown) {
          if (error) *error = "unsupported Y4M colour space '" + val + "'";
          return false;
        }
        f.format = pf;
        break;
      }
      case 'X':
      default:
        break;  // extension / unknown tags ignored
    }
  }
  if (f.width <= 0 || f.height <= 0) {
    if (error) *error = "Y4M header without W/H";
    return false;
  }
  *out = f;
  return true;
}

YuvReader::~YuvReader() { close(); }

void YuvReader::close() {
  if (file_) std::fclose(file_);
  file_ = nullptr;
  frameCount_ = 0;
  position_ = 0;
  y4mOffsets_.clear();
}

Status YuvReader::open(const std::string& path, const YuvFormat& format) {
  close();
  if (!format.valid()) return Status::Error("YuvReader: invalid format for " + path);
  std::FILE* f = openBinary(path);
  if (!f) return Status::Error("YuvReader: cannot open " + path);
  file_ = f;
  path_ = path;
  format_ = format;
  format_.y4m = false;
  fileSize_ = fileSize(path);
  frameBytes_ = format_.frameSize();
  frameCount_ = frameBytes_ ? int64_t(fileSize_ / frameBytes_) : 0;
  position_ = 0;
  if (fileSize_ % frameBytes_ != 0) {
    MATS_LOG_WARN("yuv", "%s: file size %llu is not a multiple of the frame size %llu (%s)", path.c_str(),
                  static_cast<unsigned long long>(fileSize_), static_cast<unsigned long long>(frameBytes_),
                  format_.describe().c_str());
  }
  return Status::Ok();
}

Status YuvReader::openY4m(const std::string& path) {
  close();
  std::FILE* f = openBinary(path);
  if (!f) return Status::Error("YuvReader: cannot open " + path);
  file_ = f;
  path_ = path;
  fileSize_ = fileSize(path);
  // read the header line
  std::string line;
  int c;
  while ((c = std::fgetc(file_)) != EOF && c != '\n' && line.size() < 4096) line.push_back(char(c));
  if (c != '\n') {
    close();
    return Status::Error("YuvReader: " + path + " has no Y4M header line");
  }
  std::string err;
  if (!parseY4mHeaderLine(line, &format_, &err)) {
    close();
    return Status::Error("YuvReader: " + path + ": " + err);
  }
  y4mHeaderEnd_ = int64_t(line.size()) + 1;
  frameBytes_ = format_.frameSize();
  Status s = indexY4m();
  if (!s.ok()) {
    close();
    return s;
  }
  position_ = 0;
  return Status::Ok();
}

Status YuvReader::indexY4m() {
  // Each frame: "FRAME" [params] "\n" + payload. Params are rare; read the line then skip the payload.
  y4mOffsets_.clear();
  int64_t off = y4mHeaderEnd_;
  while (uint64_t(off) + 6 <= fileSize_) {
    if (MATS_FSEEK64(file_, off, SEEK_SET) != 0) break;
    std::string line;
    int c;
    while ((c = std::fgetc(file_)) != EOF && c != '\n' && line.size() < 1024) line.push_back(char(c));
    if (c != '\n' || !startsWith(line, "FRAME")) {
      if (!y4mOffsets_.empty() || line.empty()) break;
      return Status::Error("YuvReader: " + path_ + ": malformed FRAME header at offset " + std::to_string(off));
    }
    int64_t payload = off + int64_t(line.size()) + 1;
    if (uint64_t(payload) + frameBytes_ > fileSize_) break;  // truncated last frame
    y4mOffsets_.push_back(payload);
    off = payload + int64_t(frameBytes_);
  }
  frameCount_ = int64_t(y4mOffsets_.size());
  return Status::Ok();
}

Status YuvReader::openAuto(const std::string& path, const YuvFormat* format) {
  // magic check
  bool isY4m = fileExtension(path) == "y4m";
  if (!isY4m) {
    std::FILE* f = openBinary(path);
    if (!f) return Status::Error("YuvReader: cannot open " + path);
    char magic[9] = {0};
    size_t n = std::fread(magic, 1, 9, f);
    std::fclose(f);
    isY4m = (n == 9 && std::memcmp(magic, "YUV4MPEG2", 9) == 0);
  }
  if (isY4m) return openY4m(path);
  YuvFormat fmt;
  if (format && format->valid()) {
    fmt = *format;
  } else {
    if (format) fmt = *format;
    if (!guessFormatFromFileName(path, &fmt) || !fmt.valid())
      return Status::Error("YuvReader: cannot guess the raw format of " + path + " (specify width/height/pixel format)");
  }
  return open(path, fmt);
}

bool YuvReader::readAt(int64_t byteOffset, uint8_t* dst, size_t size) {
  if (!file_) return false;
  if (MATS_FSEEK64(file_, byteOffset, SEEK_SET) != 0) return false;
  return std::fread(dst, 1, size, file_) == size;
}

Status YuvReader::fillFrame(int64_t index, VideoFrame* frame) {
  if (!file_) return Status::Error("YuvReader: not open");
  if (!frame) return Status::Error("YuvReader: null frame");
  if (index < 0 || index >= frameCount_) return Status::Error(strf("YuvReader: frame %lld out of range (0..%lld)", static_cast<long long>(index), static_cast<long long>(frameCount_ - 1)));
  int64_t off = format_.y4m ? y4mOffsets_[size_t(index)] : int64_t(frameBytes_) * index;
  frame->allocate(format_.width, format_.height, format_.format);
  const PixelFormatInfo& info = pixelFormatInfo(format_.format);
  int memPlanes = info.packed ? 1 : info.planes;
  for (int p = 0; p < memPlanes; ++p) {
    size_t n = frame->planes[p].size();
    if (!readAt(off, frame->planes[p].data(), n)) return Status::Error("YuvReader: short read in " + path_);
    off += int64_t(n);
  }
  frame->frameIndex = index;
  frame->displayIndex = index;
  frame->pts = index;
  frame->dts = index;
  frame->timeSec = format_.fps > 0 ? double(index) / format_.fps : -1.0;
  frame->pictType = PictureType::I;
  frame->keyFrame = true;
  frame->interlaced = format_.interlaced;
  frame->topFieldFirst = format_.topFieldFirst;
  if (format_.sarNum > 0 && format_.sarDen > 0) {
    frame->sarNum = format_.sarNum;
    frame->sarDen = format_.sarDen;
  }
  frame->pktSize = int(frameBytes_);
  frame->pktPos = off - int64_t(frameBytes_);
  return Status::Ok();
}

Status YuvReader::readFrame(int64_t index, VideoFrame* frame) { return fillFrame(index, frame); }

bool YuvReader::next(VideoFrame* frame) {
  if (position_ >= frameCount_) return false;
  Status s = fillFrame(position_, frame);
  if (!s.ok()) {
    MATS_LOG_ERROR("yuv", "%s", s.message().c_str());
    return false;
  }
  ++position_;
  return true;
}

}  // namespace yuv
}  // namespace mats
