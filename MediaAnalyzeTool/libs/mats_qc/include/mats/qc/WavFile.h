#pragma once
#include <cstdint>
#include <fstream>
#include <string>

#include "mats/core/Frame.h"
#include "mats/core/Status.h"

namespace mats {
namespace qc {

// Format information of a RIFF/WAVE file.
struct WavInfo {
  int sampleRate = 0;
  int channels = 0;
  int bitsPerSample = 0;     // 16/24/32 (int) or 32/64 (float)
  bool isFloat = false;
  uint64_t channelLayout = 0;  // FFmpeg-style channel mask (from WAVE_FORMAT_EXTENSIBLE dwChannelMask) or 0
  int64_t frameCount = 0;    // samples per channel
  double durationSec() const { return sampleRate > 0 ? double(frameCount) / sampleRate : 0.0; }
};

// Tiny PCM WAV reader: RIFF/WAVE with fmt + data chunks, PCM 8/16/24/32-bit integer, 32/64-bit float,
// plain and WAVE_FORMAT_EXTENSIBLE headers. Samples are converted to interleaved float [-1, 1].
class WavReader {
 public:
  WavReader() = default;
  ~WavReader() = default;
  Status open(const std::string& path);
  void close();
  bool isOpen() const { return file_.is_open(); }
  const WavInfo& info() const { return info_; }
  // Reads up to maxFrames samples per channel into `out` (interleaved float). Returns false at end of data.
  // `out->timeSec` and `out->pts` (in samples) are set from the read position.
  bool read(int maxFrames, AudioFrame* out);
  // Position in frames (samples per channel) from the start of the data chunk.
  int64_t position() const { return position_; }
  bool seek(int64_t frame);

 private:
  std::ifstream file_;
  WavInfo info_;
  uint16_t formatTag_ = 0;
  int blockAlign_ = 0;
  std::streamoff dataOffset_ = 0;
  int64_t dataBytes_ = 0;
  int64_t position_ = 0;
};

// Convenience: reads the whole file into one AudioFrame.
Status readWavFile(const std::string& path, AudioFrame* out, WavInfo* info = nullptr);

// Writes interleaved float samples as 16-bit (or 32-bit float) PCM WAV. Used by tests and CLI tools.
Status writeWavFile(const std::string& path, const AudioFrame& frame, bool asFloat = false);

}  // namespace qc
}  // namespace mats
