// Demo content for the mosaic until mats_media / mats_qc / mats_ts are wired: ~40 simulated services (TV + radio) with
// animated synthetic pictures, random audio levels, EIT now/next, subtitles/teletext and cycling alarms; plus the
// built-in wall presets (2x2, 3x3, 4x4, 1+5, 2+8, broadcast wall). Nothing here is used by real analysis paths.
#pragma once
#include <QHash>
#include <QImage>
#include <QStringList>
#include <QVector>

#include "modules/mosaic/model/MosaicModel.h"

namespace mats::gui::mosaic {

class MosaicDemo {
 public:
  static QStringList presetNames();
  static WallLayout preset(const QString& name);  // unknown -> broadcast wall
  static QString broadcastWallName();

  explicit MosaicDemo(MosaicModel* model);
  void populate();       // channels + EIT + ETR 290 inputs + first pictures + a few alarms
  void tick(int frame);  // call at ~12.5 Hz: levels every tick, pictures staggered, alarms cycle every few seconds

 private:
  QImage picture(int channelIndex, int frame);
  MosaicModel* model_;
  QVector<QImage> bases_;
  struct ActiveAlarm {
    QString id;
    AlarmType type;
    int until;
  };
  QVector<ActiveAlarm> alarms_;
};

}  // namespace mats::gui::mosaic
