// Installs a mats::LogSink that forwards log lines to the GUI thread (LogWidget) via a queued signal.
#pragma once
#include <QObject>
#include <QString>
#include <atomic>

#include "mats/core/Log.h"

namespace mats::gui {

class LogBridge : public QObject {
  Q_OBJECT
 public:
  explicit LogBridge(QObject* parent = nullptr);
  ~LogBridge() override;

  // Installs this bridge as the process-wide mats log sink. The previous sink (stderr) is restored on destruction.
  void install();
  void uninstall();
  // When enabled, lines are also written to stderr (useful with --log-level on the command line).
  void setEchoToStderr(bool enabled) { echo_ = enabled; }
  bool echoToStderr() const { return echo_; }

 signals:
  // level is int(mats::LogLevel) so that it is a plain queued-connection friendly type.
  void messageLogged(int level, const QString& component, const QString& message);

 private:
  void handle(mats::LogLevel level, const std::string& component, const std::string& message);
  std::atomic<bool> installed_{false};
  std::atomic<bool> echo_{false};
};

}  // namespace mats::gui
