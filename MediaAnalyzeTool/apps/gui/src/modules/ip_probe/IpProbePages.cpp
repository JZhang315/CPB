#include "modules/ip_probe/IpProbePages.h"

#if MATS_GUI_HAVE_ST2110
#include <QComboBox>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QProgressBar>
#include <QScrollArea>
#include <QSplitter>
#include <QVBoxLayout>
#include <cmath>

#include "app/ThemeManager.h"
#include "modules/ip_probe/IpProbeFormat.h"
#include "modules/ip_probe/VideoFlowPage.h"
#include "widgets/JsonTreeView.h"
#include "widgets/LevelMeter.h"
#include "widgets/TableWidgetBase.h"

namespace mats::gui::ipprobe {

using namespace mats::st2110;

namespace {

QString tr2(const char* s) { return QCoreApplication::translate("mats::gui::ipprobe::IpProbePages", s); }

QString dbText(double db) { return db <= kSilenceDbfs + 0.5 ? QStringLiteral("-inf") : QString::number(db, 'f', 1); }

QString statsNs(const RunningStats& s) {
  if (!s.count()) return QStringLiteral("-");
  return QStringLiteral("%1 / %2 / %3").arg(fmtNs(s.min()), fmtNs(s.mean()), fmtNs(s.max()));
}

QGroupBox* group(const QString& title, QWidget* parent) { return new QGroupBox(title, parent); }

QScrollArea* scrollWrap(QWidget* content, QWidget* parent) {
  auto* sa = new QScrollArea(parent);
  sa->setWidgetResizable(true);
  sa->setFrameShape(QFrame::NoFrame);
  sa->setWidget(content);
  return sa;
}

void setRowsKeyValue(TableWidgetBase* t, const QVector<QPair<QString, QString>>& rows) {
  t->setRowCount(int(rows.size()));
  for (int r = 0; r < rows.size(); ++r) {
    t->setCellText(r, 0, rows[r].first);
    t->setCellText(r, 1, rows[r].second);
  }
}

}  // namespace

// =============================================================================================== identity rows

void IdentityRows::build(QFormLayout* f) {
  name = addValueRow(f, tr2("Name"));
  type = addValueRow(f, tr2("Type"), tr2("Protocol / how the flow was classified"));
  src = addValueRow(f, tr2("Source"));
  dst = addValueRow(f, tr2("Destination"));
  ssrc = addValueRow(f, tr2("SSRC / PT"));
  status = addValueRow(f, tr2("Status"));
  bitrate = addValueRow(f, tr2("Bitrate (L2)"));
  packets = addValueRow(f, tr2("Packets"));
  pit = addValueRow(f, tr2("PIT"), tr2("Inter-packet time min / avg / max"));
  rtpSeq = addValueRow(f, tr2("RTP sequence"), tr2("lost / gap events / duplicates / reordered"));
}

void IdentityRows::update(const FlowInfo& i) {
  name->setText(QString::fromStdString(i.displayName()));
  type->setText(QStringLiteral("%1 (%2)").arg(protocolText(i.protocol), QString::fromStdString(i.classification)));
  src->setText(QString::fromStdString(i.key.src.toString()));
  dst->setText(QString::fromStdString(i.key.dst.toString()) + (i.vlanId >= 0 ? tr2("  (VLAN %1)").arg(i.vlanId) : QString()));
  ssrc->setText(i.isRtp ? QStringLiteral("%1 / %2").arg(fmtHex32(i.key.ssrc)).arg(i.payloadType) : tr2("not RTP"));
  QString st = statusText(i.status);
  if (!i.statusReasons.empty()) {
    QStringList rs;
    for (const auto& r : i.statusReasons) rs << QString::fromStdString(r);
    st += QStringLiteral(" - ") + rs.join(QStringLiteral(", "));
  }
  if (i.worstStatus != i.status && i.worstStatus < i.status) st += tr2("  (worst since reset: %1)").arg(statusText(i.worstStatus));
  status->setText(st);
  status->setStyleSheet(QStringLiteral("color:%1;font-weight:bold;").arg(statusColor(i.status).name()));
  status->setWordWrap(true);
  bitrate->setText(QStringLiteral("%1 (payload %2), %3 pkt/s").arg(fmtBitrate(i.wireBitrate), fmtBitrate(i.payloadBitrate)).arg(i.packetRate, 0, 'f', 0));
  packets->setText(QStringLiteral("%1 (%2 payload bytes)").arg(fmtCount(i.packets), fmtCount(i.payloadBytes)));
  pit->setText(statsNs(i.pitNs) + (i.timestampsPrecise ? QString() : tr2("  (estimated)")));
  rtpSeq->setText(i.isRtp ? QStringLiteral("%1 / %2 / %3 / %4")
                                .arg(fmtCount(i.rtpSeq.lost), fmtCount(i.rtpSeq.gapEvents), fmtCount(i.rtpSeq.duplicates), fmtCount(i.rtpSeq.reordered))
                          : QStringLiteral("-"));
}

// ======================================================================================================= audio

AudioFlowPage::AudioFlowPage(QWidget* parent) : QWidget(parent) {
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  auto* content = new QWidget(this);
  auto* grid = new QGridLayout(content);
  grid->setContentsMargins(2, 2, 2, 2);
  grid->setSpacing(6);
  outer->addWidget(scrollWrap(content, this));

  QGroupBox* idBox = group(tr("Stream identity"), content);
  QFormLayout* f = makeForm(idBox);
  id_.build(f);
  grid->addWidget(idBox, 0, 0, Qt::AlignTop);

  QGroupBox* fmtBox = group(tr("Audio format and checks"), content);
  QFormLayout* f2 = makeForm(fmtBox);
  encoding_ = addValueRow(f2, tr("Encoding"));
  rate_ = addValueRow(f2, tr("Sample rate"));
  channels_ = addValueRow(f2, tr("Channels"));
  ptime_ = addValueRow(f2, tr("Packet time"), tr("declared (SDP) / measured mean arrival interval"));
  spp_ = addValueRow(f2, tr("Samples / packet"));
  order_ = addValueRow(f2, tr("Channel order"));
  from_ = addValueRow(f2, tr("Format from"));
  sizeErr_ = addValueRow(f2, tr("Size errors"), tr("Payload not a whole number of sample frames / unexpected size"));
  tsDisc_ = addValueRow(f2, tr("RTP TS discontinuities"), tr("RTP timestamp step != samples per packet (after accounting for losses)"));
  interval_ = addValueRow(f2, tr("Packet interval"), tr("min / avg / max arrival interval"));
  grid->addWidget(fmtBox, 0, 1, Qt::AlignTop);

  QGroupBox* meterBox = group(tr("Levels (last %1 window)").arg(tr("400 ms")), content);
  auto* mh = new QHBoxLayout(meterBox);
  peak_ = new LevelMeter(meterBox);
  peak_->setTitle(tr("Peak dBFS"));
  peak_->setMinimumHeight(200);
  rms_ = new LevelMeter(meterBox);
  rms_->setTitle(tr("RMS dBFS"));
  rms_->setMinimumHeight(200);
  rms_->setPeakHoldEnabled(false);
  mh->addWidget(peak_);
  mh->addWidget(rms_);
  channels2_ = new TableWidgetBase({tr("Channel"), tr("Peak dBFS"), tr("RMS dBFS"), tr("Peak hold dBFS")}, meterBox);
  channels2_->setSortingEnabled(false);
  channels2_->setMinimumWidth(280);
  mh->addWidget(channels2_, 1);
  grid->addWidget(meterBox, 1, 0, 1, 2);

  QGroupBox* recentBox = group(tr("Recent packets (last 100)"), content);
  auto* rv = new QVBoxLayout(recentBox);
  recent_ = new RecentPacketsTable(recentBox);
  recent_->setMinimumHeight(220);
  rv->addWidget(recent_);
  grid->addWidget(recentBox, 2, 0, 1, 2);
  grid->setColumnStretch(0, 1);
  grid->setColumnStretch(1, 1);
  grid->setRowStretch(3, 1);
}

void AudioFlowPage::setSnapshot(const FlowSnapshot& s) {
  id_.update(s.info);
  recent_->setPackets(s.info.recent, false, s.info.timestampsPrecise);
  if (!s.audio) return;
  const AudioStats& a = *s.audio;
  encoding_->setText(QString::fromStdString(a.format.encoding.empty() ? std::string("?") : a.format.encoding) +
                     (s.info.protocol == FlowProtocol::St2110_31 ? tr(" (ST 2110-31 AES3 - label bits not decoded, partial)") : QString()));
  rate_->setText(a.format.sampleRate ? tr("%1 Hz").arg(a.format.sampleRate) : QStringLiteral("-"));
  channels_->setText(QString::number(a.format.channels));
  ptime_->setText(QStringLiteral("%1 ms / %2 ms").arg(a.format.ptimeMs, 0, 'f', 3).arg(a.measuredPtimeMs, 0, 'f', 3));
  spp_->setText(QString::number(a.samplesPerPacket));
  order_->setText(a.format.channelOrder.empty() ? QStringLiteral("-") : QString::fromStdString(a.format.channelOrder));
  from_->setText(a.formatFromSdp ? tr("SDP") : QString::fromStdString(a.format.source.empty() ? std::string("heuristic") : a.format.source));
  sizeErr_->setText(fmtCount(a.sizeErrors));
  tsDisc_->setText(fmtCount(a.tsDiscontinuities));
  interval_->setText(statsNs(a.packetIntervalNs) + (s.info.timestampsPrecise ? QString() : tr("  (estimated)")));
  const int n = int(a.levels.size());
  if (n != lastChannels_) {
    lastChannels_ = n;
    QStringList labels;
    for (int c = 0; c < n; ++c) labels << QString::number(c + 1);
    peak_->setChannelCount(n);
    peak_->setChannelLabels(labels);
    rms_->setChannelCount(n);
    rms_->setChannelLabels(labels);
    channels2_->setRowCount(n);
  }
  QVector<float> pk, rm;
  for (int c = 0; c < n; ++c) {
    const AudioChannelLevel& l = a.levels[size_t(c)];
    pk << float(l.peakDbfs);
    rm << float(l.rmsDbfs);
    channels2_->setCellText(c, 0, QString::number(c + 1));
    channels2_->setCellText(c, 1, dbText(l.peakDbfs));
    channels2_->setCellText(c, 2, dbText(l.rmsDbfs));
    channels2_->setCellText(c, 3, dbText(l.peakHoldDbfs));
  }
  peak_->setLevels(pk);
  rms_->setLevels(rm);
}

// ========================================================================================================= ANC

AncFlowPage::AncFlowPage(QWidget* parent) : QWidget(parent) {
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  auto* content = new QWidget(this);
  auto* grid = new QGridLayout(content);
  grid->setContentsMargins(2, 2, 2, 2);
  grid->setSpacing(6);
  outer->addWidget(scrollWrap(content, this));

  QGroupBox* idBox = group(tr("Stream identity"), content);
  id_.build(makeForm(idBox));
  grid->addWidget(idBox, 0, 0, Qt::AlignTop);

  QGroupBox* tcBox = group(tr("Timecode / AFD / counters"), content);
  auto* tv = new QVBoxLayout(tcBox);
  timecode_ = new QLabel(QStringLiteral("--:--:--:--"), tcBox);
  // the application style sheet sets the font size on QWidget, so size it through a style sheet as well
  timecode_->setStyleSheet(QStringLiteral("QLabel{font-size:20pt;font-weight:bold;font-family:monospace;}"));
  timecode_->setAlignment(Qt::AlignCenter);
  timecode_->setToolTip(tr("Last SMPTE ST 12-2 ancillary timecode (ATC, DID 0x60 / SDID 0x60)"));
  tv->addWidget(timecode_);
  QFormLayout* f = makeForm(nullptr);
  afd_ = addValueRow(f, tr("AFD"));
  field_ = addValueRow(f, tr("Last field (F bits)"));
  rtpPkts_ = addValueRow(f, tr("RTP packets"));
  ancPkts_ = addValueRow(f, tr("ANC packets"));
  empty_ = addValueRow(f, tr("Empty RTP packets"), tr("ANC_Count = 0 (keep-alive)"));
  errors_ = addValueRow(f, tr("Errors"), tr("parse / parity / checksum"));
  undeclared_ = addValueRow(f, tr("Undeclared DID/SDID"), tr("Packets with a DID/SDID not listed in the SDP (only checked when the SDP lists any)"));
  tv->addLayout(f);
  grid->addWidget(tcBox, 0, 1, Qt::AlignTop);

  QGroupBox* typesBox = group(tr("DID / SDID"), content);
  auto* tyv = new QVBoxLayout(typesBox);
  types_ = new TableWidgetBase({tr("DID"), tr("SDID"), tr("Type"), tr("Count"), tr("Last line"), tr("Data count"), tr("Checksum errors"), tr("Declared")},
                               typesBox);
  types_->setMinimumHeight(160);
  types_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  types_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
  types_->horizontalHeader()->setStretchLastSection(false);
  tyv->addWidget(types_);
  grid->addWidget(typesBox, 1, 0, 1, 2);

  QGroupBox* recentBox = group(tr("Recent packets (last 100)"), content);
  auto* rv = new QVBoxLayout(recentBox);
  recent_ = new RecentPacketsTable(recentBox);
  recent_->setMinimumHeight(220);
  rv->addWidget(recent_);
  grid->addWidget(recentBox, 2, 0, 1, 2);
  grid->setColumnStretch(0, 1);
  grid->setColumnStretch(1, 1);
  grid->setRowStretch(3, 1);
}

void AncFlowPage::setSnapshot(const FlowSnapshot& s) {
  id_.update(s.info);
  recent_->setPackets(s.info.recent, true, s.info.timestampsPrecise);
  if (!s.anc) return;
  const AncStats& a = *s.anc;
  timecode_->setText(a.hasTimecode ? QString::fromStdString(a.lastTimecode.toString()) : QStringLiteral("--:--:--:--"));
  afd_->setText(a.lastAfdCode >= 0 ? QStringLiteral("%1 (0x%2)").arg(a.lastAfdCode).arg(a.lastAfdCode, 1, 16) : QStringLiteral("-"));
  field_->setText(a.lastField == 0 ? tr("progressive / unspecified") : a.lastField == 2 ? tr("field 1") : a.lastField == 3 ? tr("field 2") : QString::number(a.lastField));
  rtpPkts_->setText(fmtCount(a.rtpPackets));
  ancPkts_->setText(fmtCount(a.ancPackets));
  empty_->setText(fmtCount(a.emptyRtpPackets));
  errors_->setText(QStringLiteral("%1 / %2 / %3").arg(fmtCount(a.parseErrors), fmtCount(a.parityErrors), fmtCount(a.checksumErrors)));
  undeclared_->setText(fmtCount(a.undeclaredTypes));
  types_->setSortingEnabled(false);
  types_->setRowCount(int(a.types.size()));
  for (int r = 0; r < int(a.types.size()); ++r) {
    const AncTypeCount& t = a.types[size_t(r)];
    types_->setCellText(r, 0, QStringLiteral("0x%1").arg(t.did, 2, 16, QLatin1Char('0')).toUpper().replace(QLatin1String("0X"), QLatin1String("0x")));
    types_->setCellText(r, 1, QStringLiteral("0x%1").arg(t.sdid, 2, 16, QLatin1Char('0')).toUpper().replace(QLatin1String("0X"), QLatin1String("0x")));
    types_->setCellText(r, 2, QString::fromStdString(t.name));
    types_->setCellText(r, 3, fmtCount(t.count));
    types_->setCellText(r, 4, QString::number(t.lastLine));
    types_->setCellText(r, 5, QString::number(t.lastDataCount));
    types_->setCellText(r, 6, fmtCount(t.checksumErrors));
    types_->setCellText(r, 7, t.declared ? tr("yes") : tr("no"));
  }
}

// ===================================================================================================== generic

GenericFlowPage::GenericFlowPage(QWidget* parent) : QWidget(parent) {
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  auto* split = new QSplitter(Qt::Vertical, this);
  outer->addWidget(split);
  auto* top = new QWidget(split);
  auto* th = new QHBoxLayout(top);
  th->setContentsMargins(2, 2, 2, 2);
  QGroupBox* idBox = group(tr("Stream identity"), top);
  id_.build(makeForm(idBox));
  th->addWidget(idBox, 1, Qt::AlignTop);
  QGroupBox* valBox = group(tr("Protocol analysis"), top);
  auto* vv = new QVBoxLayout(valBox);
  note_ = new QLabel(valBox);
  note_->setObjectName(QStringLiteral("placeholderNote"));
  note_->setWordWrap(true);
  vv->addWidget(note_);
  values_ = new TableWidgetBase({tr("Value"), QString()}, valBox);
  values_->setSortingEnabled(false);
  values_->horizontalHeader()->setVisible(false);
  values_->setColumnWidth(0, 220);
  vv->addWidget(values_, 1);
  th->addWidget(valBox, 1);
  split->addWidget(top);
  auto* tabs = new QSplitter(Qt::Horizontal, split);
  json_ = new JsonTreeView(tabs);
  json_->setAutoExpandDepth(1);
  recent_ = new RecentPacketsTable(tabs);
  split->addWidget(tabs);
  split->setStretchFactor(0, 1);
  split->setStretchFactor(1, 1);
}

void GenericFlowPage::setSnapshot(const FlowSnapshot& s, bool refreshJson) {
  id_.update(s.info);
  recent_->setPackets(s.info.recent, false, s.info.timestampsPrecise);
  QVector<QPair<QString, QString>> rows;
  QString note;
  if (s.jxs) {
    const JxsStats& j = *s.jxs;
    note = tr("ST 2110-22 / RFC 9134 JPEG XS: packetisation checks only (no decoding / preview).");
    rows << qMakePair(tr("Format"), j.format.hasRaster() ? QString::fromStdString(j.format.describe()) : tr("unknown (no SDP)"));
    rows << qMakePair(tr("Frames"), fmtCount(j.frames));
    rows << qMakePair(tr("Packets / frame (cur/min/max)"), QStringLiteral("%1 / %2 / %3").arg(j.packetsPerFrameCur).arg(j.packetsPerFrameMin).arg(j.packetsPerFrameMax));
    rows << qMakePair(tr("Packetisation mode"), j.last.k ? tr("slice") : tr("codestream"));
    rows << qMakePair(tr("Transmission mode"), j.last.t ? tr("sequential") : tr("out of order allowed"));
    rows << qMakePair(tr("Frame size avg"), j.frameBytes.count() ? tr("%1 bytes").arg(j.frameBytes.mean(), 0, 'f', 0) : QStringLiteral("-"));
    rows << qMakePair(tr("Codestream bitrate"), fmtBitrate(j.codestreamBitrate));
    rows << qMakePair(tr("SOC markers"), fmtCount(j.socMarkers));
    rows << qMakePair(tr("Frame counter errors"), fmtCount(j.frameCounterErrors));
    rows << qMakePair(tr("Packet counter errors"), fmtCount(j.packetCounterErrors));
    rows << qMakePair(tr("Parse errors"), fmtCount(j.parseErrors));
  } else if (s.hbrmt) {
    const HbrmtStats& h = *s.hbrmt;
    note = tr("ST 2022-6 (HBRMT): header analysis only - the SDI payload is not deframed (partial). Format names are best effort.");
    rows << qMakePair(tr("Video format (FRAME)"), QString::fromStdString(hbrmtFrameName(h.last.frame)));
    rows << qMakePair(tr("Frame rate (FRATE)"), QString::fromStdString(hbrmtFrateName(h.last.frate)));
    rows << qMakePair(tr("Sampling (SAMPLE)"), QString::fromStdString(hbrmtSampleName(h.last.sample)));
    rows << qMakePair(tr("Frames"), fmtCount(h.frames));
    rows << qMakePair(tr("Packets / frame (cur/min/max)"), QStringLiteral("%1 / %2 / %3").arg(h.packetsPerFrameCur).arg(h.packetsPerFrameMin).arg(h.packetsPerFrameMax));
    rows << qMakePair(tr("SDI bitrate (estimate)"), fmtBitrate(h.sdiBitrate));
    rows << qMakePair(tr("Media size errors"), fmtCount(h.sizeErrors));
    rows << qMakePair(tr("FRCount errors"), fmtCount(h.frameCountErrors));
    rows << qMakePair(tr("Parse errors"), fmtCount(h.parseErrors));
  } else if (s.ts) {
    const TsFlowInfo& t = *s.ts;
    note = tr("MPEG-TS over IP is only reported here. Use the Stream Analyzer / Live Monitor for TS analysis (ETR 290, PSI/SI ...).");
    rows << qMakePair(tr("TS packets"), fmtCount(t.tsPackets));
    rows << qMakePair(tr("Sync errors"), fmtCount(t.syncErrors));
    rows << qMakePair(tr("Programs (PAT)"), t.programs < 0 ? tr("not seen yet") : QString::number(t.programs));
    rows << qMakePair(tr("Transport stream id"), t.transportStreamId < 0 ? QStringLiteral("-") : QString::number(t.transportStreamId));
    rows << qMakePair(tr("Type"), t.programs < 0 ? QStringLiteral("-") : t.mpts() ? tr("MPTS") : tr("SPTS"));
  } else if (s.rtcp) {
    const RtcpInfo& r = *s.rtcp;
    note = tr("RTCP control flow (no media checks).");
    rows << qMakePair(tr("Packets"), fmtCount(r.packets));
    rows << qMakePair(tr("SR / RR / SDES / BYE / APP"), QStringLiteral("%1 / %2 / %3 / %4 / %5")
                                                           .arg(fmtCount(r.senderReports), fmtCount(r.receiverReports), fmtCount(r.sdes), fmtCount(r.bye), fmtCount(r.app)));
    rows << qMakePair(tr("Last SSRC"), fmtHex32(r.lastSsrc));
    rows << qMakePair(tr("CNAME"), QString::fromStdString(r.cname));
  } else {
    note = tr("No protocol specific checks for this flow (%1).").arg(protocolText(s.info.protocol));
  }
  note_->setText(note);
  setRowsKeyValue(values_, rows);
  if (refreshJson) json_->setJson(s.toJson(false));
}

// ========================================================================================================= PTP

PtpPage::PtpPage(QWidget* parent) : QWidget(parent) {
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  none_ = new QLabel(tr("No PTP traffic seen (UDP 319 / 320). The demo source does not generate PTP; open a capture that "
                        "contains PTPv2 messages or join the PTP multicast group (224.0.1.129:319 and :320)."),
                     this);
  none_->setObjectName(QStringLiteral("placeholderNote"));
  none_->setWordWrap(true);
  none_->setAlignment(Qt::AlignCenter);
  outer->addWidget(none_);
  body_ = new QWidget(this);
  bodyScroll_ = scrollWrap(body_, this);
  outer->addWidget(bodyScroll_, 1);
  auto* grid = new QGridLayout(body_);
  grid->setContentsMargins(2, 2, 2, 2);
  grid->setSpacing(6);
  auto* top = new QHBoxLayout();
  top->addWidget(new QLabel(tr("Domain"), body_));
  domain_ = new QComboBox(body_);
  top->addWidget(domain_);
  messages_ = new QLabel(body_);
  top->addWidget(messages_, 1);
  grid->addLayout(top, 0, 0, 1, 2);

  QGroupBox* gm = group(tr("Grandmaster (best announced clock)"), body_);
  QFormLayout* f = makeForm(gm);
  gmId_ = addValueRow(f, tr("Clock identity"));
  gmPort_ = addValueRow(f, tr("Announcing port"));
  gmClass_ = addValueRow(f, tr("Clock class"));
  gmAccuracy_ = addValueRow(f, tr("Clock accuracy"));
  gmPriority_ = addValueRow(f, tr("Priority 1 / 2"));
  gmVariance_ = addValueRow(f, tr("Offset scaled log variance"));
  gmSource_ = addValueRow(f, tr("Time source"));
  gmSteps_ = addValueRow(f, tr("Steps removed"));
  gmUtc_ = addValueRow(f, tr("UTC offset"));
  gmFlags_ = addValueRow(f, tr("Flags"));
  gmChanges_ = addValueRow(f, tr("Grandmaster changes"));
  grid->addWidget(gm, 1, 0, Qt::AlignTop);

  QGroupBox* est = group(tr("Offset / delay (passive estimate)"), body_);
  QFormLayout* f2 = makeForm(est);
  estBadge_ = new QLabel(est);
  f2->addRow(tr("Quality"), estBadge_);
  estOffset_ = addValueRow(f2, tr("Offset from master"), tr("capture clock - master, computed with the capture point as a virtual two-step slave"));
  estDelay_ = addValueRow(f2, tr("Mean path delay"));
  estOffsetStats_ = addValueRow(f2, tr("Offset min / avg / max"));
  estDelayStats_ = addValueRow(f2, tr("Delay min / avg / max"));
  estNote_ = new QLabel(est);
  estNote_->setWordWrap(true);
  estNote_->setObjectName(QStringLiteral("placeholderNote"));
  f2->addRow(estNote_);
  slaves_ = addValueRow(f2, tr("Slaves (Delay_Req senders)"));
  slaves_->setWordWrap(true);
  grid->addWidget(est, 1, 1, Qt::AlignTop);

  QGroupBox* ty = group(tr("Messages"), body_);
  auto* tv = new QVBoxLayout(ty);
  types_ = new TableWidgetBase({tr("Message"), tr("Count"), tr("Rate /s"), tr("Log interval"), tr("Sequence errors")}, ty);
  types_->setSortingEnabled(false);
  types_->setMinimumHeight(170);
  types_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  tv->addWidget(types_);
  grid->addWidget(ty, 2, 0);

  QGroupBox* ms = group(tr("Announcing masters"), body_);
  auto* mv = new QVBoxLayout(ms);
  masters_ = new TableWidgetBase({tr("Port"), tr("GM identity"), tr("P1"), tr("Class"), tr("Accuracy"), tr("P2"), tr("Steps"), tr("Announces"), tr("Best")}, ms);
  masters_->setSortingEnabled(false);
  masters_->setMinimumHeight(170);
  masters_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  mv->addWidget(masters_);
  grid->addWidget(ms, 2, 1);
  grid->setColumnStretch(0, 1);
  grid->setColumnStretch(1, 1);
  grid->setRowStretch(3, 1);
  bodyScroll_->setVisible(false);
}

void PtpPage::setStats(const PtpStats& s, bool precise) {
  const bool has = !s.domains.empty();
  none_->setVisible(!has);
  bodyScroll_->setVisible(has);
  if (!has) return;
  // domain selector
  const int prev = domain_->currentData().isValid() ? domain_->currentData().toInt() : s.domains.front().domain;
  if (domain_->count() != int(s.domains.size())) {
    domain_->clear();
    for (const auto& d : s.domains) domain_->addItem(QString::number(d.domain), d.domain);
  }
  int idx = 0;
  for (int i = 0; i < int(s.domains.size()); ++i)
    if (s.domains[size_t(i)].domain == prev) idx = i;
  domain_->setCurrentIndex(idx);
  const PtpDomainStats& d = s.domains[size_t(idx)];
  messages_->setText(tr("%1 PTP packets, %2 parse errors; this domain: %3 messages").arg(fmtCount(s.packets), fmtCount(s.parseErrors), fmtCount(d.messages)));
  const ThemeManager& tm = ThemeManager::instance();
  if (d.hasGrandmaster) {
    const PtpAnnounce& a = d.grandmaster.announce;
    gmId_->setText(QString::fromStdString(ptpClockIdentityToString(a.grandmasterIdentity)));
    gmPort_->setText(QString::fromStdString(d.grandmaster.port.toString()));
    gmClass_->setText(QString::number(a.clockClass));
    gmAccuracy_->setText(QString::fromLatin1(ptpClockAccuracyName(a.clockAccuracy)));
    gmPriority_->setText(QStringLiteral("%1 / %2").arg(a.priority1).arg(a.priority2));
    gmVariance_->setText(QString::number(a.offsetScaledLogVariance));
    gmSource_->setText(QString::fromLatin1(ptpTimeSourceName(a.timeSource)));
    gmSteps_->setText(QString::number(a.stepsRemoved));
  } else {
    for (QLabel* l : {gmId_, gmPort_, gmClass_, gmAccuracy_, gmPriority_, gmVariance_, gmSource_, gmSteps_}) l->setText(tr("no Announce seen"));
  }
  gmUtc_->setText(d.utcOffsetValid ? tr("%1 s (valid)").arg(d.currentUtcOffset) : tr("%1 s (not flagged valid)").arg(d.currentUtcOffset));
  gmFlags_->setText(QStringLiteral("%1, %2").arg(d.twoStep ? tr("two-step") : tr("one-step"), d.ptpTimescale ? tr("PTP timescale") : tr("ARB timescale")));
  gmChanges_->setText(fmtCount(d.grandmasterChanges));
  gmChanges_->setStyleSheet(d.grandmasterChanges ? QStringLiteral("color:%1;font-weight:bold;").arg(tm.warning().name()) : QString());

  if (precise)
    setBadge(estBadge_, tr("PASSIVE ESTIMATE"), tm.info());
  else
    setBadge(estBadge_, tr("PASSIVE ESTIMATE - SOFTWARE TIMESTAMPS"), tm.warning());
  if (d.estimateValid) {
    estOffset_->setText(fmtNs(d.offsetNs, 1));
    estDelay_->setText(fmtNs(d.meanPathDelayNs, 1));
    estOffsetStats_->setText(statsNs(d.offsetStats));
    estDelayStats_->setText(statsNs(d.delayStats));
  } else {
    for (QLabel* l : {estOffset_, estDelay_, estOffsetStats_, estDelayStats_}) l->setText(tr("n/a (needs Sync/Follow_Up + Delay_Req/Delay_Resp)"));
  }
  estNote_->setText(QString::fromStdString(d.estimateNote));
  QStringList sl;
  for (const auto& p : d.slaves) sl << QString::fromStdString(p.toString());
  slaves_->setText(sl.isEmpty() ? QStringLiteral("-") : sl.join(QStringLiteral(", ")));

  int rows = 0;
  for (const auto& t : d.types)
    if (t.count) ++rows;
  types_->setRowCount(rows);
  int r = 0;
  for (int k = 0; k < 16; ++k) {
    const PtpTypeCounter& t = d.types[size_t(k)];
    if (!t.count) continue;
    types_->setCellText(r, 0, QString::fromLatin1(ptpMessageTypeName(k)));
    types_->setCellText(r, 1, fmtCount(t.count));
    types_->setCellText(r, 2, QString::number(t.ratePerSec(), 'f', 2));
    types_->setCellText(r, 3, QString::number(t.logInterval));
    types_->setCellText(r, 4, fmtCount(t.sequenceErrors));
    if (QTableWidgetItem* it = types_->item(r, 4)) it->setForeground(t.sequenceErrors ? tm.error() : tm.foreground());
    ++r;
  }
  masters_->setRowCount(int(d.masters.size()));
  for (int m = 0; m < int(d.masters.size()); ++m) {
    const PtpMasterInfo& mi = d.masters[size_t(m)];
    masters_->setCellText(m, 0, QString::fromStdString(mi.port.toString()));
    masters_->setCellText(m, 1, QString::fromStdString(ptpClockIdentityToString(mi.announce.grandmasterIdentity)));
    masters_->setCellText(m, 2, QString::number(mi.announce.priority1));
    masters_->setCellText(m, 3, QString::number(mi.announce.clockClass));
    masters_->setCellText(m, 4, QString::fromLatin1(ptpClockAccuracyName(mi.announce.clockAccuracy)));
    masters_->setCellText(m, 5, QString::number(mi.announce.priority2));
    masters_->setCellText(m, 6, QString::number(mi.announce.stepsRemoved));
    masters_->setCellText(m, 7, fmtCount(mi.announces));
    masters_->setCellText(m, 8, mi.best ? tr("yes") : QString());
  }
}

// ==================================================================================================== 2022-7

SeamlessPage::SeamlessPage(QWidget* parent) : QWidget(parent) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  none_ = new QLabel(tr("No ST 2022-7 pair configured or detected. Pairs come from an SDP a=group:DUP, from flows with equal "
                        "SSRC / payload type (automatic pairing) or from the demo source (leg B)."),
                     this);
  none_->setObjectName(QStringLiteral("placeholderNote"));
  none_->setWordWrap(true);
  v->addWidget(none_);
  groups_ = new TableWidgetBase({tr("Group"), tr("Expected"), tr("Merged lost"), tr("Leg A lost"), tr("Leg B lost"), tr("Max |skew|"), tr("Skew class")}, this);
  groups_->setSortingEnabled(false);
  groups_->setSelectionMode(QAbstractItemView::SingleSelection);
  groups_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  groups_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  groups_->horizontalHeader()->setStretchLastSection(false);
  groups_->setMaximumHeight(groups_->horizontalHeader()->sizeHint().height() + 5 * groups_->verticalHeader()->defaultSectionSize() + 6);
  v->addWidget(groups_);
  detailTitle_ = new QLabel(this);
  detailTitle_->setObjectName(QStringLiteral("sectionTitle"));
  v->addWidget(detailTitle_);
  legs_ = new TableWidgetBase({QString(), tr("Leg A (primary)"), tr("Leg B (secondary)"), tr("Merged")}, this);
  legs_->setSortingEnabled(false);
  legs_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  legs_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  v->addWidget(legs_, 1);
  note_ = new QLabel(this);
  note_->setObjectName(QStringLiteral("placeholderNote"));
  note_->setWordWrap(true);
  v->addWidget(note_);
}

void SeamlessPage::setStats(const std::vector<SeamlessStats>& groups, bool precise) {
  const bool has = !groups.empty();
  none_->setVisible(!has);
  groups_->setVisible(has);
  legs_->setVisible(has);
  detailTitle_->setVisible(has);
  const ThemeManager& tm = ThemeManager::instance();
  const int sel = qMax(0, groups_->currentRow());
  groups_->setRowCount(int(groups.size()));
  for (int r = 0; r < int(groups.size()); ++r) {
    const SeamlessStats& g = groups[size_t(r)];
    groups_->setCellText(r, 0, QString::fromStdString(g.name));
    groups_->setCellText(r, 1, fmtCount(g.expected));
    groups_->setCellText(r, 2, fmtCount(g.mergedLost));
    groups_->setCellText(r, 3, fmtCount(g.legs[0].lost));
    groups_->setCellText(r, 4, fmtCount(g.legs[1].lost));
    groups_->setCellText(r, 5, g.skewNs.count() ? fmtNs(g.maxAbsSkewNs) : QStringLiteral("-"));
    groups_->setCellText(r, 6, QString::fromStdString(g.skewClass));
    if (QTableWidgetItem* it = groups_->item(r, 2)) it->setForeground(g.mergedLost ? tm.critical() : tm.ok());
  }
  if (!has) return;
  const SeamlessStats& g = groups[size_t(qMin(sel, int(groups.size()) - 1))];
  detailTitle_->setText(tr("Details: %1").arg(QString::fromStdString(g.name)));
  const QString na = QStringLiteral("-");
  QVector<QStringList> rows;
  rows << QStringList{tr("Flow"), QString::fromStdString(g.legs[0].name), QString::fromStdString(g.legs[1].name), na};
  rows << QStringList{tr("Expected (finalised sequence numbers)"), na, na, fmtCount(g.expected)};
  rows << QStringList{tr("Received"), fmtCount(g.legs[0].received), fmtCount(g.legs[1].received), fmtCount(g.mergedReceived)};
  rows << QStringList{tr("Lost"), fmtCount(g.legs[0].lost), fmtCount(g.legs[1].lost), fmtCount(g.mergedLost)};
  rows << QStringList{tr("Duplicates on the leg"), fmtCount(g.legs[0].duplicates), fmtCount(g.legs[1].duplicates), na};
  rows << QStringList{tr("Only this leg delivered (protection)"), fmtCount(g.legs[0].onlyThisLeg), fmtCount(g.legs[1].onlyThisLeg), na};
  rows << QStringList{tr("Arrived first"), fmtCount(g.legs[0].firstArrivals), fmtCount(g.legs[1].firstArrivals), na};
  rows << QStringList{tr("Out of merge window"), na, na, fmtCount(g.outOfWindow)};
  rows << QStringList{tr("Skew B - A avg (min .. max)"), na, na,
                      g.skewNs.count() ? QStringLiteral("%1 (%2 .. %3)").arg(fmtNs(g.skewNs.mean()), fmtNs(g.skewNs.min()), fmtNs(g.skewNs.max())) : na};
  rows << QStringList{tr("Skew class"), na, na, QString::fromStdString(g.skewClass)};
  legs_->setRowCount(int(rows.size()));
  for (int r = 0; r < rows.size(); ++r)
    for (int c = 0; c < 4; ++c) legs_->setCellText(r, c, rows[r].value(c));
  if (QTableWidgetItem* it = legs_->item(3, 3)) it->setForeground(g.mergedLost ? tm.critical() : tm.ok());
  note_->setText(tr("Merged lost = sequence numbers missing on both legs (not recoverable). Skew = arrival(B) - arrival(A) for "
                    "packets seen on both legs; class A <= 10 ms, B <= 50 ms (informative).") +
                 (precise ? QString() : tr(" Skew values are estimates (software timestamps).")));
}

// ==================================================================================================== overview

FlowsOverviewPage::FlowsOverviewPage(QWidget* parent) : QWidget(parent) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  title_ = new QLabel(this);
  title_->setObjectName(QStringLiteral("sectionTitle"));
  v->addWidget(title_);
  table_ = new TableWidgetBase({tr("ID"), tr("Name"), tr("Type"), tr("Source"), tr("Destination"), tr("SSRC"), tr("Status"), tr("Worst"), tr("Reasons"),
                                tr("Bitrate"), tr("Packets"), tr("Lost"), tr("PIT avg"), tr("Monitored")},
                               this);
  table_->setSortingEnabled(false);
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
  table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  table_->horizontalHeader()->setSectionResizeMode(8, QHeaderView::Stretch);
  table_->horizontalHeader()->setStretchLastSection(false);
  table_->horizontalHeaderItem(7)->setToolTip(tr("Worst status since the last error reset (latched)"));
  v->addWidget(table_, 1);
  auto* hint = new QLabel(tr("Double-click a flow to open its page. Right-click toggles monitoring (not monitored flows do not raise alerts)."), this);
  hint->setObjectName(QStringLiteral("placeholderNote"));
  hint->setWordWrap(true);
  v->addWidget(hint);
  QObject::connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
    const QTableWidgetItem* it = table_->item(row, 0);
    if (it && onActivated) onActivated(it->text().toInt());
  });
  table_->setContextMenuPolicy(Qt::CustomContextMenu);
  QObject::connect(table_, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
    const int row = table_->rowAt(pos.y());
    const QTableWidgetItem* it = row >= 0 ? table_->item(row, 0) : nullptr;
    if (!it) return;
    const int id = it->text().toInt();
    const bool monitored = table_->item(row, 13) && table_->item(row, 13)->text() == tr("yes");
    QMenu menu(this);
    QAction* open = menu.addAction(tr("Open flow page"));
    QAction* mon = menu.addAction(tr("Monitored"));
    mon->setCheckable(true);
    mon->setChecked(monitored);
    QAction* chosen = menu.exec(table_->viewport()->mapToGlobal(pos));
    if (chosen == open && onActivated) onActivated(id);
    if (chosen == mon && onMonitoredToggled) onMonitoredToggled(id, mon->isChecked());
  });
}

void FlowsOverviewPage::setFlows(const std::vector<FlowInfo>& flows, const QString& filterTitle) {
  title_->setText(filterTitle);
  table_->setRowCount(int(flows.size()));
  for (int r = 0; r < int(flows.size()); ++r) {
    const FlowInfo& i = flows[size_t(r)];
    QStringList reasons;
    for (const auto& s : i.statusReasons) reasons << QString::fromStdString(s);
    table_->setCellText(r, 0, QString::number(i.id));
    table_->setCellText(r, 1, QString::fromStdString(i.displayName()));
    table_->setCellText(r, 2, protocolText(i.protocol));
    table_->setCellText(r, 3, QString::fromStdString(i.key.src.toString()));
    table_->setCellText(r, 4, QString::fromStdString(i.key.dst.toString()));
    table_->setCellText(r, 5, i.isRtp ? fmtHex32(i.key.ssrc) : QStringLiteral("-"));
    table_->setCellText(r, 6, statusText(i.status));
    table_->setCellText(r, 7, statusText(i.worstStatus));
    table_->setCellText(r, 8, reasons.join(QStringLiteral(", ")));
    table_->setCellText(r, 9, fmtBitrate(i.wireBitrate));
    table_->setCellText(r, 10, fmtCount(i.packets));
    table_->setCellText(r, 11, i.isRtp ? fmtCount(i.rtpSeq.lost) : QStringLiteral("-"));
    table_->setCellText(r, 12, i.pitNs.count() ? fmtNs(i.pitNs.mean()) : QStringLiteral("-"));
    table_->setCellText(r, 13, i.monitored ? tr("yes") : tr("no"));
    for (int c : {6, 7})
      if (QTableWidgetItem* it = table_->item(r, c)) {
        it->setForeground(statusColor(c == 6 ? i.status : i.worstStatus));
        QFont f = it->font();
        f.setBold(true);
        it->setFont(f);
      }
  }
}

// ===================================================================================================== summary

SummaryPanel::SummaryPanel(QWidget* parent) : QWidget(parent) {
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  auto* content = new QWidget(this);
  auto* v = new QVBoxLayout(content);
  v->setContentsMargins(2, 2, 2, 2);
  v->setSpacing(6);
  QScrollArea* sa = scrollWrap(content, this);
  sa->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  outer->addWidget(sa);

  QGroupBox* src = group(tr("Source"), content);
  QFormLayout* f = makeForm(src);
  f->setRowWrapPolicy(QFormLayout::WrapLongRows);
  srcKind_ = new QLabel(src);
  srcKind_->setWordWrap(true);
  QFont bold = srcKind_->font();
  bold.setBold(true);
  srcKind_->setFont(bold);
  f->addRow(srcKind_);
  srcLabel_ = new QLabel(src);
  srcLabel_->setWordWrap(true);
  srcLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  srcLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);  // long paths / URLs must not widen the panel
  f->addRow(srcLabel_);
  srcState_ = addValueRow(f, tr("State"));
  progress_ = new QProgressBar(src);
  progress_->setRange(0, 1000);
  progress_->setMaximumHeight(14);
  f->addRow(progress_);
  srcPackets_ = addValueRow(f, tr("Packets"));
  srcSdp_ = addValueRow(f, tr("SDP files"));
  srcNote_ = new QLabel(src);
  srcNote_->setObjectName(QStringLiteral("placeholderNote"));
  srcNote_->setWordWrap(true);
  srcNote_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  f->addRow(srcNote_);
  v->addWidget(src);

  QGroupBox* ts = group(tr("Timestamp precision"), content);
  auto* tv = new QVBoxLayout(ts);
  tsBadge_ = new QLabel(ts);
  tsBadge_->setAlignment(Qt::AlignCenter);
  tv->addWidget(tsBadge_, 0, Qt::AlignHCenter);
  tsText_ = new QLabel(ts);
  tsText_->setWordWrap(true);
  tsText_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  tsText_->setObjectName(QStringLiteral("placeholderNote"));
  tv->addWidget(tsText_);
  v->addWidget(ts);

  QGroupBox* sum = group(tr("Summary"), content);
  auto* sg0 = new QGridLayout(sum);
  sg0->setContentsMargins(4, 4, 4, 4);
  sg0->setSpacing(4);
  auto tile = [sum, sg0](const QString& caption, const QString& tip, int row, int col, int span) {
    auto* fr = new QFrame(sum);
    fr->setFrameShape(QFrame::StyledPanel);
    fr->setToolTip(tip);
    auto* tv2 = new QVBoxLayout(fr);
    tv2->setContentsMargins(4, 3, 4, 3);
    tv2->setSpacing(0);
    auto* value = new QLabel(QStringLiteral("-"), fr);
    value->setObjectName(QStringLiteral("ipProbeTileValue"));
    value->setAlignment(Qt::AlignCenter);
    auto* cap = new QLabel(caption, fr);
    cap->setAlignment(Qt::AlignCenter);
    // tiles shrink (clip) instead of widening the side panel
    value->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    cap->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    value->setMinimumWidth(0);
    cap->setObjectName(QStringLiteral("placeholderNote"));
    tv2->addWidget(value);
    tv2->addWidget(cap);
    sg0->addWidget(fr, row, col, 1, span);
    return value;
  };
  bitrate_ = tile(tr("total bitrate"), tr("L2 bitrate of the active flows over the last second"), 0, 0, 2);
  active_ = tile(tr("active / total"), tr("Flows that received packets within the last 2 s / all discovered flows"), 1, 0, 1);
  alerts_ = tile(tr("alerts"), tr("Flows in Critical + Major + Minor"), 1, 1, 1);
  networks_ = tile(tr("networks"), tr("Distinct capture inputs / interfaces"), 2, 0, 1);
  events_ = tile(tr("events"), tr("Events raised by the analyser (see the Events dock)"), 2, 1, 1);
  tsPrecisionTile_ = tile(tr("timestamps"), tr("Receive timestamp quality of the analysed packets"), 3, 0, 2);
  sg0->setColumnStretch(0, 1);
  sg0->setColumnStretch(1, 1);
  sum->setStyleSheet(QStringLiteral("QLabel#ipProbeTileValue{font-size:11pt;font-weight:bold;}"));
  v->addWidget(sum);

  QGroupBox* st = group(tr("Flow status"), content);
  auto* sg = new QGridLayout(st);
  sg->setContentsMargins(6, 4, 6, 4);
  sg->setVerticalSpacing(2);
  for (int i = 0; i < kFlowStatusCount; ++i) {
    auto* dot = new QLabel(st);
    dot->setFixedSize(12, 12);
    dot->setStyleSheet(QStringLiteral("background:%1;border-radius:6px;").arg(statusColor(FlowStatus(i)).name()));
    sg->addWidget(dot, i, 0);
    sg->addWidget(new QLabel(statusText(FlowStatus(i)), st), i, 1);
    auto* n = new QLabel(QStringLiteral("0"), st);
    n->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    sg->addWidget(n, i, 2);
    statusCounts_ << n;
  }
  sg->setColumnStretch(1, 1);
  v->addWidget(st);

  QGroupBox* pr = group(tr("Protocols"), content);
  auto* pg = new QGridLayout(pr);
  pg->setContentsMargins(6, 4, 6, 4);
  pg->setVerticalSpacing(2);
  for (int i = 0; i < kProtocolCount; ++i) {
    auto* name = new QLabel(protocolText(FlowProtocol(i)), pr);
    auto* n = new QLabel(QStringLiteral("0"), pr);
    n->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    pg->addWidget(name, i, 0);
    pg->addWidget(n, i, 1);
    protocolCounts_ << n;
    protocolRows_ << name;
  }
  pg->setColumnStretch(0, 1);
  v->addWidget(pr);
  v->addStretch(1);
  clear();
}

void SummaryPanel::clear() {
  srcKind_->setText(tr("none"));
  srcLabel_->setText(tr("Open a pcap / pcapng capture, join multicast groups or start the demo source."));
  srcState_->setText(QStringLiteral("-"));
  progress_->setVisible(false);
  srcPackets_->setText(QStringLiteral("0"));
  srcSdp_->setText(QStringLiteral("0"));
  srcNote_->clear();
  setBadgeNeutral(tsBadge_, tr("NO INPUT"));
  tsText_->clear();
  for (QLabel* l : {active_, bitrate_, networks_, alerts_, events_, tsPrecisionTile_}) l->setText(QStringLiteral("-"));
  for (QLabel* l : statusCounts_) l->setText(QStringLiteral("0"));
  for (int i = 0; i < protocolCounts_.size(); ++i) {
    protocolCounts_[i]->setText(QStringLiteral("0"));
    protocolCounts_[i]->setVisible(false);
    protocolRows_[i]->setVisible(false);
  }
}

void SummaryPanel::setSummary(const Summary& s, const SourceState& src) {
  const ThemeManager& tm = ThemeManager::instance();
  srcKind_->setText(src.kind);
  // allow line breaks inside long URLs / paths
  QString lbl = src.label;
  const QChar zwsp(0x200B);  // zero-width space = break opportunity
  lbl.replace(QLatin1Char(','), QString(QLatin1Char(',')) + zwsp).replace(QLatin1Char('/'), QString(QLatin1Char('/')) + zwsp);
  srcLabel_->setText(lbl);
  srcLabel_->setToolTip(src.label);
  srcState_->setText(src.state);
  progress_->setVisible(src.progress >= 0 && src.progress < 1.0);
  if (src.progress >= 0) progress_->setValue(int(src.progress * 1000));
  srcPackets_->setText(QString::number(src.packetsFed));
  srcSdp_->setText(QString::number(src.sdpCount));
  srcNote_->setText(src.note);
  srcNote_->setVisible(!src.note.isEmpty());

  if (s.packets == 0) {
    setBadgeNeutral(tsBadge_, tr("NO PACKETS YET"));
    tsText_->setText(QString());
  } else if (s.timestampsPrecise) {
    setBadge(tsBadge_, tr("PRECISE"), tm.ok());
    tsText_->setText(tr("%1 timestamps. ST 2110-21 TRO / VRX / CINST / PIT values are measurements at the capture point.").arg(src.timestampSource));
  } else {
    setBadge(tsBadge_, tr("ESTIMATED"), tm.warning());
    tsText_->setText(src.live ? tr("%1 timestamps (live UDP, no NIC hardware timestamps). All timing values (TRO, VRX, CINST, PIT, "
                                   "PTP offset) include host / scheduler jitter and are estimates only - not valid for compliance "
                                   "decisions.")
                                    .arg(src.timestampSource)
                              : tr("%1 timestamps (microsecond capture or unknown source). Timing values are estimates only.").arg(src.timestampSource));
  }

  active_->setText(QStringLiteral("%1 / %2").arg(s.activeFlows).arg(s.totalFlows));
  bitrate_->setText(fmtBitrate(s.totalBitrate));
  networks_->setText(QString::number(s.networks));
  alerts_->setText(QString::number(s.alerts));
  alerts_->setStyleSheet(s.alerts ? QStringLiteral("color:%1;").arg(tm.error().name()) : QStringLiteral("color:%1;").arg(tm.ok().name()));
  events_->setText(QString::number(qulonglong(s.events)));
  tsPrecisionTile_->setText(s.packets == 0 ? QStringLiteral("-") : s.timestampsPrecise ? tr("precise") : tr("estimated"));
  tsPrecisionTile_->setStyleSheet(s.packets == 0 ? QString() : QStringLiteral("color:%1;").arg((s.timestampsPrecise ? tm.ok() : tm.warning()).name()));
  for (int i = 0; i < kFlowStatusCount && i < statusCounts_.size(); ++i) statusCounts_[i]->setText(QString::number(s.statusCounts[size_t(i)]));
  for (int i = 0; i < kProtocolCount && i < protocolCounts_.size(); ++i) {
    const int n = s.protocolCounts[size_t(i)];
    protocolCounts_[i]->setText(QString::number(n));
    // the ST 2110 / 2022 types are always listed, other protocols only when present
    const bool always = i >= int(FlowProtocol::St2110_20) && i <= int(FlowProtocol::Ptp);
    protocolCounts_[i]->setVisible(always || n > 0);
    protocolRows_[i]->setVisible(always || n > 0);
  }
}

}  // namespace mats::gui::ipprobe
#endif  // MATS_GUI_HAVE_ST2110
