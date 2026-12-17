// QPainter rendering of all mosaic tile types (video, clocks, radio list, teletext, subtitles, ETR 290, text/logo,
// alarm summary). Stateless; the wall calls paintTile() for every dirty tile.
#pragma once
#include <QDateTime>
#include <QRect>

#include "modules/mosaic/model/MosaicModel.h"

class QPainter;

namespace mats::gui::mosaic {

struct TilePaintContext {
  const MosaicModel* model = nullptr;
  QDateTime now;
  bool blinkPhase = true;     // alarm banners alternate when blinking is enabled
  bool blinkEnabled = true;
  bool listening = false;     // audio of this tile is being monitored
  bool solo = false;
};

void paintTile(QPainter& p, const QRect& r, const TileConfig& tile, const TilePaintContext& ctx);

}  // namespace mats::gui::mosaic
