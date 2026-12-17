#include "app/ThemeManager.h"

#include <QApplication>
#include <QFile>
#include <QStyleFactory>
#include <QTextStream>

#include "app/Icons.h"

namespace mats::gui {

ThemeManager& ThemeManager::instance() {
  static ThemeManager mgr;
  return mgr;
}

QStringList ThemeManager::availableThemes() { return {QStringLiteral("dark"), QStringLiteral("light")}; }

QString ThemeManager::defaultTheme() { return QStringLiteral("dark"); }

QPalette ThemeManager::darkPalette() {
  QPalette p;
  const QColor window(0x24, 0x27, 0x2d);
  const QColor base(0x1e, 0x21, 0x26);
  const QColor altBase(0x22, 0x25, 0x2b);
  const QColor text(0xd4, 0xd7, 0xde);
  const QColor disabled(0x6f, 0x75, 0x7f);
  const QColor button(0x2e, 0x32, 0x3a);
  const QColor highlight(0x2d, 0x4a, 0x86);
  p.setColor(QPalette::Window, window);
  p.setColor(QPalette::WindowText, text);
  p.setColor(QPalette::Base, base);
  p.setColor(QPalette::AlternateBase, altBase);
  p.setColor(QPalette::ToolTipBase, QColor(0x2b, 0x2f, 0x37));
  p.setColor(QPalette::ToolTipText, text);
  p.setColor(QPalette::Text, text);
  p.setColor(QPalette::PlaceholderText, disabled);
  p.setColor(QPalette::Button, button);
  p.setColor(QPalette::ButtonText, text);
  p.setColor(QPalette::BrightText, Qt::white);
  p.setColor(QPalette::Link, QColor(0x60, 0xa5, 0xfa));
  p.setColor(QPalette::LinkVisited, QColor(0xa7, 0x8b, 0xfa));
  p.setColor(QPalette::Highlight, highlight);
  p.setColor(QPalette::HighlightedText, Qt::white);
  p.setColor(QPalette::Light, QColor(0x3b, 0x3f, 0x48));
  p.setColor(QPalette::Midlight, QColor(0x33, 0x37, 0x3f));
  p.setColor(QPalette::Mid, QColor(0x2a, 0x2d, 0x33));
  p.setColor(QPalette::Dark, QColor(0x18, 0x1a, 0x1e));
  p.setColor(QPalette::Shadow, QColor(0x10, 0x11, 0x14));
  p.setColor(QPalette::Disabled, QPalette::Text, disabled);
  p.setColor(QPalette::Disabled, QPalette::WindowText, disabled);
  p.setColor(QPalette::Disabled, QPalette::ButtonText, disabled);
  p.setColor(QPalette::Disabled, QPalette::Highlight, QColor(0x3a, 0x3f, 0x4a));
  return p;
}

QPalette ThemeManager::lightPalette() {
  QPalette p;
  const QColor window(0xf3, 0xf4, 0xf6);
  const QColor base(0xff, 0xff, 0xff);
  const QColor altBase(0xf6, 0xf7, 0xf9);
  const QColor text(0x1f, 0x29, 0x37);
  const QColor disabled(0x9c, 0xa3, 0xaf);
  const QColor button(0xf9, 0xfa, 0xfb);
  const QColor highlight(0x25, 0x63, 0xeb);
  p.setColor(QPalette::Window, window);
  p.setColor(QPalette::WindowText, text);
  p.setColor(QPalette::Base, base);
  p.setColor(QPalette::AlternateBase, altBase);
  p.setColor(QPalette::ToolTipBase, base);
  p.setColor(QPalette::ToolTipText, text);
  p.setColor(QPalette::Text, text);
  p.setColor(QPalette::PlaceholderText, disabled);
  p.setColor(QPalette::Button, button);
  p.setColor(QPalette::ButtonText, text);
  p.setColor(QPalette::BrightText, Qt::white);
  p.setColor(QPalette::Link, QColor(0x1d, 0x4e, 0xd8));
  p.setColor(QPalette::LinkVisited, QColor(0x6d, 0x28, 0xd9));
  p.setColor(QPalette::Highlight, highlight);
  p.setColor(QPalette::HighlightedText, Qt::white);
  p.setColor(QPalette::Light, QColor(0xff, 0xff, 0xff));
  p.setColor(QPalette::Midlight, QColor(0xe5, 0xe7, 0xeb));
  p.setColor(QPalette::Mid, QColor(0xd1, 0xd5, 0xdb));
  p.setColor(QPalette::Dark, QColor(0x9c, 0xa3, 0xaf));
  p.setColor(QPalette::Shadow, QColor(0x6b, 0x72, 0x80));
  p.setColor(QPalette::Disabled, QPalette::Text, disabled);
  p.setColor(QPalette::Disabled, QPalette::WindowText, disabled);
  p.setColor(QPalette::Disabled, QPalette::ButtonText, disabled);
  return p;
}

void ThemeManager::apply(const QString& nameIn) {
  QString name = nameIn.toLower();
  if (!availableThemes().contains(name)) name = defaultTheme();
  QApplication* app = qobject_cast<QApplication*>(QCoreApplication::instance());
  if (!app) return;
  if (QStyle* fusion = QStyleFactory::create(QStringLiteral("Fusion"))) app->setStyle(fusion);
  const bool dark = name != QLatin1String("light");
  app->setPalette(dark ? darkPalette() : lightPalette());

  QString sheet;
  QFile f(QStringLiteral(":/style/%1.qss").arg(name));
  if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    sheet = QString::fromUtf8(f.readAll());
  }
  app->setStyleSheet(sheet);
  current_ = name;
  Icons::invalidateCache();
  Q_EMIT themeChanged(name);
}

QColor ThemeManager::background() const { return isDark() ? QColor(0x1e, 0x21, 0x26) : QColor(0xff, 0xff, 0xff); }
QColor ThemeManager::panel() const { return isDark() ? QColor(0x26, 0x29, 0x30) : QColor(0xf3, 0xf4, 0xf6); }
QColor ThemeManager::foreground() const { return isDark() ? QColor(0xd4, 0xd7, 0xde) : QColor(0x1f, 0x29, 0x37); }
QColor ThemeManager::mutedForeground() const { return isDark() ? QColor(0x8a, 0x91, 0x9c) : QColor(0x6b, 0x72, 0x80); }
QColor ThemeManager::grid() const { return isDark() ? QColor(0x33, 0x37, 0x3f) : QColor(0xe5, 0xe7, 0xeb); }
QColor ThemeManager::accent() const { return isDark() ? QColor(0x3b, 0x82, 0xf6) : QColor(0x25, 0x63, 0xeb); }
QColor ThemeManager::iconColor() const { return isDark() ? QColor(0xc8, 0xcc, 0xd4) : QColor(0x37, 0x41, 0x51); }
QColor ThemeManager::ok() const { return QColor(0x22, 0xc5, 0x5e); }
QColor ThemeManager::warning() const { return QColor(0xf5, 0x9e, 0x0b); }
QColor ThemeManager::error() const { return QColor(0xef, 0x44, 0x44); }
QColor ThemeManager::critical() const { return QColor(0xc0, 0x26, 0xd3); }
QColor ThemeManager::info() const { return QColor(0x60, 0xa5, 0xfa); }

QColor ThemeManager::seriesColor(int index) const {
  static const QColor dark[] = {QColor(0x60, 0xa5, 0xfa), QColor(0xf9, 0x73, 0x16), QColor(0x34, 0xd3, 0x99),
                                QColor(0xf4, 0x72, 0xb6), QColor(0xa7, 0x8b, 0xfa), QColor(0xfa, 0xcc, 0x15),
                                QColor(0x2d, 0xd4, 0xbf), QColor(0xfb, 0x92, 0x3c)};
  static const QColor light[] = {QColor(0x25, 0x63, 0xeb), QColor(0xea, 0x58, 0x0c), QColor(0x05, 0x96, 0x69),
                                 QColor(0xdb, 0x27, 0x77), QColor(0x7c, 0x3a, 0xed), QColor(0xca, 0x8a, 0x04),
                                 QColor(0x0d, 0x94, 0x88), QColor(0xc2, 0x41, 0x0c)};
  const int n = 8;
  const int i = ((index % n) + n) % n;
  return isDark() ? dark[i] : light[i];
}

}  // namespace mats::gui
