// Applies the application theme: Fusion style + QPalette + the matching .qss from resources.
#pragma once
#include <QColor>
#include <QObject>
#include <QPalette>
#include <QString>
#include <QStringList>

namespace mats::gui {

class ThemeManager : public QObject {
  Q_OBJECT
 public:
  static ThemeManager& instance();

  static QStringList availableThemes();          // {"dark", "light"}
  static QString defaultTheme();                 // "dark"
  // Applies the theme to the QApplication (style sheet + palette). Unknown names fall back to the default.
  void apply(const QString& name);
  QString current() const { return current_; }
  bool isDark() const { return current_ != QLatin1String("light"); }

  // Semantic colours for custom painted widgets (plots, meters, LEDs...).
  QColor background() const;        // widget canvas background
  QColor panel() const;             // slightly raised panel background
  QColor foreground() const;        // primary text
  QColor mutedForeground() const;   // secondary text / grid labels
  QColor grid() const;              // grid lines
  QColor accent() const;            // selection / highlight
  QColor iconColor() const;         // monochrome icon colour
  QColor ok() const;
  QColor warning() const;
  QColor error() const;
  QColor critical() const;
  QColor info() const;
  // Categorical series palette (8 entries) suitable for both themes.
  QColor seriesColor(int index) const;

 signals:
  void themeChanged(const QString& name);

 private:
  ThemeManager() = default;
  static QPalette darkPalette();
  static QPalette lightPalette();
  QString current_;
};

}  // namespace mats::gui
