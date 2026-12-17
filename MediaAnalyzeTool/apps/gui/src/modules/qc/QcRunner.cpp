#include "modules/qc/QcRunner.h"

#include <QFileInfo>

#if defined(MATS_GUI_HAVE_QC) && defined(MATS_GUI_HAVE_MEDIA)
#define MATS_GUI_QC_ENGINE 1
#include "mats/core/StringUtil.h"
#include "mats/media/MediaReader.h"
#include "mats/qc/QcEngine.h"
#include "mats/qc/QcProfile.h"
#include "mats/qc/QcReport.h"
#endif

namespace mats::gui::qc {

bool qcEngineAvailable() {
#if defined(MATS_GUI_QC_ENGINE)
  return true;
#else
  return false;
#endif
}

#if defined(MATS_GUI_QC_ENGINE)

namespace {

QcModule::CheckStatus statusOf(mats::qc::QcSeverity s) {
  switch (s) {
    case mats::qc::QcSeverity::Pass: return QcModule::CheckStatus::Pass;
    case mats::qc::QcSeverity::Info: return QcModule::CheckStatus::Info;
    case mats::qc::QcSeverity::Warning: return QcModule::CheckStatus::Warn;
    case mats::qc::QcSeverity::Fail: return QcModule::CheckStatus::Fail;
  }
  return QcModule::CheckStatus::Info;
}

QString q(const std::string& s) { return QString::fromStdString(s); }

void addSegments(QVector<QcModule::CheckResult>* out, const QString& name, const std::vector<mats::qc::Segment>& segs) {
  for (const mats::qc::Segment& s : segs) {
    QcModule::CheckResult r;
    r.section = QStringLiteral("Detections");
    r.check = name;
    r.status = QcModule::CheckStatus::Info;
    r.measured = QStringLiteral("%1 s").arg(s.durationSec(), 0, 'f', 3);
    r.message = QStringLiteral("%1 - %2%3").arg(q(mats::formatHms(s.startSec)), q(mats::formatHms(s.endSec)), s.open ? QStringLiteral(" (open)") : QString());
    r.timeSec = s.startSec;
    out->append(r);
  }
}

}  // namespace

QcRunResult runQcJob(const QString& file, const QString& profilePath, std::atomic<bool>* cancel, const std::function<void(int)>& progress) {
  QcRunResult res;
  try {
    // profile (none = measurements only, like mats-qc without --profile)
    mats::qc::QcProfile profile;
    if (!profilePath.isEmpty()) {
      const Status s = profile.load(profilePath.toStdString());
      if (!s.ok()) {
        res.error = QStringLiteral("profile %1: %2").arg(profilePath, q(s.message()));
        return res;
      }
    } else {
      profile.name = "";
      profile.video.required = false;
      profile.audio.required = false;
    }
    mats::qc::QcOptions qopt;  // mats-qc defaults
    mats::qc::QcEngine engine(profile, qopt);
    mats::media::ReaderOptions ro;
    ro.decodeVideo = qopt.enableVideo;
    ro.decodeAudio = qopt.enableAudio;
    mats::media::MediaReader reader;
    Status s = reader.open(file.toStdString(), ro);
    if (!s.ok()) {
      res.error = q(s.message());
      return res;
    }
    int last = -1;
    s = engine.run(reader, [&](double frac, double) {
      const int pct = frac >= 0 ? int(frac * 100.0) : -1;
      if (pct >= 0 && pct != last) {
        last = pct;
        progress(pct);
      }
    }, cancel);
    if (!engine.finished()) {
      res.cancelled = cancel && cancel->load();
      res.error = q(s.message());
      return res;
    }
    const mats::qc::QcReport& r = engine.report();
    res.ok = true;
    res.cancelled = r.cancelled;
    if (!s.ok()) res.error = q(s.message());
    res.overall = QString::fromLatin1(mats::qc::qcSeverityName(r.overall));
    res.durationSec = r.durationSec;
    res.analysisSec = r.analysisSec;
    for (const mats::qc::QcItem& it : r.items) {
      QcModule::CheckResult c;
      c.section = q(it.category);
      c.check = q(it.id);
      c.status = statusOf(it.severity);
      c.measured = q(it.measured);
      c.expected = q(it.expected);
      c.message = q(it.message);
      if (!it.timeRanges.empty()) c.timeSec = it.timeRanges.front().startSec;
      res.results.append(c);
    }
    // detector findings, as listed by mats-qc under "Detections"
    addSegments(&res.results, QStringLiteral("black"), engine.blackDetector().segments());
    addSegments(&res.results, QStringLiteral("freeze"), engine.freezeDetector().segments());
    addSegments(&res.results, QStringLiteral("levels"), engine.videoErrors().illegalLevelSegments());
    addSegments(&res.results, QStringLiteral("letterbox"), engine.videoErrors().letterboxSegments());
    addSegments(&res.results, QStringLiteral("pillarbox"), engine.videoErrors().pillarboxSegments());
    if (const mats::qc::SilenceDetector* sd = engine.silenceDetector()) addSegments(&res.results, QStringLiteral("silence"), sd->segments());
    if (const mats::qc::AudioErrorDetector* ae = engine.audioErrors()) {
      addSegments(&res.results, QStringLiteral("clipping"), ae->clippingSegments());
      addSegments(&res.results, QStringLiteral("dropout"), ae->dropouts());
    }
    res.reportJson = r.toJson();
    res.reportHtml = q(r.toHtml());
    res.reportCsv = q(r.toCsv());
  } catch (const std::exception& e) {
    res.ok = false;
    res.error = QStringLiteral("QC failed: %1").arg(QString::fromLocal8Bit(e.what()));
  }
  return res;
}

#else

QcRunResult runQcJob(const QString&, const QString&, std::atomic<bool>*, const std::function<void(int)>&) {
  QcRunResult r;
  r.error = QStringLiteral("built without mats_qc / mats_media");
  return r;
}

#endif

}  // namespace mats::gui::qc
