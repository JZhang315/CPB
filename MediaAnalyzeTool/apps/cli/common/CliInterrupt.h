// Ctrl+C / SIGTERM handling shared by the long running MATS CLI tools (header-only, depends on mats_core only).
//
// installStopHandler() registers SIGINT/SIGTERM (POSIX: also SIGHUP) handlers, on Windows a console control handler
// (Ctrl+C, Ctrl+Break, console close, logoff, shutdown). The handlers only set a lock-free atomic flag; the tool polls
// stopRequested() (or runs a StopWatcher thread that calls InputSource::interrupt() from a normal thread context).
// A second Ctrl+C terminates the process immediately (exit code 130).
// On Windows the close/logoff/shutdown events terminate the process as soon as the handler returns, so the handler
// waits (up to ~4.5 s) until the tool reports the end of its shutdown through markShutdownComplete().
#pragma once
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <functional>
#include <thread>

#include "mats/core/Platform.h"

namespace mats {
namespace cli {

namespace detail {
inline std::atomic<int> gStopCount{0};
inline std::atomic<bool> gShutdownComplete{false};

#if defined(MATS_PLATFORM_WINDOWS)
inline BOOL WINAPI consoleCtrlHandler(DWORD type) {
  switch (type) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
      if (gStopCount.fetch_add(1) >= 1) std::_Exit(130);
      return TRUE;
    case CTRL_CLOSE_EVENT:
    case CTRL_LOGOFF_EVENT:
    case CTRL_SHUTDOWN_EVENT:
      gStopCount.fetch_add(1);
      // The process is killed when this handler returns: give the main thread time for a clean shutdown.
      for (int i = 0; i < 90 && !gShutdownComplete.load(); ++i) ::Sleep(50);
      return TRUE;
    default:
      return FALSE;
  }
}
#else
extern "C" inline void posixStopHandler(int) {
  if (gStopCount.fetch_add(1) >= 1) std::_Exit(130);
}
#endif
}  // namespace detail

inline void installStopHandler() {
  detail::gStopCount.store(0);
  detail::gShutdownComplete.store(false);
#if defined(MATS_PLATFORM_WINDOWS)
  ::SetConsoleCtrlHandler(detail::consoleCtrlHandler, TRUE);
#else
  std::signal(SIGINT, detail::posixStopHandler);
  std::signal(SIGTERM, detail::posixStopHandler);
  std::signal(SIGHUP, detail::posixStopHandler);
#endif
}

inline bool stopRequested() { return detail::gStopCount.load() > 0; }
inline void requestStop() { detail::gStopCount.fetch_add(1); }
// Call once the tool has finished its shutdown (Windows console close: lets the handler return).
inline void markShutdownComplete() { detail::gShutdownComplete.store(true); }

// Polls stopRequested() on a normal thread and invokes `onStop` once (e.g. InputSource::interrupt(), which is not
// async-signal-safe and therefore must not be called from the signal handler itself).
class StopWatcher {
 public:
  explicit StopWatcher(std::function<void()> onStop) : onStop_(std::move(onStop)) {
    thread_ = std::thread([this] {
      while (!done_.load()) {
        if (stopRequested()) {
          if (onStop_) onStop_();
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
    });
  }
  ~StopWatcher() {
    done_.store(true);
    if (thread_.joinable()) thread_.join();
  }
  StopWatcher(const StopWatcher&) = delete;
  StopWatcher& operator=(const StopWatcher&) = delete;

 private:
  std::function<void()> onStop_;
  std::atomic<bool> done_{false};
  std::thread thread_;
};

}  // namespace cli
}  // namespace mats
