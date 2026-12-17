#include "mats/yuv/YuvWriter.h"

#include <cmath>

#include "mats/core/StringUtil.h"

namespace mats {
namespace yuv {

namespace {
std::FILE* openWrite(const std::string& path) {
#if defined(_WIN32)
  std::FILE* f = nullptr;
  if (fopen_s(&f, path.c_str(), "wb") != 0) return nullptr;
  return f;
#else
  return std::fopen(path.c_str(), "wb");
#endif
}

// Rational approximation of a frame rate for the Y4M 'F' tag.
void fpsToRatio(double fps, int* num, int* den) {
  const struct { double v; int n, d; } kKnown[] = {{23.976, 24000, 1001}, {29.97, 30000, 1001}, {59.94, 60000, 1001}, {119.88, 120000, 1001}};
  for (const auto& k : kKnown) {
    if (std::fabs(fps - k.v) < 0.01) {
      *num = k.n;
      *den = k.d;
      return;
    }
  }
  if (std::fabs(fps - std::round(fps)) < 1e-6) {
    *num = int(std::round(fps));
    *den = 1;
    return;
  }
  *num = int(std::round(fps * 1000.0));
  *den = 1000;
}
}  // namespace

YuvWriter::~YuvWriter() { close(); }

void YuvWriter::close() {
  if (file_) std::fclose(file_);
  file_ = nullptr;
}

Status YuvWriter::open(const std::string& path, const YuvFormat& format, bool y4m) {
  close();
  if (!format.valid()) return Status::Error("YuvWriter: invalid format");
  y4m_ = y4m || format.y4m;
  if (y4m_ && y4mTagFromPixelFormat(format.format).empty())
    return Status::Error(std::string("YuvWriter: pixel format ") + pixelFormatInfo(format.format).name + " cannot be stored in Y4M");
  file_ = openWrite(path);
  if (!file_) return Status::Error("YuvWriter: cannot create " + path);
  format_ = format;
  format_.y4m = y4m_;
  frames_ = 0;
  if (y4m_) {
    int n = 25, d = 1;
    fpsToRatio(format.fps > 0 ? format.fps : 25.0, &n, &d);
    std::string hdr = strf("YUV4MPEG2 W%d H%d F%d:%d I%c", format.width, format.height, n, d,
                           format.interlaced ? (format.topFieldFirst ? 't' : 'b') : 'p');
    if (format.sarNum > 0 && format.sarDen > 0) hdr += strf(" A%d:%d", format.sarNum, format.sarDen);
    hdr += " C" + y4mTagFromPixelFormat(format.format) + "\n";
    if (std::fwrite(hdr.data(), 1, hdr.size(), file_) != hdr.size()) {
      close();
      return Status::Error("YuvWriter: write error");
    }
  }
  return Status::Ok();
}

Status YuvWriter::write(const VideoFrame& frame) {
  if (!file_) return Status::Error("YuvWriter: not open");
  if (frame.width != format_.width || frame.height != format_.height || frame.format != format_.format)
    return Status::Error("YuvWriter: frame " + frame.describe() + " does not match " + format_.describe());
  if (y4m_) {
    if (std::fwrite("FRAME\n", 1, 6, file_) != 6) return Status::Error("YuvWriter: write error");
  }
  const PixelFormatInfo& info = pixelFormatInfo(frame.format);
  int memPlanes = info.packed ? 1 : info.planes;
  for (int p = 0; p < memPlanes; ++p) {
    int rows = frame.planeHeight(p);
    int rowBytes = 0;
    if (info.packed) {
      int comps = info.isRgb ? ((frame.format == PixelFormat::RGBA || frame.format == PixelFormat::BGRA) ? 4 : 3) : 2;
      rowBytes = frame.width * comps * info.bytesPerSample;
    } else {
      rowBytes = frame.planeWidth(p) * info.bytesPerSample;
    }
    if (frame.planes[p].size() < size_t(frame.stride[p]) * size_t(rows > 0 ? rows - 1 : 0) + size_t(rowBytes))
      return Status::Error("YuvWriter: frame plane too small");
    for (int y = 0; y < rows; ++y) {
      if (std::fwrite(frame.row(p, y), 1, size_t(rowBytes), file_) != size_t(rowBytes)) return Status::Error("YuvWriter: write error");
    }
  }
  ++frames_;
  return Status::Ok();
}

Status YuvWriter::flush() {
  if (file_ && std::fflush(file_) != 0) return Status::Error("YuvWriter: flush error");
  return Status::Ok();
}

}  // namespace yuv
}  // namespace mats
