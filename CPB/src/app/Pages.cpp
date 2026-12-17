#include "Pages.h"
#include "ChartWidget.h"
#include "FilmStrip.h"
#include "GopStrip.h"
#include "CodecParser.h"
#include "Icons.h"
#include "Theme.h"
#include "Widgets.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTableView>
#include <QTabWidget>
#include <QProgressDialog>
#include <QTableWidget>
#include <QTextStream>
#include <QTreeWidget>

#include <algorithm>
#include <cmath>

using namespace cpb;

// ============================================================ helpers

QString fmtBits(double bits) { return QString::fromStdString(formatBits(bits, 3)); }
QString fmtRate(double bps) { return QString::fromStdString(formatBitrate(bps, 3)); }

static QString shortNum(double v) {
    double a = std::abs(v);
    if (a >= 1e9) return QString::number(v / 1e9, 'f', a >= 1e10 ? 0 : 1) + "G";
    if (a >= 1e6) return QString::number(v / 1e6, 'f', a >= 1e7 ? 0 : 1) + "M";
    if (a >= 1e3) return QString::number(v / 1e3, 'f', a >= 1e4 ? 0 : 1) + "k";
    return QString::number(v, 'g', 3);
}

static QString fmtTime(double s) {
    if (std::abs(s) < 100) return QString::number(s, 'f', std::abs(s) < 10 ? 2 : 1) + " s";
    const bool neg = s < 0;
    s = std::abs(s);
    int h = int(s / 3600), m = int((s - h * 3600) / 60);
    const double sec = s - h * 3600 - m * 60;
    QString t = h ? QString("%1:%2:%3").arg(h).arg(m, 2, 10, QChar('0')).arg(int(sec), 2, 10, QChar('0')) // 1:56:40
                  : QString("%1:%2").arg(m).arg(sec, 4, 'f', 1, QChar('0'));                              // 33:20.0
    return neg ? "-" + t : t;
}

static QString pct(double f) { return QString::number(f * 100, 'f', f < 0.1 ? 1 : 0) + "%"; }

// page with scroll area; returns the content layout
static QVBoxLayout* scrollPage(QWidget* page) {
    auto* outer = new QVBoxLayout(page);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* sa = new QScrollArea;
    sa->setWidgetResizable(true);
    sa->setFrameShape(QFrame::NoFrame);
    auto* content = new QWidget;
    content->setObjectName("page");
    sa->setWidget(content);
    outer->addWidget(sa);
    auto* v = new QVBoxLayout(content);
    v->setContentsMargins(20, 14, 20, 20);
    v->setSpacing(14);
    return v;
}

static QVBoxLayout* plainPage(QWidget* page) {
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(20, 14, 20, 16);
    v->setSpacing(12);
    return v;
}

static Card* chartCard(ChartWidget* chart, const QString& title, int minH = 300) {
    auto* c = new Card(title);
    c->body()->addWidget(chart);
    c->setMinimumHeight(minH);
    return c;
}

static QColor statusColor(CheckStatus s) {
    switch (s) {
    case CheckStatus::Pass: return theme::green;
    case CheckStatus::Warn: return theme::yellow;
    case CheckStatus::Fail: return theme::red;
    default: return theme::textSecondary;
    }
}

static QString statusText(CheckStatus s) {
    switch (s) {
    case CheckStatus::Pass: return "Pass";
    case CheckStatus::Warn: return "Warning";
    case CheckStatus::Fail: return "Fail";
    default: return "Info";
    }
}

// CPB fullness sawtooth series
static void buildFullnessSeries(const AnalysisSnapshot& s, QVector<ChartWidget::Series>& out, bool markers = true) {
    const auto& cpb = s.cpb;
    ChartWidget::Series full;
    full.name = "CPB fullness";
    full.type = ChartWidget::Type::Area;
    full.color = theme::green;
    full.lineWidth = 1.4;
    ChartWidget::Series under, over;
    under.name = "Underflow";
    under.type = ChartWidget::Type::Markers;
    under.color = theme::red;
    over.name = "Overflow";
    over.type = ChartWidget::Type::Markers;
    over.color = theme::orange;
    ChartWidget::Series loss;
    loss.name = "Data loss";
    loss.type = ChartWidget::Type::Markers;
    loss.color = theme::yellow;
    // while receiving, the newest AUs are not final yet (future arrivals unknown): draw only covered ones
    double covered = 1e300;
    if (s.running && s.model.live)
        for (size_t i = cpb.au.size(); i-- > 0;)
            if (cpb.au[i].valid) {
                covered = cpb.au[i].taf;
                break;
            }
    full.points.reserve(int(cpb.au.size() * 2));
    for (size_t i = 0; i < cpb.au.size(); ++i) {
        const auto& t = cpb.au[i];
        if (!t.valid || t.tr > covered) continue;
        full.points << QPointF(t.tr, t.fullBefore) << QPointF(t.tr, t.fullAfter);
        if (i < s.model.aus.size() && s.model.aus[i].damaged) loss.points << QPointF(t.tr, t.fullAfter);
        if (t.uncertain) continue;
        if (t.underflow) under.points << QPointF(t.tr, t.fullAfter);
        if (t.overflow) over.points << QPointF(t.tr, t.fullBefore);
    }
    ChartWidget::Series size;
    size.name = "CPB size";
    size.type = ChartWidget::Type::HLine;
    size.color = theme::red;
    size.dashed = true;
    size.lineWidth = 1.3;
    size.points << QPointF(0, cpb.cpbSize);
    out << full << size;
    if (markers) {
        if (!under.points.isEmpty()) out << under;
        if (!over.points.isEmpty()) out << over;
        if (!loss.points.isEmpty()) out << loss;
    }
}

static ChartWidget::Series frameBars(const AnalysisSnapshot& s, bool byTime) {
    ChartWidget::Series bars;
    bars.name = "Frame size";
    bars.type = ChartWidget::Type::Bars;
    bars.color = theme::blue;
    bars.legend = false;
    double fd = s.model.frameDuration();
    bars.barWidth = byTime ? fd : 1.0;
    bars.points.reserve(int(s.model.aus.size()));
    bars.pointColors.reserve(int(s.model.aus.size()));
    for (const auto& a : s.model.aus) {
        bars.points << QPointF(byTime ? a.dtsSec : a.index, double(a.sizeBytes) * 8);
        bars.pointColors << theme::frameColor(a.picType);
    }
    if (byTime && bars.points.size() > 1) {
        // container timestamps may be irregular - keep x ascending
        bool sorted = std::is_sorted(bars.points.begin(), bars.points.end(),
                                     [](const QPointF& a, const QPointF& b) { return a.x() < b.x(); });
        if (!sorted)
            for (int i = 0; i < bars.points.size(); ++i) bars.points[i].setX(i * fd);
    }
    return bars;
}

// AU serial whose removal time is nearest to x (graphs on the removal-time axis), -1 if none
static qint64 auNearestRemoval(const AnalysisSnapshot& s, double x) {
    const auto& au = s.cpb.au;
    int best = -1;
    double bd = 1e300;
    for (size_t i = 0; i < au.size() && i < s.model.aus.size(); ++i)
        if (au[i].valid && std::abs(au[i].tr - x) < bd) {
            bd = std::abs(au[i].tr - x);
            best = int(i);
        }
    return best < 0 ? -1 : s.model.aus[size_t(best)].index;
}

// AU serial for a frame-size graph: x = AU serial, or decode time when byTime
static qint64 auFromFrameX(const AnalysisSnapshot& s, double x, bool byTime) {
    const auto& aus = s.model.aus;
    if (aus.empty()) return -1;
    if (!byTime) return std::clamp<qint64>(std::llround(x), aus.front().index, aus.back().index);
    size_t best = 0;
    double bd = 1e300;
    for (size_t i = 0; i < aus.size(); ++i)
        if (std::abs(aus[i].dtsSec - x) < bd) {
            bd = std::abs(aus[i].dtsSec - x);
            best = i;
        }
    return aus[best].index;
}

static QVector<QPair<QString, QColor>> frameLegend() {
    return {{"I frame", theme::frameI}, {"P frame", theme::frameP}, {"B frame", theme::frameB}};
}

static QString profileLevel(const StreamModel& m, const SpsInfo& s) {
    QString p = QString::fromStdString(profileName(m.codec, s.profileIdc, s.constraintFlags));
    QString l = QString::fromStdString(levelName(m.codec, s.levelIdc, s.constraintFlags, s.profileIdc));
    if (m.codec == Codec::H264) return p + " @ L" + l;
    return p + " @ L" + l + (s.tierHigh ? " High tier" : " Main tier");
}

// ============================================================ Dashboard

DashboardPage::DashboardPage(QWidget* parent) : Page(parent) {
    // one screen, no page scrolling: overview row / graphs (take the free height) / analysis row
    auto* v = plainPage(this);
    v->setSpacing(10);

    // ---- overview
    auto* row = new QHBoxLayout;
    row->setSpacing(10);
    auto* streamCard = new Card("Stream");
    m_stream = new KeyValueList;
    for (const char* k : {"Codec", "Profile / Level", "Resolution", "Frame rate", "Container", "Access units"})
        m_stream->set(k, "-");
    streamCard->body()->addWidget(m_stream);
    streamCard->body()->addStretch();
    streamCard->setMinimumWidth(240);
    row->addWidget(streamCard, 3);
    m_gMax = new GaugeCard("Max CPB occupancy");
    m_gMax->gauge()->setInverted(true);
    m_gMin = new GaugeCard("Min CPB occupancy");
    m_gRate = new GaugeCard("Avg bitrate / HRD rate");
    m_gRate->gauge()->setInverted(true);
    row->addWidget(m_gMax, 2);
    row->addWidget(m_gMin, 2);
    row->addWidget(m_gRate, 2);
    auto* grid = new QGridLayout;
    grid->setSpacing(10);
    m_cpbSize = new StatCard("CPB size");
    m_bitRate = new StatCard("HRD bit rate");
    m_under = new StatCard("Underflows");
    m_over = new StatCard("Overflows");
    for (StatCard* c : {m_cpbSize, m_bitRate, m_under, m_over}) c->setCompact(true);
    grid->addWidget(m_cpbSize, 0, 0);
    grid->addWidget(m_bitRate, 0, 1);
    grid->addWidget(m_under, 1, 0);
    grid->addWidget(m_over, 1, 1);
    auto* gw = new QWidget;
    gw->setLayout(grid);
    grid->setContentsMargins(0, 0, 0, 0);
    row->addWidget(gw, 4);
    v->addLayout(row);

    // ---- buffer statistics
    m_modeLabel = new QLabel;
    m_modeLabel->setObjectName("muted");
    auto* row2 = new QHBoxLayout;
    row2->setSpacing(10);
    m_fullness = new ChartWidget;
    m_fullness->setYFormatter(shortNum);
    m_fullness->setXFormatter(fmtTime);
    m_fullness->setXLabel("removal time");
    m_frames = new ChartWidget;
    m_frames->setYFormatter(shortNum);
    m_frames->setXFormatter([](double x) { return "#" + QString::number(qint64(std::llround(x))); });
    m_frames->setExtraLegend(frameLegend());
    m_frames->setXLabel("access unit");
    Card* fullCard = chartCard(m_fullness, "CPB fullness (bits)", 200);
    fullCard->headerRight()->layout()->addWidget(m_modeLabel);
    row2->addWidget(fullCard, 1);
    row2->addWidget(chartCard(m_frames, "Frame size (bits)", 200), 1);
    m_fullness->setXLabel("removal time \u00B7 click: show picture");
    m_frames->setXLabel("access unit \u00B7 click: show picture");
    connect(m_fullness, &ChartWidget::pointClicked, this, [this](double x) {
        if (m_snap) if (qint64 a = auNearestRemoval(*m_snap, x); a >= 0) emit auSelected(a);
    });
    connect(m_frames, &ChartWidget::pointClicked, this, [this](double x) {
        if (m_snap) if (qint64 a = auFromFrameX(*m_snap, x, false); a >= 0) emit auSelected(a);
    });
    v->addLayout(row2, 1);

    // ---- analysis
    auto* row3 = new QHBoxLayout;
    row3->setSpacing(10);
    auto* rcCard = new Card("Rate control");
    m_rc = new KeyValueList;
    for (const char* k : {"Mode", "Average", "Peak (1 s)", "Variation (CV)", "Filler data"}) m_rc->set(k, "-");
    rcCard->body()->addWidget(m_rc);
    rcCard->body()->addStretch();
    auto* confCard = new Card("Conformance");
    m_conf = new KeyValueList;
    for (const char* k : {"Passed", "Warnings", "Failures"}) m_conf->set(k, "-");
    m_confIssues = new QLabel;
    m_confIssues->setWordWrap(true);
    m_confIssues->setObjectName("muted");
    confCard->body()->addWidget(m_conf);
    confCard->body()->addWidget(m_confIssues);
    confCard->body()->addStretch();
    auto* nav = new Card("Quick navigation");
    struct NavItem { const char* icon; const char* title; const char* sub; int page; };
    const NavItem items[] = {{"info", "Media info", "Container, programs & streams", pageidx::MediaInfo},
                             {"play", "Player", "Play the stream with the CPB graph", pageidx::Player},
                             {"buffer", "CPB buffer", "Fullness & removal timing", pageidx::Cpb},
                             {"bitrate", "Bitrate", "Frame-level & CBR/VBR", pageidx::Bitrate},
                             {"hrd", "HRD parameters", "SPS / VUI syntax", pageidx::Hrd},
                             {"sei", "SEI messages", "Buffering period / picture timing", pageidx::Sei}};
    auto* navGrid = new QGridLayout;
    navGrid->setHorizontalSpacing(18);
    navGrid->setVerticalSpacing(0);
    int navIdx = 0;
    for (const auto& it : items) {
        auto* b = new QPushButton;
        b->setObjectName("link");
        b->setCursor(Qt::PointingHandCursor);
        auto* hl = new QHBoxLayout(b);
        hl->setContentsMargins(4, 0, 4, 0);
        auto* ic = new QLabel;
        ic->setPixmap(icons::pixmap(it.icon, theme::textSecondary, 20));
        auto* t = new QLabel(it.title);
        auto* ar = new QLabel(QStringLiteral("\u2192"));
        hl->addWidget(ic);
        hl->addWidget(t);
        hl->addStretch();
        hl->addWidget(ar);
        b->setMinimumHeight(34);
        b->setToolTip(it.sub);
        int page = it.page;
        connect(b, &QPushButton::clicked, this, [this, page]() { emit navigate(page); });
        navGrid->addWidget(b, navIdx % 3, navIdx / 3); // 3 rows x 2 columns
        ++navIdx;
    }
    nav->body()->addLayout(navGrid);
    nav->body()->addStretch();
    row3->addWidget(rcCard, 1);
    row3->addWidget(confCard, 1);
    row3->addWidget(nav, 2);
    v->addLayout(row3);
}

void DashboardPage::setSnapshot(const SnapshotPtr& sp) {
    if (!sp) return;
    m_snap = sp;
    const auto& s = *sp;
    const auto& m = s.model;
    const SpsInfo* sps = m.activeSps();
    m_stream->set("Codec", codecName(m.codec));
    {
        // short name ("MPEG-TS (MPEG-2 Transport Stream)" -> "MPEG-TS"): long values would wrap and grow the card
        const QString c = QString::fromStdString(m.container);
        m_stream->set("Container", c.section(" (", 0, 0));
    }
    m_stream->set("Access units", QString::number(m.aus.size()) + (s.running ? (m.live ? "  (live)" : "  (analysing…)") : ""));
    if (sps) {
        m_stream->set("Profile / Level", profileLevel(m, *sps));
        m_stream->set("Resolution", QString("%1x%2  %3-bit").arg(sps->width).arg(sps->height).arg(sps->bitDepthLuma));
        m_stream->set("Frame rate", QString::number(1.0 / m.frameDuration(), 'f', 3) + " fps");
    }
    const auto& c = s.cpb;
    if (c.valid && c.cpbSize > 0) {
        double fMax = c.maxFull / c.cpbSize;
        QColor col = c.overflows ? theme::red : fMax > 0.9 ? theme::yellow : theme::green;
        m_gMax->gauge()->setValue(fMax, pct(fMax), col);
        m_gMax->setSub(fmtBits(c.maxFull) + " at AU #" + QString::number(c.maxIdx));
        double fMin = c.minFull / c.cpbSize;
        QColor col2 = c.underflows ? theme::red : fMin < 0.05 ? theme::yellow : theme::green;
        m_gMin->gauge()->setValue(fMin, pct(fMin), col2);
        m_gMin->setSub(fmtBits(c.minFull) + " at AU #" + QString::number(c.minIdx));
        double fr = c.bitRate > 0 ? s.stats.avgBitrate / c.bitRate : 0;
        m_gRate->gauge()->setValue(std::min(fr, 1.0), pct(fr), fr > 1.0 ? theme::red : fr > 0.95 ? theme::yellow : theme::green);
        m_gRate->setSub(fmtRate(s.stats.avgBitrate) + " of " + fmtRate(c.bitRate));
        m_cpbSize->setValue(fmtBits(c.cpbSize));
        m_cpbSize->setSub(QString::number(c.cpbSize / c.bitRate, 'f', 2) + " s at bit rate");
        m_bitRate->setValue(fmtRate(c.bitRate));
        m_bitRate->setSub(c.cbr ? "CBR" : "VBR");
        m_under->setValue(QString::number(c.underflows), c.underflows ? theme::red : theme::green);
        m_over->setValue(QString::number(c.overflows), c.overflows ? theme::red : theme::green);
        m_modeLabel->setText(QString::fromStdString(c.paramSource));
    }
    QVector<ChartWidget::Series> fs;
    buildFullnessSeries(s, fs);
    m_fullness->setXLabelOffset(s.cpb.clockOffset); // live: session clock
    m_fullness->setSeries(fs, s.running);
    m_frames->setSeries({frameBars(s, false)}, s.running);

    const auto& st = s.stats;
    m_rc->set("Mode", QString::fromStdString(st.rcMode),
              st.rcMode.rfind("CBR", 0) == 0 ? theme::green : theme::blue);
    m_rc->set("Average", fmtRate(st.avgBitrate));
    m_rc->set("Peak (1 s)", fmtRate(st.peakBitrate1s));
    m_rc->set("Variation (CV)", QString::number(st.cv * 100, 'f', 1) + " %");
    m_rc->set("Filler data", QString::number(st.fillerRatio * 100, 'f', 2) + " %");
    int pass = 0, warn = 0, fail = 0;
    QStringList issues;
    for (const auto& ck : s.checks) {
        if (ck.status == CheckStatus::Pass) ++pass;
        if (ck.status == CheckStatus::Warn) ++warn;
        if (ck.status == CheckStatus::Fail) {
            ++fail;
            if (issues.size() < 4) issues << QStringLiteral("\u2716 ") + QString::fromStdString(ck.name);
        }
    }
    for (const auto& ck : s.checks)
        if (ck.status == CheckStatus::Warn && issues.size() < 4) issues << QStringLiteral("\u26A0 ") + QString::fromStdString(ck.name);
    m_conf->set("Passed", QString::number(pass), theme::green);
    m_conf->set("Warnings", QString::number(warn), warn ? theme::yellow : theme::textPrimary);
    m_conf->set("Failures", QString::number(fail), fail ? theme::red : theme::textPrimary);
    m_confIssues->setText(issues.join("\n"));
}

// ============================================================ Source

SourcePage::SourcePage(QWidget* parent) : Page(parent) {
    auto* v = plainPage(this); // one screen, no page scrolling
    auto* grid = new QGridLayout;
    grid->setSpacing(10);

    // file + network URL in one card
    auto* openCard = new Card("Open");
    auto* og = new QGridLayout;
    og->setHorizontalSpacing(8);
    og->setVerticalSpacing(8);
    m_file = new QLineEdit;
    m_file->setPlaceholderText("Path to .ts / .m2ts / .mp4 / .mov / .mkv / .264 / .265 / .266 ...  (or drop a file onto the window)");
    m_file->setToolTip("Demuxing via FFmpeg (MPEG-TS, MP4/MOV, Matroska/WebM, FLV, raw Annex-B elementary streams).\n"
                       "Files can also be dropped onto the window.");
    auto* browse = new QPushButton("Browse...");
    m_fileBtn = new QPushButton(icons::icon("play", QColor(Qt::white), 16), " Analyze");
    m_fileBtn->setObjectName("primary");
    m_url = new QLineEdit;
    m_url->setPlaceholderText("rtp://@:5004   rtp://239.1.1.1:5004   udp://@:1234   rtsp://host/path   srt://host:port");
    m_url->setToolTip("rtp:// and udp:// use the MPEG-TS receiver below (RTP payload type 33 / raw UDP).\n"
                      "RTSP, SRT and SDP files are opened through the FFmpeg libraries.");
    m_netBtn = new QPushButton(icons::icon("play", QColor(Qt::white), 16), " Start");
    m_netBtn->setObjectName("primary");
    og->addWidget(new QLabel("Local file"), 0, 0);
    og->addWidget(m_file, 0, 1);
    og->addWidget(browse, 0, 2);
    og->addWidget(m_fileBtn, 0, 3);
    og->addWidget(new QLabel("Network stream"), 1, 0);
    og->addWidget(m_url, 1, 1, 1, 2);
    og->addWidget(m_netBtn, 1, 3);
    og->setColumnStretch(1, 1);
    openCard->body()->addLayout(og);
    grid->addWidget(openCard, 0, 0, 1, 2);

    // raw RTP helper
    auto* rtpCard = new Card("MPEG-TS over RTP / UDP receiver");
    auto* form = new QGridLayout;
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);
    m_rtpAddr = new QLineEdit("0.0.0.0");
    m_rtpAddr->setToolTip("0.0.0.0 = any local address (unicast), or a multicast group such as 239.1.1.1");
    m_rtpPort = new QSpinBox;
    m_rtpPort->setRange(1, 65535);
    m_rtpPort->setValue(5004);
    m_rtpIface = new QLineEdit;
    m_rtpIface->setPlaceholderText("default");
    m_rtpIface->setToolTip("Local interface address used to join a multicast group (optional)");
    m_rtpMode = new QComboBox;
    m_rtpMode->addItems({"RTP (PT 33)", "Raw UDP"});
    m_rtpMode->setToolTip("RTP: MPEG-TS over RTP, payload type 33 (RFC 2250). Raw UDP: MPEG-TS directly in UDP.\n"
                          "Both are detected automatically per datagram; this only selects the URL scheme.");
    m_rtpBtn = new QPushButton(icons::icon("network", QColor(Qt::white), 16), " Listen");
    m_rtpBtn->setObjectName("primary");
    form->addWidget(new QLabel("Address / group"), 0, 0);
    form->addWidget(m_rtpAddr, 0, 1);
    form->addWidget(new QLabel("Port"), 0, 2);
    form->addWidget(m_rtpPort, 0, 3);
    form->addWidget(new QLabel("Encapsulation"), 1, 0);
    form->addWidget(m_rtpMode, 1, 1);
    form->addWidget(new QLabel("Interface"), 1, 2);
    form->addWidget(m_rtpIface, 1, 3);
    form->addWidget(m_rtpBtn, 2, 3);
    rtpCard->body()->addLayout(form);
    auto* hint3 = new QLabel("Own receiver: RTP loss / jitter, TS continuity, MDI and exact arrival times.");
    hint3->setToolTip("Own socket receiver: RTP sequence loss / reordering / RFC 3550 jitter, TS continuity and sync "
                      "checks per PID, MDI (RFC 4445) delay factor and loss rate, exact arrival time per PES.\n"
                      "The transport stream is demultiplexed with the FFmpeg libraries.");
    hint3->setObjectName("hint");
    hint3->setWordWrap(true);
    rtpCard->body()->addWidget(hint3);
    grid->addWidget(rtpCard, 1, 0);

    // options
    auto* optCard = new Card("Capture options");
    auto* of = new QFormLayout;
    of->setLabelAlignment(Qt::AlignLeft);
    m_maxSec = new QSpinBox;
    m_maxSec->setRange(0, 24 * 3600);
    m_maxSec->setSuffix(" s");
    m_maxSec->setSpecialValueText("unlimited");
    m_timeout = new QSpinBox;
    m_timeout->setRange(2, 600);
    m_timeout->setValue(5);
    m_timeout->setSuffix(" s");
    m_window = new QSpinBox;
    m_window->setRange(0, 24 * 3600);
    m_window->setValue(300);
    m_window->setSuffix(" s");
    m_window->setSpecialValueText("keep everything");
    m_window->setToolTip("Live sources keep only the newest N seconds of access units in memory.\n"
                         "Underflow / overflow totals and the event log are cumulative.");
    m_reconnect = new QCheckBox("Reconnect automatically after loss / timeout");
    m_reconnect->setChecked(true);
    m_decode = new QCheckBox("Decode pictures");
    m_decode->setToolTip("libavcodec decoding (8 / 10 / 12-bit): decode verification, picture previews, luma range");
    m_decode->setChecked(true);
    m_avopts = new QPlainTextEdit;
    m_avopts->setPlaceholderText("FFmpeg options, one key=value per line\ne.g. rtsp_transport=tcp\nlocaladdr=192.168.1.10");
    m_avopts->setMaximumHeight(56);
    for (QWidget* w : {static_cast<QWidget*>(m_maxSec), static_cast<QWidget*>(m_timeout), static_cast<QWidget*>(m_window)})
        w->setMinimumWidth(90);
    of->addRow("Stop after", m_maxSec);
    m_maxSec->setToolTip("Stop after this much media time (0 = unlimited)");
    of->addRow("No-data timeout", m_timeout);
    of->addRow("Live window", m_window);
    auto* checks = new QHBoxLayout;
    checks->setSpacing(16);
    m_reconnect->setText("Reconnect after loss");
    m_reconnect->setToolTip("Reopen the input automatically after loss / no-data timeout");
    checks->addWidget(m_reconnect);
    checks->addWidget(m_decode);
    checks->addStretch();
    of->addRow("", checks);
    of->addRow("FFmpeg options", m_avopts);
    optCard->body()->addLayout(of);
    grid->addWidget(optCard, 1, 1);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    v->addLayout(grid);

    auto* row = new QHBoxLayout;
    row->setSpacing(10);
    auto* cur = new Card("Current source");
    m_info = new KeyValueList;
    for (const char* k : {"Source", "State", "Container", "Codec", "Access units", "Data read"}) m_info->set(k, "-");
    cur->body()->addWidget(m_info);
    m_stopBtn = new QPushButton(icons::icon("stop", QColor(Qt::white), 16), " Stop");
    m_stopBtn->setObjectName("danger");
    m_stopBtn->setEnabled(false);
    cur->headerRight()->layout()->addWidget(m_stopBtn);
    cur->body()->addStretch();
    auto* rec = new Card("Recent files");
    m_recent = new QListWidget;
    m_recent->setMinimumHeight(80);
    rec->body()->addWidget(m_recent);
    row->addWidget(cur, 1);
    row->addWidget(rec, 1);
    v->addLayout(row, 1); // session row takes the remaining height

    QSettings st;
    for (const QString& f : st.value("recentFiles").toStringList()) m_recent->addItem(f);

    connect(browse, &QPushButton::clicked, this, [this]() {
        QSettings st;
        QString f = QFileDialog::getOpenFileName(
            this, "Open bitstream", st.value("lastDir").toString(),
            "Video streams (*.ts *.m2ts *.mts *.trp *.mp4 *.m4v *.mov *.mkv *.webm *.flv *.264 *.h264 *.avc *.jsv "
            "*.265 *.h265 *.hevc *.bin *.266 *.h266 *.vvc);;All files (*)");
        if (!f.isEmpty()) {
            st.setValue("lastDir", QFileInfo(f).absolutePath());
            m_file->setText(QDir::toNativeSeparators(f));
        }
    });
    connect(m_fileBtn, &QPushButton::clicked, this, [this]() { openFile(m_file->text()); });
    connect(m_file, &QLineEdit::returnPressed, this, [this]() { openFile(m_file->text()); });
    connect(m_netBtn, &QPushButton::clicked, this, &SourcePage::startNetwork);
    connect(m_url, &QLineEdit::returnPressed, this, &SourcePage::startNetwork);
    connect(m_rtpBtn, &QPushButton::clicked, this, [this]() {
        QString addr = m_rtpAddr->text().trimmed();
        if (addr.isEmpty()) addr = "0.0.0.0";
        QString url = QString("%1://%2:%3").arg(m_rtpMode->currentIndex() == 0 ? "rtp" : "udp", addr).arg(m_rtpPort->value());
        if (!m_rtpIface->text().trimmed().isEmpty()) url += "?localaddr=" + m_rtpIface->text().trimmed();
        m_url->setText(url);
        SourceOptions o = baseOptions();
        o.url = url.toStdString();
        emit startRequested(o);
    });
    connect(m_stopBtn, &QPushButton::clicked, this, &SourcePage::stopRequested);
    connect(m_recent, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
        m_file->setText(it->text());
        openFile(it->text());
    });
}

SourceOptions SourcePage::baseOptions() const {
    SourceOptions o;
    o.maxDurationSec = m_maxSec->value();
    o.networkTimeoutSec = m_timeout->value();
    o.liveWindowSec = m_window->value();
    o.reconnect = m_reconnect->isChecked();
    o.decode = m_decode->isChecked();
    for (const QString& line : m_avopts->toPlainText().split('\n')) {
        int eq = line.indexOf('=');
        if (eq > 0) o.avOptions[line.left(eq).trimmed().toStdString()] = line.mid(eq + 1).trimmed().toStdString();
    }
    return o;
}

void SourcePage::setDecode(bool on) { m_decode->setChecked(on); }

void SourcePage::openFile(const QString& path) {
    QString p = path.trimmed();
    if (p.isEmpty()) return;
    if (!QFileInfo::exists(p)) {
        QMessageBox::warning(this, "CPB Analyzer", "File not found:\n" + p);
        return;
    }
    m_file->setText(QDir::toNativeSeparators(p));
    addRecent(QDir::toNativeSeparators(p));
    SourceOptions o = baseOptions();
    o.url = QDir::fromNativeSeparators(p).toUtf8().toStdString();
    o.maxDurationSec = 0; // files: analyse completely
    o.reconnect = false;
    emit startRequested(o);
}

void SourcePage::setUrl(const QString& url) { m_url->setText(url); }

void SourcePage::startNetwork() {
    QString u = m_url->text().trimmed();
    if (u.isEmpty()) return;
    SourceOptions o = baseOptions();
    o.url = u.toUtf8().toStdString();
    emit startRequested(o);
}

void SourcePage::addRecent(const QString& path) {
    QSettings st;
    QStringList l = st.value("recentFiles").toStringList();
    l.removeAll(path);
    l.prepend(path);
    while (l.size() > 12) l.removeLast();
    st.setValue("recentFiles", l);
    m_recent->clear();
    m_recent->addItems(l);
}

void SourcePage::setRunning(bool running) {
    m_stopBtn->setEnabled(running);
    m_fileBtn->setEnabled(!running);
    m_netBtn->setEnabled(!running);
    m_rtpBtn->setEnabled(!running);
}

void SourcePage::setSnapshot(const SnapshotPtr& sp) {
    if (!sp) return;
    const auto& m = sp->model;
    m_info->set("Source", QString::fromStdString(m.source));
    QString state = sp->running ? "Receiving / analysing..." : (m.error.empty() ? "Finished" : QString::fromStdString(m.error));
    m_info->set("State", state, sp->running ? theme::yellow : (m.error.empty() ? theme::green : theme::red));
    m_info->set("Container", QString::fromStdString(m.container));
    m_info->set("Codec", codecName(m.codec));
    m_info->set("Access units", QString::number(m.aus.size()));
    m_info->set("Data read", QString::number(double(m.totalBytes) / 1e6, 'f', 2) + " MB");
}

// ============================================================ Live monitor

LivePage::LivePage(QWidget* parent) : Page(parent) {
    auto* v = plainPage(this); // one screen, no page scrolling
    v->setSpacing(10);

    // ---- control bar
    auto* bar = new Card;
    auto* bl = new QHBoxLayout;
    bl->setSpacing(10);
    m_state = new QLabel;
    m_state->setTextFormat(Qt::RichText);
    m_state->setStyleSheet("font-size:13pt; font-weight:600;");
    m_elapsed = new QLabel;
    m_elapsed->setObjectName("muted");
    m_elapsed->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_span = new QComboBox;
    m_span->addItem("Last 10 s", 10.0);
    m_span->addItem("Last 30 s", 30.0);
    m_span->addItem("Last 60 s", 60.0);
    m_span->addItem("Last 5 min", 300.0);
    m_span->addItem("Whole window", 0.0);
    m_span->setCurrentIndex(1);
    m_arrival = new QComboBox;
    m_arrival->addItem("Arrival: HRD schedule");
    m_arrival->addItem("Arrival: measured reception");
    m_arrival->setToolTip("HRD schedule: data enters the CPB at the signalled bit rate (Annex C).\n"
                          "Measured: data enters the CPB when it was actually received from the network;\n"
                          "removal follows the HRD timing, anchored to the minimum transit delay.");
    m_follow = new QCheckBox("Follow live");
    m_follow->setChecked(true);
    m_freeze = new QPushButton("Freeze");
    m_freeze->setCheckable(true);
    m_stop = new QPushButton(icons::icon("stop", QColor(Qt::white), 16), " Stop");
    m_stop->setObjectName("danger");
    bl->addWidget(m_state);
    bl->addWidget(m_elapsed, 1);
    bl->addWidget(m_span);
    bl->addWidget(m_arrival);
    bl->addWidget(m_follow);
    bl->addWidget(m_freeze);
    bl->addWidget(m_stop);
    bar->body()->addLayout(bl);
    v->addWidget(bar);

    // ---- live figures
    auto* row = new QHBoxLayout;
    row->setSpacing(10);
    m_gCpb = new GaugeCard("CPB fullness (now)");
    m_gCpb->gauge()->setInverted(true);
    m_gCpb->setMinimumHeight(176);
    row->addWidget(m_gCpb, 2);
    auto* grid = new QGridLayout;
    grid->setSpacing(10);
    m_recv = new StatCard("Received bitrate");
    m_fps = new StatCard("Received frame rate");
    m_jitter = new StatCard("Inter-arrival jitter");
    m_link = new StatCard("Data flow");
    m_under = new StatCard("Underflows (total)");
    m_over = new StatCard("Overflows (total)");
    m_aus = new StatCard("Access units");
    m_rtpCard = new StatCard("RTP packets lost");
    m_tsCard = new StatCard("TS continuity errors");
    m_mdiCard = new StatCard("MDI  DF : MLR");
    StatCard* cards[] = {m_recv, m_fps, m_jitter, m_link, m_rtpCard, m_under, m_over, m_aus, m_tsCard, m_mdiCard};
    for (int i = 0; i < 10; ++i) {
        cards[i]->setCompact(true);
        grid->addWidget(cards[i], i / 5, i % 5);
    }
    auto* gw = new QWidget;
    grid->setContentsMargins(0, 0, 0, 0);
    gw->setLayout(grid);
    row->addWidget(gw, 7);
    v->addLayout(row);

    // ---- rolling charts
    auto mk = [](const QString& xl) {
        auto* c = new ChartWidget;
        c->setYFormatter(shortNum);
        c->setXFormatter(fmtTime);
        c->setXLabel(xl);
        return c;
    };
    m_cpbChart = mk("removal time");
    m_rateChart = mk("reception time (wall clock)");
    m_rateChart->setYFormatter([](double v) { return shortNum(v) + "bps"; });
    m_frameChart = mk("decode time");
    m_frameChart->setExtraLegend(frameLegend());
    m_delayChart = mk("reception time (wall clock)");
    m_delayChart->setYFormatter([](double v) { return QString::number(v, 'f', v < 10 ? 1 : 0) + " ms"; });
    m_mdiChart = mk("reception time (wall clock)");
    m_mdiChart->setYFormatter([](double v) { return QString::number(v, 'f', v < 10 ? 1 : 0); });
    m_rtpJitChart = mk("reception time (wall clock)");
    m_rtpJitChart->setYFormatter([](double v) { return QString::number(v, 'f', v < 10 ? 1 : 0) + " ms"; });
    // CPB fullness always visible; the other graphs and the event log are tabs (one graph per tab)
    auto* g2 = new QHBoxLayout;
    g2->setSpacing(10);
    g2->addWidget(chartCard(m_cpbChart, "CPB fullness", 240), 1);
    auto* tabs = new QTabWidget;
    auto tabOf = [](QWidget* w, const QString& note = {}) {
        auto* t = new QWidget;
        auto* l = new QVBoxLayout(t);
        l->setContentsMargins(8, 8, 8, 8);
        if (!note.isEmpty()) {
            auto* n = new QLabel(note);
            n->setObjectName("muted");
            l->addWidget(n);
        }
        l->addWidget(w, 1);
        return t;
    };
    tabs->addTab(tabOf(m_rateChart, "Received bitrate, 1 s window"), "Bitrate");
    tabs->addTab(tabOf(m_frameChart), "Frame size");
    tabs->addTab(tabOf(m_delayChart, "Arrival delay variation: transit - minimum transit"), "Delay");
    tabs->addTab(tabOf(m_mdiChart, "Media Delivery Index (RFC 4445) per second"), "MDI");
    tabs->addTab(tabOf(m_rtpJitChart, "RTP interarrival jitter (RFC 3550)"), "RTP jitter");
    m_events = new QTableWidget(0, 4);
    m_events->setHorizontalHeaderLabels({"Time", "Severity", "AU", "Event"});
    m_events->verticalHeader()->setVisible(false);
    m_events->verticalHeader()->setDefaultSectionSize(24);
    m_events->horizontalHeader()->setStretchLastSection(true);
    m_events->setColumnWidth(0, 90);
    m_events->setColumnWidth(1, 90);
    m_events->setColumnWidth(2, 80);
    m_events->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_events->setSelectionBehavior(QAbstractItemView::SelectRows);
    tabs->addTab(tabOf(m_events, "Newest first"), "Events");
    g2->addWidget(tabs, 1);
    v->addLayout(g2, 1);

    for (ChartWidget* c : {m_cpbChart, m_rateChart, m_frameChart, m_delayChart, m_mdiChart, m_rtpJitChart})
        connect(c, &ChartWidget::followPaused, this, [this]() {
            QSignalBlocker b(m_follow);
            m_follow->setChecked(false);
            for (ChartWidget* o : {m_cpbChart, m_rateChart, m_frameChart, m_delayChart, m_mdiChart, m_rtpJitChart})
                o->setFollow(false, 0);
        });
    connect(m_follow, &QCheckBox::toggled, this, &LivePage::applyFollow);
    connect(m_span, qOverload<int>(&QComboBox::currentIndexChanged), this, &LivePage::applyFollow);
    connect(m_freeze, &QPushButton::toggled, this, [this](bool on) {
        m_freeze->setText(on ? "Frozen" : "Freeze");
        if (!on) render();
    });
    connect(m_stop, &QPushButton::clicked, this, &LivePage::stopRequested);
    connect(m_arrival, qOverload<int>(&QComboBox::activated), this, [this](int i) {
        cpb::CpbConfig c = m_cfg;
        c.measuredArrival = i == 1;
        m_cfg = c;
        emit configChanged(c);
    });
    applyFollow();
}

void LivePage::setConfig(const CpbConfig& c) {
    m_cfg = c;
    m_arrival->setCurrentIndex(c.measuredArrival ? 1 : 0);
}

void LivePage::applyFollow() {
    double span = m_span->currentData().toDouble();
    for (ChartWidget* c : {m_cpbChart, m_rateChart, m_frameChart, m_delayChart, m_mdiChart, m_rtpJitChart})
        c->setFollow(m_follow->isChecked(), span);
}

void LivePage::setSnapshot(const SnapshotPtr& sp) {
    if (!sp) return;
    m_snap = sp;
    if (!m_freeze->isChecked()) render();
}

void LivePage::render() {
    if (!m_snap) return;
    const auto& s = *m_snap;
    const auto& m = s.model;
    const auto& ls = s.live;
    const bool live = m.live;

    // ---- state
    if (s.running && live) {
        bool stalled = ls.sinceLastData > 2.0;
        m_state->setText(stalled ? colorText("●  NO DATA", theme::yellow) : colorText("●  LIVE", theme::red));
    } else if (s.running) {
        m_state->setText(colorText("●  ANALYSING FILE", theme::yellow));
    } else {
        m_state->setText(colorText("■  STOPPED", theme::textSecondary));
    }
    QString el = QString("%1  ·  %2  ·  elapsed %3")
                     .arg(QString(codecName(m.codec)), QString::fromStdString(m.source))
                     .arg(fmtTime(ls.wallNow));
    if (!live) el += "  ·  (live figures are meaningful for network sources)";
    m_elapsed->setText(el);
    m_stop->setEnabled(s.running);

    // ---- figures
    const auto& c = s.cpb;
    if (c.valid && c.cpbSize > 0) {
        double f = ls.cpbNowFrac;
        m_gCpb->gauge()->setValue(f, pct(f), f > 1.0 ? theme::red : f > 0.9 ? theme::yellow : f < 0.05 ? theme::yellow : theme::green);
        m_gCpb->setSub(fmtBits(ls.cpbNow) + " of " + fmtBits(c.cpbSize) + (s.config.measuredArrival && live ? "  (measured)" : "  (HRD)"));
    }
    m_recv->setValue(fmtRate(ls.recvBitrate), c.bitRate > 0 && ls.recvBitrate > c.bitRate * 1.1 ? theme::yellow : QColor());
    m_recv->setSub(c.bitRate > 0 ? "HRD rate " + fmtRate(c.bitRate) : QString());
    m_fps->setValue(QString::number(ls.recvFps, 'f', 1) + " fps");
    m_fps->setSub("nominal " + QString::number(1.0 / m.frameDuration(), 'f', 2) + " fps");
    m_jitter->setValue(QString::number(ls.jitterMs, 'f', 2) + " ms", ls.jitterMs > 30 ? theme::yellow : QColor());
    m_jitter->setSub("max delay variation " + QString::number(ls.maxJitterMs, 'f', 1) + " ms");
    if (live) {
        bool stalled = s.running && ls.sinceLastData > 2.0;
        m_link->setValue(stalled ? "Stalled" : (s.running ? "Flowing" : "Ended"),
                         stalled ? theme::yellow : (s.running ? theme::green : theme::textSecondary));
        m_link->setSub(QString("corrupt pkts %1 · disc. %2 · reconnects %3")
                           .arg(m.corruptPackets).arg(m.discontinuities).arg(m.reconnects));
    } else {
        m_link->setValue("File");
        m_link->setSub({});
    }
    m_under->setValue(QString::number(s.totalUnderflows), s.totalUnderflows ? theme::red : theme::green);
    m_under->setSub(QString::number(c.underflows) + " in window");
    m_over->setValue(QString::number(s.totalOverflows), s.totalOverflows ? theme::red : theme::green);
    m_over->setSub(QString::number(c.overflows) + " in window");
    m_aus->setValue(QString::number(ls.totalAus));
    m_aus->setSub(QString::number(m.aus.size()) + " in window (" + fmtTime(ls.windowSpan) + ")");

    // ---- charts
    QVector<ChartWidget::Series> fs;
    buildFullnessSeries(s, fs);
    m_cpbChart->setXLabelOffset(s.cpb.clockOffset);
    m_cpbChart->setSeries(fs, true);
    m_cpbChart->setXLabel(!live ? "removal time (HRD)" : s.config.measuredArrival ? "removal time (session clock, measured arrival)" : "removal time (session clock)");

    ChartWidget::Series rate;
    rate.name = live ? "Received" : "Sliding 1 s";
    rate.type = ChartWidget::Type::Area;
    rate.color = theme::blue;
    {
        // bits received in the last wall-clock second, evaluated at each AU reception
        size_t j = 0;
        double acc = 0;
        for (size_t i = 0; i < m.aus.size(); ++i) {
            const auto& a = m.aus[i];
            double t = live ? a.recvEnd : a.dtsSec;
            acc += double(a.sizeBytes) * 8;
            while (j < i && (live ? m.aus[j].recvEnd : m.aus[j].dtsSec) <= t - 1.0) {
                acc -= double(m.aus[j].sizeBytes) * 8;
                ++j;
            }
            double first = live ? m.aus.front().recvEnd : m.aus.front().dtsSec;
            if (t - first >= 1.0 && t >= 0) rate.points << QPointF(t, acc);
        }
    }
    QVector<ChartWidget::Series> rs{rate};
    if (c.bitRate > 0) {
        ChartWidget::Series h;
        h.name = "HRD bit rate";
        h.type = ChartWidget::Type::HLine;
        h.color = theme::yellow;
        h.dashed = true;
        h.points << QPointF(0, c.bitRate);
        rs << h;
    }
    m_rateChart->setXLabel(live ? "reception time (wall clock)" : "decode time");
    m_rateChart->setSeries(rs, true);

    m_frameChart->setSeries({frameBars(s, true)}, true);

    ChartWidget::Series delay;
    delay.name = "Delay variation";
    delay.type = ChartWidget::Type::Line;
    delay.color = theme::teal;
    if (live) {
        double minT = 1e300;
        for (const auto& a : m.aus)
            if (a.recvEnd >= 0 && !a.recvBuffered) minT = std::min(minT, a.recvEnd - a.dtsSec);
        for (const auto& a : m.aus)
            if (a.recvEnd >= 0 && !a.recvBuffered) delay.points << QPointF(a.recvEnd, (a.recvEnd - a.dtsSec - minT) * 1000);
    }
    m_delayChart->setSeries({delay}, true);

    // ---- transport (MPEG-TS over RTP / UDP receiver)
    const TransportStats& tr = m.transport;
    if (tr.active) {
        double lossPct = tr.datagrams ? 100.0 * double(tr.rtpLost) / double(tr.datagrams + tr.rtpLost) : 0;
        m_rtpCard->setValue(tr.rtp ? QString::number(tr.rtpLost) : QString("n/a"), tr.rtpLost ? theme::red : theme::green);
        m_rtpCard->setSub(tr.rtp ? QString("PT %1 \u00B7 %2% \u00B7 reord. %3 \u00B7 SSRC %4")
                                       .arg(tr.payloadType)
                                       .arg(lossPct, 0, 'f', 3)
                                       .arg(tr.rtpReordered)
                                       .arg(QString::number(tr.ssrc, 16).toUpper())
                                 : QString("raw UDP MPEG-TS (no RTP header)"));
        m_tsCard->setValue(QString::number(tr.ccErrors), tr.ccErrors ? theme::red : theme::green);
        m_tsCard->setSub(QString("~%1 TS pkts lost \u00B7 sync err %2").arg(tr.tsLost).arg(tr.syncErrors));
        m_mdiCard->setValue(QString("%1 : %2").arg(tr.df, 0, 'f', 1).arg(tr.mlr, 0, 'f', 1), tr.mlr > 0 ? theme::red : QColor());
        m_mdiCard->setSub(QString("max DF %1 ms \u00B7 max MLR %2/s").arg(tr.dfMax, 0, 'f', 1).arg(tr.mlrMax, 0, 'f', 1));
        m_jitter->setTitle("Inter-arrival jitter (RTP)");
        if (tr.rtp) {
            m_jitter->setValue(QString::number(tr.rtpJitterMs, 'f', 2) + " ms", tr.rtpJitterMs > 30 ? theme::yellow : QColor());
            m_jitter->setSub("AU delay variation max " + QString::number(ls.maxJitterMs, 'f', 1) + " ms");
        }
    } else {
        for (StatCard* c : {m_rtpCard, m_tsCard, m_mdiCard}) {
            c->setValue("-");
            c->setSub("use rtp:// or udp:// MPEG-TS input");
        }
    }
    ChartWidget::Series df, mlr, jit;
    df.name = "Delay factor (ms)";
    df.type = ChartWidget::Type::Line;
    df.color = theme::teal;
    mlr.name = "Media loss rate (pkts/s)";
    mlr.type = ChartWidget::Type::Bars;
    mlr.color = theme::red;
    mlr.barWidth = 0.8;
    jit.name = "RTP jitter";
    jit.type = ChartWidget::Type::Line;
    jit.color = theme::purple;
    for (const auto& h : tr.history) {
        df.points << QPointF(h.wall, h.df);
        mlr.points << QPointF(h.wall, h.mlr);
        jit.points << QPointF(h.wall, h.rtpJitterMs);
    }
    m_mdiChart->setSeries({mlr, df}, true);
    m_rtpJitChart->setSeries({jit}, true);

    // ---- events (newest first)
    int lastId = s.events.empty() ? -1 : s.events.back().id;
    if (int(s.events.size()) != m_shownEvents || lastId != m_lastEventId) {
        m_shownEvents = int(s.events.size());
        m_lastEventId = lastId;
        int n = std::min<int>(400, int(s.events.size()));
        m_events->setRowCount(n);
        for (int r = 0; r < n; ++r) {
            const auto& e = s.events[s.events.size() - 1 - size_t(r)];
            QColor col = e.severity == 2 ? theme::red : e.severity == 1 ? theme::yellow : theme::textSecondary;
            auto* t = new QTableWidgetItem(QString::number(e.wall, 'f', 2) + " s");
            auto* sv = new QTableWidgetItem(e.severity == 2 ? "Error" : e.severity == 1 ? "Warning" : "Info");
            sv->setForeground(col);
            auto* au = new QTableWidgetItem(e.au >= 0 ? "#" + QString::number(e.au) : QString("-"));
            auto* tx = new QTableWidgetItem(QString::fromStdString(e.text));
            tx->setToolTip(tx->text());
            m_events->setItem(r, 0, t);
            m_events->setItem(r, 1, sv);
            m_events->setItem(r, 2, au);
            m_events->setItem(r, 3, tx);
        }
    }
}

// ============================================================ CPB page

CpbPage::CpbPage(QWidget* parent) : Page(parent) {
    // fits the window without page scrolling: collapsible model settings, one row of figures, graphs in tabs
    auto* v = plainPage(this);
    v->setSpacing(10);

    // ---- 1) buffer model (collapsed by default; the header shows where the parameters come from)
    auto* modelSec = new Section("Buffer model");
    m_source = new QLabel;
    m_source->setObjectName("muted");
    m_source->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    modelSec->headerLayout()->insertWidget(1, m_source, 1);
    auto* modelCard = new Card;
    auto* g = new QGridLayout;
    g->setHorizontalSpacing(10);
    g->setVerticalSpacing(8);
    m_hrdKind = new QComboBox;
    m_hrdKind->addItems({"NAL HRD (Type II)", "VCL HRD (Type I)"});
    m_sched = new QSpinBox;
    m_sched->setRange(0, 31);
    m_timing = new QComboBox;
    m_timing->addItems({"Auto (SEI if present)", "Buffering period / picture timing SEI", "Container DTS"});
    m_override = new QCheckBox("Override HRD parameters");
    m_rate = new QDoubleSpinBox;
    m_rate->setRange(1, 10'000'000);
    m_rate->setDecimals(1);
    m_rate->setSuffix(" kbps");
    m_rate->setValue(5000);
    m_cpb = new QDoubleSpinBox;
    m_cpb->setRange(1, 10'000'000);
    m_cpb->setDecimals(1);
    m_cpb->setSuffix(" kbit");
    m_cpb->setValue(5000);
    m_cbr = new QCheckBox("CBR");
    m_init = new QDoubleSpinBox;
    m_init->setRange(-1, 100000);
    m_init->setDecimals(1);
    m_init->setSuffix(" ms");
    m_init->setValue(-1);
    m_init->setSpecialValueText("auto");
    auto* apply = new QPushButton("Apply");
    apply->setObjectName("primary");
    g->addWidget(new QLabel("HRD"), 0, 0);
    g->addWidget(m_hrdKind, 0, 1);
    g->addWidget(new QLabel("SchedSelIdx"), 0, 2);
    g->addWidget(m_sched, 0, 3);
    g->addWidget(new QLabel("Removal timing"), 0, 4);
    g->addWidget(m_timing, 0, 5);
    g->addWidget(m_override, 1, 0, 1, 2);
    g->addWidget(new QLabel("Bit rate"), 1, 2);
    g->addWidget(m_rate, 1, 3);
    g->addWidget(new QLabel("CPB size"), 1, 4);
    g->addWidget(m_cpb, 1, 5);
    g->addWidget(m_cbr, 2, 0);
    g->addWidget(new QLabel("Initial delay"), 2, 2);
    g->addWidget(m_init, 2, 3);
    auto* btns = new QHBoxLayout;
    btns->addStretch();
    btns->addWidget(apply);
    g->addLayout(btns, 2, 4, 1, 2);
    g->setColumnStretch(1, 1);
    g->setColumnStretch(5, 1);
    modelCard->body()->addLayout(g);
    modelSec->body()->addWidget(modelCard);
    modelSec->setExpanded(false);
    v->addWidget(modelSec);

    // ---- 2) key figures: one compact row
    auto* cards = new QHBoxLayout;
    cards->setSpacing(8);
    m_cSize = new StatCard("CPB size");
    m_cRate = new StatCard("Bit rate");
    m_cInit = new StatCard("Initial delay");
    m_cMax = new StatCard("Max fill");
    m_cMin = new StatCard("Min fill");
    m_cAvg = new StatCard("Avg fill");
    m_cUnder = new StatCard("Underflow");
    m_cOver = new StatCard("Overflow");
    m_cInit->setToolTip("Initial CPB removal delay");
    m_cMax->setToolTip("Maximum CPB occupancy");
    m_cMin->setToolTip("Minimum CPB occupancy");
    m_cAvg->setToolTip("Average CPB occupancy");
    for (StatCard* c : {m_cSize, m_cRate, m_cInit, m_cMax, m_cMin, m_cAvg, m_cUnder, m_cOver}) {
        c->setCompact(true);
        c->setMinimumWidth(0);
        c->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Maximum); // equal widths
        cards->addWidget(c, 1);
    }
    v->addLayout(cards);

    // ---- 3) graphs in tabs; GOP navigation in the tab bar corner (applies to every tab)
    m_tabs = new QTabWidget;
    {
        auto* corner = new QWidget;
        auto* hl = new QHBoxLayout(corner);
        hl->setContentsMargins(0, 0, 0, 0);
        hl->setSpacing(6);
        auto* prev = new QPushButton(QStringLiteral("◀  GOP"));
        prev->setToolTip("Previous GOP (Up / Page Up)");
        auto* next = new QPushButton(QStringLiteral("GOP  ▶"));
        next->setToolTip("Next GOP (Down / Page Down)");
        m_gopCombo = new QComboBox;
        m_gopCombo->setMinimumWidth(280);
        m_gopCombo->setMaxVisibleItems(20);
        m_gopCombo->setPlaceholderText(QStringLiteral("Select GOP…"));
        m_zoomGop = new QCheckBox("Zoom to GOP");
        m_zoomGop->setChecked(true);
        auto* whole = new QPushButton("Whole stream");
        whole->setToolTip("Show the whole stream (the GOP stays highlighted)");
        hl->addWidget(prev);
        hl->addWidget(m_gopCombo);
        hl->addWidget(next);
        hl->addSpacing(8);
        hl->addWidget(m_zoomGop);
        hl->addWidget(whole);
        auto* hint = new QLabel(QStringLiteral("GOP strip keys:  \u2190 \u2192 picture   \u2191 \u2193 GOP"));
        hint->setObjectName("muted");
        hl->insertWidget(0, hint);
        hl->insertStretch(1, 1);
        v->addWidget(corner); // GOP navigation row (applies to every tab)
        connect(prev, &QPushButton::clicked, this, [this]() { selectGop(std::max(0, m_gop - 1), true); });
        connect(next, &QPushButton::clicked, this, [this]() { selectGop(std::min(int(m_gops.size()) - 1, m_gop + 1), true); });
        connect(m_gopCombo, qOverload<int>(&QComboBox::activated), this, [this](int i) { selectGop(i, true); });
        connect(m_zoomGop, &QCheckBox::toggled, this, [this](bool on) {
            if (on) updateGopViews(true);
        });
        connect(whole, &QPushButton::clicked, this, [this]() {
            m_zoomGop->setChecked(false);
            m_chart->resetZoom();
            m_margin->resetZoom();
        });
    }

    // tab 1: CPB fullness + GOP picture strip | selected AU + GOP summary
    auto* t1 = new QWidget;
    auto* t1l = new QHBoxLayout(t1);
    t1l->setContentsMargins(10, 10, 10, 10);
    t1l->setSpacing(12);
    auto* left = new QVBoxLayout;
    left->setSpacing(6);
    m_chart = new ChartWidget;
    m_chart->setYFormatter(shortNum);
    m_chart->setXFormatter(fmtTime);
    m_chart->setXLabel("removal time (s) · click: select picture / GOP");
    m_strip = new GopStrip;
    m_strip->setFixedHeight(130);
    m_strip->setPlaceholder("Click the graph or choose a GOP to list its pictures");
    left->addWidget(m_chart, 1);
    left->addWidget(m_strip);
    t1l->addLayout(left, 1);
    auto* side = new QScrollArea;
    side->setWidgetResizable(true);
    side->setFrameShape(QFrame::NoFrame);
    side->setFixedWidth(340);
    auto* sideW = new QWidget;
    side->setStyleSheet("QScrollArea { background: transparent; } QScrollArea > QWidget > QWidget { background: transparent; }");
    auto* sv = new QVBoxLayout(sideW);
    sv->setContentsMargins(0, 0, 6, 0);
    sv->setSpacing(6);
    auto* h1 = new QLabel("Selected access unit");
    h1->setObjectName("cardTitle");
    m_au = new KeyValueList;
    for (const char* k : {"AU", "Type", "Size", "Buffering period", "cpb_removal_delay", "Initial arrival t_ai",
                          "Final arrival t_af", "Nominal removal t_r,n", "Removal t_r", "CPB before removal",
                          "CPB after removal", "Status"})
        m_au->set(k, "-");
    auto* h2 = new QLabel("GOP");
    h2->setObjectName("cardTitle");
    m_gopInfo = new KeyValueList;
    for (const char* k : {"GOP", "Starts with", "Pictures", "Structure", "Duration", "Size", "GOP bit rate", "I-picture share",
                          "CPB max / min", "CPB events"})
        m_gopInfo->set(k, "-");
    sv->addWidget(h1);
    sv->addWidget(m_au);
    sv->addSpacing(10);
    sv->addWidget(h2);
    sv->addWidget(m_gopInfo);
    sv->addStretch();
    side->setWidget(sideW);
    t1l->addWidget(side);
    m_tabs->addTab(t1, icons::icon("buffer"), "CPB fullness");

    // tab 2: removal margin
    auto* t2 = new QWidget;
    auto* t2l = new QVBoxLayout(t2);
    t2l->setContentsMargins(10, 10, 10, 10);
    auto* t2h = new QLabel("Removal margin  t_r,n − t_af : time between the final arrival of a picture and its removal "
                           "(negative = arrived late = underflow)");
    t2h->setObjectName("muted");
    m_margin = new ChartWidget;
    m_margin->setYFormatter([](double v) { return QString::number(v, 'f', 0) + " ms"; });
    m_margin->setXFormatter(fmtTime);
    m_margin->setYMinZero(false);
    m_margin->setXLabel("removal time (s) · click: select picture / GOP");
    m_margin->setExtraLegend({{"arrived in time", theme::green}, {"late (underflow)", theme::red}});
    t2l->addWidget(t2h);
    t2l->addWidget(m_margin, 1);
    m_tabs->addTab(t2, icons::icon("timing"), "Removal margin");

    // tab 3: all GOPs
    auto* t3 = new QWidget;
    auto* t3l = new QVBoxLayout(t3);
    t3l->setContentsMargins(10, 10, 10, 10);
    m_gopTable = new QTableWidget(0, 11);
    m_gopTable->setHorizontalHeaderLabels({"GOP", "First AU", "Starts with", "Pictures", "I / P / B", "Duration", "Size",
                                           "Bit rate", "I picture", "CPB max / min", "Status"});
    m_gopTable->verticalHeader()->setVisible(false);
    m_gopTable->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_gopTable->horizontalHeader()->setStretchLastSection(true);
    m_gopTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_gopTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_gopTable->setSelectionMode(QAbstractItemView::SingleSelection);
    auto* t3h = new QLabel("Click a row to select the GOP (shown on the CPB fullness tab).");
    t3h->setObjectName("muted");
    t3l->addWidget(t3h);
    t3l->addWidget(m_gopTable, 1);
    m_tabs->addTab(t3, icons::icon("timing"), "GOP list");
    connect(m_gopTable, &QTableWidget::cellClicked, this, [this](int r, int) {
        m_tabs->setCurrentIndex(0); // show the picked GOP on the graph
        selectGop(r, true);
    });
    v->addWidget(m_tabs, 1);

    connect(m_strip, &GopStrip::pictureClicked, this, [this](qint64 serial) {
        if (!m_snap || m_snap->model.aus.empty()) return;
        selectAuIdx(int(serial - m_snap->model.aus.front().index));
    });
    connect(m_strip, &GopStrip::stepPicture, this, [this](int d) {
        if (!m_snap || m_snap->model.aus.empty() || m_selSerial < 0) return;
        const int i = int(m_selSerial - m_snap->model.aus.front().index) + d;
        if (i >= 0 && i < int(m_snap->model.aus.size())) selectAuIdx(i);
    });
    connect(m_strip, &GopStrip::stepGop, this, [this](int d) {
        if (m_gops.isEmpty()) return;
        selectGop(std::clamp(m_gop < 0 ? 0 : m_gop + d, 0, int(m_gops.size()) - 1), true);
    });

    m_notes = new QLabel;
    m_notes->setObjectName("muted");
    m_notes->setWordWrap(true);
    m_notes->setMaximumHeight(48);
    v->addWidget(m_notes);

    connect(apply, &QPushButton::clicked, this, &CpbPage::apply);
    connect(m_chart, &ChartWidget::viewChanged, m_margin, &ChartWidget::setXView);
    connect(m_margin, &ChartWidget::viewChanged, m_chart, &ChartWidget::setXView);
    auto pick = [this](double x) {
        if (!m_snap) return;
        const auto& au = m_snap->cpb.au;
        int best = -1;
        double bd = 1e300;
        for (size_t i = 0; i < au.size(); ++i) {
            if (!au[i].valid) continue;
            double d = std::abs(au[i].tr - x);
            if (d < bd) {
                bd = d;
                best = int(i);
            }
        }
        selectAuIdx(best);
        m_strip->setFocus(); // arrow keys step pictures / GOPs
    };
    connect(m_chart, &ChartWidget::pointClicked, this, pick);
    connect(m_margin, &ChartWidget::pointClicked, this, pick);
}

void CpbPage::setConfig(const CpbConfig& c) {
    m_cfg = c;
    m_hrdKind->setCurrentIndex(c.useNal ? 0 : 1);
    m_sched->setValue(c.schedSelIdx);
    m_timing->setCurrentIndex(c.timing == TimingSource::Auto ? 0 : c.timing == TimingSource::Sei ? 1 : 2);
    m_override->setChecked(c.overrideParams);
    m_cbr->setChecked(c.cbr);
    m_init->setValue(c.initialDelay < 0 ? -1 : c.initialDelay * 1000);
}

void CpbPage::apply() {
    CpbConfig c = m_cfg; // keeps settings owned by other pages (e.g. measured arrival)
    c.useNal = m_hrdKind->currentIndex() == 0;
    c.schedSelIdx = m_sched->value();
    c.timing = m_timing->currentIndex() == 0 ? TimingSource::Auto : m_timing->currentIndex() == 1 ? TimingSource::Sei : TimingSource::Dts;
    c.overrideParams = m_override->isChecked();
    c.bitRate = m_rate->value() * 1000;
    c.cpbSize = m_cpb->value() * 1000;
    c.cbr = m_cbr->isChecked();
    c.initialDelay = m_init->value() < 0 ? -1 : m_init->value() / 1000.0;
    emit configChanged(c);
}

void CpbPage::showAu(int i) {
    if (!m_snap || i < 0 || i >= int(m_snap->model.aus.size())) return;
    const auto& a = m_snap->model.aus[size_t(i)];
    const auto& t = m_snap->cpb.au[size_t(i)];
    m_au->set("AU", "#" + QString::number(a.index));
    m_au->set("Type", QString(QChar(a.picType)) + (a.irap ? "  (IRAP)" : ""), theme::frameColor(a.picType));
    m_au->set("Size", QString::number(a.sizeBytes) + " bytes  (" + fmtBits(double(a.sizeBytes) * 8) + ")");
    m_au->set("Buffering period", a.hasBP ? "yes" : "no");
    m_au->set("cpb_removal_delay", a.hasPT ? QString::number(a.pt.cpbRemovalDelay) : "-");
    if (t.valid) {
        m_au->set("Initial arrival t_ai", QString::number(t.tai, 'f', 6) + " s");
        m_au->set("Final arrival t_af", QString::number(t.taf, 'f', 6) + " s");
        m_au->set("Nominal removal t_r,n", QString::number(t.trn, 'f', 6) + " s");
        m_au->set("Removal t_r", QString::number(t.tr, 'f', 6) + " s");
        m_au->set("CPB before removal", fmtBits(t.fullBefore) + "  (" + pct(t.fullBefore / m_snap->cpb.cpbSize) + ")");
        m_au->set("CPB after removal", fmtBits(t.fullAfter) + "  (" + pct(t.fullAfter / m_snap->cpb.cpbSize) + ")");
        QString st = t.overflow ? "OVERFLOW" : t.underflow ? "UNDERFLOW" : "OK";
        m_au->set("Status", st, st == "OK" ? theme::green : theme::red);
    } else {
        m_au->set("Status", "not simulated (before first BP)", theme::textSecondary);
    }
}

void CpbPage::setSnapshot(const SnapshotPtr& sp) {
    if (!sp) return;
    m_snap = sp;
    const auto& c = sp->cpb;
    if (!c.valid) return;
    {
        const QString src = "Parameters: " + QString::fromStdString(c.paramSource) + "   |   Removal times: " +
                            QString::fromStdString(c.timingSource) + "   |   Initial delay: " +
                            QString::fromStdString(c.initDelaySource);
        m_source->setText(src);
        m_source->setToolTip(src);
    }
    m_cSize->setValue(fmtBits(c.cpbSize));
    m_cSize->setSub(QString::number(c.cpbSize / c.bitRate * 1000, 'f', 0) + " ms of data");
    m_cRate->setValue(fmtRate(c.bitRate));
    m_cRate->setSub(c.cbr ? "CBR" : "VBR");
    m_cRate->setToolTip(c.cbr ? "cbr_flag = 1 (constant bit rate delivery)" : "cbr_flag = 0 (variable bit rate delivery)");
    m_cInit->setValue(QString::number(c.initialDelay * 1000, 'f', 1) + " ms");
    m_cInit->setSub(QString::number(std::llround(c.initialDelay * 90000)) + " (90 kHz)");
    m_cMax->setValue(pct(c.maxFull / c.cpbSize), c.overflows ? theme::red : theme::textPrimary);
    m_cMax->setSub(fmtBits(c.maxFull) + " @ #" + QString::number(c.maxIdx));
    m_cMin->setValue(pct(c.minFull / c.cpbSize));
    m_cMin->setSub(fmtBits(c.minFull) + " @ #" + QString::number(c.minIdx));
    m_cAvg->setValue(pct(c.avgFull / c.cpbSize));
    m_cAvg->setSub(fmtBits(c.avgFull));
    m_cUnder->setValue(QString::number(c.underflows), c.underflows ? theme::red : theme::green);
    m_cUnder->setSub(c.firstUnderflow >= 0 ? "first @ #" + QString::number(c.firstUnderflow) : "none");
    m_cOver->setValue(QString::number(c.overflows), c.overflows ? theme::red : theme::green);
    m_cOver->setSub(c.firstOverflow >= 0 ? "first @ #" + QString::number(c.firstOverflow) : "none");
    if (!m_override->isChecked()) {
        m_rate->setValue(c.bitRate / 1000);
        m_cpb->setValue(c.cpbSize / 1000);
        m_cbr->setChecked(c.cbr);
    }

    QVector<ChartWidget::Series> fs;
    buildFullnessSeries(*sp, fs);
    m_chart->setXLabelOffset(sp->cpb.clockOffset);
    const QString xl = sp->model.live ? "removal time (session clock) · click: select picture / GOP"
                                      : "removal time (s) · click: select picture / GOP";
    m_chart->setXLabel(xl);
    m_margin->setXLabel(xl);
    m_chart->setSeries(fs, true);

    ChartWidget::Series margin;
    margin.name = "Margin";
    margin.type = ChartWidget::Type::Bars;
    margin.color = theme::green;
    margin.legend = false;
    margin.barWidth = sp->model.frameDuration();
    for (const auto& t : c.au) {
        if (!t.valid) continue;
        margin.points << QPointF(t.tr, (t.trn - t.taf) * 1000.0);
        margin.pointColors << (t.taf > t.trn + 1e-9 ? theme::red : theme::green);
    }
    m_margin->setXLabelOffset(sp->cpb.clockOffset);
    m_margin->setSeries({margin}, true);

    // GOPs: keep the selected picture (by AU serial) across updates
    rebuildGops();
    {
        const auto& aus = sp->model.aus;
        int idx = (m_selSerial >= 0 && !aus.empty()) ? int(m_selSerial - aus.front().index) : -1;
        if (idx < 0 || idx >= int(aus.size())) {
            m_selSerial = -1;
            m_gop = -1;
        } else {
            m_gop = gopOf(idx);
            showAu(idx);
        }
        updateGopViews(false);
        updateGopTable();
    }

    QStringList notes;
    for (const auto& n : c.notes) notes << QStringLiteral("\u2022 ") + QString::fromStdString(n);
    if (sp->model.timestampsRebuilt) notes << QStringLiteral("\u2022 Container provided no monotonic DTS - decode timestamps rebuilt from PTS order.");
    m_notes->setText(notes.join("\n"));
}

// ---- GOP selection

// Name of the picture that starts a GOP (NAL unit type of its first VCL NAL unit).
static QString irapName(Codec c, const AccessUnit& a) {
    if (!a.irap) return "no IRAP (stream start)";
    const int t = a.firstVclNalType;
    if (c == Codec::H265) {
        if (t >= 16 && t <= 18) return "BLA";
        if (t == 19 || t == 20) return "IDR";
        if (t == 21) return "CRA";
    } else if (c == Codec::H266) {
        if (t == 7 || t == 8) return "IDR";
        if (t == 9) return "CRA";
        if (t == 10) return "GDR";
    }
    return a.idr ? "IDR" : "I (recovery point)";
}

void CpbPage::rebuildGops() {
    m_gops.clear();
    if (!m_snap) return;
    const auto& aus = m_snap->model.aus;
    for (int i = 0; i < int(aus.size()); ++i) {
        if (i == 0 || aus[size_t(i)].irap) m_gops.push_back({i, i});
        else m_gops.back().last = i;
    }
}

int CpbPage::gopOf(int auIdx) const {
    // binary search: last GOP with first <= auIdx
    auto it = std::upper_bound(m_gops.begin(), m_gops.end(), auIdx, [](int v, const Gop& g) { return v < g.first; });
    return it == m_gops.begin() ? -1 : int(it - m_gops.begin()) - 1;
}

QString CpbPage::gopLabel(int g) const {
    const auto& aus = m_snap->model.aus;
    const Gop& gp = m_gops[g];
    const AccessUnit& a = aus[size_t(gp.first)];
    return QString("GOP %1  ·  #%2 – #%3  ·  %4 pictures%5")
        .arg(g + 1)
        .arg(a.index)
        .arg(aus[size_t(gp.last)].index)
        .arg(gp.last - gp.first + 1)
        .arg(a.irap ? "" : "  (no IRAP)");
}

void CpbPage::selectGop(int g, bool pickFirst) {
    if (!m_snap || g < 0 || g >= m_gops.size()) return;
    m_gop = g;
    if (pickFirst) {
        const int i = m_gops[g].first;
        m_selSerial = m_snap->model.aus[size_t(i)].index;
        showAu(i);
        emit auSelected(m_selSerial);
    }
    updateGopViews(m_zoomGop->isChecked());
    m_strip->setFocus();
}

void CpbPage::selectAuSerial(qint64 serial) {
    if (!m_snap || m_snap->model.aus.empty()) return;
    const int i = int(serial - m_snap->model.aus.front().index);
    if (i < 0 || i >= int(m_snap->model.aus.size())) return;
    m_selSerial = serial;
    showAu(i);
    const int g = gopOf(i);
    const bool changed = g != m_gop;
    m_gop = g;
    updateGopViews(changed && m_zoomGop->isChecked());
}

void CpbPage::selectAuIdx(int i) {
    if (!m_snap || i < 0 || i >= int(m_snap->model.aus.size())) return;
    emit auSelected(m_snap->model.aus[size_t(i)].index);
    m_selSerial = m_snap->model.aus[size_t(i)].index;
    showAu(i);
    const int g = gopOf(i);
    const bool changed = g != m_gop;
    m_gop = g;
    updateGopViews(changed && m_zoomGop->isChecked());
}

void CpbPage::updateGopViews(bool zoom) {
    if (!m_snap || m_gop < 0 || m_gop >= m_gops.size()) {
        m_strip->setPictures({});
        m_strip->setSelected(-1);
        m_chart->clearBand();
        m_margin->clearBand();
        m_chart->clearPlayhead();
        m_margin->clearPlayhead();
        for (const char* k : {"GOP", "Starts with", "Pictures", "Structure", "Duration", "Size", "GOP bit rate",
                              "I-picture share", "CPB max / min", "CPB events"})
            m_gopInfo->set(k, "-");
        return;
    }
    const auto& m = m_snap->model;
    const auto& cpb = m_snap->cpb;
    const Gop& gp = m_gops[m_gop];
    const double cpbSize = cpb.cpbSize > 0 ? cpb.cpbSize : 1;

    QVector<GopStrip::Pic> pics;
    pics.reserve(gp.last - gp.first + 1);
    int counts[3] = {0, 0, 0}, under = 0, over = 0;
    double bits = 0, iBits = 0, maxF = -1, minF = 1e300, t0 = 1e300, t1 = -1e300;
    QString pattern;
    for (int i = gp.first; i <= gp.last; ++i) {
        const AccessUnit& a = m.aus[size_t(i)];
        GopStrip::Pic pc;
        pc.serial = a.index;
        pc.type = a.picType;
        pc.irap = a.irap;
        pc.bits = double(a.sizeBytes) * 8;
        pc.pts = a.ptsSec;
        bits += pc.bits;
        if (a.picType == 'I') { ++counts[0]; iBits += pc.bits; }
        else if (a.picType == 'P') ++counts[1];
        else if (a.picType == 'B') ++counts[2];
        if (pattern.size() < 24) pattern += QChar(a.picType);
        if (size_t(i) < cpb.au.size() && cpb.au[size_t(i)].valid) {
            const AuTiming& t = cpb.au[size_t(i)];
            pc.fullFrac = t.fullBefore / cpbSize;
            pc.status = t.uncertain ? 3 : t.underflow ? 1 : t.overflow ? 2 : 0;
            if (!t.uncertain) {
                under += t.underflow;
                over += t.overflow;
            }
            maxF = std::max(maxF, t.fullBefore);
            minF = std::min(minF, t.fullAfter);
            t0 = std::min(t0, t.tr);
            t1 = std::max(t1, t.tr);
        } else {
            pc.status = 3;
        }
        pics << pc;
    }
    m_strip->setPictures(pics);
    m_strip->setSelected(m_selSerial);

    const int n = gp.last - gp.first + 1;
    const double fd = m.frameDuration() > 0 ? m.frameDuration() : 1.0 / 30;
    const double dur = n * fd;
    const AccessUnit& first = m.aus[size_t(gp.first)];
    m_gopInfo->set("GOP", QString("%1 of %2  ·  AU #%3 – #%4").arg(m_gop + 1).arg(m_gops.size()).arg(first.index).arg(m.aus[size_t(gp.last)].index));
    m_gopInfo->set("Starts with", irapName(m.codec, first) + (!first.irap ? "" : first.idr ? "  (closed GOP)" : "  (open GOP)"));
    m_gopInfo->set("Pictures", QString("%1   (I %2 · P %3 · B %4)").arg(n).arg(counts[0]).arg(counts[1]).arg(counts[2]));
    m_gopInfo->set("Structure", pattern + (n > pattern.size() ? QStringLiteral("…") : QString()));
    m_gopInfo->set("Duration", QString::number(dur, 'f', 3) + " s");
    m_gopInfo->set("Size", fmtBits(bits));
    m_gopInfo->set("GOP bit rate", fmtRate(bits / dur));
    m_gopInfo->set("I-picture share", bits > 0 ? pct(iBits / bits) : "-");
    m_gopInfo->set("CPB max / min", maxF >= 0 ? pct(maxF / cpbSize) + "  /  " + pct(minF / cpbSize) : "not simulated");
    m_gopInfo->set("CPB events", QString("%1 underflow  ·  %2 overflow").arg(under).arg(over), under || over ? theme::red : theme::green);

    // graph: shade the GOP, mark the selected picture
    if (t1 >= t0) {
        const QString lbl = QString("GOP %1").arg(m_gop + 1);
        m_chart->setBand(t0 - fd / 2, t1 + fd / 2, lbl);
        m_margin->setBand(t0 - fd / 2, t1 + fd / 2);
        if (zoom) {
            const double pad = std::max((t1 - t0) * 0.15, fd * 3);
            m_chart->setXView(t0 - pad, t1 + pad);
            m_margin->setXView(t0 - pad, t1 + pad);
        }
    } else {
        m_chart->clearBand();
        m_margin->clearBand();
    }
    const int sel = m.aus.empty() ? -1 : int(m_selSerial - m.aus.front().index);
    if (sel >= 0 && size_t(sel) < cpb.au.size() && cpb.au[size_t(sel)].valid) {
        m_chart->setPlayhead(cpb.au[size_t(sel)].tr);
        m_margin->setPlayhead(cpb.au[size_t(sel)].tr);
    } else {
        m_chart->clearPlayhead();
        m_margin->clearPlayhead();
    }

    // combo + table follow the selection
    if (m_gopCombo->currentIndex() != m_gop && m_gop < m_gopCombo->count()) {
        QSignalBlocker b(m_gopCombo);
        m_gopCombo->setCurrentIndex(m_gop);
    }
    if (m_gop < m_gopTable->rowCount() && m_gopTable->currentRow() != m_gop) {
        QSignalBlocker b(m_gopTable);
        m_gopTable->selectRow(m_gop);
        m_gopTable->scrollToItem(m_gopTable->item(m_gop, 0));
    }
}

void CpbPage::updateGopTable() {
    if (!m_snap) return;
    const auto& m = m_snap->model;
    const auto& cpb = m_snap->cpb;
    // rebuild only when the GOP layout or the simulation changed
    QString key = QString("%1/%2/%3/%4/%5")
                      .arg(m_gops.size())
                      .arg(m.aus.empty() ? -1 : m.aus.front().index)
                      .arg(m.aus.empty() ? -1 : m.aus.back().index)
                      .arg(cpb.cpbSize)
                      .arg(cpb.bitRate);
    if (key == m_gopKey) return;
    m_gopKey = key;
    const double fd = m.frameDuration() > 0 ? m.frameDuration() : 1.0 / 30;
    const double cpbSize = cpb.cpbSize > 0 ? cpb.cpbSize : 1;

    QSignalBlocker cb(m_gopCombo);
    m_gopCombo->clear();
    QSignalBlocker tb(m_gopTable);
    m_gopTable->setUpdatesEnabled(false);
    m_gopTable->setRowCount(m_gops.size());
    auto cell = [this](int r, int c, const QString& t, const QColor& col = QColor()) {
        QTableWidgetItem* it = m_gopTable->item(r, c);
        if (!it) {
            it = new QTableWidgetItem;
            m_gopTable->setItem(r, c, it);
        }
        it->setText(t);
        it->setForeground(col.isValid() ? col : theme::textPrimary);
    };
    for (int g = 0; g < m_gops.size(); ++g) {
        const Gop& gp = m_gops[g];
        m_gopCombo->addItem(gopLabel(g));
        const AccessUnit& first = m.aus[size_t(gp.first)];
        int counts[3] = {0, 0, 0}, under = 0, over = 0;
        double bits = 0, iBits = 0, maxF = -1, minF = 1e300;
        for (int i = gp.first; i <= gp.last; ++i) {
            const AccessUnit& a = m.aus[size_t(i)];
            const double b = double(a.sizeBytes) * 8;
            bits += b;
            if (a.picType == 'I') { ++counts[0]; iBits = std::max(iBits, b); }
            else if (a.picType == 'P') ++counts[1];
            else if (a.picType == 'B') ++counts[2];
            if (size_t(i) < cpb.au.size() && cpb.au[size_t(i)].valid) {
                const AuTiming& t = cpb.au[size_t(i)];
                if (!t.uncertain) {
                    under += t.underflow;
                    over += t.overflow;
                }
                maxF = std::max(maxF, t.fullBefore);
                minF = std::min(minF, t.fullAfter);
            }
        }
        const int n = gp.last - gp.first + 1;
        cell(g, 0, QString::number(g + 1));
        cell(g, 1, "#" + QString::number(first.index));
        cell(g, 2, irapName(m.codec, first), !first.irap ? theme::textMuted : theme::frameI);
        cell(g, 3, QString::number(n));
        cell(g, 4, QString("%1 / %2 / %3").arg(counts[0]).arg(counts[1]).arg(counts[2]));
        cell(g, 5, QString::number(n * fd, 'f', 3) + " s");
        cell(g, 6, fmtBits(bits));
        cell(g, 7, fmtRate(bits / (n * fd)));
        cell(g, 8, iBits > 0 ? fmtBits(iBits) : "-");
        cell(g, 9, maxF >= 0 ? pct(maxF / cpbSize) + " / " + pct(minF / cpbSize) : "-");
        const bool bad = under || over;
        QStringList ev;
        if (under) ev << QString("%1 underflow").arg(under);
        if (over) ev << QString("%1 overflow").arg(over);
        cell(g, 10, maxF < 0 ? "not simulated" : bad ? ev.join(", ") : "OK",
             maxF < 0 ? theme::textMuted : bad ? theme::red : theme::green);
    }
    m_gopTable->setUpdatesEnabled(true);
    if (m_gop >= 0 && m_gop < m_gops.size()) {
        m_gopCombo->setCurrentIndex(m_gop);
        m_gopTable->selectRow(m_gop);
    } else {
        m_gopCombo->setCurrentIndex(-1); // placeholder until a GOP is chosen
        m_gopTable->clearSelection();
    }
}

// ============================================================ Bitrate page

BitratePage::BitratePage(QWidget* parent) : Page(parent) {
    auto* v = plainPage(this); // one screen, no page scrolling
    v->setSpacing(10);
    auto* cards = new QHBoxLayout;
    cards->setSpacing(10);
    m_avg = new StatCard("Average bitrate");
    m_peak = new StatCard("Peak (1 s window)");
    m_min = new StatCard("Minimum (1 s window)");
    m_cv = new StatCard("Variation (CV)");
    m_mode = new StatCard("Rate control");
    m_filler = new StatCard("Filler data");
    for (StatCard* c : {m_avg, m_peak, m_min, m_cv, m_mode, m_filler}) {
        c->setCompact(true);
        cards->addWidget(c);
    }
    v->addLayout(cards);

    // graphs: one per tab | CBR / VBR analysis
    auto* row = new QHBoxLayout;
    row->setSpacing(10);
    auto* tabs = new QTabWidget;
    auto* t1 = new QWidget;
    auto* t1l = new QVBoxLayout(t1);
    t1l->setContentsMargins(8, 8, 8, 8);
    auto* t1h = new QHBoxLayout;
    auto* t1n = new QLabel("Coded size of every picture with its 1 s moving average");
    t1n->setObjectName("muted");
    m_xAxis = new QComboBox;
    m_xAxis->addItems({"x: access unit (decode order)", "x: decode time"});
    t1h->addWidget(t1n, 1);
    t1h->addWidget(m_xAxis);
    m_frames = new ChartWidget;
    m_frames->setYFormatter(shortNum);
    m_frames->setExtraLegend(frameLegend());
    t1l->addLayout(t1h);
    t1l->addWidget(m_frames, 1);
    tabs->addTab(t1, icons::icon("bitrate"), "Frame size");
    auto* t2 = new QWidget;
    auto* t2l = new QVBoxLayout(t2);
    t2l->setContentsMargins(8, 8, 8, 8);
    auto* t2n = new QLabel("Bit rate per second and sliding 1 s window, against the HRD bit rate");
    t2n->setObjectName("muted");
    m_rate = new ChartWidget;
    m_rate->setYFormatter([](double v) { return shortNum(v) + "bps"; });
    m_rate->setXFormatter(fmtTime);
    m_rate->setXLabel("decode time");
    t2l->addWidget(t2n);
    t2l->addWidget(m_rate, 1);
    tabs->addTab(t2, icons::icon("timing"), "Bitrate");
    row->addWidget(tabs, 1);

    auto* an = new Card("CBR / VBR analysis");
    m_analysis = new KeyValueList;
    m_analysis->setValuesLeftAligned(true);
    an->body()->addWidget(m_analysis);
    an->body()->addStretch();
    an->setMinimumWidth(330);
    an->setMaximumWidth(460);
    row->addWidget(an, 0);
    v->addLayout(row, 1);
    connect(m_xAxis, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) { rebuildFrames(); });
    connect(m_frames, &ChartWidget::pointClicked, this, [this](double x) {
        if (m_snap) if (qint64 a = auFromFrameX(*m_snap, x, m_xAxis->currentIndex() == 1); a >= 0) emit auSelected(a);
    });
}

void BitratePage::rebuildFrames() {
    if (!m_snap) return;
    bool byTime = m_xAxis->currentIndex() == 1;
    m_frames->setXFormatter(byTime ? std::function<QString(double)>(fmtTime)
                                   : std::function<QString(double)>([](double x) { return "#" + QString::number(qint64(std::llround(x))); }));
    m_frames->setXLabel(byTime ? "decode time" : "access unit");
    QVector<ChartWidget::Series> s{frameBars(*m_snap, byTime)};
    // moving average of frame size
    ChartWidget::Series avg;
    avg.name = "Moving average (1 s)";
    avg.type = ChartWidget::Type::Line;
    avg.color = theme::yellow;
    avg.lineWidth = 1.5;
    const auto& bars = s[0].points;
    const auto& st = m_snap->stats;
    double fd = m_snap->model.frameDuration();
    for (int i = 0; i < bars.size() && i < int(st.slidingBitrate.size()); ++i)
        if (st.slidingBitrate[size_t(i)] >= 0) avg.points << QPointF(bars[i].x(), st.slidingBitrate[size_t(i)] * fd);
    s << avg;
    m_frames->setSeries(s, m_snap->running);
}

void BitratePage::setSnapshot(const SnapshotPtr& sp) {
    if (!sp) return;
    m_snap = sp;
    const auto& st = sp->stats;
    const auto& m = sp->model;
    m_avg->setValue(fmtRate(st.avgBitrate));
    m_avg->setSub(QString::number(st.durationSec, 'f', 2) + " s, " + fmtBits(st.totalBits));
    m_peak->setValue(fmtRate(st.peakBitrate1s));
    m_peak->setSub("peak/avg " + QString::number(st.avgBitrate > 0 ? st.peakBitrate1s / st.avgBitrate : 0, 'f', 2));
    m_min->setValue(fmtRate(st.minBitrate1s));
    m_cv->setValue(QString::number(st.cv * 100, 'f', 1) + " %");
    m_cv->setSub("std dev " + fmtRate(st.stdDev1s));
    m_mode->setValue(QString::fromStdString(st.rcMode), st.rcMode.rfind("CBR", 0) == 0 ? theme::green : theme::blue);
    m_mode->setSub(sp->cpb.cbr ? "declared CBR" : "declared VBR");
    m_filler->setValue(QString::number(st.fillerRatio * 100, 'f', 2) + " %");
    m_filler->setSub(fmtBits(double(m.totalFillerBytes) * 8));
    rebuildFrames();

    QVector<ChartWidget::Series> rs;
    ChartWidget::Series perSec;
    perSec.name = "Per second";
    perSec.type = ChartWidget::Type::Bars;
    perSec.color = theme::blue;
    perSec.barWidth = 1.0;
    double t0 = m.aus.empty() ? 0 : m.aus.front().dtsSec;
    for (size_t i = 0; i < st.perSecond.size(); ++i) perSec.points << QPointF(t0 + i + 0.5, st.perSecond[i]);
    ChartWidget::Series slide;
    slide.name = "Sliding 1 s";
    slide.type = ChartWidget::Type::Line;
    slide.color = theme::green;
    for (size_t i = 0; i < m.aus.size() && i < st.slidingBitrate.size(); ++i)
        if (st.slidingBitrate[i] >= 0) slide.points << QPointF(m.aus[i].dtsSec, st.slidingBitrate[i]);
    if (!std::is_sorted(slide.points.begin(), slide.points.end(), [](const QPointF& a, const QPointF& b) { return a.x() < b.x(); }))
        std::sort(slide.points.begin(), slide.points.end(), [](const QPointF& a, const QPointF& b) { return a.x() < b.x(); });
    rs << perSec << slide;
    if (sp->cpb.valid) {
        ChartWidget::Series hrd;
        hrd.name = "HRD bit rate";
        hrd.type = ChartWidget::Type::HLine;
        hrd.color = theme::yellow;
        hrd.dashed = true;
        hrd.points << QPointF(0, sp->cpb.bitRate);
        rs << hrd;
    }
    ChartWidget::Series avg;
    avg.name = "Average";
    avg.type = ChartWidget::Type::HLine;
    avg.color = theme::purple;
    avg.dashed = true;
    avg.points << QPointF(0, st.avgBitrate);
    rs << avg;
    m_rate->setSeries(rs, sp->running);

    // analysis
    const SpsInfo* s = m.activeSps();
    m_analysis->set("Declared rate control", sp->cpb.cbr ? "CBR (cbr_flag = 1)" : (s && s->hrd.present ? "VBR (cbr_flag = 0)" : "not signalled (no HRD)"));
    m_analysis->set("Measured behaviour", QString::fromStdString(st.rcMode + "  -  " + st.rcExplanation));
    m_analysis->set("Average / HRD rate", fmtRate(st.avgBitrate) + "  /  " + fmtRate(sp->cpb.bitRate));
    m_analysis->set("Average I / P / B frame",
                    fmtBits(st.avgFrameBits[0]) + "  /  " + fmtBits(st.avgFrameBits[1]) + "  /  " + fmtBits(st.avgFrameBits[2]));
    m_analysis->set("Frame count I / P / B", QString("%1 / %2 / %3").arg(st.frameCount[0]).arg(st.frameCount[1]).arg(st.frameCount[2]));
    m_analysis->set("I / P size ratio", st.avgFrameBits[1] > 0 ? QString::number(st.avgFrameBits[0] / st.avgFrameBits[1], 'f', 2) : "-");
    m_analysis->set("Largest access unit", fmtBits(st.maxFrameBits) + " (#" + QString::number(st.maxFrameIdx) + ")  =  " +
                                               pct(sp->cpb.cpbSize > 0 ? st.maxFrameBits / sp->cpb.cpbSize : 0) + " of CPB");
    uint64_t ps = 0, sei = 0;
    for (const auto& a : m.aus) {
        ps += a.paramSetBytes;
        sei += a.seiBytes;
    }
    m_analysis->set("Overhead (param sets / SEI / filler)",
                    fmtBits(double(ps) * 8) + "  /  " + fmtBits(double(sei) * 8) + "  /  " + fmtBits(double(m.totalFillerBytes) * 8));
}

// ============================================================ AU timing table

namespace {
enum Col { cIdx, cType, cNal, cSize, cDts, cPts, cBp, cCrd, cDod, cTai, cTaf, cTrn, cTr, cMargin, cBefore, cAfter, cFill,
           cDecode, cYmin, cYmax, cStatus, cCount };
const char* kHeaders[] = {"#", "Type", "NAL", "Size (bytes)", "DTS (s)", "PTS (s)", "BP", "cpb_removal_delay",
                          "dpb_output_delay", "t_ai (s)", "t_af (s)", "t_r,n (s)", "t_r (s)", "Margin (ms)",
                          "CPB before (bits)", "CPB after (bits)", "Fill %", "Decode", "Y min", "Y max", "Status"};
} // namespace

int AuTableModel::columnCount(const QModelIndex&) const { return cCount; }

void AuTableModel::setSnapshot(const SnapshotPtr& s, int filter) {
    beginResetModel();
    m_snap = s;
    m_rows.clear();
    if (s) {
        const auto& aus = s->model.aus;
        m_rows.reserve(aus.size());
        for (size_t i = 0; i < aus.size(); ++i) {
            const auto& a = aus[i];
            const auto& t = s->cpb.au[i];
            bool keep = true;
            switch (filter) {
            case 1: keep = t.underflow || t.overflow; break;
            case 2: keep = a.irap; break;
            case 3: keep = a.hasBP; break;
            case 4: keep = a.picType == 'I'; break;
            case 5: keep = a.picType == 'P'; break;
            case 6: keep = a.picType == 'B'; break;
            default: break;
            }
            if (keep) m_rows.push_back(int(i));
        }
    }
    endResetModel();
}

int AuTableModel::rowOf(int serial) const {
    if (!m_snap || m_snap->model.aus.empty()) return -1;
    int au = serial - m_snap->model.aus.front().index; // serial -> position in the (live) window
    auto it = std::lower_bound(m_rows.begin(), m_rows.end(), au);
    return it == m_rows.end() ? -1 : int(it - m_rows.begin());
}

QVariant AuTableModel::headerData(int section, Qt::Orientation o, int role) const {
    if (o == Qt::Horizontal && role == Qt::DisplayRole && section >= 0 && section < cCount) return kHeaders[section];
    return {};
}

QVariant AuTableModel::data(const QModelIndex& idx, int role) const {
    if (!m_snap || !idx.isValid()) return {};
    int i = m_rows[size_t(idx.row())];
    const auto& a = m_snap->model.aus[size_t(i)];
    const auto& t = m_snap->cpb.au[size_t(i)];
    if (role == Qt::TextAlignmentRole) return idx.column() <= cNal ? int(Qt::AlignLeft | Qt::AlignVCenter) : int(Qt::AlignRight | Qt::AlignVCenter);
    if (role == Qt::ForegroundRole) {
        if (idx.column() == cType) return theme::frameColor(a.picType);
        if (idx.column() == cDecode) return a.decodeStatus == 2 ? theme::red : a.decodeStatus == 1 ? theme::green : theme::textMuted;
        if (idx.column() == cStatus || idx.column() == cMargin) {
            if (!t.valid) return theme::textMuted;
            if (t.uncertain) return theme::yellow;
            return (t.underflow || t.overflow) ? theme::red : theme::green;
        }
        if (!t.valid && idx.column() >= cTai) return theme::textMuted;
        return {};
    }
    if (role == Qt::BackgroundRole && !t.uncertain && (t.underflow || t.overflow)) return QColor(0x3a, 0x1f, 0x22);
    if (role != Qt::DisplayRole) return {};
    static thread_local std::unique_ptr<CodecParser> parser;
    static thread_local Codec parserCodec = Codec::Unknown;
    if (parserCodec != m_snap->model.codec) {
        parser = CodecParser::create(m_snap->model.codec);
        parserCodec = m_snap->model.codec;
    }
    switch (idx.column()) {
    case cIdx: return a.index;
    case cType: return QString(QChar(a.picType)) + (a.idr ? " IDR" : a.irap ? " IRAP" : "");
    case cNal: return parser && a.firstVclNalType >= 0 ? QString::fromStdString(parser->nalTypeName(a.firstVclNalType)) : QString("-");
    case cSize: return QVariant::fromValue<qulonglong>(a.sizeBytes);
    case cDts: return QString::number(a.dtsSec, 'f', 4) + (a.dtsInterpolated ? "*" : "");
    case cPts: return QString::number(a.ptsSec, 'f', 4);
    case cBp: return a.hasBP ? "BP" : "";
    case cCrd: return a.hasPT ? QVariant(a.pt.cpbRemovalDelay) : QVariant("-");
    case cDod: return a.hasPT ? QVariant(a.pt.dpbOutputDelay) : QVariant("-");
    case cDecode:
        return a.decodeStatus == 1 ? QString("OK %1 ms").arg(a.decodeMs, 0, 'f', 2)
               : a.decodeStatus == 2 ? QString("ERROR")
               : a.decodeStatus == 3 ? QString("no IRAP yet") : QString("-");
    case cYmin: return a.decodeStatus == 1 ? QVariant(a.yMin) : QVariant("-");
    case cYmax: return a.decodeStatus == 1 ? QVariant(a.yMax) : QVariant("-");
    default: break;
    }
    if (!t.valid) return idx.column() == cStatus ? QVariant("not simulated") : QVariant("-");
    switch (idx.column()) {
    case cTai: return QString::number(t.tai, 'f', 6);
    case cTaf: return QString::number(t.taf, 'f', 6);
    case cTrn: return QString::number(t.trn, 'f', 6);
    case cTr: return QString::number(t.tr, 'f', 6);
    case cMargin: return QString::number((t.trn - t.taf) * 1000, 'f', 2);
    case cBefore: return QString::number(t.fullBefore, 'f', 0);
    case cAfter: return QString::number(t.fullAfter, 'f', 0);
    case cFill: return QString::number(100.0 * t.fullBefore / m_snap->cpb.cpbSize, 'f', 1);
    case cStatus:
        if (t.uncertain) return a.damaged ? "not evaluated (damaged by packet loss)" : "not evaluated (after data loss)";
        return t.overflow ? "OVERFLOW" : t.underflow ? "UNDERFLOW" : "OK";
    }
    return {};
}

TimingPage::TimingPage(QWidget* parent) : Page(parent) {
    auto* v = plainPage(this);
    auto* bar = new QHBoxLayout;
    m_filter = new QComboBox;
    m_filter->addItems({"All access units", "Problems (underflow / overflow)", "IRAP pictures", "With buffering period SEI",
                        "I pictures", "P pictures", "B pictures"});
    m_goto = new QSpinBox;
    m_goto->setRange(0, 0);
    m_goto->setPrefix("Go to AU #");
    m_count = new QLabel;
    m_count->setObjectName("muted");
    auto* exp = new QPushButton(icons::icon("export"), " Export CSV");
    bar->addWidget(m_filter);
    bar->addWidget(m_goto);
    bar->addWidget(m_count);
    bar->addStretch();
    bar->addWidget(exp);
    v->addLayout(bar);
    m_model = new AuTableModel(this);
    m_view = new QTableView;
    m_view->setModel(m_model);
    m_view->setAlternatingRowColors(true);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->verticalHeader()->setVisible(false);
    m_view->verticalHeader()->setDefaultSectionSize(24);
    m_view->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_view->horizontalHeader()->setDefaultSectionSize(98);
    m_view->horizontalHeader()->setStretchLastSection(true);
    m_view->setColumnWidth(0, 60);
    m_view->setColumnWidth(1, 70);
    m_view->setColumnWidth(2, 110);
    v->addWidget(m_view, 1);
    auto* hint = new QLabel("t_ai / t_af: initial / final arrival of the AU in the CPB.  t_r,n: nominal removal time (from "
                            "buffering period + picture timing SEI or DTS).  t_r: actual removal (delayed on underflow).  "
                            "* = interpolated timestamp.");
    hint->setObjectName("hint");
    hint->setWordWrap(true);
    v->addWidget(hint);

    connect(m_filter, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int f) {
        m_model->setSnapshot(m_snap, f);
        m_count->setText(QString::number(m_model->rowCount()) + " rows");
    });
    connect(m_goto, qOverload<int>(&QSpinBox::valueChanged), this, [this](int au) {
        int r = m_model->rowOf(au);
        if (r >= 0) {
            m_view->selectRow(r);
            m_view->scrollTo(m_model->index(r, 0), QAbstractItemView::PositionAtCenter);
        }
    });
    connect(exp, &QPushButton::clicked, this, &TimingPage::exportCsv);
    connect(m_view, &QTableView::clicked, this, [this](const QModelIndex& i) {
        const int pos = m_model->auAt(i.row());
        if (m_snap && pos >= 0 && pos < int(m_snap->model.aus.size())) emit auSelected(m_snap->model.aus[size_t(pos)].index);
    });
}

void TimingPage::setSnapshot(const SnapshotPtr& s) {
    m_snap = s;
    // keep the scroll position; stick to the newest rows when the view is at the bottom
    QScrollBar* sb = m_view->verticalScrollBar();
    const bool atEnd = sb->value() >= sb->maximum() - 1;
    const int pos = sb->value();
    m_model->setSnapshot(s, m_filter->currentIndex());
    if (s && s->running && atEnd) m_view->scrollToBottom();
    else sb->setValue(pos);
    if (s && !s->model.aus.empty()) {
        QSignalBlocker b(m_goto);
        m_goto->setRange(s->model.aus.front().index, s->model.aus.back().index);
    }
    m_count->setText(QString::number(m_model->rowCount()) + " rows");
}

void TimingPage::exportCsv() {
    if (!m_snap) return;
    QString f = QFileDialog::getSaveFileName(this, "Export AU timing", "cpb_timing.csv", "CSV (*.csv)");
    if (f.isEmpty()) return;
    QFile file(f);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return;
    QTextStream out(&file);
    QStringList h;
    for (int c = 0; c < cCount; ++c) h << kHeaders[c];
    out << h.join(',') << "\n";
    const int rows = m_model->rowCount();
    // large inputs (hundreds of thousands of AUs): progress with cancel instead of a frozen window
    QProgressDialog prog(QString("Exporting %1 rows…").arg(rows), "Cancel", 0, rows, this);
    prog.setWindowTitle("Export AU timing");
    prog.setWindowModality(Qt::WindowModal);
    prog.setMinimumDuration(400);
    for (int r = 0; r < rows; ++r) {
        if ((r & 2047) == 0) {
            prog.setValue(r);
            if (prog.wasCanceled()) break;
        }
        QStringList row;
        for (int c = 0; c < cCount; ++c) row << m_model->data(m_model->index(r, c), Qt::DisplayRole).toString();
        out << row.join(',') << "\n";
    }
    prog.setValue(rows);
}

// ============================================================ HRD page

static void fillTree(QTreeWidgetItem* parent, const SyntaxNode& n) {
    for (const auto& c : n.children) {
        auto* it = new QTreeWidgetItem(parent, {QString::fromStdString(c.name), QString::fromStdString(c.value)});
        if (c.name.rfind("=>", 0) == 0) {
            it->setForeground(0, theme::green);
            it->setForeground(1, theme::green);
        } else if (c.name.find("hrd") != std::string::npos || c.name.find("timing") != std::string::npos ||
                   c.name.find("cpb") != std::string::npos || c.name.find("bit_rate") != std::string::npos) {
            it->setForeground(0, theme::yellow);
        }
        if (c.name == "parse error") it->setForeground(1, theme::red);
        fillTree(it, c);
    }
}

static void showTree(QTreeWidget* tree, const SyntaxNode& root) {
    tree->clear();
    auto* top = new QTreeWidgetItem(tree, {QString::fromStdString(root.name), QString::fromStdString(root.value)});
    fillTree(top, root);
    tree->expandAll();
    tree->resizeColumnToContents(0);
}

HrdPage::HrdPage(QWidget* parent) : Page(parent) {
    auto* v = plainPage(this);
    auto* top = new QHBoxLayout;
    top->setSpacing(10);
    auto* sum = new Card("HRD summary (active SPS)");
    m_summary = new KeyValueList;
    sum->body()->addWidget(m_summary);
    sum->body()->addStretch();
    sum->setMinimumWidth(380);
    auto* sch = new Card("CPB delivery schedules (highest sub-layer)");
    m_sched = new QTableWidget(0, 8);
    m_sched->setHorizontalHeaderLabels({"HRD", "SchedSelIdx", "bit_rate_value_minus1", "BitRate", "cpb_size_value_minus1",
                                        "CpbSize", "cbr_flag", "CpbSize / BitRate"});
    m_sched->verticalHeader()->setVisible(false);
    m_sched->horizontalHeader()->setStretchLastSection(true);
    m_sched->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_sched->setEditTriggers(QAbstractItemView::NoEditTriggers);
    sch->body()->addWidget(m_sched);
    top->addWidget(sum, 2);
    top->addWidget(sch, 3);
    v->addLayout(top, 2);

    auto* split = new QSplitter;
    auto* lc = new Card("Parameter sets");
    m_list = new QListWidget;
    lc->body()->addWidget(m_list);
    auto* tc = new Card("Syntax (SPS / VUI / HRD)");
    m_tree = new QTreeWidget;
    m_tree->setHeaderLabels({"Syntax element", "Value"});
    m_tree->setAlternatingRowColors(true);
    tc->body()->addWidget(m_tree);
    split->addWidget(lc);
    split->addWidget(tc);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 3);
    v->addWidget(split, 3);
    connect(m_list, &QListWidget::currentRowChanged, this, &HrdPage::showParamSet);
}

void HrdPage::showParamSet(int row) {
    if (!m_snap || row < 0 || row >= int(m_snap->model.paramSets.size())) return;
    showTree(m_tree, m_snap->model.paramSets[size_t(row)].tree);
}

void HrdPage::setSnapshot(const SnapshotPtr& sp) {
    if (!sp) return;
    m_snap = sp;
    const auto& m = sp->model;
    const SpsInfo* s = m.activeSps();
    if (s) {
        const HrdParams& h = s->hrd;
        m_summary->set("Codec / SPS id", QString(codecName(m.codec)) + "  /  " + QString::number(s->id));
        m_summary->set("Profile / Level", profileLevel(m, *s));
        if (s->timingInfoPresent) {
            double tc = double(s->numUnitsInTick) / s->timeScale;
            m_summary->set("num_units_in_tick / time_scale", QString("%1 / %2").arg(s->numUnitsInTick).arg(s->timeScale));
            m_summary->set("Clock tick t_c", QString::number(tc * 1000, 'f', 4) + " ms");
        } else {
            m_summary->set("num_units_in_tick / time_scale", "not present", theme::yellow);
            m_summary->set("Clock tick t_c", "-");
        }
        m_summary->set("NAL / VCL HRD present", QString("%1 / %2").arg(h.nalPresent ? "yes" : "no", h.vclPresent ? "yes" : "no"),
                       h.present ? theme::green : theme::yellow);
        if (h.present) {
            m_summary->set("bit_rate_scale / cpb_size_scale", QString("%1 / %2").arg(h.bitRateScale).arg(h.cpbSizeScale));
            if (m.codec != Codec::H266)
                m_summary->set("Delay lengths (init / removal / dpb)",
                               QString("%1 / %2 / %3 bits").arg(h.initialCpbRemovalDelayLength).arg(h.cpbRemovalDelayLength).arg(h.dpbOutputDelayLength));
            else
                m_summary->set("Delay lengths (init / removal / dpb)", "signalled in buffering period SEI");
            m_summary->set("low_delay_hrd_flag", h.lowDelay ? "1" : "0");
            m_summary->set("Sub-picture / DU HRD", h.subPicParamsPresent ? "yes" : "no");
            if (m.codec != Codec::H264)
                m_summary->set("fixed_pic_rate / elemental_duration", QString("%1 / %2").arg(h.fixedPicRate ? "1" : "0").arg(h.elementalDurationInTcMinus1 + 1));
        }
        m_summary->set("Buffering period / picture timing SEI", QString("%1 / %2").arg(m.bpCount).arg(m.ptCount));
        m_sched->setRowCount(0);
        for (int k = 0; k < 2; ++k) {
            const auto& vec = k == 0 ? h.nal : h.vcl;
            for (size_t i = 0; i < vec.size(); ++i) {
                int r = m_sched->rowCount();
                m_sched->insertRow(r);
                const auto& sp2 = vec[i];
                QStringList cells{k == 0 ? "NAL" : "VCL", QString::number(i), QString::number(sp2.bitRateValueMinus1),
                                  fmtRate(double(sp2.bitRate)), QString::number(sp2.cpbSizeValueMinus1), fmtBits(double(sp2.cpbSize)),
                                  sp2.cbr ? "1 (CBR)" : "0 (VBR)",
                                  QString::number(double(sp2.cpbSize) / double(sp2.bitRate), 'f', 3) + " s"};
                for (int c = 0; c < cells.size(); ++c) m_sched->setItem(r, c, new QTableWidgetItem(cells[c]));
            }
        }
    }
    if (m_shownSets != m.paramSets.size()) {
        m_shownSets = m.paramSets.size();
        int keep = m_list->currentRow();
        m_list->clear();
        for (const auto& ps : m.paramSets)
            m_list->addItem(QString("%1 id %2   (AU #%3, %4 bytes)").arg(QString::fromStdString(ps.kind)).arg(ps.id).arg(ps.auIndex).arg(ps.sizeBytes));
        int sel = keep;
        if (sel < 0)
            for (size_t i = 0; i < m.paramSets.size(); ++i)
                if (m.paramSets[i].kind == "SPS") {
                    sel = int(i);
                    break;
                }
        if (sel >= 0 && sel < m_list->count()) m_list->setCurrentRow(sel);
    }
}

// ============================================================ SEI page

void SeiTableModel::setSnapshot(const SnapshotPtr& s, int filter) {
    beginResetModel();
    m_snap = s;
    m_rows.clear();
    if (s) {
        const auto& v = s->model.seis;
        for (size_t i = 0; i < v.size(); ++i) {
            int t = v[i].payloadType;
            bool keep = filter == 0 || (filter == 1 && t == 0) || (filter == 2 && t == 1) || (filter == 3 && t != 0 && t != 1);
            if (keep) m_rows.push_back(int(i));
        }
    }
    endResetModel();
}

QVariant SeiTableModel::headerData(int section, Qt::Orientation o, int role) const {
    static const char* h[] = {"AU", "NAL", "payloadType", "Message", "Size (bytes)", "Decoded"};
    if (o == Qt::Horizontal && role == Qt::DisplayRole && section >= 0 && section < 6) return h[section];
    return {};
}

QVariant SeiTableModel::data(const QModelIndex& idx, int role) const {
    if (!m_snap || !idx.isValid()) return {};
    const auto& r = m_snap->model.seis[size_t(m_rows[size_t(idx.row())])];
    if (role == Qt::ForegroundRole && idx.column() == 3) {
        if (r.payloadType == 0) return theme::yellow;
        if (r.payloadType == 1) return theme::blue;
        return {};
    }
    if (role != Qt::DisplayRole) return {};
    switch (idx.column()) {
    case 0: return r.auIndex;
    case 1: {
        bool suffix = (m_snap->model.codec == Codec::H265 && r.nalType == 40) || (m_snap->model.codec == Codec::H266 && r.nalType == 24);
        return suffix ? "suffix SEI" : "prefix SEI";
    }
    case 2: return r.payloadType;
    case 3: return QString::fromStdString(r.name);
    case 4: return r.payloadSize;
    case 5: return QString::fromStdString(r.summary);
    }
    return {};
}

SeiPage::SeiPage(QWidget* parent) : Page(parent) {
    auto* v = plainPage(this);
    auto* cards = new QHBoxLayout;
    cards->setSpacing(10);
    m_total = new StatCard("SEI messages");
    m_bp = new StatCard("Buffering period");
    m_pt = new StatCard("Picture timing");
    m_other = new StatCard("Other");
    for (StatCard* c : {m_total, m_bp, m_pt, m_other}) cards->addWidget(c);
    v->addLayout(cards);
    auto* bar = new QHBoxLayout;
    m_filter = new QComboBox;
    m_filter->addItems({"All SEI messages", "Buffering period (payloadType 0)", "Picture timing (payloadType 1)", "Other"});
    bar->addWidget(m_filter);
    bar->addStretch();
    v->addLayout(bar);
    auto* split = new QSplitter;
    m_model = new SeiTableModel(this);
    m_view = new QTableView;
    m_view->setModel(m_model);
    m_view->setAlternatingRowColors(true);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);
    m_view->verticalHeader()->setVisible(false);
    m_view->verticalHeader()->setDefaultSectionSize(24);
    m_view->horizontalHeader()->setStretchLastSection(true);
    m_view->setColumnWidth(0, 70);
    m_view->setColumnWidth(1, 90);
    m_view->setColumnWidth(2, 90);
    m_view->setColumnWidth(3, 190);
    m_tree = new QTreeWidget;
    m_tree->setHeaderLabels({"Syntax element", "Value"});
    m_tree->setAlternatingRowColors(true);
    split->addWidget(m_view);
    split->addWidget(m_tree);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    split->setSizes({820, 520});
    v->addWidget(split, 1);
    connect(m_filter, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int f) { m_model->setSnapshot(m_snap, f); });
    connect(m_view, &QTableView::clicked, this, [this](const QModelIndex& i) { showSei(i.row()); });
    connect(m_view, &QTableView::activated, this, [this](const QModelIndex& i) { showSei(i.row()); });
}

void SeiPage::showSei(int row) {
    int i = m_model->seiAt(row);
    if (!m_snap || i < 0) return;
    const auto& r = m_snap->model.seis[size_t(i)];
    if (r.tree) {
        showTree(m_tree, *r.tree);
    } else {
        m_tree->clear();
        new QTreeWidgetItem(m_tree, {QString::fromStdString(r.name),
                                     r.payloadType <= 1 ? "(syntax tree kept for the first 20000 SEI messages only)"
                                                        : "payload not decoded"});
    }
}

void SeiPage::setSnapshot(const SnapshotPtr& sp) {
    if (!sp) return;
    m_snap = sp;
    const auto& m = sp->model;
    // counts over the messages held (live: rolling window); bpCount / ptCount are totals since the start
    int bp = 0, pt = 0;
    for (const auto& r : m.seis) {
        if (r.payloadType == 0) ++bp;
        else if (r.payloadType == 1) ++pt;
    }
    const int total = int(m.seis.size());
    m_total->setValue(QString::number(total));
    m_bp->setValue(QString::number(bp), bp ? theme::green : theme::textSecondary);
    m_pt->setValue(QString::number(pt), pt ? theme::green : theme::textSecondary);
    m_other->setValue(QString::number(total - bp - pt));
    const QString scope = m.live ? "in window" : "";
    m_total->setSub(scope);
    m_bp->setSub(m.live ? QString("in window · %1 since start").arg(m.bpCount) : scope);
    m_pt->setSub(m.live ? QString("in window · %1 since start").arg(m.ptCount) : scope);
    m_other->setSub(scope);
    QScrollBar* sb = m_view->verticalScrollBar();
    const bool atEnd = sb->value() >= sb->maximum() - 1;
    const int pos = sb->value();
    m_model->setSnapshot(sp, m_filter->currentIndex());
    if (sp->running && atEnd) m_view->scrollToBottom();
    else sb->setValue(pos);
}

// ============================================================ Decoder page

static QString chromaName(int c) {
    switch (c) {
    case 0: return "4:0:0";
    case 1: return "4:2:0";
    case 2: return "4:2:2";
    case 3: return "4:4:4";
    default: return "?";
    }
}

static QImage previewImage(const PicturePreview& p) {
    if (p.rgb.empty() || p.width <= 0) return {};
    QImage img(p.rgb.data(), p.width, p.height, p.width * 3, QImage::Format_RGB888);
    return img.copy(); // detach from the snapshot buffer
}

DecoderPage::DecoderPage(QWidget* parent) : Page(parent) {
    auto* v = plainPage(this); // one screen, no page scrolling
    v->setSpacing(10);
    auto* cards = new QHBoxLayout;
    cards->setSpacing(10);
    m_name = new StatCard("Decoder (libavcodec)");
    m_fmt = new StatCard("Output format");
    m_frames = new StatCard("Pictures decoded");
    m_errors = new StatCard("Decode errors");
    m_speed = new StatCard("Decode speed");
    m_range = new StatCard("Luma range (code values)");
    for (StatCard* c : {m_name, m_fmt, m_frames, m_errors, m_speed, m_range}) {
        c->setCompact(true);
        cards->addWidget(c);
    }
    v->addLayout(cards);

    // picture | graphs (one per tab)
    auto* row = new QHBoxLayout;
    row->setSpacing(10);
    auto* pc = new Card("Decoded picture (latest or selected, converted to 8-bit RGB for display)");
    m_image = new QLabel;
    m_image->setAlignment(Qt::AlignCenter);
    m_image->setMinimumSize(320, 180);
    m_image->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_image->setStyleSheet("background:#0f1115; border:1px solid #2c3037;");
    m_imageInfo = new QLabel;
    m_imageInfo->setObjectName("muted");
    m_imageInfo->setWordWrap(true);
    pc->body()->addWidget(m_image, 1);
    pc->body()->addWidget(m_imageInfo);
    row->addWidget(pc, 1);

    auto* tabs = new QTabWidget;
    auto tabOf = [](QWidget* w, const QString& note) {
        auto* t = new QWidget;
        auto* l = new QVBoxLayout(t);
        l->setContentsMargins(8, 8, 8, 8);
        auto* n = new QLabel(note);
        n->setObjectName("muted");
        l->addWidget(n);
        l->addWidget(w, 1);
        return t;
    };
    m_hist = new ChartWidget;
    m_hist->setYFormatter(shortNum);
    m_hist->setXFormatter([](double x) { return QString::number(qint64(std::llround(x))); });
    m_hist->setXLabel("luma code value (native bit depth)");
    m_hist->setExtraLegend({{"legal range limits", theme::yellow}});
    tabs->addTab(tabOf(m_hist, "Luma histogram of the latest picture"), "Histogram");
    m_luma = new ChartWidget;
    m_luma->setYFormatter([](double y) { return QString::number(qint64(std::llround(y))); });
    m_luma->setXFormatter([](double x) { return "#" + QString::number(qint64(std::llround(x))); });
    m_luma->setYMinZero(false);
    m_luma->setXLabel("access unit (decode order)");
    tabs->addTab(tabOf(m_luma, "Luma sample range per picture (native code values)"), "Luma range");
    m_time = new ChartWidget;
    m_time->setYFormatter([](double y) { return QString::number(y, 'f', y < 10 ? 1 : 0) + " ms"; });
    m_time->setXFormatter([](double x) { return "#" + QString::number(qint64(std::llround(x))); });
    m_time->setXLabel("access unit (decode order)");
    m_time->setExtraLegend(frameLegend());
    tabs->addTab(tabOf(m_time, "Decode time per access unit"), "Decode time");
    row->addWidget(tabs, 1);
    v->addLayout(row, 1);

    auto* tc = new Card("Decoded pictures (display order) - click a picture to view it");
    m_filmInfo = new QLabel;
    m_filmInfo->setObjectName("muted");
    tc->headerRight()->layout()->addWidget(m_filmInfo);
    m_film = new FilmStrip;
    m_film->setToolTip("Every decoded picture in display order.  Click: show it (exact picture in the Picture viewer).\n"
                       "Keys: Left / Right picture, PgUp / PgDn page, Home / End.");
    tc->body()->addWidget(m_film);
    v->addWidget(tc);
    connect(m_film, &FilmStrip::pictureClicked, this, [this](qint64 serial) {
        showThumb(serial);
        emit auSelected(serial); // exact, full-resolution picture in the Picture viewer
    });
}

void DecoderPage::showThumb(qint64 serial) {
    const PicturePreview* k = m_film->picture(serial);
    if (!k) return;
    const auto px = m_film->thumbnail(serial);
    QImage img = px ? previewImage(*px) : QImage();
    if (!img.isNull())
        m_image->setPixmap(QPixmap::fromImage(img).scaled(m_image->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    else
        m_image->setText("thumbnail not kept (memory budget) - see the Picture viewer");
    m_imageInfo->setText(QString("AU #%1  ·  %2  ·  PTS %3 s  ·  %4x%5 %6  ·  luma %7..%8 avg %9%10  ·  thumbnail, exact picture in the Picture viewer")
                             .arg(k->serial).arg(QChar(k->picType)).arg(k->ptsSec, 0, 'f', 3)
                             .arg(k->codedWidth).arg(k->codedHeight).arg(QString::fromStdString(k->pixFmt))
                             .arg(k->yMin).arg(k->yMax).arg(k->yAvg, 0, 'f', 1)
                             .arg(k->corrupt ? "  ·  DECODE ERROR" : ""));
}

void DecoderPage::selectAuSerial(qint64 serial) {
    // selection made elsewhere (Picture viewer step, other pages)
    m_film->selectSerial(serial, true);
    showThumb(serial);
}

void DecoderPage::setSnapshot(const SnapshotPtr& sp) {
    if (!sp) return;
    m_snap = sp;
    const auto& m = sp->model;
    const DecoderInfo& d = m.decoder;
    if (!d.enabled) {
        m_name->setValue("off");
        m_name->setSub("enable \"Decode pictures\" on the Source page");
        return;
    }
    if (!d.available) {
        m_name->setValue("unavailable", theme::yellow);
        m_name->setSub(QString::fromStdString(d.error));
        return;
    }
    QString nm = QString::fromStdString(d.name);
    m_name->setValue(nm.section(' ', 0, 0));
    m_name->setSub(QString("%1 thread(s)").arg(d.threads));
    const SpsInfo* sps = m.activeSps();
    bool depthOk = !sps || d.bitDepth == 0 || sps->bitDepthLuma == d.bitDepth;
    m_fmt->setValue(d.bitDepth ? QString("%1-bit %2").arg(d.bitDepth).arg(chromaName(d.chromaFormat)) : QString("-"),
                    depthOk ? (d.bitDepth > 8 ? theme::green : QColor()) : theme::red);
    m_fmt->setSub(QString("%1 · %2 range · SPS %3-bit").arg(QString::fromStdString(d.pixFmt), d.fullRange ? "full" : "limited")
                      .arg(sps ? sps->bitDepthLuma : 0));
    m_frames->setValue(QString::number(d.framesOut));
    m_frames->setSub(d.skipped ? QString("%1 skipped before first IRAP").arg(d.skipped) : QString("%1x%2").arg(d.width).arg(d.height));
    m_errors->setValue(QString::number(d.decodeErrors), d.decodeErrors ? theme::red : theme::green);
    double avg = d.framesOut ? d.totalMs / double(d.framesOut) : 0;
    double rt = avg > 0 ? m.frameDuration() * 1000.0 / avg : 0;
    m_speed->setValue(QString::number(rt, 'f', 1) + "x", rt > 0 && rt < 1.0 ? theme::red : QColor());
    m_speed->setSub(QString("real time \u00B7 avg %1 ms \u00B7 max %2 ms").arg(avg, 0, 'f', 2).arg(d.maxMs, 0, 'f', 1));

    const int depth = d.bitDepth > 0 ? d.bitDepth : 8;
    const int lo = 16 << (depth - 8), hi = 235 << (depth - 8);
    if (d.latest) {
        const PicturePreview& p = *d.latest;
        double outPct = (p.belowLegal + p.aboveLegal) * 100;
        m_range->setValue(QString("%1 .. %2").arg(p.yMin).arg(p.yMax),
                          !p.fullRange && (p.yMin < lo || p.yMax > hi) ? theme::yellow : QColor());
        m_range->setSub(p.fullRange ? QString("full range · avg %1").arg(p.yAvg, 0, 'f', 1)
                                    : QString("legal %1..%2 · outside %3%").arg(lo).arg(hi).arg(outPct, 0, 'g', 3));
        if (p.serial != m_shownPreview) {
            m_shownPreview = p.serial;
            QImage img = previewImage(p);
            const bool pinned = m_film->selectedSerial() >= 0; // the user picked a picture in the strip
            if (!img.isNull() && !pinned)
                m_image->setPixmap(QPixmap::fromImage(img).scaled(m_image->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
            if (!pinned) m_imageInfo->setText(QString("AU #%1  ·  type %2  ·  PTS %3 s  ·  %4x%5  ·  %6 (%7-bit, %8 range)  ·  "
                                         "luma min %9 / max %10 / avg %11")
                                     .arg(p.serial).arg(QChar(p.picType)).arg(p.ptsSec, 0, 'f', 3).arg(p.codedWidth).arg(p.codedHeight)
                                     .arg(QString::fromStdString(p.pixFmt)).arg(p.bitDepth).arg(p.fullRange ? "full" : "limited")
                                     .arg(p.yMin).arg(p.yMax).arg(p.yAvg, 0, 'f', 1));
            ChartWidget::Series h;
            h.name = "Samples";
            h.type = ChartWidget::Type::Bars;
            h.color = theme::blue;
            h.legend = false;
            const int bins = int(p.histogram.size());
            const double binW = bins ? double(1 << p.bitDepth) / bins : 1;
            h.barWidth = binW;
            double peak = 0;
            for (int i = 0; i < bins; ++i) {
                h.points << QPointF((i + 0.5) * binW, p.histogram[size_t(i)]);
                peak = std::max(peak, double(p.histogram[size_t(i)]));
            }
            ChartWidget::Series lim;
            lim.name = "legal";
            lim.type = ChartWidget::Type::Bars;
            lim.color = theme::yellow;
            lim.legend = false;
            lim.tooltip = false;
            lim.barWidth = binW * 0.25;
            const int plo = 16 << (p.bitDepth - 8), phi = 235 << (p.bitDepth - 8);
            lim.points << QPointF(plo, peak) << QPointF(phi, peak);
            m_hist->setSeries({h, lim});
        }
    }

    // per-AU luma range + decode time
    ChartWidget::Series ymin, yavg, ymax, t;
    ymin.name = "Y min";
    ymin.color = theme::blue;
    yavg.name = "Y avg";
    yavg.color = theme::green;
    ymax.name = "Y max";
    ymax.color = theme::orange;
    t.name = "Decode time";
    t.type = ChartWidget::Type::Bars;
    t.barWidth = 1;
    t.legend = false;
    t.color = theme::blue;
    ChartWidget::Series err;
    err.name = "Decode error";
    err.type = ChartWidget::Type::Markers;
    err.color = theme::red;
    for (const auto& a : m.aus) {
        if (a.decodeStatus == 1 || (a.decodeStatus == 2 && a.yMax > 0)) {
            ymin.points << QPointF(a.index, a.yMin);
            yavg.points << QPointF(a.index, a.yAvg);
            ymax.points << QPointF(a.index, a.yMax);
        }
        if (a.decodeStatus == 2) err.points << QPointF(a.index, 0);
        if (a.decodeStatus != 0 && a.decodeStatus != 3) {
            t.points << QPointF(a.index, a.decodeMs);
            t.pointColors << theme::frameColor(a.picType);
        }
    }
    QVector<ChartWidget::Series> ls{ymin, yavg, ymax};
    if (!d.fullRange) {
        ChartWidget::Series l1, l2;
        l1.name = QString("legal min %1").arg(lo);
        l1.type = ChartWidget::Type::HLine;
        l1.color = theme::yellow;
        l1.dashed = true;
        l1.points << QPointF(0, lo);
        l2 = l1;
        l2.name = QString("legal max %1").arg(hi);
        l2.points = {QPointF(0, hi)};
        ls << l1 << l2;
    }
    if (!err.points.isEmpty()) ls << err;
    m_luma->setSeries(ls, sp->running);
    ChartWidget::Series rtLine;
    rtLine.name = "real-time budget (frame duration)";
    rtLine.type = ChartWidget::Type::HLine;
    rtLine.color = theme::red;
    rtLine.dashed = true;
    rtLine.points << QPointF(0, m.frameDuration() * 1000);
    m_time->setSeries({t, rtLine}, sp->running);

    // filmstrip of every decoded picture
    const int64_t lastSerial = d.pictures.empty() ? -1 : d.pictures.back()->serial;
    if (d.pictures.size() != m_lastPicCount || lastSerial != m_lastPicSerial || d.thumbStride != m_lastStride) {
        m_film->setPictures(d.pictures, d.thumbs, sp->running && m.live); // live: follow the newest picture
        m_lastPicCount = d.pictures.size();
        m_lastPicSerial = lastSerial;
        m_lastStride = d.thumbStride;
        QString info = QString("%1 pictures").arg(d.pictures.size());
        if (m.live && d.picturesDropped) info += QString(" (latest, %1 earlier dropped)").arg(d.picturesDropped);
        if (d.thumbStride > 1) info += QString("  ·  thumbnails: I + every %1th").arg(d.thumbStride);
        m_filmInfo->setText(info);
        m_filmInfo->setToolTip(d.thumbStride > 1 ? "Long input: to bound memory, thumbnails are kept for every I picture and every "
                                                   "N-th other picture. Any picture can still be clicked to decode it exactly."
                                                 : QString());
    }
}

// ============================================================ Conformance page

ConformancePage::ConformancePage(QWidget* parent) : Page(parent) {
    auto* v = plainPage(this);
    auto* cards = new QHBoxLayout;
    cards->setSpacing(10);
    m_pass = new StatCard("Passed");
    m_warn = new StatCard("Warnings");
    m_fail = new StatCard("Failures");
    m_info = new StatCard("Informational");
    for (StatCard* c : {m_pass, m_warn, m_fail, m_info}) cards->addWidget(c);
    v->addLayout(cards);
    auto* row = new QHBoxLayout;
    row->setSpacing(10);
    auto* tc = new Card("Checks");
    m_table = new QTableWidget(0, 6);
    m_table->setHorizontalHeaderLabels({"Status", "Category", "Check", "Value", "Limit / expected", "Detail"});
    m_table->verticalHeader()->setVisible(false);
    m_table->verticalHeader()->setDefaultSectionSize(26);
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setAlternatingRowColors(true);
    m_table->setWordWrap(false);
    tc->body()->addWidget(m_table);
    auto* lc = new Card("Level limits (signalled level)");
    m_level = new KeyValueList;
    lc->body()->addWidget(m_level);
    auto* note = new QLabel("Limits from ITU-T H.264 Table A-1, H.265 Tables A.8/A.9 and H.266 Tables A.1/A.2, scaled by the "
                            "profile-specific cpbBrVclFactor / CpbVclFactor. NAL HRD limits use the NAL factor.");
    note->setObjectName("hint");
    note->setWordWrap(true);
    lc->body()->addWidget(note);
    lc->body()->addStretch();
    lc->setMinimumWidth(400);
    row->addWidget(tc, 3);
    row->addWidget(lc, 1);
    v->addLayout(row, 1);
}

void ConformancePage::setSnapshot(const SnapshotPtr& sp) {
    if (!sp) return;
    int counts[4] = {0, 0, 0, 0};
    m_table->setRowCount(int(sp->checks.size()));
    int r = 0;
    for (const auto& c : sp->checks) {
        counts[int(c.status)]++;
        auto* st = new QTableWidgetItem(icons::icon(c.status == CheckStatus::Pass ? "check" : c.status == CheckStatus::Warn ? "warn"
                                                    : c.status == CheckStatus::Fail ? "fail" : "info",
                                                    statusColor(c.status), 16),
                                        statusText(c.status));
        st->setForeground(statusColor(c.status));
        m_table->setItem(r, 0, st);
        m_table->setItem(r, 1, new QTableWidgetItem(QString::fromStdString(c.category)));
        m_table->setItem(r, 2, new QTableWidgetItem(QString::fromStdString(c.name)));
        m_table->setItem(r, 3, new QTableWidgetItem(QString::fromStdString(c.value)));
        m_table->setItem(r, 4, new QTableWidgetItem(QString::fromStdString(c.limit)));
        auto* d = new QTableWidgetItem(QString::fromStdString(c.detail));
        d->setToolTip(QString::fromStdString(c.detail));
        m_table->setItem(r, 5, d);
        ++r;
    }
    m_table->resizeColumnsToContents();
    if (m_table->columnWidth(5) > 400) m_table->setColumnWidth(5, 400);
    m_pass->setValue(QString::number(counts[0]), theme::green);
    m_warn->setValue(QString::number(counts[1]), counts[1] ? theme::yellow : theme::textPrimary);
    m_fail->setValue(QString::number(counts[2]), counts[2] ? theme::red : theme::textPrimary);
    m_info->setValue(QString::number(counts[3]));

    const auto& m = sp->model;
    if (const SpsInfo* s = m.activeSps()) {
        LevelLimits L = levelLimits(m.codec, *s);
        m_level->set("Profile / Level", profileLevel(m, *s));
        if (L.valid) {
            m_level->set(m.codec == Codec::H264 ? "MaxFS (luma samples)" : "MaxLumaPs", QString::number(L.maxLumaPs, 'f', 0));
            m_level->set(m.codec == Codec::H264 ? "MaxMBPS (luma samples/s)" : "MaxLumaSr", QString::number(L.maxLumaSr, 'f', 0));
            m_level->set("MaxBR VCL / NAL", fmtRate(L.maxBr) + " / " + fmtRate(L.maxBr * L.nalFactorRatio));
            m_level->set("MaxCPB VCL / NAL", fmtBits(L.maxCpb) + " / " + fmtBits(L.maxCpb * L.nalFactorRatio));
            if (m.codec == Codec::H264) m_level->set("MaxDpbMbs", QString::number(L.maxDpbMbs, 'f', 0));
        } else {
            m_level->set("Level table", "level not found", theme::yellow);
        }
    }
}
