#include "engine/EngineTypes.h"

#include <QCoreApplication>

namespace mats::gui::engine {

QString decodeModeName(DecodeMode m) {
  switch (m) {
    case DecodeMode::Off: return QStringLiteral("off");
    case DecodeMode::KeyFrames: return QStringLiteral("key frames");
    case DecodeMode::Reduced: return QStringLiteral("reduced");
    case DecodeMode::Full: return QStringLiteral("full");
  }
  return QString();
}

bool ServiceDesc::operator==(const ServiceDesc& o) const {
  if (serviceId != o.serviceId || name != o.name || provider != o.provider || radio != o.radio || pmtPid != o.pmtPid || pcrPid != o.pcrPid ||
      videoPid != o.videoPid || videoCodec != o.videoCodec || audioPids != o.audioPids || subtitles != o.subtitles || teletext != o.teletext ||
      ait != o.ait || scrambled != o.scrambled || eitPresentFollowing != o.eitPresentFollowing || components.size() != o.components.size())
    return false;
  for (int i = 0; i < components.size(); ++i) {
    const ComponentDesc& a = components[i];
    const ComponentDesc& b = o.components[i];
    if (a.pid != b.pid || a.kind != b.kind || a.codec != b.codec || a.language != b.language) return false;
  }
  return true;
}

bool DetectionConfig::operator==(const DetectionConfig& o) const {
  return blackEnabled == o.blackEnabled && blackSec == o.blackSec && blackLuma == o.blackLuma && freezeEnabled == o.freezeEnabled &&
         freezeSec == o.freezeSec && freezeDiff == o.freezeDiff && silenceEnabled == o.silenceEnabled && silenceSec == o.silenceSec &&
         silenceDbfs == o.silenceDbfs && aspectEnabled == o.aspectEnabled && aspectSec == o.aspectSec &&
         serviceLossEnabled == o.serviceLossEnabled && serviceLossSec == o.serviceLossSec && pidLossEnabled == o.pidLossEnabled &&
         pidLossSec == o.pidLossSec;
}

void registerMetaTypes() {
  static bool done = false;
  if (done) return;
  done = true;
  qRegisterMetaType<ServiceDesc>("mats::gui::engine::ServiceDesc");
  qRegisterMetaType<ServiceStatus>("mats::gui::engine::ServiceStatus");
  qRegisterMetaType<EtrCheck>("mats::gui::engine::EtrCheck");
  qRegisterMetaType<QosInfo>("mats::gui::engine::QosInfo");
  qRegisterMetaType<VqInfo>("mats::gui::engine::VqInfo");
  qRegisterMetaType<LoudnessInfo>("mats::gui::engine::LoudnessInfo");
  qRegisterMetaType<QVector<ServiceDesc>>("QVector<mats::gui::engine::ServiceDesc>");
  qRegisterMetaType<QVector<ServiceStatus>>("QVector<mats::gui::engine::ServiceStatus>");
  qRegisterMetaType<QVector<EtrCheck>>("QVector<mats::gui::engine::EtrCheck>");
  qRegisterMetaType<QVector<float>>("QVector<float>");
}

}  // namespace mats::gui::engine
