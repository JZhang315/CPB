// MediaAnalyzeTool entry point.
//
//   MediaAnalyzeTool [options] [file-or-url...]
//     --module <id>        module to activate (stream_analyzer, streameye, vq_estimator, yuv_viewer, mosaic, monitor,
//                          live_monitor, qc)
//     --theme <dark|light> theme override (not persisted)
//     --log-level <0..5>   mats log level (0 trace ... 5 off), log lines are echoed to stderr
//     --selftest           CI smoke test: build the main window, instantiate + show every module with demo data,
//                          process events, print a summary and exit (0 = success). Uses temporary settings.
//     --screenshot <dir>   (hidden) like --selftest, additionally saves <dir>/<module>.png for every module; with
//                          sources: opens them, waits MATS_SCREENSHOT_DELAY_MS and saves <dir>/<module>_open.png
//     --selftest-live <urls> end-to-end check with real inputs (comma separated URLs/files, "" = QC only): QC, Mosaic,
//                          DVB Monitor (+ web dashboard) and Live Monitor; screenshots with --screenshot <dir>;
//                          MATS_LIVE_SECONDS sets the wait per module (default 10). See engine/LiveSelfTest.h.
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTextStream>
#include <QTimer>
#include <cstdio>

#include "app/AboutDialog.h"
#include "app/Application.h"
#include "app/MainWindow.h"
#include "app/ModuleRegistry.h"
#include "app/ModuleWidget.h"
#include "app/QtEventBridge.h"
#include "app/ThemeManager.h"
#include "app/QtCompat.h"
#include "engine/LiveSelfTest.h"
#include "widgets/EventLogWidget.h"

namespace {

void processEventsFor(int ms) {
  QElapsedTimer t;
  t.start();
  while (t.elapsed() < ms) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QEventLoop loop;
    QTimer::singleShot(10, &loop, &QEventLoop::quit);
    loop.exec();
  }
}

void out(const QString& line) {
  std::fprintf(stdout, "%s\n", line.toUtf8().constData());
  std::fflush(stdout);
}

int runSelfTest(mats::gui::MainWindow& w, const QString& screenshotDir) {
  using namespace mats::gui;
  out(QStringLiteral("MediaAnalyzeTool selftest"));
  out(AboutDialog::buildInfoText().trimmed());
  if (!screenshotDir.isEmpty()) QDir().mkpath(screenshotDir);
  w.resize(1600, 1000);
  w.show();
  processEventsFor(100);

  int failures = 0;
  int index = 0;
  const QVector<ModuleInfo>& mods = ModuleRegistry::modules();
  for (const ModuleInfo& info : mods) {
    ++index;
    QElapsedTimer t;
    t.start();
    if (!w.activateModule(info.id)) {
      out(QStringLiteral("  [FAIL] %1: cannot instantiate").arg(info.id));
      ++failures;
      continue;
    }
    ModuleWidget* m = w.currentModule();
    if (!m || m->moduleId() != info.id) {
      out(QStringLiteral("  [FAIL] %1: module id mismatch").arg(info.id));
      ++failures;
      continue;
    }
    m->selfTest();
    processEventsFor(150);
    // Modules may report a functional selftest result through the dynamic properties "selfTestError" (non-empty =
    // failure) and "selfTestDetail" (one informational line).
    const QString selfTestError = m->property("selfTestError").toString();
    const bool visible = m->isVisible() && m->width() > 0 && m->height() > 0 && selfTestError.isEmpty();
    if (!visible) ++failures;
    out(QStringLiteral("  [%1] %2/%3 %4 (%5): %6x%7, %8 toolbar actions, %9 ms")
            .arg(visible ? QStringLiteral(" OK ") : QStringLiteral("FAIL"))
            .arg(index)
            .arg(mods.size())
            .arg(info.id, m->title())
            .arg(m->width())
            .arg(m->height())
            .arg(m->toolbarActions().size())
            .arg(t.elapsed()));
    const QString selfTestDetail = m->property("selfTestDetail").toString();
    if (!selfTestDetail.isEmpty()) out(QStringLiteral("         %1").arg(selfTestDetail));
    if (!screenshotDir.isEmpty()) {
      const QString path = QDir(screenshotDir).filePath(info.id + QStringLiteral(".png"));
      if (!w.saveScreenshot(path)) out(QStringLiteral("  [WARN] screenshot failed: %1").arg(path));
    }
  }

  // Theme round trip (exercises every custom painted widget with both palettes).
  const QString theme = ThemeManager::instance().current();
  w.setTheme(theme == QLatin1String("dark") ? QStringLiteral("light") : QStringLiteral("dark"));
  processEventsFor(80);
  if (!screenshotDir.isEmpty()) w.saveScreenshot(QDir(screenshotDir).filePath(QStringLiteral("theme_alt.png")));
  w.setTheme(theme);
  processEventsFor(80);

  // Report export of every module into a temporary location.
  int exported = 0;
  const QString tmp = QDir::temp().filePath(QStringLiteral("mats_selftest_reports"));
  QDir().mkpath(tmp);
  for (ModuleWidget* m : w.createdModules()) {
    QString err;
    if (m->exportReport(QDir(tmp).filePath(m->moduleId() + QStringLiteral(".json")), &err))
      ++exported;
    else
      out(QStringLiteral("  [WARN] %1 report export failed: %2").arg(m->moduleId(), err));
  }
  QDir(tmp).removeRecursively();

  const EventLogWidget* ev = w.eventLog();
  out(QStringLiteral("Summary: %1/%2 modules OK, %3 reports exported, %4 events (%5 warning, %6 error, %7 critical), theme %8, Qt %9")
          .arg(mods.size() - failures)
          .arg(mods.size())
          .arg(exported)
          .arg(ev->eventCount())
          .arg(ev->countBySeverity(mats::Severity::Warning))
          .arg(ev->countBySeverity(mats::Severity::Error))
          .arg(ev->countBySeverity(mats::Severity::Critical))
          .arg(ThemeManager::instance().current(), QLatin1String(qVersion())));
  out(failures == 0 ? QStringLiteral("SELFTEST PASSED") : QStringLiteral("SELFTEST FAILED (%1)").arg(failures));
  w.close();
  return failures == 0 ? 0 : 1;
}

// --screenshot <dir> with sources: opens them (in --module), lets the analysis run for MATS_SCREENSHOT_DELAY_MS
// (default 6000 ms), saves <dir>/<module>_open.png and exits. Used to check modules with real data.
int runOpenScreenshot(mats::gui::MainWindow& w, const QString& moduleId, const QStringList& sources, const QString& dir) {
  QDir().mkpath(dir);
  w.resize(1600, 1000);
  w.show();
  processEventsFor(200);
  int failures = 0;
  for (const QString& s : sources) {
    QString err;
    if (!w.openSource(s, moduleId, &err)) {
      out(QStringLiteral("cannot open %1: %2").arg(s, err));
      ++failures;
    }
  }
  const int delay = qEnvironmentVariableIntValue("MATS_SCREENSHOT_DELAY_MS") > 0 ? qEnvironmentVariableIntValue("MATS_SCREENSHOT_DELAY_MS") : 6000;
  processEventsFor(delay);
  const QString path = QDir(dir).filePath((moduleId.isEmpty() ? QStringLiteral("module") : moduleId) + QStringLiteral("_open.png"));
  if (!w.saveScreenshot(path)) ++failures;
  out(QStringLiteral("screenshot %1 %2").arg(path, failures ? QStringLiteral("FAILED") : QStringLiteral("saved")));
  w.close();
  return failures ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
  QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
  QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
#endif
  mats::gui::Application app(argc, argv);

  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("MediaAnalyzeTool - professional media / DVB analysis suite"));
  parser.addHelpOption();
  parser.addVersionOption();
  const QCommandLineOption moduleOpt(QStringLiteral("module"), QStringLiteral("Module to activate: %1.")
                                                                   .arg(mats::gui::ModuleRegistry::ids().join(QStringLiteral(", "))),
                                     QStringLiteral("id"));
  const QCommandLineOption themeOpt(QStringLiteral("theme"), QStringLiteral("Theme override: dark or light."), QStringLiteral("name"));
  const QCommandLineOption logOpt(QStringLiteral("log-level"), QStringLiteral("Log level 0 (trace) .. 5 (off); echoes the log to stderr."),
                                  QStringLiteral("level"));
  const QCommandLineOption selftestOpt(QStringLiteral("selftest"),
                                       QStringLiteral("Instantiate every module with demo data, print a summary and exit."));
  QCommandLineOption screenshotOpt(QStringLiteral("screenshot"), QStringLiteral("Selftest + save module screenshots to <dir>."),
                                   QStringLiteral("dir"));
  screenshotOpt.setFlags(QCommandLineOption::HiddenFromHelp);
  const QCommandLineOption liveOpt(QStringLiteral("selftest-live"),
                                   QStringLiteral("End-to-end check with real inputs (comma separated URLs or files) and exit."), QStringLiteral("urls"));
  parser.addOption(moduleOpt);
  parser.addOption(themeOpt);
  parser.addOption(logOpt);
  parser.addOption(selftestOpt);
  parser.addOption(screenshotOpt);
  parser.addOption(liveOpt);
  parser.addPositionalArgument(QStringLiteral("sources"), QStringLiteral("Files or URLs to open."), QStringLiteral("[file-or-url...]"));
  parser.process(app);

  const bool live = parser.isSet(liveOpt);
  const bool selftest = parser.isSet(selftestOpt) || parser.isSet(screenshotOpt) || live;
  mats::gui::Application::Options options;
  options.theme = parser.value(themeOpt);
  options.isolatedSettings = selftest;
  if (parser.isSet(logOpt)) {
    bool ok = false;
    const int lvl = parser.value(logOpt).toInt(&ok);
    if (ok) {
      options.logLevel = qBound(0, lvl, 5);
      options.echoLogToStderr = true;
    }
  }
  app.initialize(options);

  mats::gui::MainWindow window;
  if (live)
    return mats::gui::engine::runLiveSelfTest(window, parser.value(liveOpt).split(QLatin1Char(','), mats::gui::compat::skipEmptyParts()),
                                              parser.value(screenshotOpt), qEnvironmentVariableIntValue("MATS_LIVE_SECONDS") > 0
                                                                               ? qEnvironmentVariableIntValue("MATS_LIVE_SECONDS")
                                                                               : 10);
  if (parser.isSet(screenshotOpt) && !live && !parser.positionalArguments().isEmpty())
    return runOpenScreenshot(window, parser.value(moduleOpt), parser.positionalArguments(), parser.value(screenshotOpt));
  if (selftest) return runSelfTest(window, parser.value(screenshotOpt));

  window.restoreSettings();
  if (parser.isSet(moduleOpt)) window.activateModule(parser.value(moduleOpt));
  const QStringList sources = parser.positionalArguments();
  for (const QString& s : sources) {
    QString err;
    if (!window.openSource(s, parser.isSet(moduleOpt) ? parser.value(moduleOpt) : QString(), &err))
      std::fprintf(stderr, "cannot open %s: %s\n", s.toUtf8().constData(), err.toUtf8().constData());
  }
  window.show();
  return app.exec();
}
