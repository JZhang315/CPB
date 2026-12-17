// File input: chunked reading with optional TS alignment, real-time pacing (fixed bitrate or PCR) and looping.
#pragma once
#include <atomic>
#include <cstdio>
#include <string>

#include "mats/net/InputSource.h"

namespace mats {
namespace net {

class FileSource : public InputSource {
 public:
  // pathOrUrl: plain path or file:// URL. Query options: chunk=, align=, pace=/bitrate=, pcr=1, loop=1, offset=.
  explicit FileSource(const std::string& pathOrUrl, const SourceOptions& options = SourceOptions());
  ~FileSource() override;

  Status open() override;
  void close() override;
  Status read(DataChunk* chunk, int timeoutMs) override;
  std::string description() const override;

  std::string path() const { return path_; }
  uint64_t fileSize() const { return fileSize_; }
  uint64_t position() const { return position_; }     // next byte to be read
  Status seek(uint64_t byteOffset);
  int packetSize() const { return packetSize_; }       // 188/192/204, 0 when not detected as TS
  int loops() const { return loops_; }                 // completed loops
  // Stream time derived from PCR (seconds since first PCR) when pacing by PCR; -1 otherwise.
  double pcrTimeSec() const;

  // Detects the TS packet size by checking sync bytes over several packets. Returns 0 when not TS.
  // *syncOffset receives the offset of the first sync byte (0 for a clean file).
  static int detectTsPacketSize(const uint8_t* data, size_t size, size_t* syncOffset = nullptr);
  // Extracts the PCR (27 MHz) from a TS packet; returns false when the packet carries no PCR.
  static bool extractPcr(const uint8_t* packet, int packetSize, int* pid, int64_t* pcr27MHz);

 private:
  void paceByBitrate(size_t bytesAboutToDeliver);
  void paceByPcr(const uint8_t* data, size_t size);
  void sleepUntilMono(int64_t targetMonoNs);
  size_t alignedChunkSize() const;

  std::string path_;
  FILE* file_ = nullptr;
  uint64_t fileSize_ = 0;
  uint64_t position_ = 0;
  size_t syncOffset_ = 0;
  std::atomic<int> packetSize_{0};  // read by description() from other threads
  int loops_ = 0;
  // pacing
  int64_t paceStartMonoNs_ = 0;
  uint64_t pacedBytes_ = 0;
  int pcrPid_ = -1;
  int64_t firstPcr_ = -1;
  int64_t lastPcr_ = -1;
  int64_t pcrBaseMonoNs_ = 0;
  double pcrTimeSec_ = -1.0;
};

}  // namespace net
}  // namespace mats
