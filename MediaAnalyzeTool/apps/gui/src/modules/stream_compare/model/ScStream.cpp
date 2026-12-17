#include "modules/stream_compare/model/ScStream.h"

#include <QColor>
#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <algorithm>
#include <cmath>

#include "mats/quality/ContentFeatures.h"
#if defined(MATS_GUI_HAVE_MEDIA)
#include "mats/media/MediaReader.h"
#endif

namespace mats::gui::sc {

QString seriesName(Series s) {
  switch (s) {
    case Series::BitAllocation: return QObject::tr("Bit allocation");
    case Series::InstantBitrate: return QObject::tr("Instant bitrate");
    case Series::Luminance: return QObject::tr("Luminance");
    case Series::Movement: return QObject::tr("Movement");
    case Series::LumaMovement: return QObject::tr("Luminance & movement");
    case Series::Sizes: return QObject::tr("Sizes");
    case Series::Qp: return QObject::tr("QP");
    default: return QString();
  }
}

QColor seriesColor(Series s) {
  switch (s) {
    case Series::BitAllocation: return QColor(0xe5, 0x39, 0x35);
    case Series::InstantBitrate: return QColor(0x26, 0xc6, 0xda);
    case Series::Luminance: return QColor(0xf4, 0xc4, 0x30);
    case Series::Movement: return QColor(0xff, 0x8a, 0x3d);
    case Series::LumaMovement: return QColor(0x9c, 0xcc, 0x65);
    case Series::Sizes: return QColor(0x43, 0xa0, 0x47);
    case Series::Qp: return QColor(0x3f, 0x51, 0xd8);
    default: return QColor(Qt::gray);
  }
}

ContentResult analyzeContent(const QString& path, const std::atomic<bool>* cancel, const std::function<void(double)>& progress) {
  ContentResult r;
#if defined(MATS_GUI_HAVE_MEDIA)
  mats::media::MediaReader reader;
  mats::media::ReaderOptions ro;
  ro.decodeAudio = false;
  const mats::Status s = reader.open(path.toStdString(), ro);
  if (!s.ok()) {
    r.error = QString::fromStdString(s.message());
    return r;
  }
  if (reader.videoDecoder()) r.decoder = QString::fromStdString(reader.videoDecoder()->codecName());
  mats::quality::ContentAnalyzer ca;
  mats::quality::ContentFeatures cf;
  mats::VideoFrame f;
  int n = 0;
  double movSum = 0;
  while (reader.nextVideo(&f)) {
    if (cancel && cancel->load()) {
      r.cancelled = true;
      r.error = QStringLiteral("cancelled");
      return r;
    }
    if (!ca.process(f, &cf)) continue;
    r.luma.push_back(cf.meanLuma);
    r.movement.push_back(cf.hasPrevious ? cf.meanAbsDiff : 0.0);
    movSum += r.movement.back();
    if (progress && (++n % 16) == 0) progress(std::max(0.0, reader.progress()));
  }
  r.lumaAvg = ca.meanLumaAvg();
  r.siMax = ca.siMax();
  r.tiMax = ca.tiMax();
  r.movementAvg = r.movement.empty() ? 0.0 : movSum / double(r.movement.size());
  if (r.luma.empty()) r.error = QStringLiteral("no frame decoded");
#else
  (void)path;
  (void)cancel;
  (void)progress;
  r.error = QStringLiteral("decoding (mats_media / FFmpeg) is not available in this build");
#endif
  return r;
}

std::vector<double> StreamData::instantBitrate(double windowSec) const {
  const auto& pics = probe.pictures;
  std::vector<double> out(pics.size(), 0.0);
  const int win = std::max(1, int(std::lround(windowSec * fps())));
  double sum = 0;
  for (size_t i = 0; i < pics.size(); ++i) {
    sum += double(pics[i].bytes) * 8.0;
    if (i >= size_t(win)) sum -= double(pics[i - size_t(win)].bytes) * 8.0;
    const size_t n = std::min(i + 1, size_t(win));
    out[i] = sum * fps() / double(n);
  }
  return out;
}

void StreamData::series(Series s, QVector<double>* x, QVector<double>* y) const {
  x->clear();
  y->clear();
  const double dt = 1.0 / fps();
  const auto& pics = probe.pictures;
  switch (s) {
    case Series::BitAllocation:
    case Series::Sizes:
      for (size_t i = 0; i < pics.size(); ++i) {
        x->append(double(i) * dt);
        y->append(double(pics[i].bytes) * (s == Series::BitAllocation ? 8.0 : 1.0));
      }
      break;
    case Series::Qp:
      for (size_t i = 0; i < pics.size(); ++i) {
        x->append(double(i) * dt);
        y->append(pics[i].qp >= 0 ? pics[i].qp : std::nan(""));
      }
      break;
    case Series::InstantBitrate: {
      const std::vector<double> ib = instantBitrate(1.0);
      for (size_t i = 0; i < ib.size(); ++i) {
        x->append(double(i) * dt);
        y->append(ib[i]);
      }
      break;
    }
    case Series::Luminance:
    case Series::Movement:
    case Series::LumaMovement: {
      const std::vector<double>& v = s == Series::Movement ? content.movement : content.luma;
      for (size_t i = 0; i < v.size(); ++i) {
        x->append(double(i) * dt);
        y->append(v[i]);
      }
      break;
    }
    default:
      break;
  }
}

QString StreamData::headerTitle() const { return demo ? path : QDir::toNativeSeparators(path); }

QString StreamData::headerDetail() const {
  if (!probeDone) return QObject::tr("[analysing...]");
  if (!probe.ok) return QObject::tr("[%1]").arg(probe.error);
  QString d = probe.summaryLine();
  if (contentRunning) d += QObject::tr("   decoding %1%").arg(int(contentProgress * 100));
  else if (contentDone && !content.error.isEmpty()) d += QObject::tr("   (luminance / movement: %1)").arg(content.error);
  return d;
}

}  // namespace mats::gui::sc
