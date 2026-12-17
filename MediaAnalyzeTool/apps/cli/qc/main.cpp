// mats-qc: automated file-based QC. Decodes each input (mats_media / FFmpeg; WAV files natively without FFmpeg),
// runs black / freeze / silence / loudness (EBU R128, BS.1770-4) / audio + video error detectors through
// mats::qc::QcEngine, checks the result against an optional JSON delivery profile and writes JSON / HTML / CSV
// reports.
//
// Exit codes: 0 = every file passed (warnings and info items allowed, unless --fail-on-warning),
//             2 = at least one file failed a check (or had warnings with --fail-on-warning),
//             1 = usage / I/O / decoding error (no verdict for at least one file).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "common/CliArgs.h"
#include "common/CliCommon.h"
#include "mats/core/FileUtil.h"
#include "mats/core/FrameSource.h"
#include "mats/core/Json.h"
#include "mats/core/StringUtil.h"
#include "mats/qc/QcEngine.h"
#include "mats/qc/QcProfile.h"
#include "mats/qc/QcReport.h"
#include "mats/qc/Segment.h"
#include "mats/qc/WavFile.h"

#ifdef MATS_CLI_HAVE_MEDIA
#include "mats/media/FfmpegLog.h"
#include "mats/media/MediaReader.h"
#endif

namespace {

using mats::Json;
using mats::Status;
using mats::strf;
using mats::qc::QcSeverity;

const char* const kProg = "mats-qc";
constexpr int kExitFail = 2;

namespace fs = std::filesystem;

// ------------------------------------------------------------------------------------------ profiles
int listProfiles(const std::string& dir) {
  std::error_code ec;
  if (!fs::is_directory(fs::u8path(dir), ec)) return mats::cli::fail(kProg, "not a directory: " + dir);
  std::vector<fs::path> files;
  for (const auto& e : fs::directory_iterator(fs::u8path(dir), ec)) {
    if (e.is_regular_file(ec) && mats::toLower(e.path().extension().u8string()) == ".json") files.push_back(e.path());
  }
  std::sort(files.begin(), files.end());
  if (files.empty()) {
    std::printf("no profiles (*.json) in %s\n", dir.c_str());
    return mats::cli::kExitOk;
  }
  int bad = 0;
  for (const auto& f : files) {
    mats::qc::QcProfile p;
    Status s = p.load(f.u8string());
    std::printf("%s\n", f.filename().u8string().c_str());
    if (!s.ok()) {
      std::printf("    INVALID: %s\n", s.message().c_str());
      ++bad;
      continue;
    }
    std::printf("    name       : %s%s\n", p.name.c_str(), p.version.empty() ? "" : (" (v" + p.version + ")").c_str());
    if (!p.description.empty()) {
      std::string d = p.description;
      if (d.size() > 160) d = d.substr(0, 157) + "...";
      std::printf("    description: %s\n", d.c_str());
    }
    std::vector<std::string> parts;
    if (!p.container.allowed.empty()) parts.push_back("container " + mats::join(p.container.allowed, "/"));
    if (!p.video.codecs.empty()) parts.push_back("video " + mats::join(p.video.codecs, "/"));
    if (!p.audio.codecs.empty()) parts.push_back("audio " + mats::join(p.audio.codecs, "/"));
    if (p.audio.loudness.targetLufs) parts.push_back(strf("loudness %.1f LUFS", *p.audio.loudness.targetLufs));
    if (!parts.empty()) std::printf("    checks     : %s\n", mats::join(parts, ", ").c_str());
  }
  return bad ? mats::cli::kExitError : mats::cli::kExitOk;
}

// ------------------------------------------------------------------------------------------ report paths
// Single input: the path is used as given. Several inputs: "{name}" is replaced by the input base name, or the
// path is treated as a directory (existing, or ending with a separator) receiving <name>.qc.<ext>.
bool resolveReportPath(const std::string& spec, const std::string& input, const char* ext, bool multi, std::string* out,
                       std::string* err) {
  const std::string base = fs::u8path(input).stem().u8string();
  if (spec.find("{name}") != std::string::npos) {
    *out = mats::replaceAll(spec, "{name}", base);
    return true;
  }
  std::error_code ec;
  const bool isDir = fs::is_directory(fs::u8path(spec), ec) || mats::endsWith(spec, "/") || mats::endsWith(spec, "\\");
  if (isDir) {
    mats::makeDirectories(spec);
    *out = mats::joinPath(spec, base + ".qc." + ext);
    return true;
  }
  if (multi) {
    *err = "with several inputs the report path must be a directory or contain {name}: " + spec;
    return false;
  }
  *out = spec;
  return true;
}

// ------------------------------------------------------------------------------------------ analysis
struct FileResult {
  bool ok = false;           // analysis produced a verdict
  QcSeverity overall = QcSeverity::Pass;
};

#ifdef MATS_CLI_HAVE_MEDIA
Status runMedia(const std::string& path, mats::qc::QcEngine& engine, const mats::qc::QcOptions& qopt, mats::cli::ProgressBar& bar) {
  mats::media::ReaderOptions ro;
  ro.decodeVideo = qopt.enableVideo;
  ro.decodeAudio = qopt.enableAudio;
  mats::media::MediaReader reader;
  Status s = reader.open(path, ro);
  if (!s.ok()) return s;
  return engine.run(reader, [&](double frac, double pos) {
    bar.update(frac >= 0 ? frac : 0.0, mats::formatHms(pos, false));
  });
}
#endif

// Native WAV path (used when built without FFmpeg).
Status runWav(const std::string& path, mats::qc::QcEngine& engine, mats::cli::ProgressBar& bar) {
  mats::qc::WavReader wav;
  Status s = wav.open(path);
  if (!s.ok()) return s;
  const mats::qc::WavInfo& info = wav.info();
  mats::MediaDescriptor d;
  d.path = path;
  d.container = "wav";
  d.containerLong = "WAV / WAVE (Waveform Audio)";
  d.durationSec = info.durationSec();
  d.sizeBytes = int64_t(mats::fileSize(path));
  mats::StreamDescriptor a;
  a.index = 0;
  a.kind = mats::StreamDescriptor::Kind::Audio;
  a.codec = info.isFloat ? (info.bitsPerSample == 64 ? "pcm_f64le" : "pcm_f32le") : strf("pcm_s%dle", info.bitsPerSample);
  if (info.bitsPerSample == 8) a.codec = "pcm_u8";
  a.sampleRate = info.sampleRate;
  a.channels = info.channels;
  a.audioBitDepth = info.bitsPerSample;
  a.durationSec = info.durationSec();
  a.bitrate = int64_t(info.sampleRate) * info.channels * info.bitsPerSample;
  d.streams.push_back(a);
  d.bitrate = a.bitrate;
  engine.setDescriptor(d);
  mats::AudioFrame f;
  const int block = std::max(1, info.sampleRate / 10);
  while (wav.read(block, &f)) {
    f.streamIndex = 0;
    engine.pushAudio(f);
    if (info.frameCount > 0) bar.update(double(wav.position()) / double(info.frameCount), mats::formatHms(f.timeSec, false));
  }
  engine.finish();
  return Status::Ok();
}

const char* severityLabel(QcSeverity s) {
  switch (s) {
    case QcSeverity::Pass: return "PASS";
    case QcSeverity::Info: return "INFO";
    case QcSeverity::Warning: return "WARN";
    case QcSeverity::Fail: return "FAIL";
  }
  return "?";
}

void printSegments(const char* label, const std::vector<mats::qc::Segment>& segs, size_t maxShown) {
  if (segs.empty()) return;
  double total = 0;
  for (const auto& s : segs) total += s.durationSec();
  std::printf("  %-10s %zu segment(s), %.3f s total\n", label, segs.size(), total);
  for (size_t i = 0; i < segs.size() && i < maxShown; ++i) {
    std::printf("    %s - %s  (%.3f s)%s\n", mats::formatHms(segs[i].startSec).c_str(), mats::formatHms(segs[i].endSec).c_str(),
                segs[i].durationSec(), segs[i].open ? " open" : "");
  }
  if (segs.size() > maxShown) std::printf("    ... %zu more\n", segs.size() - maxShown);
}

void printReport(const mats::qc::QcEngine& engine, const mats::qc::QcReport& r, bool allItems, const std::string& path) {
  std::printf("File     : %s\n", path.c_str());
  std::printf("Profile  : %s%s\n", r.profileName.empty() ? "(none)" : r.profileName.c_str(),
              r.profileVersion.empty() ? "" : (" v" + r.profileVersion).c_str());
  std::printf("Duration : %s (analysis took %.2f s)%s\n", mats::formatHms(r.durationSec).c_str(), r.analysisSec,
              r.cancelled ? " - CANCELLED" : "");
  std::printf("Overall  : %s  (pass %zu, info %zu, warning %zu, fail %zu)\n", severityLabel(r.overall), r.count(QcSeverity::Pass),
              r.count(QcSeverity::Info), r.count(QcSeverity::Warning), r.count(QcSeverity::Fail));

  bool header = false;
  for (const auto& it : r.items) {
    if (!allItems && (it.severity == QcSeverity::Pass || it.severity == QcSeverity::Info)) continue;
    if (!header) {
      std::printf("\n  %-5s %-26s %-22s %-22s %s\n", "SEV", "CHECK", "MEASURED", "EXPECTED", "MESSAGE");
      header = true;
    }
    std::string measured = it.measured, expected = it.expected;
    if (measured.size() > 22) measured = measured.substr(0, 19) + "...";
    if (expected.size() > 22) expected = expected.substr(0, 19) + "...";
    std::printf("  %-5s %-26s %-22s %-22s %s\n", severityLabel(it.severity), it.id.c_str(), measured.c_str(), expected.c_str(),
                it.message.c_str());
  }

  // detector findings
  std::printf("\nDetections:\n");
  const size_t kMaxShown = 10;
  bool any = false;
  auto segs = [&](const char* label, const std::vector<mats::qc::Segment>& v) {
    if (!v.empty()) any = true;
    printSegments(label, v, kMaxShown);
  };
  segs("black", engine.blackDetector().segments());
  segs("freeze", engine.freezeDetector().segments());
  segs("levels", engine.videoErrors().illegalLevelSegments());
  segs("letterbox", engine.videoErrors().letterboxSegments());
  segs("pillarbox", engine.videoErrors().pillarboxSegments());
  segs("combing", engine.videoErrors().combingSegments());
  if (const mats::qc::SilenceDetector* sd = engine.silenceDetector()) segs("silence", sd->segments());
  if (const mats::qc::AudioErrorDetector* ae = engine.audioErrors()) {
    segs("clipping", ae->clippingSegments());
    segs("dropout", ae->dropouts());
    segs("dc-offset", ae->dcOffsetSegments());
    segs("phase", ae->phaseInvertedSegments());
  }
  if (!any) std::printf("  none\n");
  if (const mats::qc::LoudnessMeter* lm = engine.loudness()) {
    std::printf("\nLoudness : integrated %s LUFS, LRA %s LU, true peak %s dBTP, max momentary %s LUFS\n",
                mats::cli::fmtNumber(lm->integrated(), 1).c_str(), mats::cli::fmtNumber(lm->loudnessRange(), 1).c_str(),
                mats::cli::fmtNumber(lm->truePeak(), 1).c_str(),
                mats::cli::fmtNumber(r.measurements["loudness"].get("maxMomentaryLufs", std::nan("")), 1).c_str());
  }
  std::printf("\n");
}

}  // namespace

int main(int argc, char** argv) {
  mats::cli::Args args(kProg,
                       "automated file QC (black/freeze/silence/loudness/levels + delivery profile checks).\n"
                       "Exit codes: 0 = pass (warnings allowed), 2 = fail, 1 = error");
  args.positional("input", "media file(s) to check", false);
  args.option("profile", 'P', "json", "QC delivery profile (see profiles/*.json, docs/QC_PROFILE_SCHEMA.md)");
  args.option("report-json", 0, "path", "write the JSON report (several inputs: directory or path with {name})");
  args.option("report-html", 0, "path", "write the HTML report (several inputs: directory or path with {name})");
  args.option("report-csv", 0, "path", "write the CSV report (several inputs: directory or path with {name})");
  args.option("list-profiles", 0, "dir", "list the profiles in a directory and exit");
  args.flag("json", 'j', "print the JSON report(s) on stdout instead of the text summary");
  args.option("max-duration", 0, "sec", "analyse only the first N seconds (0 = whole file)", "0");
  args.flag("all-audio", 0, "analyse every audio stream (default: first audio stream)");
  args.flag("no-video", 0, "skip video analysis");
  args.flag("no-audio", 0, "skip audio analysis");
  args.flag("all-items", 'a', "list passed/info items as well");
  args.flag("fail-on-warning", 0, "exit with 2 when warnings are present");
  args.flag("verbose", 'v', "verbose diagnostics");
  args.flag("quiet", 'q', "no progress bar, only errors on stderr");
  if (!args.parse(argc, argv)) {
    for (int i = 1; i < argc; ++i)
      if (std::string(argv[i]) == "-h" || std::string(argv[i]) == "--help") return mats::cli::kExitOk;
    return mats::cli::kExitError;
  }
  const bool quiet = args.getFlag("quiet");
  const bool verbose = args.getFlag("verbose");
  mats::cli::setupLogging(verbose, quiet);
#ifdef MATS_CLI_HAVE_MEDIA
  mats::media::installFfmpegLogRouting(verbose ? mats::LogLevel::Warning : mats::LogLevel::Error);
#endif

  if (args.has("list-profiles")) return listProfiles(args.get("list-profiles"));
  const std::vector<std::string>& inputs = args.positionals();
  if (inputs.empty()) {
    args.usage();
    return mats::cli::fail(kProg, "no input file");
  }

  // profile
  mats::qc::QcProfile profile;
  if (args.has("profile")) {
    Status s = profile.load(args.get("profile"));
    if (!s.ok()) return mats::cli::fail(kProg, "profile " + args.get("profile") + ": " + s.message());
  } else {
    profile.name = "";
    profile.video.required = false;
    profile.audio.required = false;
  }

  mats::qc::QcOptions qopt;
  qopt.allAudioStreams = args.getFlag("all-audio");
  qopt.enableVideo = !args.getFlag("no-video");
  qopt.enableAudio = !args.getFlag("no-audio");
  qopt.maxAnalyzeSec = args.getDouble("max-duration", 0.0);
  if (qopt.maxAnalyzeSec < 0) return mats::cli::fail(kProg, "invalid --max-duration value");
  if (!qopt.enableVideo && !qopt.enableAudio) return mats::cli::fail(kProg, "--no-video and --no-audio leave nothing to analyse");

  const bool multi = inputs.size() > 1;
  bool anyError = false, anyFail = false, anyWarn = false;
  Json jsonOut = Json::array();
  for (const std::string& path : inputs) {
    if (!mats::isUrl(path) && !mats::fileExists(path)) {
      mats::cli::fail(kProg, "input not found: " + path);
      anyError = true;
      continue;
    }
    mats::qc::QcEngine engine(profile, qopt);
    mats::cli::ProgressBar bar(!quiet);
    if (!quiet && multi) std::fprintf(stderr, "%s\n", path.c_str());
    Status s;
    const bool isWav = mats::fileExtension(path) == "wav";
    bool handled = false;
    if (isWav) {
      // PCM WAV is read natively (no FFmpeg needed); other WAVE codecs fall back to FFmpeg when available.
      mats::qc::WavReader probe;
      if (!qopt.enableAudio) {
        s = Status::Error("--no-audio given for an audio-only file");
        handled = true;
      } else if (probe.open(path).ok()) {
        probe.close();
        s = runWav(path, engine, bar);
        handled = true;
      }
    }
    if (!handled) {
#ifdef MATS_CLI_HAVE_MEDIA
      s = runMedia(path, engine, qopt, bar);
#else
      s = Status::Error(isWav ? "unsupported WAV format (only PCM is supported without FFmpeg)"
                              : "only WAV files can be analysed without FFmpeg (built without mats_media)");
#endif
    }
    bar.finish();
    if (!engine.finished()) {
      mats::cli::fail(kProg, path + ": " + s.message());
      anyError = true;
      continue;
    }
    if (!s.ok()) mats::cli::warn(kProg, path + ": " + s.message() + " (reported in the QC result)");
    const mats::qc::QcReport& report = engine.report();

    // reports
    struct Out {
      const char* option;
      const char* ext;
    };
    for (const Out& o : {Out{"report-json", "json"}, Out{"report-html", "html"}, Out{"report-csv", "csv"}}) {
      if (!args.has(o.option)) continue;
      std::string target, err;
      if (!resolveReportPath(args.get(o.option), path, o.ext, multi, &target, &err)) {
        mats::cli::fail(kProg, err);
        anyError = true;
        continue;
      }
      Status ws = std::string(o.ext) == "json" ? report.writeJson(target) : (std::string(o.ext) == "html" ? report.writeHtml(target) : report.writeCsv(target));
      if (!ws.ok()) {
        mats::cli::fail(kProg, "cannot write " + target + ": " + ws.message());
        anyError = true;
      } else if (verbose) {
        std::fprintf(stderr, "%s: wrote %s\n", kProg, target.c_str());
      }
    }

    if (args.getFlag("json")) jsonOut.push_back(report.toJson());
    else printReport(engine, report, args.getFlag("all-items"), path);

    if (report.overall == QcSeverity::Fail) anyFail = true;
    if (report.overall == QcSeverity::Warning) anyWarn = true;
  }
  if (args.getFlag("json")) std::printf("%s\n", (multi ? jsonOut : (jsonOut.empty() ? Json() : jsonOut[size_t(0)])).dump(2).c_str());

  if (anyError) return mats::cli::kExitError;
  if (anyFail || (anyWarn && args.getFlag("fail-on-warning"))) return kExitFail;
  return mats::cli::kExitOk;
}
