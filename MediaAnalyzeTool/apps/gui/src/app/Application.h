// QApplication subclass: organisation/application identity, settings location, theme and the mats log bridge.
#pragma once
#include <QApplication>
#include <QString>
#include <memory>

class QTemporaryDir;

namespace mats::gui {

class LogBridge;

class Application : public QApplication {
  Q_OBJECT
 public:
  struct Options {
    QString theme;                // empty = from settings (default dark)
    int logLevel = -1;            // int(mats::LogLevel); -1 = keep library default
    bool echoLogToStderr = false;
    bool isolatedSettings = false;  // --selftest / --screenshot: keep QSettings in a temporary directory
  };

  Application(int& argc, char** argv);
  ~Application() override;

  static Application* instance();
  // Must be called once after construction (and after command line parsing).
  void initialize(const Options& options);

  LogBridge* logBridge() const { return logBridge_; }
  // Theme persisted in QSettings (keys::kTheme) and applied through ThemeManager.
  void setTheme(const QString& name);
  QString theme() const;
  bool usesIsolatedSettings() const { return settingsDir_ != nullptr; }

  // Directory with the bundled QC profiles (settings override, then <exe>/../share/mats/profiles,
  // <exe>/profiles, then the source tree). Empty if none exists.
  static QString profilesDirectory();

 private:
  LogBridge* logBridge_ = nullptr;
  std::unique_ptr<QTemporaryDir> settingsDir_;
};

}  // namespace mats::gui
