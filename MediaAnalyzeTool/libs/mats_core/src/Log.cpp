#include "mats/core/Log.h"

#include <cstdio>
#include <mutex>

#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

namespace mats {

namespace {
std::mutex g_mutex;
LogLevel g_level = LogLevel::Info;
LogSink g_sink;

void defaultSink(LogLevel level, const std::string& component, const std::string& message) {
  std::string line = formatLocalTime(nowWallNs(), "%H:%M:%S") + " [" + logLevelName(level) + "] " + component + ": " + message + "\n";
  fputs(line.c_str(), stderr);
  fflush(stderr);
}
}  // namespace

const char* logLevelName(LogLevel level) {
  switch (level) {
    case LogLevel::Trace: return "TRACE";
    case LogLevel::Debug: return "DEBUG";
    case LogLevel::Info: return "INFO";
    case LogLevel::Warning: return "WARN";
    case LogLevel::Error: return "ERROR";
    case LogLevel::Off: return "OFF";
  }
  return "?";
}

void setLogLevel(LogLevel level) { g_level = level; }
LogLevel logLevel() { return g_level; }
void setLogSink(LogSink sink) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_sink = std::move(sink);
}

void logMessage(LogLevel level, const char* component, const std::string& message) {
  if (static_cast<int>(level) < static_cast<int>(g_level)) return;
  LogSink sink;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    sink = g_sink;
  }
  if (sink) sink(level, component ? component : "", message);
  else defaultSink(level, component ? component : "", message);
}

void logf(LogLevel level, const char* component, const char* fmt, ...) {
  if (static_cast<int>(level) < static_cast<int>(g_level)) return;
  va_list args;
  va_start(args, fmt);
  std::string msg = vstrf(fmt, args);
  va_end(args);
  logMessage(level, component, msg);
}

}  // namespace mats
