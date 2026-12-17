#include "modules/mosaic/MosaicRuntime.h"

#include <QFileInfo>
#include <QSet>
#include <QUrl>
#include <map>

#include "engine/ChannelHub.h"
#include "modules/mosaic/MosaicModule.h"
#include "modules/mosaic/MosaicWall.h"

namespace mats::gui::mosaic {

using engine::ChannelHub;
using engine::ChannelProcessor;
using engine::DecodeMode;

namespace {

QString shortCodec(const QString& codec) {
  if (codec == QLatin1String("h264")) return QStringLiteral("AVC");
  if (codec == QLatin1String("hevc")) return QStringLiteral("HEVC");
  if (codec == QLatin1String("mpeg2video")) return QStringLiteral("MPEG-2");
  if (codec == QLatin1String("mpeg1video")) return QStringLiteral("MPEG-1");
  if (codec == QLatin1String("vvc")) return QStringLiteral("VVC");
  if (codec == QLatin1String("av1")) return QStringLiteral("AV1");
  return codec.toUpper();
}

bool alarmTypeFor(const QString& code, AlarmType* out) {
  static const struct {
    const char* code;
    AlarmType type;
  } map[] = {{engine::alarm::kBlack, AlarmType::Black},
             {engine::alarm::kFreeze, AlarmType::Freeze},
             {engine::alarm::kSilence, AlarmType::Silence},
             {engine::alarm::kAspect, AlarmType::AspectError},
             {engine::alarm::kNoSignal, AlarmType::NoSignal},
             {engine::alarm::kServiceMissing, AlarmType::ServiceMissing},
             {engine::alarm::kPidLoss, AlarmType::PidLoss},
             {engine::alarm::kCcErrors, AlarmType::CcErrors},
             {engine::alarm::kScrambled, AlarmType::Scrambled}};
  for (const auto& m : map)
    if (code == QLatin1String(m.code)) {
      *out = m.type;
      return true;
    }
  return false;
}

}  // namespace

MosaicRuntime::MosaicRuntime(MosaicModule* module, MosaicModel* model) : QObject(module), module_(module), model_(model) {}

MosaicRuntime::~MosaicRuntime() { ChannelHub::instance().releaseAll(this); }

QString MosaicRuntime::channelId(const QString& url, int serviceId) { return QStringLiteral("%1#%2").arg(url).arg(serviceId); }

bool MosaicRuntime::parseChannelId(const QString& id, QString* url, int* serviceId) {
  const int hash = id.lastIndexOf(QLatin1Char('#'));
  if (hash <= 0) return false;
  bool ok = false;
  const int sid = id.mid(hash + 1).toInt(&ok);
  if (!ok) return false;
  if (url) *url = id.left(hash);
  if (serviceId) *serviceId = sid;
  return true;
}

QString MosaicRuntime::inputLabel(const QString& url) const {
  const QUrl u(url);
  if (!u.host().isEmpty()) return u.port() > 0 ? QStringLiteral("%1:%2").arg(u.host()).arg(u.port()) : u.host();
  return QFileInfo(url).fileName();
}

QString MosaicRuntime::addInput(const QString& url) {
  const QString key = ChannelHub::normalize(url);
  if (key.isEmpty()) return key;
  if (!inputs_.contains(key)) {
    inputs_ << key;
    if (running_) attach(key);
    Q_EMIT inputsChanged();
  }
  return key;
}

void MosaicRuntime::removeInput(const QString& url) {
  const QString key = ChannelHub::normalize(url);
  if (!inputs_.removeOne(key)) return;
  processors_.remove(key);
  ChannelHub::instance().release(key, this);
  for (const QString& id : model_->channelIds()) {
    QString u;
    if (parseChannelId(id, &u, nullptr) && u == key) model_->removeChannel(id);
  }
  model_->removeEtr290Input(inputLabel(key));
  Q_EMIT inputsChanged();
}

QString MosaicRuntime::ensureChannel(const QString& url, int serviceId) {
  const QString key = addInput(url);
  const QString id = channelId(key, serviceId);
  if (!model_->channel(id)) {
    ChannelState c;
    c.id = id;
    c.source = key;
    c.serviceId = serviceId;
    c.name = QStringLiteral("%1 #%2").arg(inputLabel(key)).arg(serviceId);
    c.levels = {-90.f, -90.f};
    model_->updateChannel(c);
  }
  return id;
}

void MosaicRuntime::start() {
  if (running_) return;
  running_ = true;
  for (const QString& url : inputs_) attach(url);
  applyRequirements();
}

void MosaicRuntime::stop() {
  if (!running_) return;
  running_ = false;
  processors_.clear();
  ChannelHub::instance().releaseAll(this);
}

void MosaicRuntime::attach(const QString& url) {
  ChannelProcessor* p = ChannelHub::instance().acquire(url, this);
  if (!p) return;
  processors_.insert(url, p);
  connect(p, &ChannelProcessor::servicesChanged, this, [this, url](const QVector<engine::ServiceDesc>& s) { onServices(url, s); });
  connect(p, &ChannelProcessor::picture, this, [this, url](int sid, const QImage& img) { model_->setPicture(channelId(url, sid), img); });
  connect(p, &ChannelProcessor::audioLevels, this, [this, url](int sid, const QVector<float>& l) { model_->setLevels(channelId(url, sid), l); });
  connect(p, &ChannelProcessor::serviceStatus, this, [this, url](const QVector<engine::ServiceStatus>& s) { onStatus(url, s); });
  connect(p, &ChannelProcessor::alarmChanged, this,
          [this, url](int sid, const QString& code, bool active, const QString&) { onAlarm(url, sid, code, active); });
  connect(p, &ChannelProcessor::teletext, this, [this, url](int sid, const QStringList& rows, const QStringList& subs) {
    const ChannelState* old = model_->channel(channelId(url, sid));
    if (!old) return;
    ChannelState c = *old;
    c.teletextRows = rows;
    c.subtitleLines = subs;
    model_->updateChannel(c);
  });
  connect(p, &ChannelProcessor::etr290, this, [this, url](const QVector<engine::EtrCheck>& c) { onEtr(url, c); });
  connect(p, &ChannelProcessor::stateChanged, this, [this, url](const QString& state, const QString& detail) {
    if (state == QLatin1String("error")) Q_EMIT statusMessage(tr("Mosaic: %1: %2").arg(url, detail));
  });
  const QVector<engine::ServiceDesc> known = p->services();
  if (!known.isEmpty()) onServices(url, known);
}

void MosaicRuntime::onServices(const QString& url, const QVector<engine::ServiceDesc>& services) {
  QStringList fresh;
  for (const engine::ServiceDesc& s : services) {
    const QString id = channelId(url, s.serviceId);
    const ChannelState* old = model_->channel(id);
    ChannelState c = old ? *old : ChannelState();
    if (!old) {
      fresh << id;
      c.levels = {-90.f, -90.f};
    }
    c.id = id;
    c.source = url;
    c.serviceId = s.serviceId;
    c.name = s.name;
    c.radio = s.radio;
    c.subtitles = s.subtitles;
    c.teletext = s.teletext;
    c.ait = s.ait;
    c.codec = s.radio ? QString() : shortCodec(s.videoCodec);
    model_->updateChannel(c);
  }
  // placeholder channels "url#0" (first service) are re-pointed to the first real service
  const QString first = channelId(url, 0);
  if (model_->channel(first) && !services.isEmpty()) {
    const QString target = channelId(url, services.first().serviceId);
    for (const TileConfig& t : module_->wall()->wallLayout().tiles)
      if (t.channelId == first) {
        TileConfig copy = t;
        copy.channelId = target;
        module_->wall()->updateTile(copy);
      }
    model_->removeChannel(first);
  }
  autoAssign(fresh);
  applyRequirements();
}

void MosaicRuntime::autoAssign(const QStringList& newChannels) {
  MosaicWall* wall = module_->wall();
  for (const QString& id : newChannels) {
    const ChannelState* c = model_->channel(id);
    if (!c || c->radio) continue;
    bool shown = false;
    for (const TileConfig& t : wall->wallLayout().tiles) shown = shown || t.channelId == id;
    if (shown) continue;
    bool assigned = false;
    for (const TileConfig& t : wall->wallLayout().tiles) {
      if (t.type != TileType::Video || (!t.channelId.isEmpty() && model_->channel(t.channelId))) continue;
      TileConfig copy = t;
      copy.channelId = id;
      assigned = wall->updateTile(copy);
      if (assigned) break;
    }
    if (!assigned && wall->addTile(TileType::Video, id) < 0) Q_EMIT statusMessage(tr("Mosaic: no free tile for %1").arg(c->name));
  }
}

void MosaicRuntime::onStatus(const QString& url, const QVector<engine::ServiceStatus>& status) {
  for (const engine::ServiceStatus& s : status) {
    const QString id = channelId(url, s.serviceId);
    const ChannelState* old = model_->channel(id);
    if (!old) continue;
    ChannelState c = *old;
    bool changed = false;
    auto set = [&changed](auto& field, const auto& value) {
      if (field != value) {
        field = value;
        changed = true;
      }
    };
    if (s.height > 0) {
      set(c.hd, s.height >= 720);
      set(c.aspect, s.aspect);
    }
    set(c.nowText, s.nowText);
    set(c.nextText, s.nextText);
    set(c.nowNext, !s.nowText.isEmpty());
    if (changed) model_->updateChannel(c);
  }
}

void MosaicRuntime::onAlarm(const QString& url, int serviceId, const QString& code, bool active) {
  AlarmType type;
  if (!alarmTypeFor(code, &type)) return;
  QStringList ids;
  if (serviceId < 0) {
    for (const ChannelState& c : model_->channels())
      if (c.source == url) ids << c.id;
  } else {
    ids << channelId(url, serviceId);
  }
  for (const QString& id : ids) {
    if (active)
      model_->raiseAlarm(id, type);
    else
      model_->clearAlarm(id, type);
  }
}

void MosaicRuntime::onEtr(const QString& url, const QVector<engine::EtrCheck>& checks) {
  EtrInput in;
  in.name = inputLabel(url);
  for (const engine::EtrCheck& c : checks) in.checks.insert(c.code, !(c.active && c.enabled));
  model_->setEtr290Input(in);
}

engine::DetectionConfig MosaicRuntime::detectionFor(const QString& channelId) const {
  int tileId = -1;
  for (const TileConfig& t : module_->wall()->wallLayout().tiles)
    if (t.channelId == channelId && t.overrideDetection) tileId = t.id;
  const DetectionSettings d = module_->detectionSettings(tileId);
  engine::DetectionConfig c;
  const DetectionRule& black = d.rules[DetectionSettings::Black];
  const DetectionRule& freeze = d.rules[DetectionSettings::Freeze];
  const DetectionRule& silence = d.rules[DetectionSettings::Silence];
  const DetectionRule& aspect = d.rules[DetectionSettings::Aspect];
  const DetectionRule& service = d.rules[DetectionSettings::ServiceLoss];
  const DetectionRule& pid = d.rules[DetectionSettings::PidLoss];
  c.blackEnabled = black.enabled;
  c.blackSec = black.durationSec;
  c.blackLuma = qBound(0.01, black.threshold / 100.0, 0.5);
  c.freezeEnabled = freeze.enabled;
  c.freezeSec = freeze.durationSec;
  c.freezeDiff = qBound(0.0001, freeze.threshold / 100.0, 0.2);
  c.silenceEnabled = silence.enabled;
  c.silenceSec = silence.durationSec;
  c.silenceDbfs = silence.threshold;
  c.aspectEnabled = aspect.enabled;
  c.aspectSec = aspect.durationSec;
  c.serviceLossEnabled = service.enabled;
  c.serviceLossSec = service.durationSec;
  c.pidLossEnabled = pid.enabled;
  c.pidLossSec = pid.durationSec;
  return c;
}

void MosaicRuntime::applyRequirements() {
  if (!running_) return;
  const MosaicWall* wall = module_->wall();
  const int solo = wall->soloTile();
  std::map<QString, std::map<int, DecodeMode>> modes;
  for (const TileConfig& t : wall->wallLayout().tiles) {
    QString url;
    int sid = -1;
    if (t.type == TileType::Video && parseChannelId(t.channelId, &url, &sid)) {
      DecodeMode& m = modes[url][sid];
      m = std::max(m, t.id == solo ? DecodeMode::Full : DecodeMode::Reduced);
    }
    if (t.type == TileType::RadioList) {
      for (const ChannelState& c : model_->channels()) {
        if (!c.radio || (!t.channelIds.isEmpty() && !t.channelIds.contains(c.id))) continue;
        if (parseChannelId(c.id, &url, &sid)) {
          DecodeMode& m = modes[url][sid];
          m = std::max(m, DecodeMode::KeyFrames);  // radio: no video, audio meters + silence
        }
      }
    }
  }
  int video = 0;
  for (const auto& u : modes)
    for (const auto& s : u.second)
      if (s.second >= DecodeMode::Reduced) ++video;
  const bool economy = video > kEconomyTiles;
  decodedVideo_ = video;
  const ChannelProcessor::OwnerId owner = ChannelHub::ownerId(this);
  for (auto it = processors_.begin(); it != processors_.end(); ++it) {
    ChannelProcessor* p = it.value();
    p->clearServiceDecode(owner);
    const auto& m = modes[it.key()];
    QSet<int> sids;
    for (const engine::ServiceDesc& s : p->services()) sids.insert(s.serviceId);
    for (const auto& s : m) sids.insert(s.first);
    for (int sid : sids) {
      auto f = m.find(sid);
      DecodeMode mode = f == m.end() ? DecodeMode::Off : f->second;
      if (economy && mode == DecodeMode::Reduced) mode = DecodeMode::KeyFrames;
      p->setServiceDecode(owner, sid, mode);
      p->setPictureSize(owner, sid,
                        mode == DecodeMode::Full ? QSize(1280, 720) : (mode == DecodeMode::KeyFrames ? QSize(320, 180) : (mode == DecodeMode::Off ? QSize() : QSize(480, 270))));
      if (mode != DecodeMode::Off) p->setDetection(sid, detectionFor(channelId(it.key(), sid)));
    }
    p->setDetection(-1, detectionFor(QString()));
  }
}

}  // namespace mats::gui::mosaic
