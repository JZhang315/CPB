// Inputs of the Video Quality Estimator (Stream A, Stream B, RAW reference): a raw YUV / Y4M file read through
// mats_yuv (explicit format + start offset) or any FFmpeg readable file decoded through mats_media.
// FrameReader gives random access by display index on top of both (raw: direct; decoded: sequential decode with a
// small cache, seeks for large jumps). Not thread safe: use one reader per thread.
#pragma once
#include <QString>
#include <cstdint>
#include <memory>

#include "mats/core/Frame.h"
#include "mats/core/FrameSource.h"
#include "mats/core/Status.h"
#include "mats/yuv/YuvFormat.h"

namespace mats::gui::vq {

struct InputSpec {
  QString path;
  bool raw = false;              // raw YUV / Y4M file (mats_yuv)
  mats::yuv::YuvFormat yuv;      // when raw
  int frameOffset = 0;           // frames skipped at the start (alignment)
  bool isSet() const { return !path.isEmpty(); }
  QString describe() const;      // "320x240 yuv420p 25 fps" / "FFmpeg decode"
};

// File name based decision (yuv, y4m, raw, rgb, nv12, i420 ... extensions).
bool looksLikeRawVideo(const QString& path);
// Raw: format from the Y4M header / file name, else `fallback`, else 1920x1080 yuv420p.
InputSpec makeInputSpec(const QString& path, const mats::yuv::YuvFormat* fallback = nullptr);
// FFmpeg based decoding (mats_media) is compiled in.
bool mediaDecodingAvailable();

class FrameReader {
 public:
  FrameReader();
  ~FrameReader();
  FrameReader(const FrameReader&) = delete;
  FrameReader& operator=(const FrameReader&) = delete;

  mats::Status open(const InputSpec& spec);
  void close();
  bool isOpen() const;
  const InputSpec& spec() const;
  const mats::MediaDescriptor& descriptor() const;
  int width() const;
  int height() const;
  mats::PixelFormat pixelFormat() const;
  double fps() const;
  int64_t frameCount() const;  // after the offset; -1 when unknown

  // Random access by display index (0 = first frame after the offset). Keeps a small cache of recent frames.
  mats::Status readFrame(int64_t index, mats::VideoFrame* out);
  // Sequential read (metric runs): next frame after the offset; false at the end.
  bool next(mats::VideoFrame* out);

 private:
  struct Impl;
  std::unique_ptr<Impl> d;
};

}  // namespace mats::gui::vq
