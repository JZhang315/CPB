#include "app/LogBridge.h"

#include <cstdio>

namespace mats::gui {

LogBridge::LogBridge(QObject* parent) : QObject(parent) {}

LogBridge::~LogBridge() { uninstall(); }

void LogBridge::install() {
  if (installed_.exchange(true)) return;
  mats::setLogSink([this](mats::LogLevel level, const std::string& component, const std::string& message) {
    handle(level, component, message);
  });
}

void LogBridge::uninstall() {
  if (!installed_.exchange(false)) return;
  mats::setLogSink(nullptr);
}

void LogBridge::handle(mats::LogLevel level, const std::string& component, const std::string& message) {
  if (echo_) {
    std::fprintf(stderr, "[%s] %s: %s\n", mats::logLevelName(level), component.c_str(), message.c_str());
    std::fflush(stderr);
  }
  const int lvl = static_cast<int>(level);
  const QString comp = QString::fromStdString(component);
  const QString msg = QString::fromStdString(message);
  QMetaObject::invokeMethod(
      this, [this, lvl, comp, msg]() { Q_EMIT messageLogged(lvl, comp, msg); }, Qt::QueuedConnection);
}

}  // namespace mats::gui
