// One QC job executed exactly like the mats-qc CLI: QcProfile::load -> MediaReader (all video + first audio stream)
// -> QcEngine::run(progress, cancel) -> QcReport. Runs on a worker thread (QThreadPool in QcModule); the result is a
// plain value copied back to the GUI thread.
#pragma once
#include <QString>
#include <QVector>
#include <atomic>
#include <functional>

#include "mats/core/Json.h"
#include "modules/qc/QcModule.h"

namespace mats::gui::qc {

struct QcRunResult {
  bool ok = false;           // a verdict was produced (the engine finished)
  bool cancelled = false;
  QString error;
  QString overall;           // "pass" / "warning" / "fail"
  double durationSec = 0, analysisSec = 0;
  QVector<QcModule::CheckResult> results;
  mats::Json reportJson;     // QcReport::toJson() (same as mats-qc --report-json)
  QString reportHtml;        // QcReport::toHtml()
  QString reportCsv;         // QcReport::toCsv()
};

bool qcEngineAvailable();
// progress: 0..100 (called from the worker thread).
QcRunResult runQcJob(const QString& file, const QString& profilePath, std::atomic<bool>* cancel, const std::function<void(int)>& progress);

}  // namespace mats::gui::qc
