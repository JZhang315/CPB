// Mosaic model seam: plain per-channel state (picture, audio levels, EIT now/next, flags, alarms), the wall layout
// (free-form tiles on a cell grid) and the detection settings. The wall and the side panels only read from here.
//
// Next phase:  mats_media decoders        -> setPicture() / setLevels()
//              mats_qc detectors          -> raiseAlarm() / clearAlarm()  (black, freeze, silence, aspect)
//              mats::ts::TsAnalyzer       -> setEit() / setFlags() / raiseAlarm(ServiceMissing|PidLoss|CcErrors|Scrambled)
//                                            setEtr290Input()
// All setters must be called on the GUI thread.
#pragma once
#include <QColor>
#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QObject>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QVector>

namespace mats::gui::mosaic {

enum class TileType { Video = 0, AnalogClock, DigitalClock, RadioList, Teletext, Subtitle, Etr290Status, Text, AlarmSummary, Count };

enum class AlarmType { Black = 0, Freeze, Silence, FreezeSilence, AspectError, NoSignal, ServiceMissing, PidLoss, CcErrors, Scrambled, Count };

QString tileTypeName(TileType t);
QString tileTypeId(TileType t);  // stable JSON id
TileType tileTypeFromId(const QString& id);
QString alarmText(AlarmType a);    // "Freeze+Silence"
QString alarmCode(AlarmType a);    // "freeze_silence"
QColor alarmColor(AlarmType a);
int alarmSeverity(AlarmType a);    // 1 warning (amber), 2 error (red)

struct ChannelState {
  QString id;            // stable key (e.g. "ts1010:11150" or URL)
  QString name;          // service name shown under the picture
  QString source;        // input URL / file
  int serviceId = -1;
  bool radio = false;
  QImage picture;
  QVector<float> levels;  // dBFS per channel (stereo default)
  QVector<float> peaks;
  QString nowText, nextText;  // "16:30-17:15 Title"
  QString aspect = QStringLiteral("16:9");
  QString codec;
  bool hd = false, subtitles = false, teletext = false, nowNext = false, ait = false;
  QStringList subtitleLines;   // current DVB / teletext subtitle
  QStringList teletextRows;    // 25 rows (level 1 attributes allowed)
  QVector<AlarmType> alarms;   // active alarms
  bool acknowledged = false;
  bool hasAlarm() const { return !alarms.isEmpty(); }
  int worstSeverity() const;
  QString alarmBanner() const;  // combined text, e.g. "Freeze+Silence"
};

struct DetectionRule {
  bool enabled = true;
  double durationSec = 2.0;  // condition must last this long
  double threshold = 0.0;    // meaning depends on the rule (luma %, diff %, dBFS, ...)
};

struct DetectionSettings {
  enum Rule { Black = 0, Freeze, Silence, Aspect, ServiceLoss, PidLoss, RuleCount };
  DetectionRule rules[RuleCount];
  DetectionSettings();
  static QString ruleName(int rule);
  static QString thresholdUnit(int rule);
  QJsonObject toJson() const;
  static DetectionSettings fromJson(const QJsonObject& o);
};

struct TileConfig {
  int id = 0;
  TileType type = TileType::Video;
  QRect cells;                 // x, y, w, h in grid cells
  QString channelId;           // Video / Teletext / Subtitle tiles
  QStringList channelIds;      // RadioList (empty = all radio channels)
  QString text;                // Text tile (or caption for others)
  QString imagePath;           // Text/logo tile image
  bool overrideDetection = false;
  DetectionSettings detection;
};

struct WallLayout {
  QString name;
  int columns = 10, rows = 8;
  QVector<TileConfig> tiles;
  QJsonObject toJson() const;
  static WallLayout fromJson(const QJsonObject& o, QString* error = nullptr);
  int nextTileId() const;
  const TileConfig* tile(int id) const;
  TileConfig* tile(int id);
  bool isFree(const QRect& cells, int ignoreTileId = -1) const;  // inside the grid and not overlapping
  QPoint firstFreeCell() const;  // (-1,-1) if the grid is full
};

struct EtrInput {
  QString name;
  QHash<QString, bool> checks;  // code -> ok
};

class MosaicModel : public QObject {
  Q_OBJECT
 public:
  explicit MosaicModel(QObject* parent = nullptr);

  // channels
  void setChannels(const QVector<ChannelState>& channels);
  void updateChannel(const ChannelState& channel);  // insert or replace by id
  void removeChannel(const QString& id);
  void setPicture(const QString& id, const QImage& image);
  void setLevels(const QString& id, const QVector<float>& levelsDb);  // peaks are held/decayed here
  void setEit(const QString& id, const QString& nowText, const QString& nextText);
  void setSubtitle(const QString& id, const QStringList& lines);
  void raiseAlarm(const QString& id, AlarmType alarm);
  void clearAlarm(const QString& id, AlarmType alarm);
  void acknowledge(const QString& id);  // empty id = all
  void setEtr290Input(const EtrInput& input);
  void removeEtr290Input(const QString& name);
  void clear();

  const QVector<ChannelState>& channels() const { return channels_; }
  const ChannelState* channel(const QString& id) const;
  QStringList channelIds() const;
  const QVector<EtrInput>& etr290Inputs() const { return etr_; }
  int activeAlarmCount() const;

 signals:
  void channelsChanged();
  void channelChanged(const QString& id);
  void alarmRaised(const QString& id, mats::gui::mosaic::AlarmType alarm);
  void alarmCleared(const QString& id, mats::gui::mosaic::AlarmType alarm);
  void etr290Changed();

 private:
  ChannelState* find(const QString& id);
  QVector<ChannelState> channels_;
  QHash<QString, int> index_;
  QVector<EtrInput> etr_;
};

}  // namespace mats::gui::mosaic

Q_DECLARE_METATYPE(mats::gui::mosaic::AlarmType)
