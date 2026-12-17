#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "mats/core/FrameSource.h"
#include "mats/core/Status.h"

namespace mats {
namespace media {

// A compressed packet as delivered by the demuxer.
struct MediaPacket {
  int streamIndex = -1;
  int64_t pts = INT64_MIN;   // stream time base units (INT64_MIN = unknown)
  int64_t dts = INT64_MIN;
  int64_t duration = 0;      // stream time base units
  int64_t pos = -1;          // byte position in the input (-1 unknown)
  int size = 0;
  bool keyFrame = false;
  int flags = 0;             // AV_PKT_FLAG_* bits
  std::vector<uint8_t> data;
  double ptsSec = -1.0;      // pts converted with the stream time base (-1 unknown)
  double dtsSec = -1.0;
  int timeBaseNum = 0, timeBaseDen = 1;
  bool hasPts() const { return pts != INT64_MIN; }
};

// Thread safe byte FIFO fed by a network/file producer and consumed by Demuxer::openPush() through a custom
// AVIO read callback. When full, new bytes are dropped (counted).
class PushSource {
 public:
  explicit PushSource(size_t maxBytes = size_t(32) << 20);
  // Appends bytes; returns the number accepted (0 after close()).
  size_t write(const uint8_t* data, size_t size);
  // Signals end of stream: pending bytes are still delivered, then readers get EOF.
  void close();
  bool closed() const;
  // Blocks until at least one byte is available, the source is closed (returns 0 when drained) or the timeout
  // expires (returns -1). Returns the number of bytes copied otherwise.
  int read(uint8_t* dst, int maxBytes, int timeoutMs);
  size_t available() const;
  size_t maxBytes() const { return maxBytes_; }
  uint64_t totalBytesWritten() const;
  uint64_t droppedBytes() const;
  uint64_t dropEvents() const;
  // Discards buffered bytes and reopens a closed source.
  void reset();

 private:
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<uint8_t> buffer_;
  size_t maxBytes_;
  bool closed_ = false;
  uint64_t written_ = 0, dropped_ = 0, dropEvents_ = 0;
};

struct DemuxerOptions {
  int program = -1;                  // MPEG-TS program number; streams of other programs are discarded
  int readTimeoutMs = 10000;         // blocking read timeout for push/network inputs (<= 0 = infinite)
  std::string formatHint;            // force a demuxer ("mpegts", "h264"...) for files/URLs
  int64_t probeSize = 0;             // 0 = default
  int64_t analyzeDurationUs = 0;     // 0 = default
  // Passed to avformat_open_input (e.g. {"rtsp_transport","tcp"}, {"timeout","5000000"}, {"fifo_size","..."}).
  std::vector<std::pair<std::string, std::string>> formatOptions;
};

struct DemuxerAccess;

// libavformat wrapper. Not thread safe (one reader thread); requestInterrupt() may be called from another
// thread to abort a blocking read.
class Demuxer {
 public:
  Demuxer();
  ~Demuxer();
  Demuxer(const Demuxer&) = delete;
  Demuxer& operator=(const Demuxer&) = delete;

  Status open(const std::string& urlOrPath, const DemuxerOptions& options = DemuxerOptions());
  // Consumes bytes from a PushSource; formatHint is the demuxer name ("mpegts" for UDP/SRT payloads).
  Status openPush(std::shared_ptr<PushSource> source, const std::string& formatHint = "mpegts", const DemuxerOptions& options = DemuxerOptions());
  void close();
  bool isOpen() const;

  const MediaDescriptor& descriptor() const;
  int streamCount() const;
  // Enables/disables delivery of a stream (disabled streams are skipped by libavformat: AVDISCARD_ALL).
  void setStreamEnabled(int streamIndex, bool enabled);
  bool streamEnabled(int streamIndex) const;
  int selectedProgram() const;
  // Stream indices belonging to a program number (empty if the container has no programs).
  std::vector<int> programStreams(int programNumber) const;

  // Returns false at end of stream or on error (check eof()/lastError()).
  bool readPacket(MediaPacket* packet);
  bool eof() const;
  Status lastError() const;
  // Seeks to the key frame at or before `seconds` (streamIndex -1 = default stream).
  bool seek(double seconds, int streamIndex = -1);

  bool streamTimeBase(int streamIndex, int* num, int* den) const;
  double ptsToSeconds(int streamIndex, int64_t pts) const;
  int64_t rescalePtsTo90k(int streamIndex, int64_t pts) const;
  // Progress helpers: byte position / size of the input (-1 unknown), 0..1 progress or -1.
  int64_t bytePosition() const;
  int64_t byteSize() const;
  double progress() const;
  // Aborts a blocking read/open from another thread.
  void requestInterrupt();

 private:
  friend struct DemuxerAccess;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace media
}  // namespace mats
