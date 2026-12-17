#include "app/AboutDialog.h"

#include "app/ModuleRegistry.h"

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSysInfo>
#include <QVBoxLayout>

#include "app/Icons.h"

#ifndef MATS_VERSION_STRING
#define MATS_VERSION_STRING "0.0.0"
#endif
#ifndef MATS_BUILD_DATE
#define MATS_BUILD_DATE "unknown"
#endif
#ifndef MATS_BUILD_TYPE
#define MATS_BUILD_TYPE "unknown"
#endif

namespace mats::gui {

namespace {
QString compilerName() {
#if defined(_MSC_VER)
  return QStringLiteral("MSVC %1").arg(_MSC_VER);
#elif defined(__clang__)
  return QStringLiteral("Clang %1.%2").arg(__clang_major__).arg(__clang_minor__);
#elif defined(__GNUC__)
  return QStringLiteral("GCC %1.%2").arg(__GNUC__).arg(__GNUC_MINOR__);
#else
  return QStringLiteral("unknown");
#endif
}
QString onOff(int v) { return v ? QStringLiteral("on") : QStringLiteral("off"); }
}  // namespace

QString AboutDialog::buildInfoText() {
  QString t;
  t += QStringLiteral("MediaAnalyzeTool %1\n").arg(QLatin1String(MATS_VERSION_STRING));
  t += QStringLiteral("Build: %1 (%2), %3\n").arg(QLatin1String(MATS_BUILD_TYPE), QLatin1String(MATS_BUILD_DATE), compilerName());
  t += QStringLiteral("Qt: %1 (runtime %2)\n").arg(QLatin1String(QT_VERSION_STR), QLatin1String(qVersion()));
  t += QStringLiteral("Platform: %1, %2\n").arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture());
  t += QStringLiteral("Features: FFmpeg %1, SRT %2, VMAF %3, NDI %4\n")
           .arg(onOff(MATS_WITH_FFMPEG), onOff(MATS_WITH_SRT), onOff(MATS_WITH_VMAF), onOff(MATS_WITH_NDI));
  QStringList modules;
  for (const ModuleInfo& m : ModuleRegistry::modules()) modules << m.title;
  t += QStringLiteral("Modules: ") + modules.join(QStringLiteral(", ")) + QLatin1Char('\n');
  return t;
}

AboutDialog::AboutDialog(QWidget* parent) : QDialog(parent) {
  setWindowTitle(tr("About MediaAnalyzeTool"));
  auto* layout = new QVBoxLayout(this);
  auto* icon = new QLabel(this);
  icon->setPixmap(Icons::appIcon().pixmap(96, 96));
  icon->setAlignment(Qt::AlignCenter);
  layout->addWidget(icon);
  auto* title = new QLabel(QStringLiteral("<h2>MediaAnalyzeTool</h2><p>%1</p>")
                               .arg(tr("Professional media / DVB analysis suite: TS analysis (ETR 290, PSI/SI, SCTE-35, T2-MI), "
                                       "codec analysis, video quality metrics, YUV viewer, mosaic and monitoring, live QoS and "
                                       "automated QC.")),
                           this);
  title->setWordWrap(true);
  title->setAlignment(Qt::AlignCenter);
  layout->addWidget(title);
  auto* info = new QLabel(buildInfoText().toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")), this);
  info->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(info);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  auto* copy = buttons->addButton(tr("Copy info"), QDialogButtonBox::ActionRole);
  auto* aboutQt = buttons->addButton(tr("About Qt"), QDialogButtonBox::ActionRole);
  layout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(copy, &QPushButton::clicked, this, []() { QApplication::clipboard()->setText(buildInfoText()); });
  connect(aboutQt, &QPushButton::clicked, this, [this]() { QMessageBox::aboutQt(this); });
}

}  // namespace mats::gui
