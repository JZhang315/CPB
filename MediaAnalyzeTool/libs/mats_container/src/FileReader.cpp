#include "mats/container/FileReader.h"

#include <algorithm>
#include <cstring>

namespace mats::container {

FileReader::FileReader() = default;
FileReader::~FileReader() { close(); }

Status FileReader::open(const std::string& path) {
  close();
  file_.open(path, std::ios::binary);
  if (!file_.is_open()) return Status::Error("cannot open file: " + path);
  file_.seekg(0, std::ios::end);
  std::streamoff end = file_.tellg();
  if (end < 0) {
    file_.close();
    return Status::Error("cannot determine file size: " + path);
  }
  size_ = static_cast<uint64_t>(end);
  path_ = path;
  open_ = true;
  memory_ = false;
  window_.resize(kWindowSize);
  windowSize_ = 0;
  return Status::Ok();
}

void FileReader::openMemory(const uint8_t* data, size_t size) {
  close();
  memData_ = data;
  size_ = size;
  open_ = true;
  memory_ = true;
  path_ = "<memory>";
}

void FileReader::openMemory(std::vector<uint8_t> data) {
  close();
  memOwned_ = std::move(data);
  memData_ = memOwned_.data();
  size_ = memOwned_.size();
  open_ = true;
  memory_ = true;
  path_ = "<memory>";
}

void FileReader::close() {
  if (file_.is_open()) file_.close();
  open_ = false;
  memory_ = false;
  size_ = 0;
  memData_ = nullptr;
  memOwned_.clear();
  windowSize_ = 0;
  windowOffset_ = 0;
  path_.clear();
}

size_t FileReader::rawRead(uint64_t offset, size_t n, uint8_t* out) {
  if (!open_ || offset >= size_) return 0;
  uint64_t avail = size_ - offset;
  if (n > avail) n = static_cast<size_t>(avail);
  if (n == 0) return 0;
  if (memory_) {
    std::memcpy(out, memData_ + offset, n);
    return n;
  }
  file_.clear();
  file_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
  if (!file_.good()) return 0;
  file_.read(reinterpret_cast<char*>(out), static_cast<std::streamsize>(n));
  std::streamsize got = file_.gcount();
  return got > 0 ? static_cast<size_t>(got) : 0;
}

size_t FileReader::read(uint64_t offset, size_t n, uint8_t* out) {
  if (!open_ || n == 0 || offset >= size_) return 0;
  // Serve from the window when fully contained.
  if (!memory_ && windowSize_ && offset >= windowOffset_ && offset + n <= windowOffset_ + windowSize_) {
    std::memcpy(out, window_.data() + (offset - windowOffset_), n);
    return n;
  }
  return rawRead(offset, n, out);
}

bool FileReader::readExact(uint64_t offset, size_t n, uint8_t* out) {
  if (!contains(offset, n)) return false;
  return read(offset, n, out) == n;
}

bool FileReader::readVector(uint64_t offset, size_t n, std::vector<uint8_t>* out) {
  if (!out || !contains(offset, n)) return false;
  out->resize(n);
  if (n == 0) return true;
  return read(offset, n, out->data()) == n;
}

const uint8_t* FileReader::view(uint64_t offset, size_t n) {
  if (!open_ || n > kWindowSize || !contains(offset, n)) return nullptr;
  if (memory_) return memData_ + offset;
  if (windowSize_ && offset >= windowOffset_ && offset + n <= windowOffset_ + windowSize_)
    return window_.data() + (offset - windowOffset_);
  size_t want = static_cast<size_t>(std::min<uint64_t>(kWindowSize, size_ - offset));
  size_t got = rawRead(offset, want, window_.data());
  windowOffset_ = offset;
  windowSize_ = got;
  if (got < n) return nullptr;
  return window_.data();
}

}  // namespace mats::container
