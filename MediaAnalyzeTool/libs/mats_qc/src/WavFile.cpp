#include "mats/qc/WavFile.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "mats/core/StringUtil.h"

namespace mats {
namespace qc {

namespace {
constexpr uint16_t kFormatPcm = 1;
constexpr uint16_t kFormatIeeeFloat = 3;
constexpr uint16_t kFormatExtensible = 0xFFFE;

uint32_t rd32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }
uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
void wr32(std::vector<uint8_t>& b, uint32_t v) {
  b.push_back(uint8_t(v & 0xFF));
  b.push_back(uint8_t((v >> 8) & 0xFF));
  b.push_back(uint8_t((v >> 16) & 0xFF));
  b.push_back(uint8_t((v >> 24) & 0xFF));
}
void wr16(std::vector<uint8_t>& b, uint16_t v) {
  b.push_back(uint8_t(v & 0xFF));
  b.push_back(uint8_t((v >> 8) & 0xFF));
}
}  // namespace

Status WavReader::open(const std::string& path) {
  close();
  file_.open(path, std::ios::binary);
  if (!file_) return Status::Error("cannot open " + path);
  uint8_t hdr[12];
  if (!file_.read(reinterpret_cast<char*>(hdr), 12)) return Status::Error("not a WAV file (short header)");
  if (std::memcmp(hdr, "RIFF", 4) != 0 && std::memcmp(hdr, "RF64", 4) != 0) return Status::Error("not a RIFF file");
  if (std::memcmp(hdr + 8, "WAVE", 4) != 0) return Status::Error("not a WAVE file");
  bool haveFmt = false;
  int64_t rf64DataSize = -1;
  while (true) {
    uint8_t ch[8];
    if (!file_.read(reinterpret_cast<char*>(ch), 8)) break;
    uint32_t size = rd32(ch + 4);
    std::streamoff chunkStart = file_.tellg();
    if (std::memcmp(ch, "ds64", 4) == 0 && size >= 28) {
      std::vector<uint8_t> b(size);
      if (!file_.read(reinterpret_cast<char*>(b.data()), std::streamsize(size))) return Status::Error("truncated ds64 chunk");
      rf64DataSize = int64_t(rd32(b.data() + 8)) | (int64_t(rd32(b.data() + 12)) << 32);
    } else if (std::memcmp(ch, "fmt ", 4) == 0) {
      if (size < 16) return Status::Error("fmt chunk too small");
      std::vector<uint8_t> b(size);
      if (!file_.read(reinterpret_cast<char*>(b.data()), std::streamsize(size))) return Status::Error("truncated fmt chunk");
      formatTag_ = rd16(b.data());
      info_.channels = rd16(b.data() + 2);
      info_.sampleRate = int(rd32(b.data() + 4));
      blockAlign_ = rd16(b.data() + 12);
      info_.bitsPerSample = rd16(b.data() + 14);
      if (formatTag_ == kFormatExtensible) {
        if (size < 40) return Status::Error("WAVE_FORMAT_EXTENSIBLE fmt chunk too small");
        info_.channelLayout = rd32(b.data() + 20);
        // SubFormat GUID: first two bytes hold the actual format tag
        formatTag_ = rd16(b.data() + 24);
      }
      info_.isFloat = (formatTag_ == kFormatIeeeFloat);
      if (formatTag_ != kFormatPcm && formatTag_ != kFormatIeeeFloat) return Status::Error(strf("unsupported WAV format tag 0x%04X", formatTag_));
      if (info_.channels <= 0 || info_.sampleRate <= 0) return Status::Error("invalid WAV format (channels/sample rate)");
      if (info_.isFloat && info_.bitsPerSample != 32 && info_.bitsPerSample != 64) return Status::Error("unsupported float WAV bit depth");
      if (!info_.isFloat && info_.bitsPerSample != 8 && info_.bitsPerSample != 16 && info_.bitsPerSample != 24 && info_.bitsPerSample != 32)
        return Status::Error(strf("unsupported PCM bit depth %d", info_.bitsPerSample));
      if (blockAlign_ <= 0) blockAlign_ = info_.channels * (info_.bitsPerSample / 8);
      haveFmt = true;
    } else if (std::memcmp(ch, "data", 4) == 0) {
      dataOffset_ = chunkStart;
      dataBytes_ = (size == 0xFFFFFFFFu && rf64DataSize >= 0) ? rf64DataSize : int64_t(size);
      // clamp to the physical file size
      file_.seekg(0, std::ios::end);
      std::streamoff fileEnd = file_.tellg();
      if (fileEnd > dataOffset_ && dataBytes_ > int64_t(fileEnd - dataOffset_)) dataBytes_ = int64_t(fileEnd - dataOffset_);
      break;
    } else {
      file_.seekg(std::streamoff(size), std::ios::cur);
    }
    if (size & 1) file_.seekg(1, std::ios::cur);  // RIFF chunks are word aligned
    if (!file_) break;
  }
  if (!haveFmt) return Status::Error("WAV file has no fmt chunk");
  if (dataOffset_ == 0) return Status::Error("WAV file has no data chunk");
  file_.clear();
  info_.frameCount = dataBytes_ / blockAlign_;
  position_ = 0;
  file_.seekg(dataOffset_);
  return Status::Ok();
}

void WavReader::close() {
  if (file_.is_open()) file_.close();
  info_ = WavInfo();
  formatTag_ = 0;
  blockAlign_ = 0;
  dataOffset_ = 0;
  dataBytes_ = 0;
  position_ = 0;
}

bool WavReader::seek(int64_t frame) {
  if (!file_.is_open() || frame < 0 || frame > info_.frameCount) return false;
  file_.clear();
  file_.seekg(dataOffset_ + std::streamoff(frame * blockAlign_));
  position_ = frame;
  return bool(file_);
}

bool WavReader::read(int maxFrames, AudioFrame* out) {
  if (!out || !file_.is_open() || maxFrames <= 0) return false;
  int64_t remaining = info_.frameCount - position_;
  if (remaining <= 0) return false;
  int frames = int(std::min<int64_t>(remaining, maxFrames));
  std::vector<uint8_t> raw(size_t(frames) * size_t(blockAlign_));
  file_.read(reinterpret_cast<char*>(raw.data()), std::streamsize(raw.size()));
  std::streamsize got = file_.gcount();
  if (got <= 0) return false;
  frames = int(got / blockAlign_);
  if (frames <= 0) return false;

  out->sampleRate = info_.sampleRate;
  out->channels = info_.channels;
  out->nbSamples = frames;
  out->channelLayout = info_.channelLayout;
  out->pts = position_;
  out->timeSec = double(position_) / info_.sampleRate;
  out->streamIndex = 0;
  out->samples.resize(size_t(frames) * size_t(info_.channels));
  const int bytesPer = info_.bitsPerSample / 8;
  const int ch = info_.channels;
  for (int f = 0; f < frames; ++f) {
    const uint8_t* p = raw.data() + size_t(f) * size_t(blockAlign_);
    for (int c = 0; c < ch; ++c) {
      const uint8_t* s = p + size_t(c) * size_t(bytesPer);
      float v = 0.0f;
      if (info_.isFloat) {
        if (bytesPer == 4) {
          uint32_t u = rd32(s);
          std::memcpy(&v, &u, 4);
        } else {
          uint64_t u = uint64_t(rd32(s)) | (uint64_t(rd32(s + 4)) << 32);
          double d;
          std::memcpy(&d, &u, 8);
          v = float(d);
        }
      } else {
        switch (bytesPer) {
          case 1: v = (float(s[0]) - 128.0f) / 128.0f; break;
          case 2: v = float(int16_t(rd16(s))) / 32768.0f; break;
          case 3: {
            int32_t i = int32_t((uint32_t(s[0]) << 8) | (uint32_t(s[1]) << 16) | (uint32_t(s[2]) << 24)) >> 8;
            v = float(i) / 8388608.0f;
            break;
          }
          default: v = float(int32_t(rd32(s))) / 2147483648.0f; break;
        }
      }
      out->samples[size_t(f) * size_t(ch) + size_t(c)] = v;
    }
  }
  position_ += frames;
  return true;
}

Status readWavFile(const std::string& path, AudioFrame* out, WavInfo* info) {
  if (!out) return Status::Error("null output");
  WavReader r;
  Status st = r.open(path);
  if (!st.ok()) return st;
  if (info) *info = r.info();
  AudioFrame all;
  all.sampleRate = r.info().sampleRate;
  all.channels = r.info().channels;
  all.channelLayout = r.info().channelLayout;
  all.pts = 0;
  all.timeSec = 0.0;
  all.streamIndex = 0;
  all.samples.reserve(size_t(std::max<int64_t>(0, r.info().frameCount)) * size_t(all.channels));
  AudioFrame chunk;
  while (r.read(65536, &chunk)) {
    all.samples.insert(all.samples.end(), chunk.samples.begin(), chunk.samples.end());
    all.nbSamples += chunk.nbSamples;
  }
  *out = std::move(all);
  return Status::Ok();
}

Status writeWavFile(const std::string& path, const AudioFrame& frame, bool asFloat) {
  if (frame.channels <= 0 || frame.sampleRate <= 0) return Status::Error("invalid audio frame");
  const int bytesPer = asFloat ? 4 : 2;
  const uint32_t dataSize = uint32_t(size_t(frame.nbSamples) * size_t(frame.channels) * size_t(bytesPer));
  std::vector<uint8_t> b;
  b.reserve(44 + dataSize);
  b.insert(b.end(), {'R', 'I', 'F', 'F'});
  wr32(b, 36 + dataSize);
  b.insert(b.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
  wr32(b, 16);
  wr16(b, asFloat ? kFormatIeeeFloat : kFormatPcm);
  wr16(b, uint16_t(frame.channels));
  wr32(b, uint32_t(frame.sampleRate));
  wr32(b, uint32_t(frame.sampleRate * frame.channels * bytesPer));
  wr16(b, uint16_t(frame.channels * bytesPer));
  wr16(b, uint16_t(bytesPer * 8));
  b.insert(b.end(), {'d', 'a', 't', 'a'});
  wr32(b, dataSize);
  const size_t n = size_t(frame.nbSamples) * size_t(frame.channels);
  for (size_t i = 0; i < n && i < frame.samples.size(); ++i) {
    float v = frame.samples[i];
    if (asFloat) {
      uint32_t u;
      std::memcpy(&u, &v, 4);
      wr32(b, u);
    } else {
      float c = std::max(-1.0f, std::min(1.0f, v));
      int s = int(std::lround(c * 32767.0f));
      wr16(b, uint16_t(int16_t(s)));
    }
  }
  std::ofstream f(path, std::ios::binary);
  if (!f) return Status::Error("cannot write " + path);
  f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
  return f ? Status::Ok() : Status::Error("write failed: " + path);
}

}  // namespace qc
}  // namespace mats
