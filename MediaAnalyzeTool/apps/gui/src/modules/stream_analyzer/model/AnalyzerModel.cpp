#include "modules/stream_analyzer/model/AnalyzerModel.h"

#include <algorithm>

namespace mats::gui::sa {

namespace {
constexpr int kMaxBitrateSamples = 36000;  // 1 h at 100 ms timeslice
constexpr int kMaxPcrSamples = 200000;
}  // namespace

AnalyzerModel::AnalyzerModel(QObject* parent) : QObject(parent) { qRegisterMetaType<BitrateSample>("mats::gui::sa::BitrateSample"); }

void AnalyzerModel::clear() {
  tsId_ = onid_ = 0;
  networkName_.clear();
  pids_.clear();
  services_.clear();
  siTables_.clear();
  epg_.clear();
  teletext_.clear();
  audio_.clear();
  gops_.clear();
  thumbnails_.clear();
  bitrate_.clear();
  pcr_.clear();
  etr290_.clear();
  status_ = AnalyzerStatus();
  Q_EMIT cleared();
}

void AnalyzerModel::setTransport(int tsId, int originalNetworkId, const QString& networkName) {
  tsId_ = tsId;
  onid_ = originalNetworkId;
  networkName_ = networkName;
  Q_EMIT transportChanged();
}

void AnalyzerModel::setPids(const QVector<PidInfo>& pids) {
  pids_ = pids;
  std::sort(pids_.begin(), pids_.end(), [](const PidInfo& a, const PidInfo& b) { return a.pid < b.pid; });
  Q_EMIT pidsChanged();
}

void AnalyzerModel::updatePid(const PidInfo& p) {
  auto it = std::lower_bound(pids_.begin(), pids_.end(), p.pid, [](const PidInfo& a, int pid) { return a.pid < pid; });
  if (it != pids_.end() && it->pid == p.pid)
    *it = p;
  else
    pids_.insert(it, p);
  Q_EMIT pidsChanged();
}

void AnalyzerModel::setServices(const QVector<ServiceInfo>& services) {
  services_ = services;
  Q_EMIT servicesChanged();
}

void AnalyzerModel::updateService(const ServiceInfo& s) {
  for (ServiceInfo& e : services_) {
    if (e.programNumber == s.programNumber) {
      e = s;
      Q_EMIT servicesChanged();
      return;
    }
  }
  services_.append(s);
  Q_EMIT servicesChanged();
}

void AnalyzerModel::setSiTables(const QVector<SiNode>& tables) {
  siTables_ = tables;
  Q_EMIT siTablesChanged();
}

void AnalyzerModel::setEpg(const QVector<EpgEvent>& events) {
  epg_ = events;
  std::sort(epg_.begin(), epg_.end(), [](const EpgEvent& a, const EpgEvent& b) {
    return a.serviceId != b.serviceId ? a.serviceId < b.serviceId : a.start < b.start;
  });
  for (ServiceInfo& s : services_) {
    const EpgEvent* now = presentFollowing(s.programNumber, false);
    const EpgEvent* next = presentFollowing(s.programNumber, true);
    s.nowTitle = now ? now->title : QString();
    s.nextTitle = next ? next->title : QString();
  }
  Q_EMIT epgChanged();
}

void AnalyzerModel::setTeletextPages(const QVector<TeletextPage>& pages) {
  teletext_ = pages;
  Q_EMIT teletextChanged();
}

void AnalyzerModel::setAudio(const QVector<AudioInfo>& audio) {
  audio_ = audio;
  Q_EMIT audioChanged(-1);
}

void AnalyzerModel::updateAudio(const AudioInfo& a) {
  for (AudioInfo& e : audio_) {
    if (e.serviceId == a.serviceId && e.pid == a.pid) {
      e = a;
      Q_EMIT audioChanged(a.serviceId);
      return;
    }
  }
  audio_.append(a);
  Q_EMIT audioChanged(a.serviceId);
}

void AnalyzerModel::setGop(int serviceId, const QVector<GopPicture>& pictures) {
  gops_.insert(serviceId, pictures);
  Q_EMIT gopChanged(serviceId);
}

void AnalyzerModel::appendGopPictures(int serviceId, const QVector<GopPicture>& pictures, int maxPictures) {
  QVector<GopPicture>& v = gops_[serviceId];
  v += pictures;
  if (maxPictures > 0 && v.size() > maxPictures) v.remove(0, v.size() - maxPictures);
  Q_EMIT gopChanged(serviceId);
}

void AnalyzerModel::setThumbnail(int serviceId, const QImage& image) {
  thumbnails_.insert(serviceId, image);
  Q_EMIT thumbnailChanged(serviceId);
}

void AnalyzerModel::addBitrateSample(const BitrateSample& s) {
  bitrate_.append(s);
  if (bitrate_.size() > kMaxBitrateSamples) bitrate_.remove(0, bitrate_.size() - kMaxBitrateSamples);
  Q_EMIT bitrateSampleAdded(s);
}

void AnalyzerModel::addPcrSample(double timeSec, double intervalMs, double accuracyNs) {
  pcr_.append(qMakePair(timeSec, qMakePair(intervalMs, accuracyNs)));
  if (pcr_.size() > kMaxPcrSamples) pcr_.remove(0, pcr_.size() - kMaxPcrSamples);
  Q_EMIT pcrSampleAdded(timeSec, intervalMs, accuracyNs);
}

void AnalyzerModel::setEtr290(const Etr290State& state) {
  etr290_.insert(state.code, state);
  Q_EMIT etr290Changed(state.code);
}

void AnalyzerModel::setStatus(const AnalyzerStatus& status) {
  status_ = status;
  Q_EMIT statusChanged();
}

void AnalyzerModel::addEvent(const mats::Event& event) { Q_EMIT eventAdded(event); }

const PidInfo* AnalyzerModel::pid(int pid) const {
  for (const PidInfo& p : pids_)
    if (p.pid == pid) return &p;
  return nullptr;
}

const ServiceInfo* AnalyzerModel::service(int programNumber) const {
  for (const ServiceInfo& s : services_)
    if (s.programNumber == programNumber) return &s;
  return nullptr;
}

QString AnalyzerModel::serviceName(int programNumber) const {
  const ServiceInfo* s = service(programNumber);
  return s && !s->name.isEmpty() ? s->name : tr("Program %1").arg(programNumber);
}

const EpgEvent* AnalyzerModel::presentFollowing(int serviceId, bool following) const {
  for (const EpgEvent& e : epg_)
    if (e.serviceId == serviceId && e.presentFollowing && e.following == following && e.tableId == 0x4E) return &e;
  return nullptr;
}

QString AnalyzerModel::kindName(PidKind k) {
  switch (k) {
    case PidKind::Video: return tr("Video");
    case PidKind::Audio: return tr("Audio");
    case PidKind::Subtitle: return tr("Subtitle");
    case PidKind::Teletext: return tr("Teletext");
    case PidKind::Data: return tr("Data");
    case PidKind::Section: return tr("SI/PSI");
    case PidKind::Null: return tr("Null");
    case PidKind::Unknown: break;
  }
  return tr("Unknown");
}

QString AnalyzerModel::formatBitrate(double bps) {
  if (bps >= 1e6) return QStringLiteral("%1 Mbps").arg(bps / 1e6, 0, 'f', 1);
  if (bps >= 1e3) return QStringLiteral("%1 kbps").arg(bps / 1e3, 0, 'f', 1);
  return QStringLiteral("%1 bps").arg(bps, 0, 'f', 0);
}

}  // namespace mats::gui::sa
