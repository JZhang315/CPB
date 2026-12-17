// Demo content for the DVB Monitor until mats_monitor is wired: 4 inputs (DVB-C / DVB-S / IP) with ~40 programs,
// thumbnails, alarm history, NR video quality, loudness and ETR 290 counters. Not used by real analysis paths.
#pragma once

namespace mats::gui::monitor {

class MonitorModel;

class MonitorDemo {
 public:
  static void populate(MonitorModel* model);
  static void tick(MonitorModel* model, int tick);  // ~1 Hz
};

}  // namespace mats::gui::monitor
