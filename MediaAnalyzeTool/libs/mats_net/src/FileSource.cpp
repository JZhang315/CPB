#include "mats/net/FileSource.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "TsUtil.h"
#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

#include "mats/core/Platform.h"

#if MATS_PLATFORM_WINDOWS
#  define MATS_FSEEK64 _fseeki64
#else
#  define MATS_FSEEK64 fseeko
#endif

namespace mats {
namespace net {

namespace {
SourceOptions optionsFromUrl(const std::string& url, const SourceOptions& base) {
  SourceOptions o = base;
  ParsedUrl p;
  if (parseUrl(url, &p)) o.applyUrl(p);
  return o;
}
#if MATS_PLATFORM_WINDOWS
using FileOffset = __int64;
#else
using FileOffset = off_t;
#endif

// Opens a UTF-8 path for binary reading (Windows: converted to UTF-16 so non-ASCII paths work).
FILE* openReadUtf8(const std::string& path) {
#if MATS_PLATFORM_WINDOWS
  int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
  if (n <= 0) return std::fopen(path.c_str(), "rb");
  std::wstring wide(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, &wide[0], n);
  return _wfopen(wide.c_str(), L"rb");
#else
  return std::fopen(path.c_str(), "rb");
#endif
}
}  // namespace

FileSource::FileSource(const std::string& pathOrUrl, const SourceOptions& options)
    : InputSource(pathOrUrl, optionsFromUrl(pathOrUrl, options)) {
  ParsedUrl p;
  path_ = parseUrl(pathOrUrl, &p) ? p.path : pathOrUrl;
}

FileSource::~FileSource() { FileSource::close(); }

int FileSource::detectTsPacketSize(const uint8_t* data, size_t size, size_t* syncOffset) {
  size_t off = 0;
  int ps = detail::detectTsPacketSize(data, size, &off);
  if (syncOffset) *syncOffset = off;
  return ps;
}

bool FileSource::extractPcr(const uint8_t* packet, int packetSize, int* pid, int64_t* pcr27MHz) {
  return detail::extractPcr(packet, packetSize, pid, pcr27MHz);
}

Status FileSource::open() {
  close();
  if (path_.empty()) return fail("empty file path");
  file_ = openReadUtf8(path_);
  if (!file_) return fail("cannot open file '" + path_ + "': " + std::string(std::strerror(errno)));
  fileSize_ = mats::fileSize(path_);
  position_ = 0;
  loops_ = 0;
  syncOffset_ = 0;
  packetSize_ = 0;
  pcrPid_ = -1;
  firstPcr_ = lastPcr_ = -1;
  pcrTimeSec_ = -1.0;
  pacedBytes_ = 0;
  paceStartMonoNs_ = 0;
  // probe for TS packet size
  std::vector<uint8_t> probe(204 * 16);
  size_t n = std::fread(probe.data(), 1, probe.size(), file_);
  if (n > 0) {
    packetSize_ = detail::detectTsPacketSize(probe.data(), n, &syncOffset_);
    if (packetSize_ == 0) syncOffset_ = 0;
  }
  uint64_t start = options_.startOffset;
  if (start > fileSize_) start = fileSize_;
  if (MATS_FSEEK64(file_, static_cast<FileOffset>(start), SEEK_SET) != 0) {
    std::fclose(file_);
    file_ = nullptr;
    return fail("seek failed");
  }
  position_ = start;
  markOpened();
  return Status::Ok();
}

void FileSource::close() {
  if (file_) {
    std::fclose(file_);
    file_ = nullptr;
  }
  markClosed();
}

Status FileSource::seek(uint64_t byteOffset) {
  if (!file_) return Status::Error("file not open");
  if (byteOffset > fileSize_) byteOffset = fileSize_;
  if (MATS_FSEEK64(file_, static_cast<FileOffset>(byteOffset), SEEK_SET) != 0)
    return fail("seek failed");
  position_ = byteOffset;
  setEof(false);
  // pacing restarts from here
  paceStartMonoNs_ = 0;
  pacedBytes_ = 0;
  firstPcr_ = lastPcr_ = -1;
  return Status::Ok();
}

size_t FileSource::alignedChunkSize() const {
  size_t cs = options_.chunkSize ? options_.chunkSize : 64 * 1024;
  if (options_.alignTs && packetSize_ > 0) {
    size_t ps = size_t(packetSize_.load());
    cs = (cs / ps) * ps;
    if (cs == 0) cs = ps;
  }
  return cs;
}

double FileSource::pcrTimeSec() const { return pcrTimeSec_; }

void FileSource::sleepUntilMono(int64_t targetMonoNs) {
  int64_t now = nowMonotonicNs();
  while (targetMonoNs > now) {
    int64_t remaining = targetMonoNs - now;
    // sleep in slices so close() from another thread is not blocked for long
    int64_t slice = remaining > 50 * 1000000LL ? 50 * 1000000LL : remaining;
    std::this_thread::sleep_for(std::chrono::nanoseconds(slice));
    if (interruptRequested()) return;
    now = nowMonotonicNs();
  }
}

void FileSource::paceByBitrate(size_t bytesAboutToDeliver) {
  if (options_.paceBitrate <= 0) return;
  int64_t now = nowMonotonicNs();
  if (paceStartMonoNs_ == 0) {
    paceStartMonoNs_ = now;
    pacedBytes_ = 0;
  }
  // deliver the chunk when the bytes delivered so far "should" have been consumed
  double dueSec = double(pacedBytes_) * 8.0 / options_.paceBitrate;
  int64_t target = paceStartMonoNs_ + int64_t(dueSec * 1e9);
  sleepUntilMono(target);
  pacedBytes_ += bytesAboutToDeliver;
}

void FileSource::paceByPcr(const uint8_t* data, size_t size) {
  if (!options_.paceFromPcr || packetSize_ <= 0) return;
  // find the first PCR in this chunk on the PCR PID (locks onto the first PCR PID found)
  size_t ps = size_t(packetSize_.load());
  size_t off = packetSize_ == 192 ? 4 : 0;
  for (size_t pos = 0; pos + ps <= size; pos += ps) {
    const uint8_t* p = data + pos + off;
    int pid = -1;
    int64_t pcr = -1;
    if (!detail::extractPcr(p, 188, &pid, &pcr)) continue;
    if (pcrPid_ < 0) pcrPid_ = pid;
    if (pid != pcrPid_) continue;
    int64_t now = nowMonotonicNs();
    if (firstPcr_ < 0) {
      firstPcr_ = pcr;
      lastPcr_ = pcr;
      pcrBaseMonoNs_ = now;
      pcrTimeSec_ = 0;
      return;
    }
    int64_t delta = pcrDiff(pcr, lastPcr_);
    // discontinuity / wrap / loop: rebase without sleeping
    if (delta < 0 || delta > kPcrClockHz * 2) {
      firstPcr_ = pcr;
      lastPcr_ = pcr;
      pcrBaseMonoNs_ = now;
      return;
    }
    int64_t sincePcrStart = pcrDiff(pcr, firstPcr_);
    pcrTimeSec_ += double(delta) / double(kPcrClockHz);
    lastPcr_ = pcr;
    // ns = pcr * 1e9 / 27e6 = pcr * 1000 / 27
    int64_t target = pcrBaseMonoNs_ + (sincePcrStart * 1000) / 27;
    sleepUntilMono(target);
    return;  // one PCR per chunk is enough for pacing granularity
  }
}

Status FileSource::read(DataChunk* chunk, int timeoutMs) {
  (void)timeoutMs;
  if (!chunk) return Status::Error("null chunk");
  chunk->clear();
  if (!file_) return Status::Error("file not open");
  if (eof() || interruptRequested()) return Status::Ok();
  size_t want = alignedChunkSize();
  chunk->data.resize(want);
  size_t n = std::fread(chunk->data.data(), 1, want, file_);
  if (n == 0) {
    if (std::ferror(file_)) {
      chunk->data.clear();
      return fail("read error on '" + path_ + "'");
    }
    // EOF
    if (options_.loop && fileSize_ > 0) {
      ++loops_;
      if (MATS_FSEEK64(file_, 0, SEEK_SET) != 0) {
        chunk->data.clear();
        return fail("seek failed");
      }
      position_ = 0;
      firstPcr_ = lastPcr_ = -1;  // PCR pacing rebases on the next PCR
      n = std::fread(chunk->data.data(), 1, want, file_);
      if (n == 0) {
        chunk->data.clear();
        setEof(true);
        return Status::Ok();
      }
    } else {
      chunk->data.clear();
      setEof(true);
      return Status::Ok();
    }
  }
  chunk->data.resize(n);
  // keep TS alignment at EOF tails: a partial trailing packet is still delivered (consumers resync)
  int64_t offset = int64_t(position_);
  position_ += n;
  if (options_.paceFromPcr && packetSize_ > 0) paceByPcr(chunk->data.data(), chunk->data.size());
  else paceByBitrate(n);
  if (interruptRequested()) {
    // interrupted while pacing: rewind so the bytes are delivered by the next read() after a re-open/seek
    if (MATS_FSEEK64(file_, static_cast<FileOffset>(offset), SEEK_SET) == 0) position_ = uint64_t(offset);
    chunk->data.clear();
    return Status::Ok();
  }
  chunk->hint = packetSize_ > 0 ? ContentHint::TS : ContentHint::Unknown;
  chunk->uri = path_;
  chunk->byteOffset = offset;
  if (pcrTimeSec_ >= 0) chunk->mediaTimeSec = pcrTimeSec_;
  int64_t mono = nowMonotonicNs();
  stampChunk(chunk, mono, nowWallNs());
  if (!options_.loop && position_ >= fileSize_ && fileSize_ > 0) setEof(true);
  return Status::Ok();
}

std::string FileSource::description() const {
  std::string d = "File " + path_;
  const int ps = packetSize_.load();
  if (ps > 0) d += strf(" (TS %d-byte packets)", ps);
  if (options_.paceBitrate > 0) d += " paced " + humanBitrate(options_.paceBitrate);
  if (options_.paceFromPcr) d += " paced by PCR";
  if (options_.loop) d += " loop";
  return d;
}

}  // namespace net
}  // namespace mats
