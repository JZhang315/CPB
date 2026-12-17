#include "modules/mosaic/model/MosaicModel.h"

#include <QColor>
#include <QJsonArray>

namespace mats::gui::mosaic {

// ------------------------------------------------------------------------------------------- enums

QString tileTypeName(TileType t) {
  switch (t) {
    case TileType::Video: return QObject::tr("Video");
    case TileType::AnalogClock: return QObject::tr("Analog clock");
    case TileType::DigitalClock: return QObject::tr("Digital clock / date");
    case TileType::RadioList: return QObject::tr("Radio list");
    case TileType::Teletext: return QObject::tr("Teletext page");
    case TileType::Subtitle: return QObject::tr("Subtitle text");
    case TileType::Etr290Status: return QObject::tr("ETR 290 status");
    case TileType::Text: return QObject::tr("Text / logo");
    case TileType::AlarmSummary: return QObject::tr("Alarm summary");
    case TileType::Count: break;
  }
  return QString();
}

QString tileTypeId(TileType t) {
  static const char* ids[] = {"video", "analog_clock", "digital_clock", "radio_list", "teletext", "subtitle", "etr290", "text", "alarm_summary"};
  const int i = int(t);
  return i >= 0 && i < int(TileType::Count) ? QLatin1String(ids[i]) : QStringLiteral("video");
}

TileType tileTypeFromId(const QString& id) {
  for (int i = 0; i < int(TileType::Count); ++i)
    if (tileTypeId(TileType(i)) == id) return TileType(i);
  return TileType::Video;
}

QString alarmText(AlarmType a) {
  switch (a) {
    case AlarmType::Black: return QObject::tr("Black");
    case AlarmType::Freeze: return QObject::tr("Freeze Error");
    case AlarmType::Silence: return QObject::tr("Silence");
    case AlarmType::FreezeSilence: return QObject::tr("Freeze+Silence");
    case AlarmType::AspectError: return QObject::tr("Aspect Error");
    case AlarmType::NoSignal: return QObject::tr("No Signal");
    case AlarmType::ServiceMissing: return QObject::tr("Service missing");
    case AlarmType::PidLoss: return QObject::tr("PID loss");
    case AlarmType::CcErrors: return QObject::tr("CC errors");
    case AlarmType::Scrambled: return QObject::tr("Scrambled");
    case AlarmType::Count: break;
  }
  return QString();
}

QString alarmCode(AlarmType a) {
  static const char* codes[] = {"black", "freeze", "silence", "freeze_silence", "aspect_error", "no_signal", "service_missing", "pid_loss", "cc_errors", "scrambled"};
  const int i = int(a);
  return i >= 0 && i < int(AlarmType::Count) ? QLatin1String(codes[i]) : QString();
}

QColor alarmColor(AlarmType a) {
  switch (a) {
    case AlarmType::AspectError: return QColor(0x4f, 0x46, 0xe5);   // blue/indigo: informational mismatch
    case AlarmType::Freeze:
    case AlarmType::FreezeSilence: return QColor(0xea, 0x7a, 0x1a);  // orange
    case AlarmType::Silence: return QColor(0xd9, 0x9a, 0x06);        // amber
    case AlarmType::Black: return QColor(0x52, 0x52, 0x5b);          // dark grey
    case AlarmType::Scrambled: return QColor(0x9d, 0x3c, 0xd6);      // purple
    case AlarmType::CcErrors: return QColor(0xdb, 0x27, 0x77);       // magenta
    case AlarmType::NoSignal:
    case AlarmType::ServiceMissing:
    case AlarmType::PidLoss: return QColor(0xdc, 0x26, 0x26);        // red
    case AlarmType::Count: break;
  }
  return QColor(0xdc, 0x26, 0x26);
}

int alarmSeverity(AlarmType a) {
  switch (a) {
    case AlarmType::AspectError:
    case AlarmType::Silence:
    case AlarmType::CcErrors: return 1;
    default: break;
  }
  return 2;
}

int ChannelState::worstSeverity() const {
  int s = 0;
  for (AlarmType a : alarms) s = qMax(s, alarmSeverity(a));
  return s;
}

QString ChannelState::alarmBanner() const {
  if (alarms.isEmpty()) return QString();
  const bool freeze = alarms.contains(AlarmType::Freeze);
  const bool silence = alarms.contains(AlarmType::Silence);
  if (freeze && silence) return alarmText(AlarmType::FreezeSilence);
  // Highest severity first
  AlarmType best = alarms.first();
  for (AlarmType a : alarms)
    if (alarmSeverity(a) > alarmSeverity(best)) best = a;
  return alarmText(best);
}

// ------------------------------------------------------------------------------------------- detection

DetectionSettings::DetectionSettings() {
  rules[Black] = {true, 2.0, 10.0};       // mean luma below 10 %
  rules[Freeze] = {true, 2.0, 0.5};       // frame difference below 0.5 %
  rules[Silence] = {true, 3.0, -60.0};    // all channels below -60 dBFS
  rules[Aspect] = {true, 5.0, 0.0};       // signalled vs. detected aspect mismatch
  rules[ServiceLoss] = {true, 1.0, 0.0};  // service not in PAT/SDT
  rules[PidLoss] = {true, 1.0, 0.0};      // component PID without packets
}

QString DetectionSettings::ruleName(int rule) {
  static const char* names[] = {"Black", "Freeze", "Silence", "Aspect mismatch", "Service loss", "PID loss"};
  return rule >= 0 && rule < RuleCount ? QObject::tr(names[rule]) : QString();
}

QString DetectionSettings::thresholdUnit(int rule) {
  switch (rule) {
    case Black: return QObject::tr("% luma");
    case Freeze: return QObject::tr("% diff");
    case Silence: return QObject::tr("dBFS");
    default: break;
  }
  return QString();
}

QJsonObject DetectionSettings::toJson() const {
  static const char* keys[] = {"black", "freeze", "silence", "aspect", "service_loss", "pid_loss"};
  QJsonObject o;
  for (int i = 0; i < RuleCount; ++i) {
    QJsonObject r;
    r.insert(QStringLiteral("enabled"), rules[i].enabled);
    r.insert(QStringLiteral("duration"), rules[i].durationSec);
    r.insert(QStringLiteral("threshold"), rules[i].threshold);
    o.insert(QLatin1String(keys[i]), r);
  }
  return o;
}

DetectionSettings DetectionSettings::fromJson(const QJsonObject& o) {
  static const char* keys[] = {"black", "freeze", "silence", "aspect", "service_loss", "pid_loss"};
  DetectionSettings s;
  for (int i = 0; i < RuleCount; ++i) {
    const QJsonObject r = o.value(QLatin1String(keys[i])).toObject();
    if (r.isEmpty()) continue;
    s.rules[i].enabled = r.value(QStringLiteral("enabled")).toBool(s.rules[i].enabled);
    s.rules[i].durationSec = r.value(QStringLiteral("duration")).toDouble(s.rules[i].durationSec);
    s.rules[i].threshold = r.value(QStringLiteral("threshold")).toDouble(s.rules[i].threshold);
  }
  return s;
}

// ------------------------------------------------------------------------------------------- layout

QJsonObject WallLayout::toJson() const {
  QJsonObject o;
  o.insert(QStringLiteral("format"), QStringLiteral("mats-mosaic-layout"));
  o.insert(QStringLiteral("version"), 1);
  o.insert(QStringLiteral("name"), name);
  o.insert(QStringLiteral("columns"), columns);
  o.insert(QStringLiteral("rows"), rows);
  QJsonArray arr;
  for (const TileConfig& t : tiles) {
    QJsonObject j;
    j.insert(QStringLiteral("id"), t.id);
    j.insert(QStringLiteral("type"), tileTypeId(t.type));
    j.insert(QStringLiteral("x"), t.cells.x());
    j.insert(QStringLiteral("y"), t.cells.y());
    j.insert(QStringLiteral("w"), t.cells.width());
    j.insert(QStringLiteral("h"), t.cells.height());
    if (!t.channelId.isEmpty()) j.insert(QStringLiteral("channel"), t.channelId);
    if (!t.channelIds.isEmpty()) j.insert(QStringLiteral("channels"), QJsonArray::fromStringList(t.channelIds));
    if (!t.text.isEmpty()) j.insert(QStringLiteral("text"), t.text);
    if (!t.imagePath.isEmpty()) j.insert(QStringLiteral("image"), t.imagePath);
    if (t.overrideDetection) j.insert(QStringLiteral("detection"), t.detection.toJson());
    arr.append(j);
  }
  o.insert(QStringLiteral("tiles"), arr);
  return o;
}

WallLayout WallLayout::fromJson(const QJsonObject& o, QString* error) {
  WallLayout l;
  l.name = o.value(QStringLiteral("name")).toString();
  l.columns = qBound(1, o.value(QStringLiteral("columns")).toInt(10), 64);
  l.rows = qBound(1, o.value(QStringLiteral("rows")).toInt(8), 64);
  int skipped = 0;
  for (const QJsonValue& v : o.value(QStringLiteral("tiles")).toArray()) {
    const QJsonObject j = v.toObject();
    TileConfig t;
    t.id = j.value(QStringLiteral("id")).toInt(l.nextTileId());
    t.type = tileTypeFromId(j.value(QStringLiteral("type")).toString());
    t.cells = QRect(j.value(QStringLiteral("x")).toInt(), j.value(QStringLiteral("y")).toInt(), qMax(1, j.value(QStringLiteral("w")).toInt(1)),
                    qMax(1, j.value(QStringLiteral("h")).toInt(1)));
    t.channelId = j.value(QStringLiteral("channel")).toString();
    for (const QJsonValue& c : j.value(QStringLiteral("channels")).toArray()) t.channelIds << c.toString();
    t.text = j.value(QStringLiteral("text")).toString();
    t.imagePath = j.value(QStringLiteral("image")).toString();
    if (j.contains(QStringLiteral("detection"))) {
      t.overrideDetection = true;
      t.detection = DetectionSettings::fromJson(j.value(QStringLiteral("detection")).toObject());
    }
    if (l.tile(t.id) || !l.isFree(t.cells)) {
      ++skipped;
      continue;
    }
    l.tiles.append(t);
  }
  if (error) *error = skipped > 0 ? QObject::tr("%1 overlapping or invalid tile(s) skipped").arg(skipped) : QString();
  return l;
}

int WallLayout::nextTileId() const {
  int id = 1;
  for (const TileConfig& t : tiles) id = qMax(id, t.id + 1);
  return id;
}

const TileConfig* WallLayout::tile(int id) const {
  for (const TileConfig& t : tiles)
    if (t.id == id) return &t;
  return nullptr;
}

TileConfig* WallLayout::tile(int id) {
  for (TileConfig& t : tiles)
    if (t.id == id) return &t;
  return nullptr;
}

bool WallLayout::isFree(const QRect& cells, int ignoreTileId) const {
  if (cells.x() < 0 || cells.y() < 0 || cells.right() >= columns || cells.bottom() >= rows || cells.isEmpty()) return false;
  for (const TileConfig& t : tiles)
    if (t.id != ignoreTileId && t.cells.intersects(cells)) return false;
  return true;
}

QPoint WallLayout::firstFreeCell() const {
  for (int y = 0; y < rows; ++y)
    for (int x = 0; x < columns; ++x)
      if (isFree(QRect(x, y, 1, 1))) return QPoint(x, y);
  return QPoint(-1, -1);
}

// ------------------------------------------------------------------------------------------- model

MosaicModel::MosaicModel(QObject* parent) : QObject(parent) { qRegisterMetaType<AlarmType>("mats::gui::mosaic::AlarmType"); }

void MosaicModel::setChannels(const QVector<ChannelState>& channels) {
  channels_ = channels;
  index_.clear();
  for (int i = 0; i < channels_.size(); ++i) index_.insert(channels_[i].id, i);
  Q_EMIT channelsChanged();
}

void MosaicModel::updateChannel(const ChannelState& c) {
  if (ChannelState* e = find(c.id)) {
    *e = c;
    Q_EMIT channelChanged(c.id);
    return;
  }
  index_.insert(c.id, channels_.size());
  channels_.append(c);
  Q_EMIT channelsChanged();
}

void MosaicModel::removeChannel(const QString& id) {
  const auto it = index_.constFind(id);
  if (it == index_.constEnd()) return;
  channels_.removeAt(it.value());
  index_.clear();
  for (int i = 0; i < channels_.size(); ++i) index_.insert(channels_[i].id, i);
  Q_EMIT channelsChanged();
}

ChannelState* MosaicModel::find(const QString& id) {
  const auto it = index_.constFind(id);
  return it == index_.constEnd() ? nullptr : &channels_[it.value()];
}

const ChannelState* MosaicModel::channel(const QString& id) const {
  const auto it = index_.constFind(id);
  return it == index_.constEnd() ? nullptr : &channels_[it.value()];
}

QStringList MosaicModel::channelIds() const {
  QStringList l;
  for (const ChannelState& c : channels_) l << c.id;
  return l;
}

void MosaicModel::setPicture(const QString& id, const QImage& image) {
  if (ChannelState* c = find(id)) {
    c->picture = image;
    Q_EMIT channelChanged(id);
  }
}

void MosaicModel::setLevels(const QString& id, const QVector<float>& levelsDb) {
  ChannelState* c = find(id);
  if (!c) return;
  c->levels = levelsDb;
  if (c->peaks.size() != levelsDb.size()) c->peaks = levelsDb;
  for (int i = 0; i < levelsDb.size(); ++i) c->peaks[i] = qMax(c->peaks[i] - 1.0f, levelsDb[i]);  // ~12 dB/s at 12.5 Hz
  Q_EMIT channelChanged(id);
}

void MosaicModel::setEit(const QString& id, const QString& nowText, const QString& nextText) {
  if (ChannelState* c = find(id)) {
    c->nowText = nowText;
    c->nextText = nextText;
    c->nowNext = !nowText.isEmpty();
    Q_EMIT channelChanged(id);
  }
}

void MosaicModel::setSubtitle(const QString& id, const QStringList& lines) {
  if (ChannelState* c = find(id)) {
    c->subtitleLines = lines;
    Q_EMIT channelChanged(id);
  }
}

void MosaicModel::raiseAlarm(const QString& id, AlarmType alarm) {
  ChannelState* c = find(id);
  if (!c || c->alarms.contains(alarm)) return;
  c->alarms.append(alarm);
  c->acknowledged = false;
  Q_EMIT alarmRaised(id, alarm);
  Q_EMIT channelChanged(id);
}

void MosaicModel::clearAlarm(const QString& id, AlarmType alarm) {
  ChannelState* c = find(id);
  if (!c || !c->alarms.removeOne(alarm)) return;
  Q_EMIT alarmCleared(id, alarm);
  Q_EMIT channelChanged(id);
}

void MosaicModel::acknowledge(const QString& id) {
  for (ChannelState& c : channels_) {
    if (!id.isEmpty() && c.id != id) continue;
    if (c.hasAlarm() && !c.acknowledged) {
      c.acknowledged = true;
      Q_EMIT channelChanged(c.id);
    }
  }
}

void MosaicModel::setEtr290Input(const EtrInput& input) {
  for (EtrInput& e : etr_)
    if (e.name == input.name) {
      e = input;
      Q_EMIT etr290Changed();
      return;
    }
  etr_.append(input);
  Q_EMIT etr290Changed();
}

void MosaicModel::removeEtr290Input(const QString& name) {
  for (int i = 0; i < etr_.size(); ++i)
    if (etr_[i].name == name) {
      etr_.removeAt(i);
      Q_EMIT etr290Changed();
      return;
    }
}

void MosaicModel::clear() {
  channels_.clear();
  index_.clear();
  etr_.clear();
  Q_EMIT channelsChanged();
  Q_EMIT etr290Changed();
}

int MosaicModel::activeAlarmCount() const {
  int n = 0;
  for (const ChannelState& c : channels_) n += c.alarms.size();
  return n;
}

}  // namespace mats::gui::mosaic
