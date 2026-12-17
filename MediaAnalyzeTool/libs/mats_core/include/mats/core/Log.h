#pragma once
#include <cstdarg>
#include <functional>
#include <string>

namespace mats {

enum class LogLevel { Trace = 0, Debug, Info, Warning, Error, Off };

using LogSink = std::function<void(LogLevel, const std::string& component, const std::string& message)>;

void setLogLevel(LogLevel level);
LogLevel logLevel();
// Replaces the default stderr sink. Pass nullptr to restore default.
void setLogSink(LogSink sink);
void logMessage(LogLevel level, const char* component, const std::string& message);
void logf(LogLevel level, const char* component, const char* fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 3, 4)))
#endif
    ;
const char* logLevelName(LogLevel level);

}  // namespace mats

#define MATS_LOG(level, component, ...)                                        \
  do {                                                                         \
    if (static_cast<int>(level) >= static_cast<int>(::mats::logLevel()))       \
      ::mats::logf(level, component, __VA_ARGS__);                             \
  } while (0)
#define MATS_LOG_TRACE(component, ...) MATS_LOG(::mats::LogLevel::Trace, component, __VA_ARGS__)
#define MATS_LOG_DEBUG(component, ...) MATS_LOG(::mats::LogLevel::Debug, component, __VA_ARGS__)
#define MATS_LOG_INFO(component, ...) MATS_LOG(::mats::LogLevel::Info, component, __VA_ARGS__)
#define MATS_LOG_WARN(component, ...) MATS_LOG(::mats::LogLevel::Warning, component, __VA_ARGS__)
#define MATS_LOG_ERROR(component, ...) MATS_LOG(::mats::LogLevel::Error, component, __VA_ARGS__)
