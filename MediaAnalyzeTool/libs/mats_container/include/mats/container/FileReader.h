#pragma once
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "mats/core/Status.h"

namespace mats::container {

// Buffered random-access byte source used by all container parsers. Works on a file (std::ifstream,
// 64-bit offsets, never loads the whole file) or on an in-memory buffer (tests, network buffers).
// Not thread safe.
class FileReader {
 public:
  static constexpr size_t kWindowSize = 64 * 1024;

  FileReader();
  ~FileReader();
  FileReader(const FileReader&) = delete;
  FileReader& operator=(const FileReader&) = delete;

  Status open(const std::string& path);
  // Non-owning memory source: the buffer must outlive the reader.
  void openMemory(const uint8_t* data, size_t size);
  // Owning memory source.
  void openMemory(std::vector<uint8_t> data);
  void close();

  bool isOpen() const { return open_; }
  uint64_t size() const { return size_; }
  const std::string& path() const { return path_; }

  // Reads up to n bytes at offset; returns the number of bytes actually read (0 at EOF / error).
  size_t read(uint64_t offset, size_t n, uint8_t* out);
  // Reads exactly n bytes; false if the range is not fully inside the source.
  bool readExact(uint64_t offset, size_t n, uint8_t* out);
  bool readVector(uint64_t offset, size_t n, std::vector<uint8_t>* out);
  // Returns a pointer to a buffered window containing [offset, offset+n). The pointer is valid until the
  // next call on this reader. Returns nullptr when n > kWindowSize or the range is outside the source.
  const uint8_t* view(uint64_t offset, size_t n);
  // True when [offset, offset+n) lies inside the source.
  bool contains(uint64_t offset, uint64_t n) const { return offset <= size_ && n <= size_ - offset; }

 private:
  size_t rawRead(uint64_t offset, size_t n, uint8_t* out);

  bool open_ = false;
  bool memory_ = false;
  std::string path_;
  uint64_t size_ = 0;
  std::ifstream file_;
  const uint8_t* memData_ = nullptr;
  std::vector<uint8_t> memOwned_;
  std::vector<uint8_t> window_;
  uint64_t windowOffset_ = 0;
  size_t windowSize_ = 0;
};

}  // namespace mats::container
