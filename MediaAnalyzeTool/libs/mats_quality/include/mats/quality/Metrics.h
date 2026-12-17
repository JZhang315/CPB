#pragma once
#include <cstdint>
#include <limits>

#include "mats/core/Frame.h"
#include "mats/core/Status.h"

namespace mats {
namespace quality {

// Threading for the per-plane kernels. threads = 0: auto (hardware_concurrency, capped), 1: single threaded.
// Frames smaller than ~128 rows always run single threaded.
struct MetricsOptions {
  int threads = 0;
};

struct SsimOptions {
  enum class Window {
    Gaussian11,  // 11x11 Gaussian window, sigma 1.5 (Wang et al. 2004 reference implementation)
    Box8,        // 8x8 box window on a 4 pixel grid (x264 / FFmpeg "ssim" filter style, faster)
  };
  Window window = Window::Gaussian11;
  double k1 = 0.01;
  double k2 = 0.03;
  // Low-pass + subsample factor applied before SSIM as in Wang's implementation:
  // 0 = automatic max(1, round(min(w,h)/256)), 1 = none, n = fixed factor.
  int downsample = 0;
};

struct MsadResult {
  double mean = 0.0;    // mean absolute difference
  int maxAbs = 0;       // largest absolute difference
  int64_t samples = 0;
};

// Returns an error when the frames cannot be compared (different size/format/invalid).
Status checkComparable(const VideoFrame& a, const VideoFrame& b);
// Number of logical planes a metric can be computed on (1 for gray, 3 for YUV / RGB).
int metricPlaneCount(const VideoFrame& f);
// Peak sample value for the frame bit depth (255, 1023, ...).
double peakValue(const VideoFrame& f);
// PSNR from an MSE value and bit depth; +inf for mse == 0.
double psnrFromMse(double mse, int bitDepth);

// --- full reference metrics on one plane (0 = Y, 1 = U, 2 = V). All return NaN on incompatible frames.
double mse(const VideoFrame& a, const VideoFrame& b, int plane, const MetricsOptions& opt = MetricsOptions());
// PSNR in dB with peak 2^bitDepth-1. Identical planes give +inf.
double psnr(const VideoFrame& a, const VideoFrame& b, int plane, const MetricsOptions& opt = MetricsOptions());
// PSNR capped at `cap` dB (default 100) for identical planes / plotting.
double psnrCapped(const VideoFrame& a, const VideoFrame& b, int plane, double cap = 100.0, const MetricsOptions& opt = MetricsOptions());
MsadResult msad(const VideoFrame& a, const VideoFrame& b, int plane, const MetricsOptions& opt = MetricsOptions());
// Mean signed difference a - b.
double deltaMean(const VideoFrame& a, const VideoFrame& b, int plane, const MetricsOptions& opt = MetricsOptions());

// SSIM (Wang, Bovik, Sheikh, Simoncelli 2004). Default: Gaussian 11x11 sigma 1.5 window, 'valid' region,
// K1 = 0.01, K2 = 0.03, L = 2^bitDepth-1, automatic low-pass downsampling max(1, round(min(w,h)/256)).
// Note: FFmpeg's ssim filter uses 8x8 box windows on a 4 pixel grid without downsampling (x264 style) and a
// slightly different C1 scaling, so values differ by a few 1e-3 from this implementation (use Window::Box8 to
// get closer).
double ssim(const VideoFrame& a, const VideoFrame& b, int plane, const SsimOptions& sopt = SsimOptions(), const MetricsOptions& opt = MetricsOptions());

// Multi-scale SSIM (Wang, Simoncelli, Bovik 2003): 5 scales, weights 0.0448 0.2856 0.3001 0.2363 0.1333,
// 2x2 low-pass + factor 2 downsampling between scales, Gaussian 11x11 window, contrast*structure at every
// scale and luminance at the coarsest. Frames smaller than 176x176 use fewer scales (weights renormalised).
double msSsim(const VideoFrame& a, const VideoFrame& b, int plane, const MetricsOptions& opt = MetricsOptions());

// Universal Quality Index / NQI (Wang & Bovik 2002), 8x8 sliding window (step 1, 'valid'):
// Q = 4*sigma_xy*mean_x*mean_y / ((sigma_x^2 + sigma_y^2) * (mean_x^2 + mean_y^2)), averaged over windows.
// Zero denominators are handled like the reference MATLAB implementation (img_qi.m): windows where
// (sigma_x^2+sigma_y^2) == 0 but (mean_x^2+mean_y^2) != 0 use 2*mean_x*mean_y/(mean_x^2+mean_y^2),
// windows where both are zero count as 1.
double nqi(const VideoFrame& a, const VideoFrame& b, int plane, const MetricsOptions& opt = MetricsOptions());

// DCT based video quality metric after F. Xiao, "DCT-based Video Quality Evaluation" (2000) as popularised by
// the MSU Video Quality Measurement Tool. 0 = identical, larger = worse (typical compressed video: 0.5 .. 5).
// Exact formula implemented (per plane; samples of >8-bit frames are scaled to the 8-bit range first):
//   1. Both planes are split into 8x8 blocks (partial border blocks are skipped) and transformed with the
//      orthonormal 2-D DCT-II, so DC = 8 * block mean (1024 for a mid-gray 8-bit block).
//   2. Local contrast: LC(u,v) = DCT(u,v) / (max(DC,8)/1024)^0.65 for all (u,v) including DC, where DC is the
//      block's own DC coefficient (Weber-law style normalisation by local mean luminance).
//   3. JND weighting: JND(u,v) = LC(u,v) * SCSF(u,v) with the 8x8 spatial contrast sensitivity matrix of the
//      paper (SCSF(0,0) = 0.7112 ... SCSF(7,7) = 0.0363).
//   4. Distortion D(u,v) = |JND_ref(u,v) - JND_dist(u,v)| for every coefficient of every block.
//   5. VQM = mean(D) + 0.005 * max(D) over all coefficients and blocks of the plane.
double vqm(const VideoFrame& a, const VideoFrame& b, int plane, const MetricsOptions& opt = MetricsOptions());

// --- no reference helpers (luma plane by default)
// Blockiness: ratio of the mean absolute gradient across 8x8 block boundaries to the mean absolute gradient
// inside blocks (horizontal + vertical). 1.0 = no visible block structure, > 1.2 clearly blocky.
double blockiness(const VideoFrame& f, int plane = 0, int blockSize = 8);
// Blur: Marziliano et al. (2002) average edge width in pixels along vertical edges (larger = blurrier).
// Returns 0 when no edges are found.
double blur(const VideoFrame& f, int plane = 0);
// Sharpness: variance of the 3x3 Laplacian (larger = sharper / noisier).
double laplacianVariance(const VideoFrame& f, int plane = 0);
// Noise standard deviation estimate (Immerkaer 1996 fast noise variance estimation) in sample units.
double noiseEstimate(const VideoFrame& f, int plane = 0);
// Ringing: mean absolute 3x3 Laplacian in a thin band (1..4 px) around strong edges, minus the same measure in
// smooth areas far (> 6 px) from edges, normalised to the sample range (0 = no ringing, larger = more
// oscillation next to edges, typical of coarse DCT quantisation). Pixels still on the edge's own transition ramp
// are excluded. Returns 0 when the picture has no strong edges.
// Content-dependent: genuine fine detail right next to edges (fractals, foliage, pixel art) also reads as ringing,
// so compare values over time for the same content rather than against an absolute threshold.
double ringing(const VideoFrame& f, int plane = 0);

// Heuristic 0..100 % scores for monitoring dashboards (higher = worse), derived from the raw measures above:
//   blockingPct = clamp((blockiness - 1.0) * 100, 0, 100)    (ratio 1.0 -> 0 %, 2.0 -> 100 %)
//   blurringPct = clamp((edgeWidth - 2.0) / 8.0 * 100, 0, 100) (2 px edges -> 0 %, 10 px -> 100 %)
//   ringingPct  = clamp(ringing * 2000, 0, 100)                 (0.05 of full range -> 100 %)
// These are relative indicators for trend monitoring and alarms, not calibrated MOS predictions.
struct NoRefScores {
  double blockiness = 0, edgeWidth = 0, ringing = 0;          // raw
  double blockingPct = 0, blurringPct = 0, ringingPct = 0;    // 0..100
  bool valid = false;
};
NoRefScores noReferenceScores(const VideoFrame& f, int plane = 0);

}  // namespace quality
}  // namespace mats
