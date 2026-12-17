// Demo content for the Stream Analyzer workspace until mats_ts / mats_codec / mats_media are wired: a DVB-T2 style
// multiplex (TS ID 1010) with 3 HD services, German audio / teletext / subtitle / AIT / DSM-CC PIDs, complete PSI/SI
// sections with valid CRCs, EIT p/f + schedule, teletext pages, audio levels, GOP structure, thumbnails and bitrate.
// Nothing here is used by real analysis paths.
#pragma once
#include <QDateTime>

namespace mats::gui::sa {

class AnalyzerModel;

class DemoData {
 public:
  // Replaces the model content with the static part of the demo multiplex (time base `now`, UTC).
  static void populate(AnalyzerModel* model, const QDateTime& now);
  // Advances the dynamic part by one timeslice (`tick` counts from 0, `sliceSec` = timeslice length):
  // bitrate/PCR samples, audio levels + loudness, new GOP pictures, thumbnails, status.
  static void tick(AnalyzerModel* model, int tick, double sliceSec);
};

}  // namespace mats::gui::sa
