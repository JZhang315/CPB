#include "app/ModuleRegistry.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QUrl>

#include "modules/ip_probe/IpProbeModule.h"
#include "modules/live_monitor/LiveMonitorModule.h"
#include "modules/monitor/MonitorModule.h"
#include "modules/mosaic/MosaicModule.h"
#include "modules/qc/QcModule.h"
#include "modules/stream_analyzer/StreamAnalyzerModule.h"
#include "modules/stream_compare/StreamCompareModule.h"
#include "modules/streameye/StreamEyeModule.h"
#include "modules/vq_estimator/VqEstimatorModule.h"
#include "modules/yuv_viewer/YuvViewerModule.h"

namespace mats::gui {

namespace {

QString trModule(const char* text) { return QCoreApplication::translate("mats::gui::ModuleRegistry", text); }

// One registry entry: module class, id (= moduleId() = icon name = settings key), title, sidebar label, description.
template <typename T>
ModuleInfo entry(const char* id, const char* title, const char* shortTitle, const char* description) {
  return {QLatin1String(id), trModule(title), trModule(shortTitle), trModule(description),
          [](QWidget* parent) -> ModuleWidget* { return new T(parent); }};
}

}  // namespace

// =====================================================================================================================
// MODULE TABLE - sidebar order. To add a module: create src/modules/<id>/ (sources are globbed by CMake), include its
// header above and add ONE line here. Provide resources/icons/<id>.svg (listed in resources.qrc) for the sidebar icon.
// =====================================================================================================================
const QVector<ModuleInfo>& ModuleRegistry::modules() {
  static const QVector<ModuleInfo> list = {
      entry<StreamAnalyzerModule>("stream_analyzer", "Stream Analyzer", "Stream\nAnalyzer", "MPEG-TS structure, PSI/SI, PCR, bitrates, ETR 290, SCTE-35, T2-MI, containers"),
      entry<StreamEyeModule>("streameye", "StreamEye", "StreamEye", "Elementary stream / codec analysis: frames, GOP, macroblocks, headers"),
      entry<VqEstimatorModule>("vq_estimator", "Video Quality Estimator", "Video\nQuality", "Full-reference metrics: PSNR, SSIM, MS-SSIM, VMAF, VQM, NQI"),
      entry<YuvViewerModule>("yuv_viewer", "YUV Viewer", "YUV\nViewer", "Raw YUV playback, component views, pixel inspector, compare"),
      entry<StreamCompareModule>("stream_compare", "Stream Compare", "Stream\nCompare", "Compare N encoded streams: bit allocation, bitrate, luminance, movement, sizes, QP"),
      entry<MosaicModule>("mosaic", "DVB Mosaic", "Mosaic", "Multi-channel wall with thumbnails, audio meters and alarms"),
      entry<MonitorModule>("monitor", "DVB Monitor", "DVB\nMonitor", "24/7 monitoring: ETR 290, SI/PSI changes, SCTE-35, loudness, alarms, SNMP"),
      entry<LiveMonitorModule>("live_monitor", "Live Monitor", "Live\nMonitor", "Live IP inputs: QoS (jitter, loss, MDI), QoE, network-wide overview"),
      entry<IpProbeModule>("ip_probe", "IP Probe (ST 2110)", "IP Probe\nST 2110", "SMPTE ST 2110 / 2022-6 / 2022-7 / PTP flow analysis from pcap, multicast or the demo source"),
      entry<QcModule>("qc", "Automated QC", "QC", "File-based quality control against delivery profiles"),
  };
  return list;
}

QStringList ModuleRegistry::ids() {
  QStringList l;
  for (const ModuleInfo& m : modules()) l << m.id;
  return l;
}

const ModuleInfo* ModuleRegistry::find(const QString& id) {
  for (const ModuleInfo& m : modules())
    if (m.id == id) return &m;
  return nullptr;
}

int ModuleRegistry::indexOf(const QString& id) {
  const QVector<ModuleInfo>& l = modules();
  for (int i = 0; i < l.size(); ++i)
    if (l[i].id == id) return i;
  return -1;
}

ModuleWidget* ModuleRegistry::create(const QString& id, QWidget* parent) {
  const ModuleInfo* info = find(id);
  return info && info->create ? info->create(parent) : nullptr;
}

QString ModuleRegistry::suggestModuleFor(const QString& pathOrUrl) {
  const QString s = pathOrUrl.trimmed();
  const QUrl url(s);
  const QString scheme = url.scheme().toLower();
  if (scheme == QLatin1String("demo")) return QStringLiteral("ip_probe");  // demo://st2110
  if (scheme.size() > 1 && scheme != QLatin1String("file")) return QStringLiteral("live_monitor");
  const QString ext = QFileInfo(scheme == QLatin1String("file") ? url.toLocalFile() : s).suffix().toLower();
  static const QStringList yuv = {QStringLiteral("yuv"), QStringLiteral("y4m"), QStringLiteral("rgb"), QStringLiteral("raw")};
  static const QStringList es = {QStringLiteral("264"), QStringLiteral("h264"), QStringLiteral("avc"), QStringLiteral("265"),
                                 QStringLiteral("h265"), QStringLiteral("hevc"), QStringLiteral("266"), QStringLiteral("vvc"),
                                 QStringLiteral("ivf"), QStringLiteral("obu"), QStringLiteral("m2v"), QStringLiteral("mpv")};
  static const QStringList ip = {QStringLiteral("pcap"), QStringLiteral("pcapng"), QStringLiteral("cap"), QStringLiteral("sdp")};
  if (ip.contains(ext) && find(QStringLiteral("ip_probe"))) return QStringLiteral("ip_probe");  // ST 2110 / 2022 captures
  if (yuv.contains(ext)) return QStringLiteral("yuv_viewer");
  if (es.contains(ext)) return QStringLiteral("streameye");
  return QStringLiteral("stream_analyzer");  // TS / PS / MP4 / MKV / AVI ... (container + transport analysis)
}

}  // namespace mats::gui
