// HLS (RFC 8216 + low-latency extensions recognised) playlist parser. Standalone and unit-testable.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace mats {
namespace net {

struct HlsVariant {
  std::string uri;              // absolute
  int64_t bandwidth = 0;
  int64_t averageBandwidth = 0;
  std::string codecs;
  int width = 0, height = 0;    // RESOLUTION
  double frameRate = 0;
  std::string audioGroup;       // AUDIO
  std::string subtitlesGroup;   // SUBTITLES
  std::string closedCaptions;
  std::string videoRange;
  std::string hdcpLevel;
  bool iFrameOnly = false;      // from EXT-X-I-FRAME-STREAM-INF
};

struct HlsRendition {           // EXT-X-MEDIA
  std::string type;             // AUDIO / VIDEO / SUBTITLES / CLOSED-CAPTIONS
  std::string groupId;
  std::string name;
  std::string language;
  std::string uri;              // absolute, may be empty
  bool isDefault = false;
  bool autoselect = false;
  bool forced = false;
  std::string characteristics;
  std::string channels;
  std::string instreamId;
};

struct HlsKey {                 // EXT-X-KEY
  std::string method;           // NONE / AES-128 / SAMPLE-AES / SAMPLE-AES-CTR
  std::string uri;
  std::string iv;
  std::string keyFormat;
  std::string keyFormatVersions;
};

struct HlsSegment {
  std::string uri;              // absolute
  double duration = 0;          // EXTINF seconds
  std::string title;
  int64_t mediaSequence = 0;    // derived from EXT-X-MEDIA-SEQUENCE + index
  int64_t discontinuitySequence = 0;
  bool discontinuity = false;   // EXT-X-DISCONTINUITY precedes this segment
  int64_t byteRangeLength = -1; // EXT-X-BYTERANGE
  int64_t byteRangeOffset = -1;
  std::string mapUri;           // EXT-X-MAP (absolute), empty when none
  int64_t mapByteRangeLength = -1;
  int64_t mapByteRangeOffset = -1;
  std::string programDateTime;  // EXT-X-PROGRAM-DATE-TIME (ISO 8601 string as written)
  bool encrypted = false;       // key method != NONE
  HlsKey key;
  bool gap = false;             // EXT-X-GAP
  int64_t bitrate = 0;          // EXT-X-BITRATE (kbit/s)
};

struct HlsPlaylist {
  bool isMaster = false;
  int version = 1;
  bool independentSegments = false;
  // master
  std::vector<HlsVariant> variants;
  std::vector<HlsRendition> renditions;
  std::vector<std::string> sessionData;   // raw EXT-X-SESSION-DATA attribute lists
  // media
  double targetDuration = 0;
  int64_t mediaSequence = 0;
  int64_t discontinuitySequence = 0;
  bool endList = false;
  std::string playlistType;     // "VOD" / "EVENT" / ""
  bool iFramesOnly = false;
  bool hasEncryption = false;
  bool lowLatency = false;      // EXT-X-SERVER-CONTROL / EXT-X-PART / EXT-X-PRELOAD-HINT / EXT-X-PART-INF seen
  double partTargetDuration = 0;
  int partCount = 0;            // EXT-X-PART tags seen (ignored otherwise)
  std::vector<HlsSegment> segments;
  std::string baseUrl;
  std::vector<std::string> unknownTags;  // for diagnostics

  // Parses a playlist text. URIs are resolved against baseUrl (the playlist URL). Returns false if
  // the text does not start with #EXTM3U or is otherwise unusable (error message in *error).
  static bool parse(const std::string& text, const std::string& baseUrl, HlsPlaylist* out,
                    std::string* error = nullptr);
  // Parses an attribute list ('KEY=value,KEY2="quoted,value"') -> map (keys upper case, quotes stripped).
  static std::map<std::string, std::string> parseAttributes(const std::string& list);

  double totalDuration() const;
  int64_t lastMediaSequence() const;  // -1 when no segments
  const HlsSegment* findBySequence(int64_t mediaSequence) const;
  // Index of the variant with the highest BANDWIDTH not exceeding maxBandwidth (0 = unlimited); -1 when none.
  int selectVariant(int64_t maxBandwidth = 0) const;
};

}  // namespace net
}  // namespace mats
