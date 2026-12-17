#include "app/Application.h"

#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>

#include "app/Icons.h"
#include "app/LogBridge.h"
#include "app/QtEventBridge.h"
#include "app/SettingsKeys.h"
#include "app/ThemeManager.h"
#include "mats/core/Log.h"

#ifndef MATS_VERSION_STRING
#define MATS_VERSION_STRING "0.0.0"
#endif
#ifndef MATS_SOURCE_DIR
#define MATS_SOURCE_DIR ""
#endif

namespace mats::gui {

Application::Application(int& argc, char** argv) : QApplication(argc, argv) {
  setOrganizationName(QStringLiteral("MATS"));
  setOrganizationDomain(QStringLiteral("mats.local"));
  setApplicationName(QStringLiteral("MediaAnalyzeTool"));
  setApplicationDisplayName(QStringLiteral("MediaAnalyzeTool"));
  setApplicationVersion(QStringLiteral(MATS_VERSION_STRING));
}

Application::~Application() {
  if (logBridge_) logBridge_->uninstall();
}

Application* Application::instance() { return qobject_cast<Application*>(QCoreApplication::instance()); }

void Application::initialize(const Options& options) {
  if (options.isolatedSettings && !settingsDir_) {
    // Self tests must neither read nor modify the user's settings (registry on Windows, ~/.config on Linux).
    settingsDir_ = std::make_unique<QTemporaryDir>();
    if (settingsDir_->isValid()) {
      QSettings::setDefaultFormat(QSettings::IniFormat);
      QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir_->path());
    } else {
      settingsDir_.reset();
    }
  }
  QtEventBridge::registerMetaTypes();
  setWindowIcon(Icons::appIcon());

  logBridge_ = new LogBridge(this);
  logBridge_->setEchoToStderr(options.echoLogToStderr);
  logBridge_->install();
  if (options.logLevel >= 0) mats::setLogLevel(static_cast<mats::LogLevel>(options.logLevel));

  QString theme = options.theme;
  if (theme.isEmpty()) theme = QSettings().value(QLatin1String(keys::kTheme), ThemeManager::defaultTheme()).toString();
  ThemeManager::instance().apply(theme);
  MATS_LOG_INFO("gui", "MediaAnalyzeTool %s started (Qt %s, theme %s)", MATS_VERSION_STRING, qVersion(),
                ThemeManager::instance().current().toUtf8().constData());
}

void Application::setTheme(const QString& name) {
  ThemeManager::instance().apply(name);
  QSettings().setValue(QLatin1String(keys::kTheme), ThemeManager::instance().current());
}

QString Application::theme() const { return ThemeManager::instance().current(); }

QString Application::profilesDirectory() {
  QStringList candidates;
  const QString configured = QSettings().value(QLatin1String(keys::kProfilesDir)).toString();
  if (!configured.isEmpty()) candidates << configured;
  const QString appDir = QCoreApplication::applicationDirPath();
  candidates << appDir + QStringLiteral("/../share/mats/profiles") << appDir + QStringLiteral("/profiles");
  const QString src = QStringLiteral(MATS_SOURCE_DIR);
  if (!src.isEmpty()) candidates << src + QStringLiteral("/profiles");
  for (const QString& c : candidates) {
    const QFileInfo fi(c);
    if (fi.isDir()) return QDir::cleanPath(fi.absoluteFilePath());
  }
  return QString();
}

}  // namespace mats::gui
