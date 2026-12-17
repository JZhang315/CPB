// --selftest-live <url[,url...]>: end-to-end check of the real analysis paths with live inputs (CI / manual loopback
// tests). Runs the QC module on testdata/qc_black_freeze.mp4 (when present), feeds the URLs to the Mosaic, the DVB
// Monitor (engine + web dashboard on the configured port) and the Live Monitor, waits, prints what arrived (pictures,
// levels, EIT, alarms, QoS, /api/status) and saves screenshots when a directory is given. Exit code 0 = all checks OK.
#pragma once
#include <QString>
#include <QStringList>

namespace mats::gui {
class MainWindow;
}

namespace mats::gui::engine {

int runLiveSelfTest(MainWindow& window, const QStringList& urls, const QString& screenshotDir, int seconds);

}  // namespace mats::gui::engine
