#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "PlaneAccess.h"
#include "mats/quality/Metrics.h"

namespace mats {
namespace quality {

using detail::FloatPlane;
using detail::PlaneRef;

namespace {
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

bool loadPlane(const VideoFrame& f, int plane, FloatPlane* out) {
  PlaneRef p;
  if (!f.valid() || !detail::planeRef(f, plane, &p)) return false;
  detail::toFloat(p, out);
  return true;
}
}  // namespace

double blockiness(const VideoFrame& f, int plane, int blockSize) {
  FloatPlane p;
  if (!loadPlane(f, plane, &p) || blockSize < 2 || p.w < 2 * blockSize || p.h < 2 * blockSize) return kNaN;
  double boundary = 0, inner = 0;
  int64_t nb = 0, ni = 0;
  // horizontal gradients (vertical block edges)
  for (int y = 0; y < p.h; ++y) {
    const float* r = p.row(y);
    for (int x = 1; x < p.w; ++x) {
      double g = std::fabs(double(r[x]) - double(r[x - 1]));
      if (x % blockSize == 0) { boundary += g; ++nb; } else { inner += g; ++ni; }
    }
  }
  // vertical gradients (horizontal block edges)
  for (int y = 1; y < p.h; ++y) {
    const float* r0 = p.row(y - 1);
    const float* r1 = p.row(y);
    bool isBoundary = (y % blockSize == 0);
    double acc = 0;
    for (int x = 0; x < p.w; ++x) acc += std::fabs(double(r1[x]) - double(r0[x]));
    if (isBoundary) { boundary += acc; nb += p.w; } else { inner += acc; ni += p.w; }
  }
  if (nb == 0 || ni == 0) return kNaN;
  double mb = boundary / double(nb), mi = inner / double(ni);
  if (mi <= 1e-9) return mb <= 1e-9 ? 1.0 : 10.0;
  return mb / mi;
}

double blur(const VideoFrame& f, int plane) {
  FloatPlane p;
  if (!loadPlane(f, plane, &p) || p.w < 8 || p.h < 3) return kNaN;
  // Marziliano: detect vertical edges (horizontal Sobel), measure edge width as the distance between the
  // local extrema left and right of the edge pixel along the row.
  double peak = double((1 << f.bitDepth()) - 1);
  double threshold = peak * 0.1;
  double widthSum = 0;
  int64_t edges = 0;
  for (int y = 1; y < p.h - 1; ++y) {
    const float* rm = p.row(y - 1);
    const float* r = p.row(y);
    const float* rp = p.row(y + 1);
    for (int x = 1; x < p.w - 1; ++x) {
      double gx = (rm[x + 1] + 2.0 * r[x + 1] + rp[x + 1]) - (rm[x - 1] + 2.0 * r[x - 1] + rp[x - 1]);
      if (std::fabs(gx) < threshold * 4.0) continue;
      // local maximum of |gx| along the row
      double gl = (rm[x] + 2.0 * r[x] + rp[x]) - (x >= 2 ? (rm[x - 2] + 2.0 * r[x - 2] + rp[x - 2]) : 0.0);
      double gr = (x + 2 < p.w ? (rm[x + 2] + 2.0 * r[x + 2] + rp[x + 2]) : 0.0) - (rm[x] + 2.0 * r[x] + rp[x]);
      if (std::fabs(gx) < std::fabs(gl) || std::fabs(gx) < std::fabs(gr)) continue;
      bool rising = gx > 0;
      int left = x, right = x;
      while (left > 0 && (rising ? r[left - 1] < r[left] : r[left - 1] > r[left])) --left;
      while (right < p.w - 1 && (rising ? r[right + 1] > r[right] : r[right + 1] < r[right])) ++right;
      widthSum += double(right - left);
      ++edges;
    }
  }
  return edges ? widthSum / double(edges) : 0.0;
}

double laplacianVariance(const VideoFrame& f, int plane) {
  FloatPlane p;
  if (!loadPlane(f, plane, &p) || p.w < 3 || p.h < 3) return kNaN;
  double sum = 0, sq = 0;
  int64_t n = 0;
  for (int y = 1; y < p.h - 1; ++y) {
    const float* rm = p.row(y - 1);
    const float* r = p.row(y);
    const float* rp = p.row(y + 1);
    for (int x = 1; x < p.w - 1; ++x) {
      double l = 4.0 * r[x] - r[x - 1] - r[x + 1] - rm[x] - rp[x];
      sum += l;
      sq += l * l;
      ++n;
    }
  }
  if (!n) return kNaN;
  double mean = sum / double(n);
  return sq / double(n) - mean * mean;
}

double noiseEstimate(const VideoFrame& f, int plane) {
  FloatPlane p;
  if (!loadPlane(f, plane, &p) || p.w < 3 || p.h < 3) return kNaN;
  // Immerkaer: sigma = sqrt(pi/2) / (6 (W-2)(H-2)) * sum |I * M|, M = [1 -2 1; -2 4 -2; 1 -2 1]
  double sum = 0;
  for (int y = 1; y < p.h - 1; ++y) {
    const float* rm = p.row(y - 1);
    const float* r = p.row(y);
    const float* rp = p.row(y + 1);
    for (int x = 1; x < p.w - 1; ++x) {
      double v = rm[x - 1] - 2.0 * rm[x] + rm[x + 1] - 2.0 * r[x - 1] + 4.0 * r[x] - 2.0 * r[x + 1] + rp[x - 1] - 2.0 * rp[x] + rp[x + 1];
      sum += std::fabs(v);
    }
  }
  const double pi = 3.14159265358979323846;
  return std::sqrt(pi / 2.0) / (6.0 * double(p.w - 2) * double(p.h - 2)) * sum;
}

double ringing(const VideoFrame& f, int plane) {
  FloatPlane p;
  if (!loadPlane(f, plane, &p) || p.w < 16 || p.h < 16) return kNaN;
  const double peak = double((1 << f.bitDepth()) - 1);
  const int w = p.w, h = p.h;
  // 1. strong edges: Sobel magnitude above 20 % of the range (x4 for the Sobel gain). Pixels whose gradient is
  //    above 10 % of that threshold still sit on the edge's own transition (real edges are ramps, not ideal
  //    steps); they are excluded from the measurement below, otherwise the edge itself reads as "ringing".
  std::vector<uint8_t> edge(size_t(w) * size_t(h), 0);
  std::vector<uint8_t> ramp(size_t(w) * size_t(h), 0);
  const double thr = peak * 0.2 * 4.0;
  const double rampThr = thr * 0.10;
  int64_t edgeCount = 0;
  for (int y = 1; y < h - 1; ++y) {
    const float* rm = p.row(y - 1);
    const float* r = p.row(y);
    const float* rp = p.row(y + 1);
    for (int x = 1; x < w - 1; ++x) {
      double gx = (rm[x + 1] + 2.0 * r[x + 1] + rp[x + 1]) - (rm[x - 1] + 2.0 * r[x - 1] + rp[x - 1]);
      double gy = (rp[x - 1] + 2.0 * rp[x] + rp[x + 1]) - (rm[x - 1] + 2.0 * rm[x] + rm[x + 1]);
      const double g = std::fabs(gx) + std::fabs(gy);
      const size_t i = size_t(y) * size_t(w) + size_t(x);
      if (g >= thr) {
        edge[i] = 1;
        ++edgeCount;
      } else if (g >= rampThr) {
        ramp[i] = 1;
      }
    }
  }
  if (edgeCount == 0) return 0.0;
  // 2. Chebyshev distance to the nearest edge (two-pass chamfer, capped at 255)
  std::vector<uint8_t> dist(edge.size(), 255);
  for (size_t i = 0; i < edge.size(); ++i)
    if (edge[i]) dist[i] = 0;
  auto at = [&](int x, int y) -> uint8_t& { return dist[size_t(y) * size_t(w) + size_t(x)]; };
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      int d = at(x, y);
      if (x > 0) d = std::min(d, at(x - 1, y) + 1);
      if (y > 0) d = std::min(d, at(x, y - 1) + 1);
      if (x > 0 && y > 0) d = std::min(d, at(x - 1, y - 1) + 1);
      if (x + 1 < w && y > 0) d = std::min(d, at(x + 1, y - 1) + 1);
      at(x, y) = uint8_t(std::min(d, 255));
    }
  for (int y = h - 1; y >= 0; --y)
    for (int x = w - 1; x >= 0; --x) {
      int d = at(x, y);
      if (x + 1 < w) d = std::min(d, at(x + 1, y) + 1);
      if (y + 1 < h) d = std::min(d, at(x, y + 1) + 1);
      if (x + 1 < w && y + 1 < h) d = std::min(d, at(x + 1, y + 1) + 1);
      if (x > 0 && y + 1 < h) d = std::min(d, at(x - 1, y + 1) + 1);
      at(x, y) = uint8_t(std::min(d, 255));
    }
  // 3. Laplacian activity near edges vs. in smooth areas
  double nearSum = 0, farSum = 0;
  int64_t nearN = 0, farN = 0;
  for (int y = 1; y < h - 1; ++y) {
    const float* rm = p.row(y - 1);
    const float* r = p.row(y);
    const float* rp = p.row(y + 1);
    for (int x = 1; x < w - 1; ++x) {
      const int d = at(x, y);
      if (d == 0 || ramp[size_t(y) * size_t(w) + size_t(x)]) continue;
      const double lap = std::fabs(4.0 * r[x] - r[x - 1] - r[x + 1] - rm[x] - rp[x]);
      if (d <= 4) {
        nearSum += lap;
        ++nearN;
      } else if (d > 6) {
        farSum += lap;
        ++farN;
      }
    }
  }
  if (nearN == 0) return 0.0;
  const double nearMean = nearSum / double(nearN);
  const double farMean = farN ? farSum / double(farN) : 0.0;
  return std::max(0.0, nearMean - farMean) / peak;
}

NoRefScores noReferenceScores(const VideoFrame& f, int plane) {
  NoRefScores s;
  const double b = blockiness(f, plane);
  const double w = blur(f, plane);
  const double r = ringing(f, plane);
  if (std::isnan(b) || std::isnan(w) || std::isnan(r)) return s;
  auto clampPct = [](double v) { return std::min(100.0, std::max(0.0, v)); };
  s.blockiness = b;
  s.edgeWidth = w;
  s.ringing = r;
  s.blockingPct = clampPct((b - 1.0) * 100.0);
  s.blurringPct = w > 0 ? clampPct((w - 2.0) / 8.0 * 100.0) : 0.0;
  s.ringingPct = clampPct(r * 2000.0);
  s.valid = true;
  return s;
}

}  // namespace quality
}  // namespace mats
