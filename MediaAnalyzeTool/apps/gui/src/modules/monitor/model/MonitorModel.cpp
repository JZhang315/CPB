#include "modules/monitor/model/MonitorModel.h"

#include "app/ThemeManager.h"

namespace mats::gui::monitor {

namespace {
constexpr int kMaxVqSamples = 7200;
constexpr int kMaxAlarms = 20000;
QString vqKey(const QString& input, int program) { return input + QLatin1Char('/') + QString::number(program); }
}  // namespace

QString categoryName(AlarmCategory c) {
  switch (c) {
    case AlarmCategory::QoS: return QStringLiteral("QoS");
    case AlarmCategory::Etr290: return QStringLiteral("ETR290");
    case AlarmCategory::Video: return QStringLiteral("Video");
    case AlarmCategory::Audio: return QStringLiteral("Audio");
    case AlarmCategory::Si: return QStringLiteral("SI");
    case AlarmCategory::Count: break;
  }
  return QString();
}

QColor categoryColor(AlarmCategory c) {
  switch (c) {
    case AlarmCategory::QoS: return QColor(0x93, 0x33, 0xea);
    case AlarmCategory::Etr290: return QColor(0xdc, 0x26, 0x26);
    case AlarmCategory::Video: return QColor(0x25, 0x63, 0xeb);
    case AlarmCategory::Audio: return QColor(0x05, 0x96, 0x69);
    case AlarmCategory::Si: return QColor(0xd9, 0x77, 0x06);
    case AlarmCategory::Count: break;
  }
  return QColor(0x6b, 0x72, 0x80);
}

QColor stateColor(State s) {
  const ThemeManager& tm = ThemeManager::instance();
  switch (s) {
    case State::Ok: return tm.ok();
    case State::Warning: return tm.warning();
    case State::Error: return tm.error();
    case State::Stopped: break;
  }
  return tm.mutedForeground();
}

MonitorModel::MonitorModel(QObject* parent) : QObject(parent) {
  qRegisterMetaType<AlarmRecord>("mats::gui::monitor::AlarmRecord");
  qRegisterMetaType<VqSample>("mats::gui::monitor::VqSample");
}

InputStatus* MonitorModel::find(const QString& id) {
  for (InputStatus& i : inputs_)
    if (i.id == id) return &i;
  return nullptr;
}

const InputStatus* MonitorModel::input(const QString& id) const {
  for (const InputStatus& i : inputs_)
    if (i.id == id) return &i;
  return nullptr;
}

void MonitorModel::setInputs(const QVector<InputStatus>& inputs) {
  inputs_ = inputs;
  Q_EMIT inputsChanged();
}

void MonitorModel::updateInput(const InputStatus& in) {
  if (InputStatus* e = find(in.id)) {
    *e = in;
    Q_EMIT inputChanged(in.id);
    return;
  }
  inputs_.append(in);
  Q_EMIT inputsChanged();
}

void MonitorModel::removeInput(const QString& id) {
  for (int i = 0; i < inputs_.size(); ++i)
    if (inputs_[i].id == id) {
      inputs_.removeAt(i);
      etr_.remove(id);
      Q_EMIT inputsChanged();
      return;
    }
}

void MonitorModel::setInputState(const QString& id, State state, double bitrateBps) {
  InputStatus* in = find(id);
  if (!in) return;
  in->state = state;
  in->bitrateBps = bitrateBps;
  Q_EMIT inputChanged(id);
}

void MonitorModel::setProgramState(const QString& inputId, int program, State state) {
  InputStatus* in = find(inputId);
  if (!in) return;
  for (ProgramStatus& p : in->programs)
    if (p.programNumber == program && p.state != state) {
      p.state = state;
      Q_EMIT inputChanged(inputId);
    }
}

void MonitorModel::setProgramThumbnail(const QString& inputId, int program, const QImage& image) {
  InputStatus* in = find(inputId);
  if (!in) return;
  for (ProgramStatus& p : in->programs)
    if (p.programNumber == program) {
      p.thumbnail = image;
      Q_EMIT thumbnailChanged(inputId, program);
    }
}

qint64 MonitorModel::addAlarm(AlarmRecord a) {
  a.id = nextAlarmId_++;
  if (!a.start.isValid()) a.start = QDateTime::currentDateTime();
  alarms_.append(a);
  if (alarms_.size() > kMaxAlarms) alarms_.remove(0, alarms_.size() - kMaxAlarms);
  Q_EMIT alarmAdded(a);
  return a.id;
}

void MonitorModel::endAlarm(qint64 id, const QDateTime& when) {
  for (AlarmRecord& a : alarms_)
    if (a.id == id && a.active()) {
      a.end = when;
      Q_EMIT alarmUpdated(id);
    }
}

void MonitorModel::acknowledge(qint64 id) {
  for (AlarmRecord& a : alarms_)
    if ((id < 0 ? a.active() : a.id == id) && !a.acknowledged) {
      a.acknowledged = true;
      Q_EMIT alarmUpdated(a.id);
    }
}

int MonitorModel::activeAlarmCount(const QString& inputId) const {
  int n = 0;
  for (const AlarmRecord& a : alarms_)
    if (a.active() && (inputId.isEmpty() || a.inputId == inputId)) ++n;
  return n;
}

void MonitorModel::addVqSample(const QString& inputId, int program, const VqSample& s) {
  QVector<VqSample>& v = vq_[vqKey(inputId, program)];
  v.append(s);
  if (v.size() > kMaxVqSamples) v.remove(0, v.size() - kMaxVqSamples);
  Q_EMIT vqSampleAdded(inputId, program, s);
}

QVector<VqSample> MonitorModel::vqHistory(const QString& inputId, int program) const { return vq_.value(vqKey(inputId, program)); }

void MonitorModel::setLoudness(const QVector<LoudnessEntry>& entries) {
  loudness_ = entries;
  Q_EMIT loudnessChanged();
}

void MonitorModel::updateLoudness(const LoudnessEntry& e) {
  for (LoudnessEntry& l : loudness_)
    if (l.inputId == e.inputId && l.pid == e.pid) {
      l = e;
      Q_EMIT loudnessChanged();
      return;
    }
  loudness_.append(e);
  Q_EMIT loudnessChanged();
}

void MonitorModel::setEtr290(const QString& inputId, const QString& code, const Etr290Counter& c) {
  etr_[inputId].insert(code, c);
  Q_EMIT etr290Changed(inputId, code);
}

void MonitorModel::clear() {
  inputs_.clear();
  alarms_.clear();
  vq_.clear();
  loudness_.clear();
  etr_.clear();
  Q_EMIT inputsChanged();
  Q_EMIT loudnessChanged();
}

}  // namespace mats::gui::monitor
