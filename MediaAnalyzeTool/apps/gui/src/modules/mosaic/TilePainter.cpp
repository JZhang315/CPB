#include "modules/mosaic/TilePainter.h"

#include <QFontDatabase>
#include <QHash>
#include <QImage>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QtMath>
#include <cmath>

namespace mats::gui::mosaic {

namespace {

const QColor kTileBg(0x0b, 0x0c, 0x0f);
const QColor kStripBg(0x17, 0x19, 0x1f);
const QColor kLabelNeutral(0x2a, 0x2f, 0x3a);
const QColor kLabelAmber(0xd9, 0x77, 0x06);
const QColor kLabelRed(0xdc, 0x26, 0x26);
const QColor kText(0xe5, 0xe7, 0xeb);
const QColor kMuted(0x9c, 0xa3, 0xaf);
const QColor kGreen(0x22, 0xc5, 0x5e);
const QColor kYellow(0xea, 0xb3, 0x08);
const QColor kRed(0xef, 0x44, 0x44);

QFont pixelFont(int px, bool bold = false) {
  QFont f(QStringLiteral("Sans"));
  f.setPixelSize(qMax(6, px));
  f.setBold(bold);
  return f;
}

int basePx(const QRect& r) { return qBound(8, int(qMin(r.height(), r.width() * 9 / 16) * 0.075), 14); }

// Vertical segmented level bar (green / yellow / red zones) with a peak tick.
void paintVerticalMeter(QPainter& p, const QRectF& r, float db, float peak) {
  p.fillRect(r, QColor(0x05, 0x06, 0x08));
  const auto norm = [](float v) { return qBound(0.0, (double(v) + 60.0) / 60.0, 1.0); };
  const double v = norm(db);
  const double h = r.height() * v;
  const double yYellow = r.bottom() - r.height() * norm(-18.f);
  const double yRed = r.bottom() - r.height() * norm(-6.f);
  const double top = r.bottom() - h;
  if (top < r.bottom()) p.fillRect(QRectF(r.left(), qMax(top, yYellow), r.width(), r.bottom() - qMax(top, yYellow)), kGreen);
  if (top < yYellow) p.fillRect(QRectF(r.left(), qMax(top, yRed), r.width(), yYellow - qMax(top, yRed)), kYellow);
  if (top < yRed) p.fillRect(QRectF(r.left(), top, r.width(), yRed - top), kRed);
  // segment gaps
  if (r.height() > 30) {
    for (double y = r.bottom() - 3; y > r.top(); y -= 3) p.fillRect(QRectF(r.left(), y, r.width(), 1), QColor(0, 0, 0, 140));
  }
  const double pk = r.bottom() - r.height() * norm(peak);
  p.fillRect(QRectF(r.left(), pk - 1, r.width(), 2), peak >= -6.f ? kRed : kText);
}

void paintHorizontalMeter(QPainter& p, const QRectF& r, float db) {
  p.fillRect(r, QColor(0x05, 0x06, 0x08));
  const double v = qBound(0.0, (double(db) + 60.0) / 60.0, 1.0);
  const double w = r.width() * v;
  const double xYellow = r.width() * (42.0 / 60.0), xRed = r.width() * (54.0 / 60.0);
  p.fillRect(QRectF(r.left(), r.top(), qMin(w, xYellow), r.height()), kGreen);
  if (w > xYellow) p.fillRect(QRectF(r.left() + xYellow, r.top(), qMin(w, xRed) - xYellow, r.height()), kYellow);
  if (w > xRed) p.fillRect(QRectF(r.left() + xRed, r.top(), w - xRed, r.height()), kRed);
  for (double x = r.left() + 4; x < r.left() + w; x += 4) p.fillRect(QRectF(x, r.top(), 1, r.height()), QColor(0, 0, 0, 120));
}

qreal paintSmallBadge(QPainter& p, qreal x, qreal y, const QString& text, int px) {
  const QFont f = pixelFont(px, true);
  p.setFont(f);
  const qreal w = p.fontMetrics().horizontalAdvance(text) + 4;
  const QRectF r(x, y, w, px + 3);
  p.fillRect(r, QColor(0, 0, 0, 170));
  p.setPen(QColor(0xd1, 0xd5, 0xdb));
  p.drawRect(r.adjusted(0, 0, -1, -1));
  p.drawText(r, Qt::AlignCenter, text);
  return w;
}

void paintNameLabel(QPainter& p, const QRect& r, const QString& name, int severity) {
  const QColor bg = severity >= 2 ? kLabelRed : (severity == 1 ? kLabelAmber : kLabelNeutral);
  p.fillRect(r, bg);
  p.setFont(pixelFont(r.height() - 4, true));
  p.setPen(severity > 0 ? QColor(Qt::white) : QColor(0x7d, 0xd3, 0xfc));
  p.drawText(r.adjusted(2, 0, -2, 0), Qt::AlignCenter, p.fontMetrics().elidedText(name, Qt::ElideRight, r.width() - 4));
}

void paintSpeaker(QPainter& p, const QPointF& at, qreal s) {
  p.save();
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(Qt::NoPen);
  p.setBrush(QColor(0x22, 0xc5, 0x5e));
  p.drawEllipse(QRectF(at.x() - s * 0.2, at.y() - s * 0.2, s * 1.4, s * 1.4));
  p.setBrush(Qt::white);
  QPolygonF poly;
  poly << QPointF(at.x() + s * 0.1, at.y() + s * 0.35) << QPointF(at.x() + s * 0.35, at.y() + s * 0.35) << QPointF(at.x() + s * 0.65, at.y() + s * 0.1)
       << QPointF(at.x() + s * 0.65, at.y() + s * 0.9) << QPointF(at.x() + s * 0.35, at.y() + s * 0.65) << QPointF(at.x() + s * 0.1, at.y() + s * 0.65);
  p.drawPolygon(poly);
  p.setPen(QPen(Qt::white, qMax(1.0, s * 0.08)));
  p.setBrush(Qt::NoBrush);
  p.drawArc(QRectF(at.x() + s * 0.45, at.y() + s * 0.2, s * 0.5, s * 0.6), -60 * 16, 120 * 16);
  p.restore();
}

// ------------------------------------------------------------------------------------------- video

void paintVideo(QPainter& p, const QRect& r, const TileConfig& tile, const TilePaintContext& ctx) {
  p.fillRect(r, kTileBg);
  const ChannelState* c = ctx.model ? ctx.model->channel(tile.channelId) : nullptr;
  const int px = basePx(r);
  const int nameH = px + 5;
  if (!c) {
    p.setPen(kMuted);
    p.setFont(pixelFont(px));
    p.drawText(r, Qt::AlignCenter, tile.channelId.isEmpty() ? QObject::tr("no source assigned") : QObject::tr("%1: no data").arg(tile.channelId));
    paintNameLabel(p, QRect(r.left(), r.bottom() - nameH + 1, r.width(), nameH), tile.text.isEmpty() ? QObject::tr("(empty)") : tile.text, 0);
    return;
  }
  const int stripPx = qMax(7, px - 2);
  const int eitLines = r.height() >= 90 ? 2 : (r.height() >= 56 ? 1 : 0);
  const int eitH = eitLines * (stripPx + 2);
  const int nch = qMax(1, int(c->levels.size()));
  const int barW = qBound(2, r.width() / 70, 6);
  const int meterW = nch * (barW + 1) + 1;
  const QRect strip(r.left(), r.top(), r.width(), eitH);
  const QRect area(r.left(), r.top() + eitH, r.width() - meterW, r.height() - eitH - nameH);
  // EIT now/next strip
  if (eitLines > 0) {
    p.fillRect(strip, kStripBg);
    p.setFont(pixelFont(stripPx));
    p.setPen(kText);
    p.drawText(QRect(strip.left() + 2, strip.top(), strip.width() - 4, stripPx + 2), Qt::AlignLeft | Qt::AlignVCenter,
               p.fontMetrics().elidedText(c->nowText, Qt::ElideRight, strip.width() - 4));
    if (eitLines > 1) {
      p.setPen(kMuted);
      p.drawText(QRect(strip.left() + 2, strip.top() + stripPx + 2, strip.width() - 4, stripPx + 2), Qt::AlignLeft | Qt::AlignVCenter,
                 p.fontMetrics().elidedText(c->nextText, Qt::ElideRight, strip.width() - 4));
    }
  }
  // picture (aspect preserved, letter/pillar boxed)
  if (c->radio) {
    p.fillRect(area, QColor(0x10, 0x14, 0x24));
    p.setPen(kMuted);
    p.setFont(pixelFont(px * 2, true));
    p.drawText(area, Qt::AlignCenter, QObject::tr("RADIO"));
  } else if (!c->picture.isNull()) {
    QSize s = c->picture.size();
    s.scale(area.size(), Qt::KeepAspectRatio);
    const QRect target(area.left() + (area.width() - s.width()) / 2, area.top() + (area.height() - s.height()) / 2, s.width(), s.height());
    p.setRenderHint(QPainter::SmoothPixmapTransform, target.width() > c->picture.width());
    p.drawImage(target, c->picture);
  }
  // audio bars
  for (int i = 0; i < nch; ++i) {
    const float lv = i < c->levels.size() ? c->levels[i] : -90.f;
    const float pk = i < c->peaks.size() ? c->peaks[i] : lv;
    paintVerticalMeter(p, QRectF(area.right() + 2 + i * (barW + 1), area.top(), barW, area.height()), lv, pk);
  }
  // badges (bottom-left over the picture)
  const int bpx = qMax(7, px - 3);
  if (area.height() > 3 * bpx) {
    qreal bx = area.left() + 2;
    const qreal by = area.bottom() - bpx - 4;
    QStringList badges;
    if (!c->radio && !c->aspect.isEmpty()) badges << c->aspect;
    if (c->subtitles) badges << QStringLiteral("SUB");
    if (c->teletext) badges << QStringLiteral("TXT");
    if (c->nowNext) badges << QStringLiteral("NN");
    if (c->ait) badges << QStringLiteral("AIT");
    if (!c->codec.isEmpty()) badges << c->codec;
    if (c->hd) badges << QStringLiteral("HD");
    for (const QString& b : badges) {
      p.setFont(pixelFont(bpx, true));
      const qreal w = p.fontMetrics().horizontalAdvance(b) + 4;
      if (bx + w > area.right() - 2) break;
      bx += paintSmallBadge(p, bx, by, b, bpx) + 2;
    }
  }
  // alarm banner
  if (c->hasAlarm()) {
    QColor col = alarmColor(c->alarms.first());
    if (c->alarms.contains(AlarmType::Freeze) && c->alarms.contains(AlarmType::Silence)) col = alarmColor(AlarmType::FreezeSilence);
    for (AlarmType a : c->alarms)
      if (alarmSeverity(a) > alarmSeverity(c->alarms.first())) col = alarmColor(a);
    const bool dim = ctx.blinkEnabled && !c->acknowledged && !ctx.blinkPhase;
    col.setAlpha(dim ? 120 : 225);
    const int bh = qMax(px + 6, area.height() / 4);
    const QRect banner(area.left() + area.width() / 25, area.center().y() - bh / 2, area.width() - 2 * (area.width() / 25), bh);
    p.fillRect(banner, col);
    p.setFont(pixelFont(qMin(int(bh * 0.55), banner.width() / 7), true));
    p.setPen(Qt::white);
    p.drawText(banner, Qt::AlignCenter, c->alarmBanner());
  }
  if (ctx.listening) paintSpeaker(p, QPointF(area.right() - px * 1.6, area.top() + 4), px * 1.3);
  paintNameLabel(p, QRect(r.left(), r.bottom() - nameH + 1, r.width(), nameH), c->name, c->acknowledged ? qMin(1, c->worstSeverity()) : c->worstSeverity());
}

// ------------------------------------------------------------------------------------------- clocks

void paintAnalogClock(QPainter& p, const QRect& r, const TilePaintContext& ctx) {
  p.fillRect(r, QColor(0x2a, 0x2c, 0x31));
  const qreal d = qMin(r.width(), r.height()) * 0.9;
  const QPointF c = QRectF(r).center();
  p.save();
  p.setRenderHint(QPainter::Antialiasing, true);
  QRadialGradient g(c, d / 2);
  g.setColorAt(0, QColor(0xfa, 0xfa, 0xfa));
  g.setColorAt(0.92, QColor(0xe5, 0xe7, 0xeb));
  g.setColorAt(1.0, QColor(0x9c, 0xa3, 0xaf));
  p.setPen(QPen(QColor(0x60, 0x64, 0x6c), d * 0.02));
  p.setBrush(g);
  p.drawEllipse(c, d / 2, d / 2);
  p.setPen(QColor(0x11, 0x11, 0x11));
  p.setFont(pixelFont(int(d * 0.11)));
  for (int h = 1; h <= 12; ++h) {
    const double a = h * M_PI / 6.0;
    const QPointF pt(c.x() + std::sin(a) * d * 0.37, c.y() - std::cos(a) * d * 0.37);
    p.drawText(QRectF(pt.x() - d * 0.08, pt.y() - d * 0.07, d * 0.16, d * 0.14), Qt::AlignCenter, QString::number(h));
  }
  for (int m = 0; m < 60; ++m) {
    const double a = m * M_PI / 30.0;
    const double r0 = m % 5 == 0 ? 0.44 : 0.465;
    p.setPen(QPen(QColor(0x22, 0x22, 0x22), m % 5 == 0 ? d * 0.012 : d * 0.005));
    p.drawLine(QPointF(c.x() + std::sin(a) * d * r0, c.y() - std::cos(a) * d * r0), QPointF(c.x() + std::sin(a) * d * 0.48, c.y() - std::cos(a) * d * 0.48));
  }
  const QTime t = ctx.now.time();
  auto hand = [&](double angle, double len, double width, const QColor& color) {
    p.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(c, QPointF(c.x() + std::sin(angle) * len, c.y() - std::cos(angle) * len));
  };
  hand((t.hour() % 12 + t.minute() / 60.0) * M_PI / 6.0, d * 0.24, d * 0.04, QColor(0x11, 0x11, 0x11));
  hand((t.minute() + t.second() / 60.0) * M_PI / 30.0, d * 0.36, d * 0.028, QColor(0x11, 0x11, 0x11));
  hand(t.second() * M_PI / 30.0, d * 0.40, d * 0.01, QColor(0xdc, 0x26, 0x26));
  p.setBrush(QColor(0xdc, 0x26, 0x26));
  p.setPen(Qt::NoPen);
  p.drawEllipse(c, d * 0.025, d * 0.025);
  p.restore();
}

void paintDigitalClock(QPainter& p, const QRect& r, const TilePaintContext& ctx) {
  p.fillRect(r, QColor(0x1f, 0x22, 0x29));
  const QDateTime now = ctx.now;
  const int px = qMax(10, r.height() / 5);
  p.setPen(QColor(0x60, 0xa5, 0xfa));
  p.setFont(pixelFont(px, true));
  p.drawText(QRect(r.left(), r.top() + r.height() / 12, r.width(), px + 6), Qt::AlignCenter, QLocale(QLocale::English).dayName(now.date().dayOfWeek()));
  p.setPen(kText);
  p.setFont(pixelFont(qMin(int(px * 1.3), r.width() / 6), true));
  p.drawText(QRect(r.left(), r.top() + r.height() / 3, r.width(), int(px * 1.6)), Qt::AlignCenter, now.toString(QStringLiteral("HH:mm:ss")));
  p.setPen(kMuted);
  p.setFont(pixelFont(qMax(8, px * 2 / 3)));
  p.drawText(QRect(r.left(), r.top() + r.height() * 2 / 3, r.width(), px + 4), Qt::AlignCenter, now.toString(QStringLiteral("yyyy-MM-dd")));
}

// ------------------------------------------------------------------------------------------- lists

void paintRadioList(QPainter& p, const QRect& r, const TileConfig& tile, const TilePaintContext& ctx) {
  p.fillRect(r, QColor(0x14, 0x16, 0x1b));
  const int px = qBound(8, r.height() / 22, 12);
  p.setFont(pixelFont(px + 1, true));
  p.setPen(kRed);
  p.drawText(QRect(r.left(), r.top() + 2, r.width(), px + 6), Qt::AlignCenter, tile.text.isEmpty() ? QObject::tr("RADIO") : tile.text);
  int y = r.top() + px + 10;
  const int rowH = 2 * px + 6;
  for (const ChannelState& c : ctx.model->channels()) {
    if (!c.radio) continue;
    if (!tile.channelIds.isEmpty() && !tile.channelIds.contains(c.id)) continue;
    if (y + rowH > r.bottom()) break;
    const float lv = c.levels.isEmpty() ? -90.f : qMax(c.levels.value(0), c.levels.value(1, c.levels.value(0)));
    paintHorizontalMeter(p, QRectF(r.left() + 6, y, r.width() - 12, px * 0.6), lv);
    const int sev = c.worstSeverity();
    p.setPen(sev >= 2 ? kRed : (sev == 1 ? kLabelAmber : QColor(0x4a, 0xde, 0x80)));
    p.setFont(pixelFont(px, true));
    p.drawText(QRect(r.left() + 2, y + int(px * 0.6) + 1, r.width() - 4, px + 4), Qt::AlignCenter,
               p.fontMetrics().elidedText(c.name.toUpper() + (c.hasAlarm() ? QStringLiteral(" (%1)").arg(c.alarmBanner()) : QString()), Qt::ElideRight, r.width() - 4));
    y += rowH;
  }
}

void paintAlarmSummary(QPainter& p, const QRect& r, const TilePaintContext& ctx) {
  p.fillRect(r, QColor(0x14, 0x16, 0x1b));
  const int px = qBound(8, r.height() / 22, 12);
  const int n = ctx.model->activeAlarmCount();
  p.fillRect(QRect(r.left(), r.top(), r.width(), px + 8), n > 0 ? kLabelRed : QColor(0x16, 0xa3, 0x4a));
  p.setPen(Qt::white);
  p.setFont(pixelFont(px + 1, true));
  p.drawText(QRect(r.left(), r.top(), r.width(), px + 8), Qt::AlignCenter, QObject::tr("ALARMS (%1)").arg(n));
  int y = r.top() + px + 12;
  p.setFont(pixelFont(px));
  for (const ChannelState& c : ctx.model->channels()) {
    for (AlarmType a : c.alarms) {
      if (y + px + 4 > r.bottom()) return;
      p.fillRect(QRect(r.left() + 4, y + 2, px - 2, px - 2), alarmColor(a));
      p.setPen(c.acknowledged ? kMuted : kText);
      p.drawText(QRect(r.left() + px + 6, y, r.width() - px - 8, px + 4), Qt::AlignLeft | Qt::AlignVCenter,
                 p.fontMetrics().elidedText(QStringLiteral("%1: %2").arg(c.name, alarmText(a)), Qt::ElideRight, r.width() - px - 8));
      y += px + 5;
    }
  }
  if (n == 0) {
    p.setPen(kMuted);
    p.drawText(r.adjusted(0, px + 8, 0, 0), Qt::AlignCenter, QObject::tr("no active alarms"));
  }
}

void paintEtr290(QPainter& p, const QRect& r, const TilePaintContext& ctx) {
  p.fillRect(r, Qt::black);
  static const char* codes[] = {"TS_sync_loss", "Sync_byte_error", "PAT_error", "Continuity_count_error", "PMT_error", "PID_error",
                                "Transport_error", "CRC_error", "PCR_error", "PCR_accuracy_error", "PTS_error", "CAT_error"};
  static const char* nums[] = {"1.1", "1.2", "1.3", "1.4", "1.5", "1.6", "2.1", "2.2", "2.3", "2.4", "2.5", "2.6"};
  const QVector<EtrInput>& inputs = ctx.model->etr290Inputs();
  const int ni = qMax(1, int(inputs.size()));
  const int px = qBound(7, r.height() / 15, 12);
  int y = r.top() + 2;
  p.setFont(pixelFont(px, true));
  p.setPen(kText);
  const int ledW = px;
  const int labelX = r.left() + 4 + ni * (ledW + 3);
  for (int i = 0; i < inputs.size(); ++i)
    p.drawText(QRect(r.left() + 4 + i * (ledW + 3), y, ledW + 2, px + 2), Qt::AlignCenter, QString(QLatin1Char(char('A' + i))));
  p.drawText(QRect(labelX, y, r.width(), px + 2), Qt::AlignLeft | Qt::AlignVCenter, QObject::tr("ETR 290"));
  y += px + 4;
  p.setFont(pixelFont(px));
  for (int k = 0; k < 12; ++k) {
    if (y + px > r.bottom()) break;
    for (int i = 0; i < inputs.size(); ++i) {
      const bool ok = inputs[i].checks.value(QLatin1String(codes[k]), true);
      p.fillRect(QRect(r.left() + 4 + i * (ledW + 3), y + 1, ledW, px - 1), ok ? kGreen : kRed);
    }
    p.setPen(kText);
    p.drawText(QRect(labelX, y - 1, r.right() - labelX, px + 2), Qt::AlignLeft | Qt::AlignVCenter,
               p.fontMetrics().elidedText(QStringLiteral("%1 %2").arg(QLatin1String(nums[k]), QLatin1String(codes[k])), Qt::ElideRight, r.right() - labelX));
    y += px + 2;
  }
}

// ------------------------------------------------------------------------------------------- teletext / subtitles / text

QColor ttColor(int i) {
  static const QColor pal[8] = {QColor(0, 0, 0), QColor(255, 0, 0), QColor(0, 255, 0), QColor(255, 255, 0),
                                QColor(0, 0, 255), QColor(255, 0, 255), QColor(0, 255, 255), QColor(255, 255, 255)};
  return pal[qBound(0, i, 7)];
}

void paintTeletext(QPainter& p, const QRect& r, const TileConfig& tile, const TilePaintContext& ctx) {
  p.fillRect(r, Qt::black);
  const ChannelState* c = ctx.model->channel(tile.channelId);
  const int nameH = basePx(r) + 5;
  const QRect area = r.adjusted(2, 2, -2, -nameH);
  if (!c || c->teletextRows.isEmpty()) {
    p.setPen(kMuted);
    p.drawText(area, Qt::AlignCenter, QObject::tr("no teletext"));
  } else {
    const double cw = area.width() / 40.0;
    const double ch = qMin(area.height() / 16.0, cw * 1.9);
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setPixelSize(qMax(5, int(ch * 0.85)));
    f.setBold(true);
    p.setFont(f);
    for (int row = 0; row < c->teletextRows.size() && (row + 1) * ch <= area.height(); ++row) {
      int fg = 7, bg = 0;
      const QString& text = c->teletextRows[row];
      for (int col = 0; col < 40; ++col) {
        const ushort code = col < text.size() ? text.at(col).unicode() : ushort(' ');
        const QRectF cell(area.left() + col * cw, area.top() + row * ch, cw + 0.5, ch + 0.5);
        if (code < 0x20) {
          if (code == 0x1C) bg = 0;
          if (code == 0x1D) bg = fg;
          if (bg) p.fillRect(cell, ttColor(bg));
          if (code <= 7) fg = code;
          continue;
        }
        if (bg) p.fillRect(cell, ttColor(bg));
        if (code == ' ') continue;
        p.setPen(ttColor(fg));
        p.drawText(cell, Qt::AlignCenter, QString(QChar(code)));
      }
    }
  }
  paintNameLabel(p, QRect(r.left(), r.bottom() - nameH + 1, r.width(), nameH), c ? QObject::tr("%1 TXT").arg(c->name) : QObject::tr("Teletext"), 0);
}

void paintSubtitle(QPainter& p, const QRect& r, const TileConfig& tile, const TilePaintContext& ctx) {
  p.fillRect(r, QColor(0x12, 0x13, 0x16));
  const ChannelState* c = ctx.model->channel(tile.channelId);
  const int px = basePx(r);
  const int nameH = px + 5;
  const QRect area = r.adjusted(4, 4, -4, -nameH - 2);
  QStringList lines = c ? c->subtitleLines : QStringList();
  if (lines.isEmpty()) lines << QObject::tr("(no subtitle)");
  int fontPx = qMin(px + 2, area.height() / qMax(2, int(lines.size()) + 1));
  for (; fontPx > 7; --fontPx) {  // shrink until the longest line fits
    p.setFont(pixelFont(fontPx, true));
    int widest = 0;
    for (const QString& l : lines) widest = qMax(widest, p.fontMetrics().horizontalAdvance(l));
    if (widest <= area.width() - 8) break;
  }
  p.setFont(pixelFont(fontPx, true));
  const int lh = p.fontMetrics().height() + 2;
  int y = area.bottom() - int(lines.size()) * lh;
  for (const QString& l : lines) {
    const QRect lr(area.left(), y, area.width(), lh);
    const QString t = p.fontMetrics().elidedText(l, Qt::ElideRight, area.width());
    const int tw = p.fontMetrics().horizontalAdvance(t) + 8;
    p.fillRect(QRect(lr.center().x() - tw / 2, lr.top(), tw, lh), QColor(0, 0, 0, 200));
    p.setPen(QColor(0xfa, 0xcc, 0x15));
    p.drawText(lr, Qt::AlignCenter, t);
    y += lh;
  }
  paintNameLabel(p, QRect(r.left(), r.bottom() - nameH + 1, r.width(), nameH), c ? QObject::tr("%1 SUB").arg(c->name) : QObject::tr("Subtitles"), 0);
}

void paintText(QPainter& p, const QRect& r, const TileConfig& tile) {
  p.fillRect(r, QColor(0x1f, 0x22, 0x29));
  if (!tile.imagePath.isEmpty()) {
    static QHash<QString, QImage> cache;
    auto it = cache.find(tile.imagePath);
    if (it == cache.end()) it = cache.insert(tile.imagePath, QImage(tile.imagePath));
    if (!it.value().isNull()) {
      QSize s = it.value().size();
      s.scale(r.size() - QSize(8, 8), Qt::KeepAspectRatio);
      p.setRenderHint(QPainter::SmoothPixmapTransform, true);
      p.drawImage(QRect(r.center().x() - s.width() / 2, r.center().y() - s.height() / 2, s.width(), s.height()), it.value());
      return;
    }
  }
  const QString text = tile.text.isEmpty() ? QStringLiteral("MATS") : tile.text;
  const int lines = int(text.count(QLatin1Char('\n'))) + 1;
  p.setFont(pixelFont(qMin(r.height() / (lines + 1), r.width() / 7), true));
  p.setPen(QColor(0x60, 0xa5, 0xfa));
  p.drawText(r.adjusted(4, 4, -4, -4), Qt::AlignCenter | Qt::TextWordWrap, text);
}

}  // namespace

void paintTile(QPainter& p, const QRect& r, const TileConfig& tile, const TilePaintContext& ctx) {
  p.save();
  p.setClipRect(r);
  switch (tile.type) {
    case TileType::Video: paintVideo(p, r, tile, ctx); break;
    case TileType::AnalogClock: paintAnalogClock(p, r, ctx); break;
    case TileType::DigitalClock: paintDigitalClock(p, r, ctx); break;
    case TileType::RadioList: paintRadioList(p, r, tile, ctx); break;
    case TileType::Teletext: paintTeletext(p, r, tile, ctx); break;
    case TileType::Subtitle: paintSubtitle(p, r, tile, ctx); break;
    case TileType::Etr290Status: paintEtr290(p, r, ctx); break;
    case TileType::Text: paintText(p, r, tile); break;
    case TileType::AlarmSummary: paintAlarmSummary(p, r, ctx); break;
    case TileType::Count: break;
  }
  p.restore();
}

}  // namespace mats::gui::mosaic
