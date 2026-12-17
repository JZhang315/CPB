#include "modules/stream_analyzer/panels/PanelUtil.h"

#include <QFontMetricsF>
#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

#include "app/ThemeManager.h"

namespace mats::gui::sa {

QColor kindColor(PidKind kind) {
  switch (kind) {
    case PidKind::Video: return QColor(0xef, 0x44, 0x44);
    case PidKind::Audio: return QColor(0x22, 0xc5, 0x5e);
    case PidKind::Subtitle: return QColor(0xa7, 0x8b, 0xfa);
    case PidKind::Teletext: return QColor(0xf5, 0x9e, 0x0b);
    case PidKind::Data: return QColor(0x2d, 0xd4, 0xbf);
    case PidKind::Section: return QColor(0x60, 0xa5, 0xfa);
    case PidKind::Null: return QColor(0x9c, 0xa3, 0xaf);
    case PidKind::Unknown: break;
  }
  return QColor(0x6b, 0x72, 0x80);
}

QIcon kindIcon(PidKind kind) {
  static QHash<int, QIcon> cache;
  auto it = cache.find(int(kind));
  if (it != cache.end()) return it.value();
  static const char* letters[] = {"V", "A", "S", "T", "D", "SI", "N", "?"};
  QPixmap pm(32, 32);
  pm.fill(Qt::transparent);
  {
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(kindColor(kind));
    p.drawRoundedRect(QRectF(2, 2, 28, 28), 7, 7);
    QFont f = p.font();
    f.setPixelSize(kind == PidKind::Section ? 14 : 18);
    f.setBold(true);
    p.setFont(f);
    p.setPen(Qt::white);
    p.drawText(QRectF(2, 2, 28, 28), Qt::AlignCenter, QLatin1String(letters[int(kind)]));
  }
  QIcon icon(pm);
  cache.insert(int(kind), icon);
  return icon;
}

QIcon serviceIcon(bool radio, const QColor& colorIn) {
  const QColor color = colorIn.isValid() ? colorIn : ThemeManager::instance().accent();
  QPixmap pm(32, 32);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(QPen(color, 3));
  p.setBrush(Qt::NoBrush);
  if (radio) {
    p.drawEllipse(QPointF(16, 18), 6, 6);
    p.drawArc(QRectF(4, 6, 24, 24), 30 * 16, 120 * 16);
  } else {
    p.drawRoundedRect(QRectF(4, 7, 24, 17), 3, 3);
    p.drawLine(QPointF(11, 28), QPointF(21, 28));
  }
  return QIcon(pm);
}

QString pidLabel(int pid) { return QStringLiteral("0x%1 (%2)").arg(pid, 4, 16, QLatin1Char('0')).arg(pid); }

qreal paintBadge(QPainter& p, const QPointF& pos, const QString& text, const QColor& color, qreal height) {
  p.save();
  QFont f = p.font();
  f.setPixelSize(int(height * 0.68));
  f.setBold(true);
  p.setFont(f);
  const QFontMetricsF fm(f);
  const qreal w = fm.horizontalAdvance(text) + height * 0.7;
  const QRectF r(pos, QSizeF(w, height));
  QColor bg = color;
  bg.setAlpha(60);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(QPen(color, 1));
  p.setBrush(bg);
  p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
  p.setPen(color.lighter(ThemeManager::instance().isDark() ? 140 : 70));
  p.drawText(r, Qt::AlignCenter, text);
  p.restore();
  return w;
}

}  // namespace mats::gui::sa
