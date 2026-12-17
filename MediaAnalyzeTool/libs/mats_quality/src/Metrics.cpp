#include "mats/quality/Metrics.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

#include "PlaneAccess.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace quality {

using detail::FloatPlane;
using detail::PlaneRef;

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

bool getPlanes(const VideoFrame& a, const VideoFrame& b, int plane, PlaneRef* pa, PlaneRef* pb) {
  if (!checkComparable(a, b).ok()) return false;
  if (!detail::planeRef(a, plane, pa) || !detail::planeRef(b, plane, pb)) return false;
  return pa->w == pb->w && pa->h == pb->h;
}

// ------------------------------------------------------------------ pixel difference accumulations
struct DiffSums {
  double sq = 0, abs = 0, signedSum = 0;
  int maxAbs = 0;
};

template <typename T>
inline void accumulateRow(const T* ra, const T* rb, int w, int step, int offA, int offB, int shift, DiffSums* s) {
  double sq = 0, ab = 0, sg = 0;
  int mx = s->maxAbs;
  for (int x = 0; x < w; ++x) {
    int va = int(ra[x * step + offA] >> shift);
    int vb = int(rb[x * step + offB] >> shift);
    int d = va - vb;
    int ad = d < 0 ? -d : d;
    sq += double(d) * double(d);
    ab += ad;
    sg += d;
    if (ad > mx) mx = ad;
  }
  s->sq += sq;
  s->abs += ab;
  s->signedSum += sg;
  s->maxAbs = mx;
}

DiffSums diffSums(const PlaneRef& a, const PlaneRef& b, const MetricsOptions& opt) {
  int threads = detail::resolveThreads(opt.threads, a.h, 128);
  std::vector<DiffSums> partial(static_cast<size_t>(threads));
  detail::parallelBands(a.h, threads, [&](int t, int y0, int y1) {
    DiffSums& s = partial[size_t(t)];
    for (int y = y0; y < y1; ++y) {
      const uint8_t* ra = a.data + size_t(y) * size_t(a.stride);
      const uint8_t* rb = b.data + size_t(y) * size_t(b.stride);
      if (a.bps == 1) accumulateRow<uint8_t>(ra, rb, a.w, a.step, a.offset, b.offset, 0, &s);
      else accumulateRow<uint16_t>(reinterpret_cast<const uint16_t*>(ra), reinterpret_cast<const uint16_t*>(rb), a.w, a.step, a.offset, b.offset, a.shift, &s);
    }
  });
  DiffSums total;
  for (const DiffSums& p : partial) {
    total.sq += p.sq;
    total.abs += p.abs;
    total.signedSum += p.signedSum;
    total.maxAbs = std::max(total.maxAbs, p.maxAbs);
  }
  return total;
}

// ------------------------------------------------------------------ Gaussian window SSIM machinery
struct Gauss11 {
  float k[11];
  Gauss11() {
    double sum = 0;
    for (int i = 0; i < 11; ++i) {
      double x = i - 5;
      k[i] = float(std::exp(-(x * x) / (2.0 * 1.5 * 1.5)));
      sum += k[i];
    }
    for (int i = 0; i < 11; ++i) k[i] = float(k[i] / sum);
  }
};

// Horizontal 11-tap filter, 'valid': out width = w - 10.
void filterRowsH(const FloatPlane& in, const Gauss11& g, FloatPlane* out, int threads) {
  out->w = in.w - 10;
  out->h = in.h;
  out->v.resize(size_t(out->w) * size_t(out->h));
  detail::parallelBands(in.h, threads, [&](int, int y0, int y1) {
    for (int y = y0; y < y1; ++y) {
      const float* s = in.row(y);
      float* d = out->row(y);
      for (int x = 0; x < out->w; ++x) {
        float acc = 0;
        for (int i = 0; i < 11; ++i) acc += s[x + i] * g.k[i];
        d[x] = acc;
      }
    }
  });
}

struct SsimSums {
  double ssim = 0, cs = 0, lum = 0;
  int64_t n = 0;
};

// Computes mean SSIM, mean contrast-structure and mean luminance terms over the 'valid' Gaussian window map.
bool ssimGaussian(const FloatPlane& x, const FloatPlane& y, double c1, double c2, int threadsReq, SsimSums* out) {
  if (x.w < 11 || x.h < 11) return false;
  static const Gauss11 g;
  int threads = detail::resolveThreads(threadsReq, x.h, 64);
  FloatPlane xx, yy, xy;
  xx.w = yy.w = xy.w = x.w;
  xx.h = yy.h = xy.h = x.h;
  xx.v.resize(x.v.size());
  yy.v.resize(x.v.size());
  xy.v.resize(x.v.size());
  detail::parallelBands(x.h, threads, [&](int, int y0, int y1) {
    for (int r = y0; r < y1; ++r) {
      const float* a = x.row(r);
      const float* b = y.row(r);
      float* pxx = xx.row(r);
      float* pyy = yy.row(r);
      float* pxy = xy.row(r);
      for (int i = 0; i < x.w; ++i) {
        pxx[i] = a[i] * a[i];
        pyy[i] = b[i] * b[i];
        pxy[i] = a[i] * b[i];
      }
    }
  });
  FloatPlane hx, hy, hxx, hyy, hxy;
  filterRowsH(x, g, &hx, threads);
  filterRowsH(y, g, &hy, threads);
  filterRowsH(xx, g, &hxx, threads);
  filterRowsH(yy, g, &hyy, threads);
  filterRowsH(xy, g, &hxy, threads);
  const int ow = hx.w, oh = x.h - 10;
  std::vector<SsimSums> partial(static_cast<size_t>(threads));
  detail::parallelBands(oh, threads, [&](int t, int y0, int y1) {
    SsimSums& s = partial[size_t(t)];
    for (int r = y0; r < y1; ++r) {
      for (int i = 0; i < ow; ++i) {
        double mx = 0, my = 0, sxx = 0, syy = 0, sxy = 0;
        for (int k = 0; k < 11; ++k) {
          double wgt = g.k[k];
          int rr = r + k;
          mx += wgt * hx.row(rr)[i];
          my += wgt * hy.row(rr)[i];
          sxx += wgt * hxx.row(rr)[i];
          syy += wgt * hyy.row(rr)[i];
          sxy += wgt * hxy.row(rr)[i];
        }
        double vx = sxx - mx * mx, vy = syy - my * my, cov = sxy - mx * my;
        double lum = (2 * mx * my + c1) / (mx * mx + my * my + c1);
        double cs = (2 * cov + c2) / (vx + vy + c2);
        s.ssim += lum * cs;
        s.cs += cs;
        s.lum += lum;
        ++s.n;
      }
    }
  });
  SsimSums total;
  for (const SsimSums& p : partial) {
    total.ssim += p.ssim;
    total.cs += p.cs;
    total.lum += p.lum;
    total.n += p.n;
  }
  *out = total;
  return total.n > 0;
}

// Block average downsampling by factor f (Wang's lpf + subsample).
FloatPlane downsample(const FloatPlane& in, int f) {
  FloatPlane out;
  out.w = in.w / f;
  out.h = in.h / f;
  out.v.resize(size_t(out.w) * size_t(out.h));
  const float inv = 1.0f / float(f * f);
  for (int y = 0; y < out.h; ++y) {
    float* d = out.row(y);
    for (int x = 0; x < out.w; ++x) {
      float acc = 0;
      for (int j = 0; j < f; ++j) {
        const float* s = in.row(y * f + j) + x * f;
        for (int i = 0; i < f; ++i) acc += s[i];
      }
      d[x] = acc * inv;
    }
  }
  return out;
}

// Generic 8x8 box window statistics with step; calls fn(meanX, meanY, varX, varY, cov) per window (population
// statistics). Accumulation is done by the caller via per-thread functors.
template <typename Fn>
void boxWindows(const FloatPlane& x, const FloatPlane& y, int win, int stepX, int stepY, int threadsReq, std::vector<Fn>& fns) {
  int ow = (x.w - win) / stepX + 1;
  int oh = (x.h - win) / stepY + 1;
  if (ow <= 0 || oh <= 0) return;
  int threads = int(fns.size());
  (void)threadsReq;
  detail::parallelBands(oh, threads, [&](int t, int r0, int r1) {
    Fn& fn = fns[size_t(t)];
    std::vector<double> cx(static_cast<size_t>(x.w)), cy(size_t(x.w)), cxx(size_t(x.w)), cyy(size_t(x.w)), cxy(size_t(x.w));
    for (int r = r0; r < r1; ++r) {
      int top = r * stepY;
      std::fill(cx.begin(), cx.end(), 0.0);
      std::fill(cy.begin(), cy.end(), 0.0);
      std::fill(cxx.begin(), cxx.end(), 0.0);
      std::fill(cyy.begin(), cyy.end(), 0.0);
      std::fill(cxy.begin(), cxy.end(), 0.0);
      for (int k = 0; k < win; ++k) {
        const float* a = x.row(top + k);
        const float* b = y.row(top + k);
        for (int i = 0; i < x.w; ++i) {
          double va = a[i], vb = b[i];
          cx[size_t(i)] += va;
          cy[size_t(i)] += vb;
          cxx[size_t(i)] += va * va;
          cyy[size_t(i)] += vb * vb;
          cxy[size_t(i)] += va * vb;
        }
      }
      const double n = double(win) * double(win);
      for (int c = 0; c < ow; ++c) {
        int left = c * stepX;
        double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
        for (int i = 0; i < win; ++i) {
          sx += cx[size_t(left + i)];
          sy += cy[size_t(left + i)];
          sxx += cxx[size_t(left + i)];
          syy += cyy[size_t(left + i)];
          sxy += cxy[size_t(left + i)];
        }
        double mx = sx / n, my = sy / n;
        fn(mx, my, sxx / n - mx * mx, syy / n - my * my, sxy / n - mx * my, sx, sy, sxx, syy, sxy, n);
      }
    }
  });
}

struct SsimBoxAcc {
  double c1 = 0, c2 = 0, sum = 0;
  int64_t n = 0;
  void operator()(double mx, double my, double vx, double vy, double cov, double, double, double, double, double, double) {
    sum += ((2 * mx * my + c1) * (2 * cov + c2)) / ((mx * mx + my * my + c1) * (vx + vy + c2));
    ++n;
  }
};

struct NqiAcc {
  double sum = 0;
  int64_t n = 0;
  // Reference implementation (img_qi.m) arithmetic with window sums.
  void operator()(double, double, double, double, double, double sx, double sy, double sxx, double syy, double sxy, double N) {
    double sumMul = sx * sy;
    double sqSumMul = sx * sx + sy * sy;
    double numerator = 4.0 * (N * sxy - sumMul) * sumMul;
    double denominator1 = N * (sxx + syy) - sqSumMul;
    double denominator = denominator1 * sqSumMul;
    double q = 1.0;
    if (denominator != 0.0) q = numerator / denominator;
    else if (denominator1 == 0.0 && sqSumMul != 0.0) q = 2.0 * sumMul / sqSumMul;
    sum += q;
    ++n;
  }
};

bool loadFloatPlanes(const VideoFrame& a, const VideoFrame& b, int plane, FloatPlane* fa, FloatPlane* fb, float scale = 1.0f) {
  PlaneRef pa, pb;
  if (!getPlanes(a, b, plane, &pa, &pb)) return false;
  detail::toFloat(pa, fa, scale);
  detail::toFloat(pb, fb, scale);
  return true;
}

// ------------------------------------------------------------------ VQM (Xiao 2000)
const double kScsf[8][8] = {
    {0.7112, 0.4072, 0.3683, 0.2731, 0.1769, 0.1156, 0.0812, 0.0624},
    {0.4072, 0.5814, 0.4246, 0.3056, 0.1958, 0.1270, 0.0888, 0.0683},
    {0.3683, 0.4246, 0.4120, 0.3086, 0.2011, 0.1313, 0.0918, 0.0707},
    {0.2731, 0.3056, 0.3086, 0.2609, 0.1829, 0.1227, 0.0871, 0.0671},
    {0.1769, 0.1958, 0.2011, 0.1829, 0.1438, 0.1033, 0.0763, 0.0603},
    {0.1156, 0.1270, 0.1313, 0.1227, 0.1033, 0.0803, 0.0623, 0.0506},
    {0.0812, 0.0888, 0.0918, 0.0871, 0.0763, 0.0623, 0.0507, 0.0423},
    {0.0624, 0.0683, 0.0707, 0.0671, 0.0603, 0.0506, 0.0423, 0.0363},
};

struct DctMatrix {
  double c[8][8];
  DctMatrix() {
    const double pi = 3.14159265358979323846;
    for (int u = 0; u < 8; ++u)
      for (int x = 0; x < 8; ++x) c[u][x] = (u == 0 ? std::sqrt(1.0 / 8.0) : std::sqrt(2.0 / 8.0)) * std::cos((2 * x + 1) * u * pi / 16.0);
  }
};

inline void dct8x8(const DctMatrix& m, const double in[8][8], double out[8][8]) {
  double tmp[8][8];
  for (int u = 0; u < 8; ++u)
    for (int x = 0; x < 8; ++x) {
      double acc = 0;
      for (int k = 0; k < 8; ++k) acc += m.c[u][k] * in[k][x];
      tmp[u][x] = acc;
    }
  for (int u = 0; u < 8; ++u)
    for (int v = 0; v < 8; ++v) {
      double acc = 0;
      for (int k = 0; k < 8; ++k) acc += tmp[u][k] * m.c[v][k];
      out[u][v] = acc;
    }
}

inline void toJnd(const double dct[8][8], double jnd[8][8]) {
  double dc = dct[0][0];
  if (dc < 8.0) dc = 8.0;
  double norm = std::pow(dc / 1024.0, 0.65);
  for (int u = 0; u < 8; ++u)
    for (int v = 0; v < 8; ++v) jnd[u][v] = dct[u][v] / norm * kScsf[u][v];
}

}  // namespace

// ------------------------------------------------------------------ public helpers

Status checkComparable(const VideoFrame& a, const VideoFrame& b) {
  if (!a.valid() || !b.valid()) return Status::Error("metrics: invalid frame");
  if (a.width != b.width || a.height != b.height) return Status::Error(strf("metrics: size mismatch %dx%d vs %dx%d", a.width, a.height, b.width, b.height));
  if (a.format != b.format) return Status::Error(std::string("metrics: pixel format mismatch ") + pixelFormatInfo(a.format).name + " vs " + pixelFormatInfo(b.format).name);
  return Status::Ok();
}

int metricPlaneCount(const VideoFrame& f) {
  const PixelFormatInfo& info = pixelFormatInfo(f.format);
  if (info.isRgb) return 3;
  return info.hasChroma ? 3 : 1;
}

double peakValue(const VideoFrame& f) { return double((1 << f.bitDepth()) - 1); }

double psnrFromMse(double mseValue, int bitDepth) {
  if (std::isnan(mseValue)) return kNaN;
  if (mseValue <= 0.0) return std::numeric_limits<double>::infinity();
  double peak = double((1 << bitDepth) - 1);
  return 10.0 * std::log10(peak * peak / mseValue);
}

// ------------------------------------------------------------------ pixel metrics

double mse(const VideoFrame& a, const VideoFrame& b, int plane, const MetricsOptions& opt) {
  PlaneRef pa, pb;
  if (!getPlanes(a, b, plane, &pa, &pb)) return kNaN;
  DiffSums s = diffSums(pa, pb, opt);
  return s.sq / (double(pa.w) * double(pa.h));
}

double psnr(const VideoFrame& a, const VideoFrame& b, int plane, const MetricsOptions& opt) {
  double m = mse(a, b, plane, opt);
  if (std::isnan(m)) return kNaN;
  return psnrFromMse(m, a.bitDepth());
}

double psnrCapped(const VideoFrame& a, const VideoFrame& b, int plane, double cap, const MetricsOptions& opt) {
  double p = psnr(a, b, plane, opt);
  if (std::isnan(p)) return kNaN;
  return std::min(p, cap);
}

MsadResult msad(const VideoFrame& a, const VideoFrame& b, int plane, const MetricsOptions& opt) {
  MsadResult r;
  PlaneRef pa, pb;
  if (!getPlanes(a, b, plane, &pa, &pb)) {
    r.mean = kNaN;
    return r;
  }
  DiffSums s = diffSums(pa, pb, opt);
  r.samples = int64_t(pa.w) * int64_t(pa.h);
  r.mean = s.abs / double(r.samples);
  r.maxAbs = s.maxAbs;
  return r;
}

double deltaMean(const VideoFrame& a, const VideoFrame& b, int plane, const MetricsOptions& opt) {
  PlaneRef pa, pb;
  if (!getPlanes(a, b, plane, &pa, &pb)) return kNaN;
  DiffSums s = diffSums(pa, pb, opt);
  return s.signedSum / (double(pa.w) * double(pa.h));
}

// ------------------------------------------------------------------ SSIM family

double ssim(const VideoFrame& a, const VideoFrame& b, int plane, const SsimOptions& sopt, const MetricsOptions& opt) {
  FloatPlane fa, fb;
  if (!loadFloatPlanes(a, b, plane, &fa, &fb)) return kNaN;
  const double L = peakValue(a);
  const double c1 = (sopt.k1 * L) * (sopt.k1 * L);
  const double c2 = (sopt.k2 * L) * (sopt.k2 * L);
  if (sopt.window == SsimOptions::Window::Box8) {
    if (fa.w < 8 || fa.h < 8) return kNaN;
    int threads = detail::resolveThreads(opt.threads, fa.h, 64);
    std::vector<SsimBoxAcc> accs(static_cast<size_t>(threads));
    for (auto& acc : accs) {
      acc.c1 = c1;
      acc.c2 = c2;
    }
    boxWindows(fa, fb, 8, 4, 4, threads, accs);
    double sum = 0;
    int64_t n = 0;
    for (const auto& acc : accs) {
      sum += acc.sum;
      n += acc.n;
    }
    return n ? sum / double(n) : kNaN;
  }
  int f = sopt.downsample;
  if (f <= 0) f = std::max(1, int(std::lround(double(std::min(fa.w, fa.h)) / 256.0)));
  if (f > 1 && fa.w / f >= 11 && fa.h / f >= 11) {
    fa = downsample(fa, f);
    fb = downsample(fb, f);
  }
  SsimSums s;
  if (!ssimGaussian(fa, fb, c1, c2, opt.threads, &s)) return kNaN;
  return s.ssim / double(s.n);
}

double msSsim(const VideoFrame& a, const VideoFrame& b, int plane, const MetricsOptions& opt) {
  FloatPlane fa, fb;
  if (!loadFloatPlanes(a, b, plane, &fa, &fb)) return kNaN;
  const double L = peakValue(a);
  const double c1 = (0.01 * L) * (0.01 * L);
  const double c2 = (0.03 * L) * (0.03 * L);
  static const double kWeights[5] = {0.0448, 0.2856, 0.3001, 0.2363, 0.1333};
  // number of usable scales: need at least 11x11 at the coarsest scale
  int scales = 5;
  while (scales > 1 && (std::min(fa.w, fa.h) >> (scales - 1)) < 11) --scales;
  double wsum = 0;
  for (int i = 0; i < scales; ++i) wsum += kWeights[i];
  double result = 1.0;
  for (int s = 0; s < scales; ++s) {
    SsimSums sums;
    if (!ssimGaussian(fa, fb, c1, c2, opt.threads, &sums)) return kNaN;
    double w = kWeights[s] / wsum;
    double cs = sums.cs / double(sums.n);
    if (s == scales - 1) {
      double lum = sums.lum / double(sums.n);
      result *= std::pow(std::max(lum, 0.0), w) * std::pow(std::max(cs, 0.0), w);
    } else {
      result *= std::pow(std::max(cs, 0.0), w);
      fa = downsample(fa, 2);
      fb = downsample(fb, 2);
    }
  }
  return result;
}

double nqi(const VideoFrame& a, const VideoFrame& b, int plane, const MetricsOptions& opt) {
  FloatPlane fa, fb;
  if (!loadFloatPlanes(a, b, plane, &fa, &fb)) return kNaN;
  if (fa.w < 8 || fa.h < 8) return kNaN;
  int threads = detail::resolveThreads(opt.threads, fa.h, 64);
  std::vector<NqiAcc> accs(static_cast<size_t>(threads));
  boxWindows(fa, fb, 8, 1, 1, threads, accs);
  double sum = 0;
  int64_t n = 0;
  for (const auto& acc : accs) {
    sum += acc.sum;
    n += acc.n;
  }
  return n ? sum / double(n) : kNaN;
}

double vqm(const VideoFrame& a, const VideoFrame& b, int plane, const MetricsOptions& opt) {
  FloatPlane fa, fb;
  float scale = 1.0f;
  if (a.bitDepth() > 8) scale = 255.0f / float((1 << a.bitDepth()) - 1);
  if (!loadFloatPlanes(a, b, plane, &fa, &fb, scale)) return kNaN;
  int bw = fa.w / 8, bh = fa.h / 8;
  if (bw <= 0 || bh <= 0) return kNaN;
  static const DctMatrix dctm;
  int threads = detail::resolveThreads(opt.threads, bh, 8);
  std::vector<double> sums(size_t(threads), 0.0), maxes(size_t(threads), 0.0);
  detail::parallelBands(bh, threads, [&](int t, int b0, int b1) {
    double blkA[8][8], blkB[8][8], dA[8][8], dB[8][8], jA[8][8], jB[8][8];
    double sum = 0, mx = 0;
    for (int by = b0; by < b1; ++by) {
      for (int bx = 0; bx < bw; ++bx) {
        for (int y = 0; y < 8; ++y) {
          const float* ra = fa.row(by * 8 + y) + bx * 8;
          const float* rb = fb.row(by * 8 + y) + bx * 8;
          for (int x = 0; x < 8; ++x) {
            blkA[y][x] = ra[x];
            blkB[y][x] = rb[x];
          }
        }
        dct8x8(dctm, blkA, dA);
        dct8x8(dctm, blkB, dB);
        toJnd(dA, jA);
        toJnd(dB, jB);
        for (int u = 0; u < 8; ++u)
          for (int v = 0; v < 8; ++v) {
            double d = std::fabs(jA[u][v] - jB[u][v]);
            sum += d;
            if (d > mx) mx = d;
          }
      }
    }
    sums[size_t(t)] = sum;
    maxes[size_t(t)] = mx;
  });
  double total = 0, mx = 0;
  for (size_t i = 0; i < sums.size(); ++i) {
    total += sums[i];
    mx = std::max(mx, maxes[i]);
  }
  double mean = total / (double(bw) * double(bh) * 64.0);
  return mean + 0.005 * mx;
}

}  // namespace quality
}  // namespace mats
