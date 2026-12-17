// Native HLS input: master/media playlist handling, variant selection, live refresh, sequential segment
// download, init segments (fMP4) delivered once, QoS events. Encryption is reported, not decrypted.
#pragma once
#include <memory>
#include <string>

#include "mats/core/Json.h"
#include "mats/net/HlsPlaylist.h"
#include "mats/net/InputSource.h"

namespace mats {
namespace net {

struct HlsStats {
  bool live = false;
  int variantIndex = -1;
  int64_t variantBandwidth = 0;
  std::string variantUri;
  int variantSwitches = 0;
  uint64_t segmentsDownloaded = 0;
  uint64_t bytesDownloaded = 0;
  int64_t currentMediaSequence = -1;
  double lastSegmentDurationSec = 0;
  double lastDownloadMs = 0;
  double downloadRatio = 0;     // segment duration / download time (> 1 = faster than real time)
  double minDownloadRatio = 0;
  double bufferSec = 0;         // sum of durations of segments known but not yet delivered
  uint64_t playlistReloads = 0;
  uint64_t playlistErrors = 0;
  uint64_t segmentErrors = 0;
  uint64_t stalls = 0;
  uint64_t discontinuities = 0;
  uint64_t initSegments = 0;
  bool encrypted = false;
  double targetDuration = 0;
  int64_t mediaSequence = 0;    // of the current playlist
  bool endList = false;
  Json toJson() const;
};

class HlsSource : public InputSource {
 public:
  // url: http(s)://.../x.m3u8?variant=&maxbandwidth=&livestart=&conntimeout=&readtimeout=&verify=
  explicit HlsSource(const std::string& url, const SourceOptions& options = SourceOptions());
  ~HlsSource() override;

  Status open() override;
  void close() override;
  void interrupt() override;
  Status read(DataChunk* chunk, int timeoutMs) override;
  std::string description() const override;
  bool isNetwork() const override { return true; }
  bool isLive() const override;

  HlsStats hlsStats() const;                  // thread-safe copy
  const HlsPlaylist& masterPlaylist() const;  // empty when the URL was a media playlist (reading thread only)
  const HlsPlaylist& mediaPlaylist() const;   // current media playlist (reading thread only)
  int selectedVariant() const;                // thread-safe
  // Switches to another variant of the master playlist at the next segment boundary (Event hls_variant_switch).
  // Thread-safe.
  Status selectVariant(int index);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace net
}  // namespace mats
