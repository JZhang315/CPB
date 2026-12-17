#pragma once
#include <optional>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/core/Status.h"

namespace mats {
namespace qc {

// Delivery / QC profile loaded from JSON (schema: docs/QC_PROFILE_SCHEMA.md).
// Empty vectors and unset optionals mean "not constrained".
struct QcProfile {
  struct Resolution {
    int width = 0;
    int height = 0;
  };
  struct ResolutionRange {
    int minWidth = 0, maxWidth = 0, minHeight = 0, maxHeight = 0;  // 0 = unconstrained
  };
  struct Container {
    std::vector<std::string> allowed;  // "mpegts", "mp4", "mov", "matroska", "mxf"...
  };
  struct Video {
    bool required = true;
    std::vector<std::string> codecs;    // "h264", "hevc", "mpeg2video", "av1", "vvc", "prores"...
    std::vector<std::string> profiles;  // substrings of the codec profile name ("High", "Main 10")
    std::optional<double> maxLevel;     // decimal codec level (4.1, 5.1); H.264/HEVC level_idc are converted
    std::vector<Resolution> resolutions;
    std::vector<ResolutionRange> resolutionRanges;
    std::vector<double> frameRates;
    double frameRateTolerance = 0.01;
    std::string scanType = "any";  // progressive | interlaced | any
    std::vector<int> bitDepths;
    std::vector<std::string> chromaFormats;  // "4:2:0", "4:2:2", "4:4:4"
    std::optional<double> bitrateMinKbps, bitrateMaxKbps;
    std::optional<int> maxGop;
    std::vector<int> colorPrimaries, colorTransfer, colorMatrix;  // ISO/IEC 23001-8 codes
    std::optional<double> durationMinSec, durationMaxSec;
  };
  struct Loudness {
    std::optional<double> targetLufs, toleranceLu, maxTruePeakDbtp, maxLra, maxShortTermLufs, maxMomentaryLufs;
  };
  struct Silence {
    std::optional<double> maxDurationSec, startMaxSec, endMaxSec;
  };
  struct Clipping {
    std::optional<int> maxCount;
  };
  struct Audio {
    bool required = true;
    std::vector<std::string> codecs;  // "aac", "ac3", "eac3", "mp2", "mp3", "opus", "pcm_s16le"...
    std::vector<int> channels;
    std::vector<int> sampleRates;
    std::vector<int> bitDepths;
    std::optional<double> bitrateMinKbps, bitrateMaxKbps;
    Loudness loudness;
    Silence silence;
    Clipping clipping;
  };
  struct Black {
    std::optional<double> maxDurationSec, startMaxSec, endMaxSec;
    std::optional<double> lumaThreshold;  // detector threshold override (fraction 0..1)
  };
  struct Freeze {
    std::optional<double> maxDurationSec;
  };
  struct Levels {
    std::optional<double> maxIllegalFraction;
  };
  struct Letterbox {
    bool allowed = true;
  };
  // Aspect ratio / active picture area checks (AspectDetector). Disabled unless "enabled": true.
  struct Aspect {
    bool enabled = false;
    std::optional<double> minDurationSec;  // errors shorter than this are ignored (detector default 2 s)
    bool allowLetterbox = true;
    bool allowPillarbox = true;
    bool isDefault() const { return !enabled && !minDurationSec && allowLetterbox && allowPillarbox; }
  };
  struct Detectors {
    Black black;
    Freeze freeze;
    Levels levels;
    Letterbox letterbox;
    Aspect aspect;
  };
  struct Timing {
    std::optional<double> avSyncMaxMs, durationMatchMs;
  };

  std::string name;
  std::string description;
  std::string version;
  Container container;
  Video video;
  Audio audio;
  Detectors detectors;
  Timing timing;
  bool hasVideoSection = false;  // JSON contained a "video" object
  bool hasAudioSection = false;
  std::string sourcePath;        // file it was loaded from (informational)

  Status load(const std::string& path);
  Status save(const std::string& path) const;
  Status fromJson(const Json& j);  // validates structure (types, unknown keys) and values
  Json toJson() const;
  Status validate() const;         // semantic checks on the loaded values
  // Structural validation without building a profile.
  static Status validateSchema(const Json& j);
};

}  // namespace qc
}  // namespace mats
