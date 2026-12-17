#include "modules/live_monitor/LiveRuntime.h"

#include "engine/ChannelHub.h"
#include "modules/live_monitor/LiveMonitorModule.h"

namespace mats::gui {

using engine::ChannelHub;
using engine::ChannelProcessor;

LiveRuntime::LiveRuntime(LiveMonitorModule* module) : QObject(module), module_(module) {}

LiveRuntime::~LiveRuntime() { stop(); }

int LiveRuntime::indexOf(const QString& url) const {
  for (int i = 0; i < module_->inputCount(); ++i)
    if (ChannelHub::normalize(module_->inputUrl(i)) == url) return i;
  return -1;
}

void LiveRuntime::sync(const QStringList& urls) {
  QStringList wanted;
  for (const QString& u : urls) wanted << ChannelHub::normalize(u);
  for (const QString& u : inputs_.keys())
    if (!wanted.contains(u)) {
      ChannelHub::instance().release(u, this);
      inputs_.remove(u);
    }
  const ChannelProcessor::OwnerId owner = ChannelHub::ownerId(this);
  for (const QString& url : wanted) {
    if (inputs_.contains(url) || url.isEmpty()) continue;
    ChannelProcessor* p = ChannelHub::instance().acquire(url, this);
    if (!p) continue;
    Input in;
    in.url = url;
    in.started.start();
    inputs_.insert(url, in);
    p->setPictureSize(owner, -1, QSize(480, 270));
    connect(p, &ChannelProcessor::qos, this, [this, url](const engine::QosInfo& q) { onQos(url, q); });
    connect(p, &ChannelProcessor::servicesChanged, this, [this, url](const QVector<engine::ServiceDesc>& s) { onServices(url, s); });
    connect(p, &ChannelProcessor::picture, this, [this, url](int sid, const QImage& img) {
      auto it = inputs_.find(url);
      if (it == inputs_.end() || sid != it->firstService) return;
      if (it->startupMs < 0) it->startupMs = it->started.elapsed();
      const int i = indexOf(url);
      if (i >= 0) module_->setThumbnail(i, img);
    });
    connect(p, &ChannelProcessor::stateChanged, this, [this, url](const QString& state, const QString& detail) {
      const int i = indexOf(url);
      if (i >= 0) module_->setInputState(i, detail.isEmpty() ? state : QStringLiteral("%1: %2").arg(state, detail));
    });
    const int i = indexOf(url);
    if (i >= 0) module_->setInputState(i, p->state());
    const QVector<engine::ServiceDesc> known = p->services();
    if (!known.isEmpty()) onServices(url, known);
  }
}

void LiveRuntime::onServices(const QString& url, const QVector<engine::ServiceDesc>& services) {
  auto it = inputs_.find(url);
  ChannelProcessor* p = ChannelHub::instance().find(url);
  if (it == inputs_.end() || !p) return;
  int first = -1;
  for (const engine::ServiceDesc& s : services)
    if (s.videoPid >= 0) {
      first = s.serviceId;
      break;
    }
  if (first == it->firstService) return;
  const ChannelProcessor::OwnerId owner = ChannelHub::ownerId(this);
  p->clearServiceDecode(owner);
  if (first >= 0) p->setServiceDecode(owner, first, engine::DecodeMode::KeyFrames);  // thumbnail only
  it->firstService = first;
}

void LiveRuntime::stop() {
  ChannelHub::instance().releaseAll(this);
  inputs_.clear();
}

void LiveRuntime::onQos(const QString& url, const engine::QosInfo& q) {
  auto it = inputs_.find(url);
  const int i = indexOf(url);
  if (it == inputs_.end() || i < 0) return;
  Input& in = *it;
  const bool receiving = q.state == QLatin1String("receiving");
  if (in.receiving && !receiving) ++in.stalls;
  if (!receiving && in.lastQosSec >= 0) in.noDataSec += q.timeSec - in.lastQosSec;
  in.receiving = receiving;
  in.lastQosSec = q.timeSec;

  LiveMonitorModule::QosSample s;
  s.bitrateBps = q.bitrateBps;
  s.jitterMs = q.jitterMs;
  s.lossPercent = q.lossPercent;
  s.packets = q.packets;
  s.lost = q.lost;
  s.mdiDfMs = q.mdiDfMs;
  s.mdiMlr = q.mdiMlr;
  module_->updateQos(i, q.timeSec, s);
  module_->setProtocolJson(i, q.protocol);
  module_->setInputState(i, q.state);
  LiveMonitorModule::QoeInfo qoe;
  qoe.state = q.state;
  qoe.startupMs = double(in.startupMs);
  qoe.stalls = in.stalls;
  qoe.rebufferRatio = q.timeSec > 0 ? in.noDataSec / q.timeSec : 0.0;
  module_->setQoe(i, qoe);
}

}  // namespace mats::gui
