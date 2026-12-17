// MPEG-DASH MPD model and parser (via mats::Xml) with segment URL generation. Standalone and testable.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace mats {
namespace net {

// ISO 8601 duration "PT1H2M3.5S" / "P1DT2H" -> seconds. Returns false on malformed input.
bool parseIso8601Duration(const std::string& text, double* seconds);
// ISO 8601 date-time "2024-01-01T00:00:00Z" / with fraction / with +hh:mm offset -> ns since epoch (UTC).
bool parseIso8601DateTime(const std::string& text, int64_t* wallNs);
// Expands $RepresentationID$, $Number[%0Nd]$, $Time[%0Nd]$, $Bandwidth[%0Nd]$, $SubNumber$ (-> 0) and $$.
std::string expandDashTemplate(const std::string& tmpl, const std::string& representationId, int64_t number,
                               int64_t time, int64_t bandwidth);

struct DashTimelineEntry {
  int64_t t = -1;   // start time (timescale units), -1 = continue from previous
  int64_t d = 0;    // duration
  int64_t r = 0;    // repeat count (-1 = until next S / period end)
};

struct DashSegmentTemplate {
  bool present = false;
  std::string initialization;   // may contain $RepresentationID$ / $Bandwidth$
  std::string media;
  std::string index;
  int64_t startNumber = 1;
  int64_t timescale = 1;
  int64_t duration = 0;         // in timescale units (0 when a timeline is used)
  int64_t presentationTimeOffset = 0;
  double availabilityTimeOffset = 0;
  std::vector<DashTimelineEntry> timeline;  // SegmentTimeline S entries
  unsigned setMask = 0;         // parser internal: bit per explicitly specified attribute (drives inherit())
  bool hasTimeline() const { return !timeline.empty(); }
  // Merge attributes from a lower level element (Representation over AdaptationSet over Period): attributes
  // not explicitly set on this element are taken from parent; the timeline is inherited when absent here.
  void inherit(const DashSegmentTemplate& parent);
};

struct DashSegmentUrl {           // SegmentList/SegmentURL
  std::string media;              // absolute URL (may be empty -> BaseURL)
  int64_t rangeStart = -1, rangeEnd = -1;  // mediaRange
};

struct DashSegmentList {
  bool present = false;
  std::string initialization;     // absolute
  int64_t initRangeStart = -1, initRangeEnd = -1;
  int64_t timescale = 1;
  int64_t duration = 0;
  int64_t startNumber = 1;
  std::vector<DashSegmentUrl> urls;
  std::vector<DashTimelineEntry> timeline;
};

struct DashSegmentBase {          // single-file representation (indexRange) -> progressive download
  bool present = false;
  std::string indexRange;         // "a-b"
  std::string initRange;          // Initialization range
  int64_t timescale = 1;
  int64_t presentationTimeOffset = 0;
};

struct DashRepresentation {
  std::string id;
  int64_t bandwidth = 0;
  int width = 0, height = 0;
  std::string frameRate;          // "25" / "30000/1001"
  std::string codecs;
  std::string mimeType;
  int audioSamplingRate = 0;
  std::string baseUrl;            // resolved absolute BaseURL applicable to this representation
  DashSegmentTemplate segmentTemplate;  // fully inherited
  DashSegmentList segmentList;
  DashSegmentBase segmentBase;
  double frameRateValue() const;
  bool isSingleFile() const { return !segmentTemplate.present && !segmentList.present; }
};

struct DashAdaptationSet {
  std::string id;
  std::string mimeType;
  std::string codecs;
  std::string contentType;        // "video" / "audio" / "text" (derived from mimeType when absent)
  std::string lang;
  int maxWidth = 0, maxHeight = 0;
  std::string frameRate;
  std::vector<DashRepresentation> representations;
  bool isVideo() const;
  bool isAudio() const;
  bool isTs() const;              // mimeType video/mp2t
  int highestBandwidthIndex(int64_t maxBandwidth = 0) const;  // -1 when none
  int findRepresentation(const std::string& repId) const;
};

struct DashPeriod {
  std::string id;
  double startSec = 0;
  double durationSec = 0;         // 0 = unknown / until next period or MPD end
  std::string baseUrl;
  std::vector<DashAdaptationSet> adaptationSets;
  const DashAdaptationSet* firstVideo() const;
  const DashAdaptationSet* firstAudio() const;
};

struct DashSegmentRef {
  std::string url;
  int64_t rangeStart = -1, rangeEnd = -1;
  int64_t number = 0;             // $Number$
  int64_t time = 0;               // $Time$ (timescale units, includes presentationTimeOffset handling as written in MPD)
  double startSec = 0;            // start within the period (seconds, PTO removed)
  double durationSec = 0;
};

struct DashMpd {
  bool dynamic = false;           // type="dynamic"
  std::string profiles;
  int64_t availabilityStartTimeNs = 0;  // 0 when absent
  int64_t publishTimeNs = 0;
  double minimumUpdatePeriodSec = 0;
  double mediaPresentationDurationSec = 0;
  double timeShiftBufferDepthSec = 0;
  double suggestedPresentationDelaySec = 0;
  double minBufferTimeSec = 0;
  double maxSegmentDurationSec = 0;
  std::string location;           // MPD@Location child
  std::string baseUrl;            // top level resolved BaseURL
  std::vector<DashPeriod> periods;
  std::string mpdUrl;

  static bool parse(const std::string& text, const std::string& mpdUrl, DashMpd* out, std::string* error = nullptr);

  // Initialisation segment URL for a representation ("" when none / single-file without init range).
  static std::string initUrl(const DashRepresentation& rep, int64_t* rangeStart = nullptr, int64_t* rangeEnd = nullptr);
  // Media segments of a representation whose start time lies in [fromSec, toSec) (period relative seconds).
  // For SegmentTemplate without timeline the list is generated from duration; toSec <= 0 means "all known"
  // (bounded by the period duration, or 1 segment past fromSec for open-ended dynamic periods).
  static std::vector<DashSegmentRef> segments(const DashPeriod& period, const DashRepresentation& rep,
                                              double fromSec, double toSec);
  // Average/first segment duration in seconds (0 unknown).
  static double segmentDurationSec(const DashRepresentation& rep);
  // Period duration (from @duration, next period start or MPD duration), 0 when open ended.
  double periodDurationSec(size_t periodIndex) const;
  // End of the last SegmentTimeline segment of a representation (period relative seconds, PTO removed);
  // -1 when the representation has no timeline or the last S element repeats open-endedly (r = -1).
  static double timelineEndSec(const DashRepresentation& rep);
  // Live edge of a dynamic MPD at wall time nowNs (period relative seconds) minus the presentation delay
  // (delaySec <= 0 -> suggestedPresentationDelay or 3 x segment duration). The available end is the time since
  // availabilityStartTime, capped by the SegmentTimeline end when the representation has a timeline (stale
  // MPDs / clock skew); without availabilityStartTime the timeline end alone is used. 0 for static MPDs.
  double liveEdgeSec(size_t periodIndex, const DashRepresentation& rep, int64_t nowWallNs, double delaySec) const;
};

}  // namespace net
}  // namespace mats
