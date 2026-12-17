// Native basic MPEG-DASH input (DASH-IF live/VoD): MPD fetch/refresh, representation selection, init +
// media segment delivery as DataChunks (hint FMP4, or TS for video/mp2t), QoS events.
// Supported: SegmentTemplate ($Number$/$Time$, SegmentTimeline), SegmentList, SegmentBase/BaseURL single files,
// multi-period static MPDs (periods played in order), dynamic MPDs (MPD@minimumUpdatePeriod refresh, live edge
// from availabilityStartTime and/or the SegmentTimeline end, MPD@Location). Not supported (roadmap): UTCTiming
// clock sync, DRM (ContentProtection is ignored, encrypted segments are delivered as is), adaptive bitrate
// switching (one video + one audio representation chosen at open), xlink, subtitles/text tracks.
#pragma once
#include <memory>
#include <string>

#include "mats/core/Json.h"
#include "mats/net/DashMpd.h"
#include "mats/net/InputSource.h"

namespace mats {
namespace net {

struct DashStats {
  bool dynamic = false;
  std::string videoRepresentation;
  std::string audioRepresentation;
  int64_t videoBandwidth = 0;
  int64_t audioBandwidth = 0;
  uint64_t segmentsDownloaded = 0;
  uint64_t bytesDownloaded = 0;
  int64_t lastSegmentNumber = -1;
  double lastSegmentDurationSec = 0;
  double lastDownloadMs = 0;
  double downloadRatio = 0;      // segment duration / download time
  uint64_t mpdReloads = 0;
  uint64_t mpdErrors = 0;
  uint64_t segmentErrors = 0;
  uint64_t stalls = 0;
  double liveEdgeSec = 0;        // last computed live edge (period relative)
  double positionSec = 0;        // start time of the last delivered media segment
  int periodIndex = 0;
  Json toJson() const;
};

class DashSource : public InputSource {
 public:
  // url: http(s)://.../x.mpd?video=<repId>&audio=<repId|none>&maxbandwidth=&delay=&conntimeout=&readtimeout=&verify=
  explicit DashSource(const std::string& url, const SourceOptions& options = SourceOptions());
  ~DashSource() override;

  Status open() override;
  void close() override;
  void interrupt() override;
  Status read(DataChunk* chunk, int timeoutMs) override;
  std::string description() const override;
  bool isNetwork() const override { return true; }
  bool isLive() const override;

  DashStats dashStats() const;  // thread-safe copy
  const DashMpd& mpd() const;   // current MPD (reading thread only)

 private:
  struct Impl;
  Status fetchMpd(bool initial);
  Status selectTracks(size_t periodIndex, bool keepPositions);
  bool advancePeriod();
  bool refillQueues();
  Status startDownload(size_t trackIndex, bool init);
  Status pumpDownload(DataChunk* chunk, int timeoutMs, bool* delivered);
  void finishDownload(bool ok, const std::string& error);
  std::unique_ptr<Impl> impl_;
};

}  // namespace net
}  // namespace mats
