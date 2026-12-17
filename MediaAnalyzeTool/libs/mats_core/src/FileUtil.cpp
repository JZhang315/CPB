#include "mats/core/FileUtil.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <system_error>

#include "mats/core/StringUtil.h"

#if defined(_WIN32)
#  include "mats/core/Platform.h"
#elif defined(__APPLE__)
#  include <mach-o/dyld.h>
#else
#  include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace mats {

static fs::path toPath(const std::string& p) { return fs::u8path(p); }

bool fileExists(const std::string& path) {
  std::error_code ec;
  return fs::exists(toPath(path), ec);
}

uint64_t fileSize(const std::string& path) {
  std::error_code ec;
  auto s = fs::file_size(toPath(path), ec);
  return ec ? 0 : uint64_t(s);
}

Status readFile(const std::string& path, std::vector<uint8_t>* out, uint64_t maxBytes) {
  std::ifstream f(toPath(path), std::ios::binary);
  if (!f) return Status::Error("cannot open " + path);
  f.seekg(0, std::ios::end);
  std::streamoff size = f.tellg();
  f.seekg(0, std::ios::beg);
  if (size < 0) return Status::Error("cannot determine size of " + path);
  uint64_t n = uint64_t(size);
  if (maxBytes && n > maxBytes) n = maxBytes;
  out->resize(size_t(n));
  if (n && !f.read(reinterpret_cast<char*>(out->data()), std::streamsize(n))) return Status::Error("read error on " + path);
  return Status::Ok();
}

Status readTextFile(const std::string& path, std::string* out) {
  std::ifstream f(toPath(path), std::ios::binary);
  if (!f) return Status::Error("cannot open " + path);
  out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return Status::Ok();
}

Status writeFile(const std::string& path, const void* data, size_t size) {
  std::ofstream f(toPath(path), std::ios::binary | std::ios::trunc);
  if (!f) return Status::Error("cannot create " + path);
  if (size && !f.write(static_cast<const char*>(data), std::streamsize(size))) return Status::Error("write error on " + path);
  return Status::Ok();
}

Status writeTextFile(const std::string& path, const std::string& text) { return writeFile(path, text.data(), text.size()); }

std::string fileExtension(const std::string& path) {
  std::string e = toPath(path).extension().u8string();
  if (!e.empty() && e[0] == '.') e.erase(0, 1);
  return toLower(e);
}
std::string fileName(const std::string& path) { return toPath(path).filename().u8string(); }
std::string parentPath(const std::string& path) { return toPath(path).parent_path().u8string(); }
std::string joinPath(const std::string& a, const std::string& b) { return (toPath(a) / toPath(b)).u8string(); }

bool makeDirectories(const std::string& path) {
  std::error_code ec;
  fs::create_directories(toPath(path), ec);
  return !ec || fs::exists(toPath(path));
}

std::string tempDirectory() {
  std::error_code ec;
  return fs::temp_directory_path(ec).u8string();
}

std::string executableDirectory() {
#if defined(_WIN32)
  wchar_t buf[MAX_PATH];
  DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
  if (n == 0) return ".";
  return fs::path(std::wstring(buf, n)).parent_path().u8string();
#elif defined(__APPLE__)
  char buf[4096];
  uint32_t size = sizeof(buf);
  if (_NSGetExecutablePath(buf, &size) != 0) return ".";
  return fs::path(buf).parent_path().u8string();
#else
  char buf[4096];
  ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  if (n <= 0) return ".";
  buf[n] = 0;
  return fs::path(buf).parent_path().u8string();
#endif
}

bool isUrl(const std::string& s) {
  size_t p = s.find("://");
  if (p == std::string::npos || p == 0) return false;
  for (size_t i = 0; i < p; ++i) {
    char c = s[i];
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-' || c == '.')) return false;
  }
  return p > 1;  // exclude windows drive letters like "c:"
}

std::string urlScheme(const std::string& url) {
  if (!isUrl(url)) return "";
  return toLower(url.substr(0, url.find("://")));
}

}  // namespace mats
