#include "Process.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace mats {
namespace quality {

#if defined(_WIN32)

namespace {
std::wstring toWide(const std::string& s) {
  if (s.empty()) return std::wstring();
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), &w[0], n);
  return w;
}

// Quotes one argument following the MSVCRT rules so CommandLineToArgvW reproduces it.
std::wstring quoteArg(const std::wstring& a) {
  if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
  std::wstring out = L"\"";
  size_t backslashes = 0;
  for (wchar_t c : a) {
    if (c == L'\\') {
      ++backslashes;
      continue;
    }
    if (c == L'"') {
      out.append(backslashes * 2 + 1, L'\\');
      out.push_back(c);
      backslashes = 0;
      continue;
    }
    out.append(backslashes, L'\\');
    backslashes = 0;
    out.push_back(c);
  }
  out.append(backslashes * 2, L'\\');
  out.push_back(L'"');
  return out;
}
}  // namespace

ProcessResult runProcess(const std::vector<std::string>& argv, int timeoutMs) {
  ProcessResult res;
  if (argv.empty()) return res;
  std::wstring cmd;
  for (size_t i = 0; i < argv.size(); ++i) {
    if (i) cmd += L' ';
    cmd += quoteArg(toWide(argv[i]));
  }
  SECURITY_ATTRIBUTES sa;
  std::memset(&sa, 0, sizeof(sa));
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;
  HANDLE readPipe = nullptr, writePipe = nullptr;
  if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) return res;
  SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
  STARTUPINFOW si;
  std::memset(&si, 0, sizeof(si));
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = writePipe;
  si.hStdError = writePipe;
  si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
  PROCESS_INFORMATION pi;
  std::memset(&pi, 0, sizeof(pi));
  std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
  cmdBuf.push_back(L'\0');
  BOOL ok = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
  CloseHandle(writePipe);
  if (!ok) {
    CloseHandle(readPipe);
    return res;
  }
  res.started = true;
  std::string output;
  std::thread reader([&] {
    char buf[4096];
    DWORD n = 0;
    while (ReadFile(readPipe, buf, sizeof(buf), &n, nullptr) && n > 0) output.append(buf, buf + n);
  });
  DWORD wait = WaitForSingleObject(pi.hProcess, timeoutMs > 0 ? DWORD(timeoutMs) : INFINITE);
  if (wait == WAIT_TIMEOUT) {
    res.timedOut = true;
    TerminateProcess(pi.hProcess, 1);
    WaitForSingleObject(pi.hProcess, 5000);
  }
  DWORD code = 0;
  GetExitCodeProcess(pi.hProcess, &code);
  res.exitCode = int(code);
  reader.join();
  CloseHandle(readPipe);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  res.output = std::move(output);
  return res;
}

std::string findExecutable(const std::string& name, const std::vector<std::string>& extraDirs) {
  std::vector<std::string> dirs = extraDirs;
  const char* path = std::getenv("PATH");
  if (path) for (const std::string& d : split(path, ';')) dirs.push_back(d);
  std::vector<std::string> names = {name};
  if (fileExtension(name).empty()) names.push_back(name + ".exe");
  for (const std::string& d : dirs)
    for (const std::string& n : names) {
      std::string p = d.empty() ? n : joinPath(d, n);
      if (fileExists(p)) return p;
    }
  return std::string();
}

#else  // POSIX

ProcessResult runProcess(const std::vector<std::string>& argv, int timeoutMs) {
  ProcessResult res;
  if (argv.empty()) return res;
  int fds[2];
  if (pipe(fds) != 0) return res;
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
  posix_spawn_file_actions_adddup2(&actions, fds[1], STDERR_FILENO);
  posix_spawn_file_actions_addclose(&actions, fds[0]);
  posix_spawn_file_actions_addclose(&actions, fds[1]);
  std::vector<char*> args;
  for (const std::string& a : argv) args.push_back(const_cast<char*>(a.c_str()));
  args.push_back(nullptr);
  pid_t pid = 0;
  int rc = posix_spawnp(&pid, argv[0].c_str(), &actions, nullptr, args.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  close(fds[1]);
  if (rc != 0) {
    close(fds[0]);
    return res;
  }
  res.started = true;
  auto start = std::chrono::steady_clock::now();
  std::string output;
  char buf[4096];
  bool eof = false;
  while (!eof) {
    int remaining = -1;
    if (timeoutMs > 0) {
      auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
      remaining = int(timeoutMs - elapsed);
      if (remaining <= 0) {
        res.timedOut = true;
        kill(pid, SIGKILL);
        break;
      }
    }
    struct pollfd pfd;
    pfd.fd = fds[0];
    pfd.events = POLLIN;
    pfd.revents = 0;
    int pr = poll(&pfd, 1, remaining);
    if (pr < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (pr == 0) continue;
    ssize_t n = read(fds[0], buf, sizeof(buf));
    if (n > 0) output.append(buf, buf + n);
    else if (n == 0) eof = true;
    else if (errno != EINTR) break;
  }
  close(fds[0]);
  int status = 0;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  if (WIFEXITED(status)) res.exitCode = WEXITSTATUS(status);
  else res.exitCode = -1;
  res.output = std::move(output);
  return res;
}

std::string findExecutable(const std::string& name, const std::vector<std::string>& extraDirs) {
  if (name.find('/') != std::string::npos) return (access(name.c_str(), X_OK) == 0) ? name : std::string();
  std::vector<std::string> dirs = extraDirs;
  const char* path = std::getenv("PATH");
  if (path) for (const std::string& d : split(path, ':')) dirs.push_back(d);
  for (const std::string& d : dirs) {
    std::string p = d.empty() ? name : joinPath(d, name);
    if (access(p.c_str(), X_OK) == 0) {
      struct stat st;
      if (stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode)) return p;
    }
  }
  return std::string();
}

#endif

}  // namespace quality
}  // namespace mats
