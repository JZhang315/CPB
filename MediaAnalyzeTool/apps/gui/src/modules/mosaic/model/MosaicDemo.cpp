#include "modules/mosaic/model/MosaicDemo.h"

#include <QDateTime>
#include <QLinearGradient>
#include <QPainter>
#include <cmath>

#include "app/DummyData.h"

namespace mats::gui::mosaic {

namespace {

constexpr int kPicW = 192, kPicH = 108;

struct ChannelDef {
  const char* name;
  bool radio;
  bool hd;
  const char* aspect;
};

// Invented service names (no real broadcaster brands).
const QVector<ChannelDef>& defs() {
  static const QVector<ChannelDef> d = {
      {"Metro 1 HD", false, true, "16:9"},     {"Nordwelle TV", false, false, "16:9"}, {"Kino Plus HD", false, true, "16:9"},
      {"Sport Arena HD", false, true, "16:9"}, {"News 24/7", false, true, "16:9"},     {"Doku Welt", false, false, "16:9"},
      {"Kids Planet", false, false, "16:9"},   {"Musik Kanal", false, false, "16:9"},  {"Shop TV", false, false, "4:3"},
      {"Regional Ost", false, false, "16:9"},  {"Regional West", false, false, "16:9"}, {"Kultur HD", false, true, "16:9"},
      {"Kinderkanal HD", false, true, "16:9"}, {"Doku HD", false, true, "16:9"},       {"Wetter Live", false, false, "16:9"},
      {"Reise TV", false, false, "16:9"},      {"Classic Movies", false, false, "4:3"}, {"Serien Eins", false, false, "16:9"},
      {"Comedy Box", false, false, "16:9"},    {"Tier & Natur", false, false, "16:9"}, {"Auto Motor TV", false, false, "16:9"},
      {"Koch Studio", false, false, "16:9"},   {"Geschichte TV", false, false, "16:9"}, {"Wissen Plus", false, true, "16:9"},
      {"Euro Info", false, false, "16:9"},     {"Alpen TV", false, false, "16:9"},     {"Kanal Sued", false, false, "16:9"},
      {"Hits TV", false, false, "4:3"},        {"Teleshop 2", false, false, "4:3"},    {"Business News", false, true, "16:9"},
      {"Parlament TV", false, false, "16:9"},  {"Bildung TV", false, false, "16:9"},   {"Weltmusik", false, false, "16:9"},
      {"Abenteuer HD", false, true, "16:9"},   {"Rock Welle", true, false, ""},       {"Klassik Radio 1", true, false, ""},
      {"Info Radio", true, false, ""},         {"Jazz FM", true, false, ""},          {"Kultur Radio", true, false, ""},
      {"Pop Antenne", true, false, ""},        {"Schlager Welle", true, false, ""},   {"Wort Radio", true, false, ""},
  };
  return d;
}

QString channelId(int i) { return QStringLiteral("ch%1").arg(i + 1, 2, 10, QLatin1Char('0')); }

const char* kTitles[] = {"Nachrichten",     "Wetter",           "Spielfilm: Der lange Weg", "Fussball live",   "Magazin",
                         "Dokumentation",   "Kinderprogramm",   "Musik-Charts",             "Kochshow",        "Talk am Abend",
                         "Serie: Hafenwache", "Reportage",      "Quiz-Zeit",                "Natur pur",       "Technik heute"};

}  // namespace

// ------------------------------------------------------------------------------------------- presets

QStringList MosaicDemo::presetNames() {
  return {QStringLiteral("2x2"), QStringLiteral("3x3"), QStringLiteral("4x4"), QStringLiteral("1+5"), QStringLiteral("2+8"), broadcastWallName()};
}

QString MosaicDemo::broadcastWallName() { return QStringLiteral("Broadcast wall"); }

WallLayout MosaicDemo::preset(const QString& name) {
  WallLayout l;
  l.name = name;
  int nextId = 1;
  int nextCh = 0;
  auto video = [&](int x, int y, int w, int h) {
    TileConfig t;
    t.id = nextId++;
    t.type = TileType::Video;
    t.cells = QRect(x, y, w, h);
    // skip radio channels for video tiles
    while (defs()[nextCh % defs().size()].radio) ++nextCh;
    t.channelId = channelId(nextCh % defs().size());
    ++nextCh;
    l.tiles.append(t);
  };
  auto special = [&](TileType type, int x, int y, int w, int h, const QString& channel = QString(), const QString& text = QString()) {
    TileConfig t;
    t.id = nextId++;
    t.type = type;
    t.cells = QRect(x, y, w, h);
    t.channelId = channel;
    t.text = text;
    l.tiles.append(t);
  };
  auto grid = [&](int n) {
    l.columns = n;
    l.rows = n;
    for (int y = 0; y < n; ++y)
      for (int x = 0; x < n; ++x) video(x, y, 1, 1);
  };
  if (name == QLatin1String("2x2")) {
    grid(2);
  } else if (name == QLatin1String("3x3")) {
    grid(3);
  } else if (name == QLatin1String("4x4")) {
    grid(4);
  } else if (name == QLatin1String("1+5")) {
    l.columns = 3;
    l.rows = 3;
    video(0, 0, 2, 2);
    video(2, 0, 1, 1);
    video(2, 1, 1, 1);
    video(0, 2, 1, 1);
    video(1, 2, 1, 1);
    video(2, 2, 1, 1);
  } else if (name == QLatin1String("2+8")) {
    l.columns = 4;
    l.rows = 4;
    video(0, 0, 2, 2);
    video(2, 0, 2, 2);
    for (int x = 0; x < 4; ++x) video(x, 2, 1, 1);
    for (int x = 0; x < 4; ++x) video(x, 3, 1, 1);
  } else {  // Broadcast wall: mixed sizes + special tiles on a 10x8 grid
    l.name = broadcastWallName();
    l.columns = 10;
    l.rows = 8;
    video(0, 0, 2, 2);
    video(2, 0, 1, 1);
    video(2, 1, 1, 1);
    special(TileType::AnalogClock, 3, 0, 1, 2);
    special(TileType::RadioList, 4, 0, 1, 2, QString(), QStringLiteral("RADIO"));
    video(5, 0, 1, 1);
    video(6, 0, 1, 1);
    video(5, 1, 1, 1);
    video(6, 1, 1, 1);
    video(7, 0, 3, 2);
    for (int y = 2; y < 5; ++y)
      for (int x = 0; x < 10; ++x) video(x, y, 1, 1);
    video(0, 5, 2, 3);
    video(2, 5, 3, 3);
    special(TileType::Teletext, 5, 5, 1, 1, channelId(12));
    special(TileType::Subtitle, 6, 5, 1, 1, channelId(0));
    video(5, 6, 1, 1);
    video(6, 6, 1, 1);
    special(TileType::DigitalClock, 5, 7, 1, 1);
    special(TileType::Etr290Status, 6, 7, 1, 1);
    special(TileType::Text, 7, 5, 1, 1, QString(), QStringLiteral("MATS\nMultiviewer"));
    video(8, 5, 1, 1);
    video(9, 5, 1, 1);
    special(TileType::AlarmSummary, 7, 6, 1, 2);
    video(8, 6, 2, 2);
  }
  return l;
}

// ------------------------------------------------------------------------------------------- demo

MosaicDemo::MosaicDemo(MosaicModel* model) : model_(model) {}

QImage MosaicDemo::picture(int ci, int frame) {
  if (bases_.size() != defs().size()) {
    bases_.clear();
    for (int i = 0; i < defs().size(); ++i) {
      QImage img(kPicW, kPicH, QImage::Format_RGB32);
      QPainter p(&img);
      const QColor c1 = QColor::fromHsv((i * 37) % 360, 160, 170);
      const QColor c2 = QColor::fromHsv((i * 37 + 60) % 360, 200, 60);
      QLinearGradient g(0, 0, kPicW, kPicH);
      g.setColorAt(0, c1);
      g.setColorAt(1, c2);
      p.fillRect(img.rect(), g);
      // horizon / scenery stripes
      p.fillRect(QRect(0, kPicH * 2 / 3, kPicW, kPicH / 3), QColor::fromHsv((i * 37 + 120) % 360, 120, 90));
      p.setPen(QColor(255, 255, 255, 200));
      QFont f(QStringLiteral("Sans"));
      f.setPixelSize(12);
      f.setBold(true);
      p.setFont(f);
      p.drawText(QRect(6, 4, kPicW - 12, 16), Qt::AlignRight | Qt::AlignTop, QString::fromLatin1(defs()[i].name).section(QLatin1Char(' '), 0, 0).toUpper());
      bases_.append(img);
    }
  }
  QImage img = bases_[ci].copy();
  QPainter p(&img);
  p.setRenderHint(QPainter::Antialiasing, true);
  const double t = frame * 0.08 + ci;
  // moving vertical bar + bouncing ball + "presenter" silhouette
  const int bx = int((std::sin(t * 0.7) * 0.5 + 0.5) * (kPicW - 20));
  p.fillRect(QRect(bx, 0, 14, kPicH * 2 / 3), QColor(255, 255, 255, 50));
  const QPointF ball(kPicW * (0.5 + 0.4 * std::cos(t)), kPicH * (0.45 + 0.25 * std::sin(t * 1.7)));
  p.setPen(Qt::NoPen);
  p.setBrush(QColor(255, 240, 200, 220));
  p.drawEllipse(ball, 9, 9);
  p.setBrush(QColor(20, 20, 30, 170));
  const double sx = kPicW * 0.25 + 6 * std::sin(t * 0.5);
  p.drawEllipse(QPointF(sx, kPicH * 0.48), 10, 12);
  p.drawRoundedRect(QRectF(sx - 18, kPicH * 0.6, 36, kPicH * 0.45), 8, 8);
  return img;
}

void MosaicDemo::populate() {
  QVector<ChannelState> chans;
  const QDateTime now = QDateTime::currentDateTime();
  const QTime base(now.time().hour(), (now.time().minute() / 15) * 15);
  for (int i = 0; i < defs().size(); ++i) {
    const ChannelDef& d = defs()[i];
    ChannelState c;
    c.id = channelId(i);
    c.name = QLatin1String(d.name);
    c.source = QStringLiteral("udp://239.10.%1.%2:1234").arg(i / 10 + 1).arg(i % 10 + 1);
    c.serviceId = 10100 + i * 10;
    c.radio = d.radio;
    c.hd = d.hd;
    c.codec = d.radio ? QStringLiteral("MP2") : (d.hd ? QStringLiteral("H.264") : QStringLiteral("MPEG-2"));
    c.aspect = QLatin1String(d.aspect);
    c.levels = {-30.f, -30.f};
    c.peaks = c.levels;
    c.subtitles = !d.radio && i % 3 == 0;
    c.teletext = !d.radio && i % 2 == 0;
    c.ait = !d.radio && i % 4 == 1;
    const int len = 15 + (i % 4) * 15;
    const QTime start = base.addSecs(-(i % 3) * 300);
    const QTime end = start.addSecs(len * 60);
    c.nowText = QStringLiteral("%1-%2 %3").arg(start.toString(QStringLiteral("HH:mm")), end.toString(QStringLiteral("HH:mm")),
                                              QLatin1String(kTitles[i % 15]));
    c.nextText = QStringLiteral("%1-%2 %3").arg(end.toString(QStringLiteral("HH:mm")), end.addSecs(45 * 60).toString(QStringLiteral("HH:mm")),
                                               QLatin1String(kTitles[(i + 5) % 15]));
    c.nowNext = true;
    if (!d.radio) c.picture = picture(i, 0);
    if (c.subtitles) c.subtitleLines = QStringList{QStringLiteral("Wir sind gleich wieder da."), QStringLiteral("- Bleiben Sie dran!")};
    if (c.teletext) {
      const QString red = QString(QChar(ushort(1))), white = QString(QChar(ushort(7))), cyan = QString(QChar(ushort(6))),
                    yellow = QString(QChar(ushort(3))), nb = QString(QChar(ushort(0x1D)));
      c.teletextRows = QStringList{QStringLiteral(" P100 ") + yellow + c.name.left(14) + white + QStringLiteral("  ") + now.toString(QStringLiteral("HH:mm")),
                        red + nb + white + QStringLiteral(" ") + c.name.toUpper() + QStringLiteral(" TEXT"),
                        QString(),
                        cyan + QStringLiteral(" 101 ") + white + QStringLiteral("Nachrichten"),
                        cyan + QStringLiteral(" 200 ") + white + QStringLiteral("Sport"),
                        cyan + QStringLiteral(" 300 ") + white + QStringLiteral("Programm"),
                        cyan + QStringLiteral(" 400 ") + white + QStringLiteral("Wetter"),
                        cyan + QStringLiteral(" 777 ") + white + QStringLiteral("Untertitel"),
                        QString(),
                        red + nb + yellow + QStringLiteral(" Jetzt: ") + white + QLatin1String(kTitles[i % 15])};
    }
    chans.append(c);
  }
  model_->setChannels(chans);
  EtrInput a;
  a.name = QStringLiteral("MUX A");
  EtrInput b;
  b.name = QStringLiteral("MUX B");
  for (const char* code : {"TS_sync_loss", "Sync_byte_error", "PAT_error", "Continuity_count_error", "PMT_error", "PID_error", "Transport_error",
                           "CRC_error", "PCR_error", "PCR_accuracy_error", "PTS_error", "CAT_error"}) {
    a.checks.insert(QLatin1String(code), true);
    b.checks.insert(QLatin1String(code), QLatin1String(code) != QLatin1String("Continuity_count_error"));
  }
  model_->setEtr290Input(a);
  model_->setEtr290Input(b);
  // initial alarms similar to a real wall
  alarms_.clear();
  auto raise = [this](int ci, AlarmType t, int until) {
    model_->raiseAlarm(channelId(ci), t);
    alarms_.append({channelId(ci), t, until});
  };
  raise(0, AlarmType::AspectError, 400);
  raise(10, AlarmType::Freeze, 300);
  raise(10, AlarmType::Silence, 300);
  raise(13, AlarmType::Freeze, 260);
  raise(14, AlarmType::Freeze, 350);
  raise(14, AlarmType::Silence, 350);
  raise(27, AlarmType::Scrambled, 500);
}

void MosaicDemo::tick(int frame) {
  const QVector<ChannelDef>& d = defs();
  dummy::Rng rng(uint32_t(31 + frame));
  for (int i = 0; i < d.size(); ++i) {
    const QString id = channelId(i);
    const ChannelState* c = model_->channel(id);
    if (!c) continue;
    const bool silent = c->alarms.contains(AlarmType::Silence);
    const bool frozen = c->alarms.contains(AlarmType::Freeze);
    const bool black = c->alarms.contains(AlarmType::Black);
    QVector<float> lv(2);
    for (int ch = 0; ch < 2; ++ch) {
      const double v = silent ? -90.0 : -20.0 + 9.0 * std::sin(frame * (0.21 + ch * 0.05) + i) + rng.gaussian(0, 3.0);
      lv[ch] = float(qBound(-90.0, v, 0.0));
    }
    model_->setLevels(id, lv);
    // pictures: each channel updates every 2nd tick (staggered) -> ~6 fps per tile at 12.5 Hz
    if (!d[i].radio && !frozen && (frame + i) % 2 == 0) {
      if (black) {
        QImage img(kPicW, kPicH, QImage::Format_RGB32);
        img.fill(QColor(4, 4, 6));
        model_->setPicture(id, img);
      } else {
        model_->setPicture(id, picture(i, frame));
      }
    }
  }
  // alarms: expire + raise a new random one every ~4 s
  for (int k = int(alarms_.size()) - 1; k >= 0; --k)
    if (frame >= alarms_[k].until) {
      model_->clearAlarm(alarms_[k].id, alarms_[k].type);
      alarms_.removeAt(k);
    }
  if (frame % 50 == 25) {
    static const AlarmType pool[] = {AlarmType::Freeze, AlarmType::Black, AlarmType::Silence, AlarmType::AspectError, AlarmType::NoSignal,
                                     AlarmType::ServiceMissing, AlarmType::PidLoss, AlarmType::CcErrors};
    const int ci = rng.range(0, int(d.size()) - 1);
    AlarmType t = pool[rng.range(0, 7)];
    if (d[ci].radio && (t == AlarmType::Freeze || t == AlarmType::Black || t == AlarmType::AspectError)) t = AlarmType::Silence;
    model_->raiseAlarm(channelId(ci), t);
    alarms_.append({channelId(ci), t, frame + rng.range(40, 120)});
  }
}

}  // namespace mats::gui::mosaic
