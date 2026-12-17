#include "mats/yuv/YuvFormat.h"

#include <cctype>
#include <cstdlib>

#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace yuv {

std::string YuvFormat::describe() const {
  std::string s = strf("%dx%d %s %.3g fps", width, height, pixelFormatInfo(format).name, fps);
  if (y4m) s += " (y4m)";
  if (interlaced) s += topFieldFirst ? " tff" : " bff";
  return s;
}

namespace {

bool isDigit(char c) { return c >= '0' && c <= '9'; }

// Reads an unsigned integer at s[pos..]; returns digits consumed.
size_t readInt(const std::string& s, size_t pos, int* out) {
  size_t i = pos;
  long v = 0;
  while (i < s.size() && isDigit(s[i]) && i - pos < 7) {
    v = v * 10 + (s[i] - '0');
    ++i;
  }
  if (i == pos) return 0;
  *out = int(v);
  return i - pos;
}

bool isTokenBoundary(const std::string& s, size_t i) {
  if (i >= s.size()) return true;
  char c = s[i];
  return !(std::isalnum(static_cast<unsigned char>(c)));
}

// Finds "WxH" or "WxHp" with W,H >= 16.
bool findResolution(const std::string& s, int* w, int* h) {
  for (size_t i = 0; i + 2 < s.size(); ++i) {
    if (!isDigit(s[i])) continue;
    if (i > 0 && isDigit(s[i - 1])) continue;
    int a = 0, b = 0;
    size_t n = readInt(s, i, &a);
    if (!n) continue;
    size_t j = i + n;
    if (j >= s.size() || (s[j] != 'x' && s[j] != 'X' && s[j] != '*')) continue;
    size_t m = readInt(s, j + 1, &b);
    if (!m) continue;
    size_t k = j + 1 + m;
    if (k < s.size() && (s[k] == 'p' || s[k] == 'i') && (k + 1 >= s.size() || !isDigit(s[k + 1]))) ++k;
    if (!isTokenBoundary(s, k) && !(k < s.size() && std::isalpha(static_cast<unsigned char>(s[k])))) continue;
    if (a >= 16 && b >= 16 && a <= 16384 && b <= 16384) {
      *w = a;
      *h = b;
      return true;
    }
  }
  return false;
}

bool findFps(const std::string& s, double* fps) {
  static const char* kSuffixes[] = {"fps", "hz", "p", "i"};
  for (size_t i = 0; i < s.size(); ++i) {
    if (!isDigit(s[i])) continue;
    if (i > 0 && (isDigit(s[i - 1]) || s[i - 1] == 'x' || s[i - 1] == 'X')) continue;
    size_t j = i;
    double v = 0;
    bool frac = false;
    double scale = 0.1;
    while (j < s.size() && (isDigit(s[j]) || (s[j] == '.' && !frac && j + 1 < s.size() && isDigit(s[j + 1])))) {
      if (s[j] == '.') {
        frac = true;
      } else if (!frac) {
        v = v * 10 + (s[j] - '0');
      } else {
        v += (s[j] - '0') * scale;
        scale *= 0.1;
      }
      ++j;
    }
    if (j < s.size() && (s[j] == 'x' || s[j] == 'X')) continue;  // part of a resolution
    std::string rest = toLower(s.substr(j, 3));
    for (const char* suf : kSuffixes) {
      size_t L = std::char_traits<char>::length(suf);
      if (rest.compare(0, L, suf) == 0 && isTokenBoundary(s, j + L)) {
        bool isRes = false;
        // "1080p" / "720p" / "576i" are resolutions, not frame rates
        if ((suf[0] == 'p' || suf[0] == 'i') && (v == 1080 || v == 720 || v == 576 || v == 480 || v == 2160 || v == 4320 || v == 1440)) isRes = true;
        if (!isRes && v >= 10 && v <= 240) {
          *fps = v;
          return true;
        }
      }
    }
  }
  return false;
}

}  // namespace

bool guessFormatFromFileName(const std::string& path, YuvFormat* out) {
  if (!out) return false;
  std::string name = fileName(path);
  std::string lower = toLower(name);
  std::string ext = fileExtension(path);
  bool found = false;
  if (ext == "y4m") {
    out->y4m = true;
    found = true;
  }
  int w = 0, h = 0;
  if (findResolution(lower, &w, &h)) {
    out->width = w;
    out->height = h;
    found = true;
  } else {
    // 1080p / 720p / 2160p / 576i style
    struct Std { const char* tag; int w, h; bool interlaced; };
    static const Std kStd[] = {{"2160p", 3840, 2160, false}, {"1080p", 1920, 1080, false}, {"1080i", 1920, 1080, true},
                               {"720p", 1280, 720, false}, {"576i", 720, 576, true}, {"576p", 720, 576, false},
                               {"480i", 720, 480, true}, {"480p", 720, 480, false}, {"4320p", 7680, 4320, false},
                               {"1440p", 2560, 1440, false}, {"uhd", 3840, 2160, false}, {"4k", 3840, 2160, false},
                               {"cif", 352, 288, false}, {"qcif", 176, 144, false}};
    for (const Std& st : kStd) {
      size_t p = lower.find(st.tag);
      if (p != std::string::npos && (p == 0 || !isDigit(lower[p - 1])) && isTokenBoundary(lower, p + std::char_traits<char>::length(st.tag))) {
        out->width = st.w;
        out->height = st.h;
        out->interlaced = st.interlaced;
        found = true;
        break;
      }
    }
  }
  // pixel format tokens (longest first)
  struct Fmt { const char* tag; PixelFormat f; };
  static const Fmt kFmts[] = {
      {"yuv420p10le", PixelFormat::YUV420P10}, {"yuv422p10le", PixelFormat::YUV422P10}, {"yuv444p10le", PixelFormat::YUV444P10},
      {"yuv420p12le", PixelFormat::YUV420P12}, {"yuv422p12le", PixelFormat::YUV422P12}, {"yuv444p12le", PixelFormat::YUV444P12},
      {"yuv420p16le", PixelFormat::YUV420P16}, {"yuv420p10", PixelFormat::YUV420P10}, {"yuv422p10", PixelFormat::YUV422P10},
      {"yuv444p10", PixelFormat::YUV444P10}, {"yuv420p12", PixelFormat::YUV420P12}, {"yuv422p12", PixelFormat::YUV422P12},
      {"yuv444p12", PixelFormat::YUV444P12}, {"yuv420p16", PixelFormat::YUV420P16}, {"420p10le", PixelFormat::YUV420P10},
      {"422p10le", PixelFormat::YUV422P10}, {"444p10le", PixelFormat::YUV444P10}, {"i420_10le", PixelFormat::YUV420P10},
      {"i420_10", PixelFormat::YUV420P10}, {"420p10", PixelFormat::YUV420P10}, {"422p10", PixelFormat::YUV422P10},
      {"444p10", PixelFormat::YUV444P10}, {"420p12", PixelFormat::YUV420P12}, {"422p12", PixelFormat::YUV422P12},
      {"444p12", PixelFormat::YUV444P12}, {"420p16", PixelFormat::YUV420P16}, {"10bit", PixelFormat::YUV420P10},
      {"10le", PixelFormat::YUV420P10}, {"p010le", PixelFormat::P010}, {"p010", PixelFormat::P010},
      {"yuv420p", PixelFormat::YUV420P}, {"yuv422p", PixelFormat::YUV422P}, {"yuv444p", PixelFormat::YUV444P},
      {"gray16le", PixelFormat::GRAY16}, {"gray10le", PixelFormat::GRAY10}, {"gray16", PixelFormat::GRAY16},
      {"gray10", PixelFormat::GRAY10}, {"gray8", PixelFormat::GRAY8}, {"gray", PixelFormat::GRAY8}, {"y800", PixelFormat::GRAY8},
      {"yuyv422", PixelFormat::YUYV422}, {"uyvy422", PixelFormat::UYVY422}, {"yuyv", PixelFormat::YUYV422},
      {"yuy2", PixelFormat::YUYV422}, {"uyvy", PixelFormat::UYVY422}, {"nv12", PixelFormat::NV12}, {"nv21", PixelFormat::NV21},
      {"i420", PixelFormat::YUV420P}, {"yv12", PixelFormat::YUV420P}, {"i422", PixelFormat::YUV422P}, {"i444", PixelFormat::YUV444P},
      {"420p", PixelFormat::YUV420P}, {"422p", PixelFormat::YUV422P}, {"444p", PixelFormat::YUV444P},
      {"rgba", PixelFormat::RGBA}, {"bgra", PixelFormat::BGRA}, {"rgb24", PixelFormat::RGB24}, {"bgr24", PixelFormat::BGR24},
      {"_420", PixelFormat::YUV420P}, {"_422", PixelFormat::YUV422P}, {"_444", PixelFormat::YUV444P},
  };
  for (const Fmt& f : kFmts) {
    size_t p = lower.find(f.tag);
    if (p == std::string::npos) continue;
    // avoid matching inside the resolution, e.g. "1920x1080p" vs "420p" is fine because of the token check below
    if (p > 0 && isDigit(lower[p - 1]) && f.tag[0] != '_' && !isDigit(f.tag[0])) continue;
    if (isDigit(f.tag[0]) && p > 0 && (isDigit(lower[p - 1]) || lower[p - 1] == 'x')) continue;
    out->format = f.f;
    found = true;
    break;
  }
  double fps = 0;
  if (findFps(lower, &fps)) {
    out->fps = fps;
    found = true;
  }
  return found;
}

PixelFormat pixelFormatFromY4mTag(const std::string& tagIn) {
  std::string t = toLower(tagIn);
  if (t == "420jpeg" || t == "420mpeg2" || t == "420paldv" || t == "420") return PixelFormat::YUV420P;
  if (t == "422") return PixelFormat::YUV422P;
  if (t == "444") return PixelFormat::YUV444P;
  if (t == "mono") return PixelFormat::GRAY8;
  if (t == "mono10") return PixelFormat::GRAY10;
  if (t == "mono16") return PixelFormat::GRAY16;
  if (t == "420p10") return PixelFormat::YUV420P10;
  if (t == "422p10") return PixelFormat::YUV422P10;
  if (t == "444p10") return PixelFormat::YUV444P10;
  if (t == "420p12") return PixelFormat::YUV420P12;
  if (t == "422p12") return PixelFormat::YUV422P12;
  if (t == "444p12") return PixelFormat::YUV444P12;
  if (t == "420p16") return PixelFormat::YUV420P16;
  return PixelFormat::Unknown;
}

std::string y4mTagFromPixelFormat(PixelFormat f) {
  switch (f) {
    case PixelFormat::YUV420P: return "420jpeg";
    case PixelFormat::YUV422P: return "422";
    case PixelFormat::YUV444P: return "444";
    case PixelFormat::GRAY8: return "mono";
    case PixelFormat::GRAY10: return "mono10";
    case PixelFormat::GRAY16: return "mono16";
    case PixelFormat::YUV420P10: return "420p10";
    case PixelFormat::YUV422P10: return "422p10";
    case PixelFormat::YUV444P10: return "444p10";
    case PixelFormat::YUV420P12: return "420p12";
    case PixelFormat::YUV422P12: return "422p12";
    case PixelFormat::YUV444P12: return "444p12";
    case PixelFormat::YUV420P16: return "420p16";
    default: return "";
  }
}

}  // namespace yuv
}  // namespace mats
