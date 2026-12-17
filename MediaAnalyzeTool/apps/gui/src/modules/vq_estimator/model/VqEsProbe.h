// Encoded stream probe shared by the Video Quality Estimator (Stream A / B panels, frame-size bars) and the Stream
// Compare module: runs mats::codec::VideoEsAnalyzer over a raw elementary stream (.264/.265/.266/.ivf/.obu/.m2v,
// native parser) or over the video packets of a container (mats_media demux; AVCC/HVCC length-prefixed packets are
// converted to Annex B with the parameter sets of the avcC/hvcC record found by mats_container).
// Collects per picture type/size/QP in display order, StreamStats, GOP stats, the header tree and the encoder
// parameter list. When a block parser is available (HEVC: HevcBlockParser, H.264: H264BlockParser; detected with
// __has_include), the "distribution (bits)" per syntax element / class is estimated over the first pictures.
// Qt-free except for QString; safe to call from a worker thread.
#pragma once
#include <QString>
#include <atomic>
#include <cstdint>
#include <functional>
#include <limits>
#include <vector>

#include "mats/codec/CodecCommon.h"
#include "mats/codec/StreamStats.h"
#include "mats/codec/VideoEsAnalyzer.h"
#include "mats/core/Json.h"

namespace mats::gui::vq {

struct EsPicture {
  int64_t decodeIndex = 0;
  int64_t displayIndex = -1;
  char type = '?';
  int64_t bytes = 0;
  double qp = -1.0;
};

struct EsDistribution {
  QString name;
  double bits = 0.0;
};

struct EsProbeResult {
  bool ok = false;
  QString error;
  QString path;
  QString inputMode;          // "elementary stream (native parser)" / "container demux (FFmpeg)"
  QString container;          // FFmpeg container name for demuxed inputs
  QString codec;              // short name: "h264", "hevc", ...
  QString codecLong;          // "H.264 / MPEG-4 AVC"
  QString codecDisplay;       // "AVC/H.264", "HEVC/H.265", ...
  QString profile, level, chroma, codingMode, declaredBitrate;
  int width = 0, height = 0, bitDepth = 8;
  double fps = 0.0;
  double durationSec = 0.0;
  double containerDurationSec = 0.0;
  std::vector<EsPicture> pictures;  // shown pictures in display order
  mats::codec::StreamStats stats;
  mats::codec::GopStats gop;
  mats::Json headers;
  mats::codec::NameValueList params;
  // syntax element bit distribution (empty when no block parser is available for the codec)
  std::vector<EsDistribution> distribution;
  double distributionTotalBits = 0.0;
  int distributionPictures = 0;
  QString distributionNote;
  double ePsnr = std::numeric_limits<double>::quiet_NaN();  // bitstream estimate from the average QP

  // "[AVC/H.264 "High" 4:2:0 1280 x 720 25,00fps]"
  QString summaryLine() const;
};

using ProbeProgress = std::function<void(double fraction)>;

// Analyses the whole stream (cancel is polled between chunks). Never throws.
EsProbeResult probeEncodedStream(const QString& path, const std::atomic<bool>* cancel = nullptr, const ProbeProgress& progress = ProbeProgress());
// True when a block level parser is compiled in for at least one codec (HEVC and/or H.264).
bool blockDistributionAvailable();
QString codecDisplayName(const QString& shortName);

}  // namespace mats::gui::vq
