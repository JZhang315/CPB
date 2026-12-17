// DVB Monitor model seam: inputs with their programs (state, thumbnail), the alarm log, per-service no-reference video
// quality history, loudness per audio PID and ETR 290 counters per input. All pages only read from it.
//
// Next phase: mats::monitor::MonitoringEngine (mats_ts TsAnalyzer + Etr290Checker, mats_qc loudness / NR video quality,
// mats_media thumbnails) writes into it on the GUI thread; the same data feeds the web dashboard of mats_monitor.
#pragma once
#include <QColor>
#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QString>
#include <QVector>

#include "mats/core/Event.h"

namespace mats::gui::monitor {

enum class State { Ok = 0, Warning, Error, Stopped };
enum class AlarmCategory { QoS = 0, Etr290, Video, Audio, Si, Count };

QString categoryName(AlarmCategory c);
QColor categoryColor(AlarmCategory c);
QColor stateColor(State s);

struct ProgramStatus {
  int programNumber = 0;
  QString name;
  bool radio = false;
  State state = State::Ok;
  QImage thumbnail;
  QString resolution;      // "1920x1080"
  double bitrateBps = 0;   // video bitrate
  int videoPid = -1;
};

struct InputStatus {
  QString id;              // stable key
  QString name;            // "ABC-DVBC"
  QString tuning;          // "304MHz" / "11.494 GHz H" / "239.1.1.1:1234"
  QString url;
  State state = State::Stopped;
  double bitrateBps = 0;
  QVector<ProgramStatus> programs;
  QString title() const { return tuning.isEmpty() ? name : QStringLiteral("%1 (%2)").arg(name, tuning); }
};

struct AlarmRecord {
  qint64 id = 0;
  QDateTime start, end;    // end invalid = still active
  QString inputId;
  QString service;
  int pid = -1;
  QString pidType;         // "Video MPEG-2", "Audio AC-3"
  AlarmCategory category = AlarmCategory::QoS;
  mats::Severity severity = mats::Severity::Warning;
  QString alarm;           // "Blurring", "CC error", "PAT_error"
  QString details;         // "VQ_Blurring threshold 40 %"
  bool acknowledged = false;
  bool active() const { return !end.isValid(); }
};

struct VqSample {
  double timeSec = 0;
  double blocking = 0, blurring = 0, ringing = 0;  // %
  double bitrateMbps = 0;
};

struct LoudnessEntry {
  QString inputId;
  int program = 0;
  QString service;
  int pid = 0;
  QString language;
  double momentary = -70, shortTerm = -70, integrated = -70;  // LUFS
  double range = 0;        // LU
  double truePeak = -70;   // dBTP
};

struct Etr290Counter {
  int count = 0;
  QString last;
  bool active = false;
  bool implemented = true;
};

class MonitorModel : public QObject {
  Q_OBJECT
 public:
  explicit MonitorModel(QObject* parent = nullptr);

  // inputs / programs
  void setInputs(const QVector<InputStatus>& inputs);
  void updateInput(const InputStatus& input);
  void removeInput(const QString& id);
  void setInputState(const QString& id, State state, double bitrateBps);
  void setProgramState(const QString& inputId, int program, State state);
  void setProgramThumbnail(const QString& inputId, int program, const QImage& image);
  const QVector<InputStatus>& inputs() const { return inputs_; }
  const InputStatus* input(const QString& id) const;

  // alarms
  qint64 addAlarm(AlarmRecord alarm);  // returns id
  void endAlarm(qint64 id, const QDateTime& when = QDateTime::currentDateTime());
  void acknowledge(qint64 id);          // < 0 = all active
  const QVector<AlarmRecord>& alarms() const { return alarms_; }
  int activeAlarmCount(const QString& inputId = QString()) const;

  // video quality / loudness / ETR 290
  void addVqSample(const QString& inputId, int program, const VqSample& s);
  QVector<VqSample> vqHistory(const QString& inputId, int program) const;
  void setLoudness(const QVector<LoudnessEntry>& entries);
  void updateLoudness(const LoudnessEntry& entry);  // by (inputId, pid)
  const QVector<LoudnessEntry>& loudness() const { return loudness_; }
  void setEtr290(const QString& inputId, const QString& code, const Etr290Counter& c);
  QHash<QString, Etr290Counter> etr290(const QString& inputId) const { return etr_.value(inputId); }

  void clear();

 signals:
  void inputsChanged();
  void inputChanged(const QString& id);
  void thumbnailChanged(const QString& inputId, int program);
  void alarmAdded(const mats::gui::monitor::AlarmRecord& alarm);
  void alarmUpdated(qint64 id);
  void vqSampleAdded(const QString& inputId, int program, const mats::gui::monitor::VqSample& sample);
  void loudnessChanged();
  void etr290Changed(const QString& inputId, const QString& code);

 private:
  InputStatus* find(const QString& id);
  QVector<InputStatus> inputs_;
  QVector<AlarmRecord> alarms_;
  qint64 nextAlarmId_ = 1;
  QHash<QString, QVector<VqSample>> vq_;  // key "input/program"
  QVector<LoudnessEntry> loudness_;
  QHash<QString, QHash<QString, Etr290Counter>> etr_;
};

}  // namespace mats::gui::monitor

Q_DECLARE_METATYPE(mats::gui::monitor::AlarmRecord)
Q_DECLARE_METATYPE(mats::gui::monitor::VqSample)
