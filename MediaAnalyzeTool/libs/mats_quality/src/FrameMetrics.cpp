#include "mats/quality/FrameMetrics.h"

#include <algorithm>
#include <fstream>
#include <sstream>

#include "mats/core/Csv.h"
#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace quality {

namespace {

const struct { MetricSet flag; const char* name; } kMetricNames[] = {
    {MetricSet::Psnr, "psnr"}, {MetricSet::Ssim, "ssim"}, {MetricSet::MsSsim, "msssim"}, {MetricSet::Mse, "mse"},
    {MetricSet::Msad, "msad"}, {MetricSet::Nqi, "nqi"},   {MetricSet::Vqm, "vqm"},       {MetricSet::Vmaf, "vmaf"},
    {MetricSet::Delta, "delta"},
};

double capped(double v) {
  if (std::isinf(v)) return v > 0 ? 100.0 : -100.0;
  return v;
}

Json num(double v) {
  if (std::isnan(v)) return Json();
  if (std::isinf(v)) return Json(v > 0 ? "inf" : "-inf");
  return Json(v);
}

std::string fmtNum(double v) {
  if (std::isnan(v)) return "";
  if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
  return strf("%.6f", v);
}

void statsJson(Json& j, const char* name, const RunningStats& s) {
  if (!s.count()) return;
  Json o = Json::object();
  o["mean"] = s.mean();
  o["min"] = s.min();
  o["max"] = s.max();
  o["stddev"] = s.stddev();
  j[name] = o;
}

}  // namespace

const char* metricName(MetricSet singleFlag) {
  for (const auto& m : kMetricNames)
    if (m.flag == singleFlag) return m.name;
  return "unknown";
}

MetricSet metricSetFromNames(const std::vector<std::string>& names) {
  MetricSet s = MetricSet::None;
  for (const std::string& n : names) {
    std::string l = toLower(trim(n));
    if (l == "all") s = s | MetricSet::All;
    else if (l == "default") s = s | MetricSet::Default;
    else if (l == "ms-ssim" || l == "ms_ssim") s = s | MetricSet::MsSsim;
    else if (l == "uqi") s = s | MetricSet::Nqi;
    else
      for (const auto& m : kMetricNames)
        if (l == m.name) s = s | m.flag;
  }
  return s;
}

Json FrameMetrics::toJson(MetricSet set) const {
  Json j = Json::object();
  j["index"] = static_cast<long long>(index);
  if (timeSec >= 0) j["time"] = timeSec;
  if (has(set, MetricSet::Psnr)) {
    Json arr = Json::array();
    for (int p = 0; p < planes; ++p) arr.push_back(num(psnr[p]));
    j["psnr"] = arr;
    j["psnrAvg"] = num(psnrAvg);
  }
  if (has(set, MetricSet::Ssim)) {
    Json arr = Json::array();
    for (int p = 0; p < planes; ++p) arr.push_back(num(ssim[p]));
    j["ssim"] = arr;
    j["ssimAvg"] = num(ssimAvg);
  }
  if (has(set, MetricSet::MsSsim)) j["msssim"] = num(msSsim);
  if (has(set, MetricSet::Mse)) {
    Json arr = Json::array();
    for (int p = 0; p < planes; ++p) arr.push_back(num(mse[p]));
    j["mse"] = arr;
    j["mseAvg"] = num(mseAvg);
  }
  if (has(set, MetricSet::Msad)) {
    Json arr = Json::array();
    for (int p = 0; p < planes; ++p) arr.push_back(num(msad[p]));
    j["msad"] = arr;
  }
  if (has(set, MetricSet::Nqi)) j["nqi"] = num(nqi);
  if (has(set, MetricSet::Vqm)) j["vqm"] = num(vqm);
  if (has(set, MetricSet::Vmaf)) j["vmaf"] = num(vmaf);
  if (has(set, MetricSet::Delta)) j["delta"] = num(delta);
  j["identical"] = identical;
  return j;
}

Status computeFrameMetrics(const VideoFrame& ref, const VideoFrame& dist, MetricSet set, FrameMetrics* out,
                           const MetricsOptions& opt, const SsimOptions& ssimOpt) {
  if (!out) return Status::Error("computeFrameMetrics: null output");
  Status s = checkComparable(ref, dist);
  if (!s.ok()) return s;
  FrameMetrics m;
  m.index = ref.frameIndex;
  m.timeSec = ref.timeSec;
  m.planes = metricPlaneCount(ref);
  m.bitDepth = ref.bitDepth();
  const bool needMse = has(set, MetricSet::Psnr) || has(set, MetricSet::Mse);
  double weightedMse = 0, totalSamples = 0;
  double weightedSsim = 0;
  const PixelFormatInfo& info = pixelFormatInfo(ref.format);
  for (int p = 0; p < m.planes; ++p) {
    double pw = double(ref.width), ph = double(ref.height);
    if (p > 0 && !info.isRgb) {
      pw = double((ref.width + (1 << info.chromaShiftX) - 1) >> info.chromaShiftX);
      ph = double((ref.height + (1 << info.chromaShiftY) - 1) >> info.chromaShiftY);
    }
    double samples = pw * ph;
    if (needMse) {
      m.mse[p] = mse(ref, dist, p, opt);
      m.psnr[p] = psnrFromMse(m.mse[p], m.bitDepth);
      weightedMse += m.mse[p] * samples;
      totalSamples += samples;
    }
    if (has(set, MetricSet::Msad)) m.msad[p] = msad(ref, dist, p, opt).mean;
    if (has(set, MetricSet::Ssim)) {
      m.ssim[p] = ssim(ref, dist, p, ssimOpt, opt);
      weightedSsim += m.ssim[p] * samples;
      if (!needMse) totalSamples += samples;
    }
  }
  if (totalSamples > 0) {
    if (needMse) {
      m.mseAvg = weightedMse / totalSamples;
      m.psnrAvg = psnrFromMse(m.mseAvg, m.bitDepth);
    }
    if (has(set, MetricSet::Ssim)) m.ssimAvg = weightedSsim / totalSamples;
  }
  if (has(set, MetricSet::MsSsim)) m.msSsim = msSsim(ref, dist, 0, opt);
  if (has(set, MetricSet::Nqi)) m.nqi = nqi(ref, dist, 0, opt);
  if (has(set, MetricSet::Vqm)) m.vqm = vqm(ref, dist, 0, opt);
  if (has(set, MetricSet::Delta)) m.delta = deltaMean(ref, dist, 0, opt);
  if (needMse) {
    m.identical = true;
    for (int p = 0; p < m.planes; ++p)
      if (m.mse[p] != 0.0) m.identical = false;
  } else if (has(set, MetricSet::Msad)) {
    m.identical = true;
    for (int p = 0; p < m.planes; ++p)
      if (m.msad[p] != 0.0) m.identical = false;
  } else {
    m.identical = (mse(ref, dist, 0, opt) == 0.0);
  }
  if (!has(set, MetricSet::Psnr)) for (int p = 0; p < 3; ++p) m.psnr[p] = kNoValue, m.psnrAvg = kNoValue;
  // MSE is a by-product of PSNR: keep it when PSNR was requested so that SequenceMetrics can compute the
  // sequence PSNR (APSNR, PSNR of the mean MSE). Callers decide whether to display it.
  if (!has(set, MetricSet::Mse) && !has(set, MetricSet::Psnr)) for (int p = 0; p < 3; ++p) m.mse[p] = kNoValue, m.mseAvg = kNoValue;
  *out = m;
  return Status::Ok();
}

void SequenceMetrics::add(const FrameMetrics& fm) {
  ++count;
  bitDepth_ = fm.bitDepth;
  if (fm.identical) ++identicalFrames;
  bool anyMse = false;
  for (int p = 0; p < 3; ++p) {
    if (hasValue(fm.psnr[p])) psnr[p].add(capped(fm.psnr[p]));
    if (hasValue(fm.ssim[p])) ssim[p].add(fm.ssim[p]);
    if (hasValue(fm.mse[p])) {
      mse[p].add(fm.mse[p]);
      mseSum_[p] += fm.mse[p];
      anyMse = true;
    }
    if (hasValue(fm.msad[p])) msad[p].add(fm.msad[p]);
  }
  if (hasValue(fm.psnrAvg)) psnrAvg.add(capped(fm.psnrAvg));
  if (hasValue(fm.ssimAvg)) ssimAvg.add(fm.ssimAvg);
  if (hasValue(fm.mseAvg)) {
    mseAvg.add(fm.mseAvg);
    mseAvgSum_ += fm.mseAvg;
  }
  if (anyMse) ++mseCount_;
  if (hasValue(fm.msSsim)) msSsim.add(fm.msSsim);
  if (hasValue(fm.nqi)) nqi.add(fm.nqi);
  if (hasValue(fm.vqm)) vqm.add(fm.vqm);
  if (hasValue(fm.delta)) delta.add(fm.delta);
  if (hasValue(fm.vmaf)) {
    vmaf.add(fm.vmaf);
    vmafInvSum_ += 1.0 / (fm.vmaf + 1.0);
    ++vmafCount_;
  }
  // worst frames by psnrAvg (fallback ssimAvg, then vmaf)
  if (worstN > 0) {
    auto key = [](const FrameMetrics& f) {
      if (hasValue(f.psnrAvg)) return capped(f.psnrAvg);
      if (hasValue(f.ssimAvg)) return f.ssimAvg * 100.0;
      if (hasValue(f.vmaf)) return f.vmaf;
      return 1e9;
    };
    double k = key(fm);
    if (k < 1e9) {
      auto pos = std::lower_bound(worstFrames.begin(), worstFrames.end(), k, [&](const FrameMetrics& a, double v) { return key(a) < v; });
      if (pos != worstFrames.end() || worstFrames.size() < size_t(worstN)) {
        worstFrames.insert(pos, fm);
        if (worstFrames.size() > size_t(worstN)) worstFrames.pop_back();
      }
    }
  }
  finish();
}

void SequenceMetrics::finish() {
  if (mseCount_ > 0) {
    for (int p = 0; p < 3; ++p) sequencePsnr[p] = mse[p].count() ? psnrFromMse(mseSum_[p] / double(mse[p].count()), bitDepth_) : kNoValue;
    sequencePsnrAvg = mseAvg.count() ? psnrFromMse(mseAvgSum_ / double(mseAvg.count()), bitDepth_) : kNoValue;
  }
  if (vmafCount_ > 0) {
    vmafPooledMean = vmaf.mean();
    vmafHarmonicMean = double(vmafCount_) / vmafInvSum_ - 1.0;
  }
}

Json SequenceMetrics::toJson(MetricSet set) const {
  Json j = Json::object();
  j["frames"] = static_cast<long long>(count);
  j["identicalFrames"] = static_cast<long long>(identicalFrames);
  static const char* kPlane[3] = {"y", "u", "v"};
  if (has(set, MetricSet::Psnr)) {
    Json p = Json::object();
    for (int i = 0; i < 3; ++i) statsJson(p, kPlane[i], psnr[i]);
    statsJson(p, "avg", psnrAvg);
    Json seq = Json::object();
    for (int i = 0; i < 3; ++i) if (hasValue(sequencePsnr[i])) seq[kPlane[i]] = num(sequencePsnr[i]);
    if (hasValue(sequencePsnrAvg)) seq["avg"] = num(sequencePsnrAvg);
    p["sequence"] = seq;
    j["psnr"] = p;
  }
  if (has(set, MetricSet::Ssim)) {
    Json p = Json::object();
    for (int i = 0; i < 3; ++i) statsJson(p, kPlane[i], ssim[i]);
    statsJson(p, "avg", ssimAvg);
    j["ssim"] = p;
  }
  if (has(set, MetricSet::MsSsim)) statsJson(j, "msssim", msSsim);
  if (has(set, MetricSet::Mse)) {
    Json p = Json::object();
    for (int i = 0; i < 3; ++i) statsJson(p, kPlane[i], mse[i]);
    statsJson(p, "avg", mseAvg);
    j["mse"] = p;
  }
  if (has(set, MetricSet::Msad)) {
    Json p = Json::object();
    for (int i = 0; i < 3; ++i) statsJson(p, kPlane[i], msad[i]);
    j["msad"] = p;
  }
  if (has(set, MetricSet::Nqi)) statsJson(j, "nqi", nqi);
  if (has(set, MetricSet::Vqm)) statsJson(j, "vqm", vqm);
  if (has(set, MetricSet::Vmaf) && vmaf.count()) {
    statsJson(j, "vmaf", vmaf);
    j["vmaf"]["pooledMean"] = num(vmafPooledMean);
    j["vmaf"]["harmonicMean"] = num(vmafHarmonicMean);
  }
  if (has(set, MetricSet::Delta)) statsJson(j, "delta", delta);
  Json worst = Json::array();
  for (const FrameMetrics& f : worstFrames) worst.push_back(f.toJson(set));
  j["worstFrames"] = worst;
  return j;
}

namespace {
std::vector<std::string> csvHeader(MetricSet set, int planes) {
  std::vector<std::string> h = {"index", "time"};
  static const char* kP[3] = {"y", "u", "v"};
  auto perPlane = [&](const char* base) {
    for (int p = 0; p < planes; ++p) h.push_back(std::string(base) + "_" + kP[p]);
  };
  if (has(set, MetricSet::Psnr)) { perPlane("psnr"); h.push_back("psnr_avg"); }
  if (has(set, MetricSet::Ssim)) { perPlane("ssim"); h.push_back("ssim_avg"); }
  if (has(set, MetricSet::MsSsim)) h.push_back("msssim");
  if (has(set, MetricSet::Mse)) { perPlane("mse"); h.push_back("mse_avg"); }
  if (has(set, MetricSet::Msad)) perPlane("msad");
  if (has(set, MetricSet::Nqi)) h.push_back("nqi");
  if (has(set, MetricSet::Vqm)) h.push_back("vqm");
  if (has(set, MetricSet::Vmaf)) h.push_back("vmaf");
  if (has(set, MetricSet::Delta)) h.push_back("delta");
  h.push_back("identical");
  return h;
}

std::vector<std::string> csvRow(const FrameMetrics& f, MetricSet set, int planes) {
  std::vector<std::string> r = {std::to_string(f.index), f.timeSec >= 0 ? strf("%.6f", f.timeSec) : std::string()};
  if (has(set, MetricSet::Psnr)) { for (int p = 0; p < planes; ++p) r.push_back(fmtNum(f.psnr[p])); r.push_back(fmtNum(f.psnrAvg)); }
  if (has(set, MetricSet::Ssim)) { for (int p = 0; p < planes; ++p) r.push_back(fmtNum(f.ssim[p])); r.push_back(fmtNum(f.ssimAvg)); }
  if (has(set, MetricSet::MsSsim)) r.push_back(fmtNum(f.msSsim));
  if (has(set, MetricSet::Mse)) { for (int p = 0; p < planes; ++p) r.push_back(fmtNum(f.mse[p])); r.push_back(fmtNum(f.mseAvg)); }
  if (has(set, MetricSet::Msad)) for (int p = 0; p < planes; ++p) r.push_back(fmtNum(f.msad[p]));
  if (has(set, MetricSet::Nqi)) r.push_back(fmtNum(f.nqi));
  if (has(set, MetricSet::Vqm)) r.push_back(fmtNum(f.vqm));
  if (has(set, MetricSet::Vmaf)) r.push_back(fmtNum(f.vmaf));
  if (has(set, MetricSet::Delta)) r.push_back(fmtNum(f.delta));
  r.push_back(f.identical ? "1" : "0");
  return r;
}
}  // namespace

std::string toCsvString(const std::vector<FrameMetrics>& frames, MetricSet set) {
  std::ostringstream os;
  CsvWriter w(os);
  int planes = frames.empty() ? 3 : frames.front().planes;
  w.row(csvHeader(set, planes));
  for (const FrameMetrics& f : frames) w.row(csvRow(f, set, planes));
  return os.str();
}

Status exportCsv(const std::vector<FrameMetrics>& frames, const std::string& path, MetricSet set) {
  return writeTextFile(path, toCsvString(frames, set));
}

Json toJson(const std::vector<FrameMetrics>& frames, MetricSet set) {
  Json arr = Json::array();
  for (const FrameMetrics& f : frames) arr.push_back(f.toJson(set));
  return arr;
}

}  // namespace quality
}  // namespace mats
