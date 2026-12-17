#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Status.h"

namespace mats {

bool fileExists(const std::string& path);
uint64_t fileSize(const std::string& path);  // 0 if missing
Status readFile(const std::string& path, std::vector<uint8_t>* out, uint64_t maxBytes = 0);
Status readTextFile(const std::string& path, std::string* out);
Status writeFile(const std::string& path, const void* data, size_t size);
Status writeTextFile(const std::string& path, const std::string& text);
std::string fileExtension(const std::string& path);  // lower case without dot
std::string fileName(const std::string& path);
std::string parentPath(const std::string& path);
std::string joinPath(const std::string& a, const std::string& b);
bool makeDirectories(const std::string& path);
std::string tempDirectory();
std::string executableDirectory();
// Returns true if the string looks like a URL (scheme://...).
bool isUrl(const std::string& s);
std::string urlScheme(const std::string& url);  // lower case, "" if none

}  // namespace mats
