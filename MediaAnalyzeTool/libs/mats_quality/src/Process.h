// Private helper: launches an external process and captures its combined stdout/stderr.
#pragma once
#include <string>
#include <vector>

namespace mats {
namespace quality {

struct ProcessResult {
  bool started = false;
  bool timedOut = false;
  int exitCode = -1;
  std::string output;  // stdout + stderr
};

// argv[0] is the program (full path or name resolved through PATH). timeoutMs <= 0 = no timeout.
ProcessResult runProcess(const std::vector<std::string>& argv, int timeoutMs);
// Finds an executable by name in PATH and in the extra directories; returns the full path or "".
std::string findExecutable(const std::string& name, const std::vector<std::string>& extraDirs);

}  // namespace quality
}  // namespace mats
