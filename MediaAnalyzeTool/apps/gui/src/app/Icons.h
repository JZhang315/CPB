// Theme-aware icon provider: renders the monochrome SVGs from resources/icons with the current theme's
// icon colour (the SVGs use the token colour #c8ccd4 which is replaced before rendering).
#pragma once
#include <QColor>
#include <QIcon>
#include <QString>

namespace mats::gui {

class Icons {
 public:
  // Icon by resource base name, e.g. "open" -> :/icons/open.svg. Returns a null icon (no warning) if missing.
  static QIcon icon(const QString& name);
  // Same, but with an explicit colour (used for e.g. coloured status icons).
  static QIcon icon(const QString& name, const QColor& color);
  // Pixmap at a given size (logical pixels; device pixel ratio handled).
  static QPixmap pixmap(const QString& name, int size, const QColor& color);
  // The multi-colour application icon.
  static QIcon appIcon();
  static bool exists(const QString& name);
  static void invalidateCache();
};

}  // namespace mats::gui
