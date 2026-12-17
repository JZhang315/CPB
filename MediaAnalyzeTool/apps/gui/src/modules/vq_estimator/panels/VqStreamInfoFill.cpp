#include "modules/vq_estimator/panels/VqStreamInfoFill.h"

#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <utility>

#include "app/QtCompat.h"
#include "widgets/VqFrameChart.h"
#include "widgets/VqStreamInfoTree.h"

namespace mats::gui::vq {

QString groupDigits(qint64 v) {
  const bool neg = v < 0;
  QString s = QString::number(neg ? -v : v);
  for (int i = compat::count(s) - 3; i > 0; i -= 3) s.insert(i, QLatin1Char(' '));
  return neg ? QLatin1Char('-') + s : s;
}

namespace {

QString fmtDuration(double sec) { return VqFrameChart::formatTime(sec); }

QString pct(double share) { return QStringLiteral("%1%").arg(share * 100.0, 0, 'f', 2); }

void addTypeRows(VqStreamInfoTree* tree, QTreeWidgetItem* parent, const mats::codec::StreamStats& st, bool sizes) {
  const struct {
    const char* name;
    const mats::codec::FrameTypeStreamStats* s;
    char type;
  } rows[] = {{"I", &st.i, 'I'}, {"P", &st.p, 'P'}, {"B", &st.b, 'B'}, {"other", &st.other, '?'}};
  for (const auto& r : rows) {
    if (r.s->count <= 0) continue;
    const QColor c = VqFrameChart::typeColor(r.type, false);
    if (!sizes) {
      tree->addRow(parent, QLatin1String(r.name), QStringLiteral("%1 (%2)").arg(r.s->count).arg(pct(r.s->countShare)), r.s->countShare, c);
    } else {
      const QString ratio = r.s->encodeRatio > 0 ? QString::number(qint64(std::llround(r.s->encodeRatio))) : QStringLiteral("-");
      tree->addRow(parent, QLatin1String(r.name), QStringLiteral("%1 / %2").arg(groupDigits(qint64(std::llround(r.s->sizeAvg))), ratio), r.s->bitsShare, c);
    }
  }
}

}  // namespace

void fillEncodedInfo(VqStreamInfoTree* tree, const EsProbeResult& r, bool showEPsnr) {
  tree->clearInfo();
  if (!r.ok) {
    tree->addRow(nullptr, QObject::tr("file"), QFileInfo(r.path).fileName());
    tree->addRow(nullptr, QObject::tr("error"), r.error);
    return;
  }
  const mats::codec::StreamStats& st = r.stats;
  tree->addRow(nullptr, QObject::tr("stream type"), r.codecDisplay);
  if (!r.profile.isEmpty()) tree->addRow(nullptr, QObject::tr("profile"), r.profile);
  if (!r.level.isEmpty()) tree->addRow(nullptr, QObject::tr("level"), r.level);
  tree->addRow(nullptr, QObject::tr("chroma format"), r.chroma);
  tree->addRow(nullptr, QObject::tr("bitdepth"), QString::number(r.bitDepth));
  tree->addRow(nullptr, QObject::tr("resolution"), QStringLiteral("%1 x %2").arg(r.width).arg(r.height));
  tree->addRow(nullptr, QObject::tr("frame rate"), QString::number(r.fps, 'f', 2));
  if (!r.codingMode.isEmpty()) tree->addRow(nullptr, QObject::tr("coding mode"), r.codingMode);
  tree->addRow(nullptr, QObject::tr("declared bitrate"), r.declaredBitrate.isEmpty() ? QObject::tr("Undefined") : r.declaredBitrate);
  tree->addRow(nullptr, QObject::tr("duration"), fmtDuration(r.durationSec));
  if (r.containerDurationSec > 0) tree->addRow(nullptr, QObject::tr("mux duration"), fmtDuration(r.containerDurationSec));
  if (!r.container.isEmpty()) tree->addRow(nullptr, QObject::tr("container"), r.container);
  tree->addRow(nullptr, QObject::tr("avg bitrate"), QStringLiteral("%1 kbit/s").arg(st.avgBitrateBps / 1000.0, 0, 'f', 1));
  if (showEPsnr)
    tree->addRow(nullptr, QObject::tr("ePSNR (estimate)"),
                 std::isfinite(r.ePsnr) ? QStringLiteral("%1 dB").arg(r.ePsnr, 0, 'f', 2) : QObject::tr("n/a for %1").arg(r.codecDisplay));

  QTreeWidgetItem* frames = tree->addSection(QObject::tr("frames"));
  tree->addRow(frames, QObject::tr("count"), QString::number(st.pictureCount));
  addTypeRows(tree, frames, st, false);
  QTreeWidgetItem* sizes = tree->addSection(QObject::tr("size (byte) / encode ratio (avg)"));
  tree->addRow(sizes, QObject::tr("all"), QStringLiteral("%1 / %2")
                                               .arg(groupDigits(qint64(std::llround(st.all.sizeAvg))))
                                               .arg(st.all.encodeRatio > 0 ? QString::number(qint64(std::llround(st.all.encodeRatio))) : QStringLiteral("-")));
  addTypeRows(tree, sizes, st, true);

  QTreeWidgetItem* bits = tree->addSection(QObject::tr("bit allocation"));
  tree->addRow(bits, QObject::tr("max"), QStringLiteral("%1 [%2]").arg(groupDigits(st.bitsMax)).arg(st.bitsMaxIndex));
  tree->addRow(bits, QObject::tr("avg"), groupDigits(qint64(std::llround(st.bitsAvg))));
  tree->addRow(bits, QObject::tr("min"), QStringLiteral("%1 [%2]").arg(groupDigits(st.bitsMin)).arg(st.bitsMinIndex));
  QTreeWidgetItem* inst = tree->addSection(QObject::tr("instant bitrate"));
  tree->addRow(inst, QObject::tr("max / min"), QStringLiteral("%1 / %2")
                                                    .arg(groupDigits(qint64(std::llround(st.instantBitrateMaxBps))))
                                                    .arg(groupDigits(qint64(std::llround(st.instantBitrateMinBps)))));
  if (st.qpAvg >= 0) {
    QTreeWidgetItem* qp = tree->addSection(QObject::tr("qp"));
    tree->addRow(qp, QObject::tr("qp min"), QString::number(st.qpMin, 'f', st.qpMin == std::floor(st.qpMin) ? 0 : 2));
    tree->addRow(qp, QObject::tr("qp avg"), QString::number(st.qpAvg, 'f', 2));
    tree->addRow(qp, QObject::tr("qp max"), QString::number(st.qpMax, 'f', st.qpMax == std::floor(st.qpMax) ? 0 : 2));
    for (const auto& t : {std::make_pair("I", &st.i), std::make_pair("P", &st.p), std::make_pair("B", &st.b)})
      if (t.second->qpAvg >= 0) tree->addRow(qp, QObject::tr("qp avg %1").arg(QLatin1String(t.first)), QString::number(t.second->qpAvg, 'f', 2));
  }
  if (r.gop.gopCount > 0) {
    QTreeWidgetItem* gop = tree->addSection(QObject::tr("gop"));
    tree->addRow(gop, QObject::tr("count"), QString::number(r.gop.gopCount));
    tree->addRow(gop, QObject::tr("length min / avg / max"),
                 QStringLiteral("%1 / %2 / %3").arg(r.gop.gopLengthMin).arg(r.gop.gopLengthAvg, 0, 'f', 1).arg(r.gop.gopLengthMax));
    tree->addRow(gop, QObject::tr("structure"), r.gop.openGopCount > 0 ? QObject::tr("open GOP") : QObject::tr("closed GOP"));
  }
  // syntax element distribution: only when a block parser produced it
  if (!r.distribution.empty() && r.distributionTotalBits > 0) {
    QTreeWidgetItem* dist = tree->addSection(QObject::tr("distribution (bits)"));
    dist->setToolTip(0, r.distributionNote);
    const QColor c(0x2f, 0x80, 0xed);
    tree->addRow(dist, QObject::tr("total_size"), QStringLiteral("%1 (100%)").arg(groupDigits(qint64(std::llround(r.distributionTotalBits)))), 1.0, c);
    std::vector<EsDistribution> sorted = r.distribution;
    std::stable_sort(sorted.begin(), sorted.end(), [](const EsDistribution& a, const EsDistribution& b) { return a.bits > b.bits; });
    for (const EsDistribution& e : sorted) {
      const double share = e.bits / r.distributionTotalBits;
      tree->addRow(dist, e.name, QStringLiteral("%1 (%2)").arg(groupDigits(qint64(std::llround(e.bits)))).arg(pct(share)), share, c);
    }
    tree->addRow(dist, QObject::tr("pictures"), QString::number(r.distributionPictures))->setToolTip(1, r.distributionNote);
  }
  tree->expandAll();
}

void fillPlainInfo(VqStreamInfoTree* tree, const InputSpec& spec, int width, int height, mats::PixelFormat format, double fps, int64_t frames,
                   const QString& codec) {
  tree->clearInfo();
  const mats::PixelFormatInfo& info = mats::pixelFormatInfo(format);
  tree->addRow(nullptr, QObject::tr("stream type"), spec.raw ? QObject::tr("raw video (%1)").arg(QLatin1String(info.name)) : codecDisplayName(codec));
  QString chroma = QStringLiteral("4:4:4");
  if (!info.hasChroma)
    chroma = QStringLiteral("4:0:0");
  else if (info.chromaShiftX == 1 && info.chromaShiftY == 1)
    chroma = QStringLiteral("4:2:0");
  else if (info.chromaShiftX == 1)
    chroma = QStringLiteral("4:2:2");
  if (info.isRgb) chroma = QStringLiteral("RGB");
  tree->addRow(nullptr, QObject::tr("chroma format"), chroma);
  tree->addRow(nullptr, QObject::tr("bitdepth"), QString::number(info.bitDepth));
  tree->addRow(nullptr, QObject::tr("resolution"), QStringLiteral("%1 x %2").arg(width).arg(height));
  tree->addRow(nullptr, QObject::tr("frame rate"), QString::number(fps, 'f', 2));
  tree->addRow(nullptr, QObject::tr("duration"), frames > 0 && fps > 0 ? fmtDuration(double(frames) / fps) : QObject::tr("unknown"));
  tree->addRow(nullptr, QObject::tr("frames"), frames >= 0 ? QString::number(frames) : QObject::tr("unknown"));
  if (spec.frameOffset > 0) tree->addRow(nullptr, QObject::tr("start offset"), QString::number(spec.frameOffset));
  tree->addRow(nullptr, QObject::tr("file"), QFileInfo(spec.path).fileName())->setToolTip(1, spec.path);
}

}  // namespace mats::gui::vq
