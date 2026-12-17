#include "PlayerPage.h"
#include "ChartWidget.h"
#include "Icons.h"
#include "Theme.h"
#include "Widgets.h"

#include <QCheckBox>
#include <QElapsedTimer>
#include <cstdio>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using namespace cpb;

// ------------------------------------------------------------------ VideoView

VideoView::VideoView(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMinimumSize(480, 270);
}

void VideoView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(0x0b, 0x0c, 0x0f));
    if (!m_img.isNull()) {
        // pictures arrive pre-scaled to the view size (libswscale in the player thread): plain blit;
        // only while resizing a fast (non-smooth) scale is applied
        QSize s = m_img.size();
        if (s.width() > width() || s.height() > height()) s = s.scaled(size(), Qt::KeepAspectRatio);
        QRect r(QPoint((width() - s.width()) / 2, (height() - s.height()) / 2), s);
        if (s == m_img.size()) p.drawImage(r.topLeft(), m_img);
        else p.drawImage(r, m_img);
    }
    QFont f = font();
    f.setPointSizeF(font().pointSizeF() * 0.95);
    p.setFont(f);
    auto box = [&](const QString& t, Qt::Alignment al) {
        if (t.isEmpty()) return;
        QFontMetrics fm(f);
        QRect br = fm.boundingRect(QRect(0, 0, width() - 20, height()), Qt::TextWordWrap, t);
        br.adjust(-8, -5, 8, 5);
        if (al & Qt::AlignRight) br.moveTopRight(QPoint(width() - 10, 10));
        else br.moveTopLeft(QPoint(10, 10));
        p.fillRect(br, QColor(0, 0, 0, 160));
        p.setPen(QColor(0xf0, 0xf0, 0xf0));
        p.drawText(br.adjusted(8, 5, -8, -5), Qt::TextWordWrap, t);
    };
    box(m_tl, Qt::AlignLeft);
    box(m_tr, Qt::AlignRight);
    if (!m_msg.isEmpty()) {
        p.setPen(theme::textSecondary);
        p.drawText(rect(), Qt::AlignCenter, m_msg);
    }
}

// ------------------------------------------------------------------ PlayerPage

static QString tfmt(double s) {
    if (s < 0) s = 0;
    int h = int(s / 3600), m = int((s - h * 3600) / 60);
    const double sec = s - h * 3600 - m * 60;
    return h ? QString("%1:%2:%3").arg(h).arg(m, 2, 10, QChar('0')).arg(sec, 6, 'f', 3, QChar('0'))
             : QString("%1:%2").arg(m).arg(sec, 6, 'f', 3, QChar('0'));
}

// PTS of the random access picture a decoder has to start from to show the picture at 'pts'
static double keyHintFor(const AnalysisSnapshot& s, double pts) {
    double best = -1;
    for (const auto& a : s.model.aus)
        if (a.irap && a.ptsSec <= pts + 1e-6) best = std::max(best, a.ptsSec);
    return best;
}

PlayerPage::PlayerPage(QWidget* parent) : Page(parent) {
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(20, 14, 20, 16);
    v->setSpacing(10);

    // ---- video + current AU panel
    auto* top = new QHBoxLayout;
    top->setSpacing(10);
    auto* vc = new Card;
    m_view = new VideoView;
    vc->body()->addWidget(m_view, 1);

    // transport bar
    auto* bar = new QHBoxLayout;
    bar->setSpacing(6);
    m_play = new QPushButton(icons::icon("play", QColor(Qt::white), 16), "");
    m_play->setObjectName("primary");
    m_play->setToolTip("Play / pause (Space)");
    m_stop = new QPushButton(icons::icon("stop"), "");
    m_stop->setToolTip("Stop (back to start)");
    m_prev = new QPushButton(QString::fromUtf8("◀|"));
    m_prev->setToolTip("Previous picture (Left)");
    m_next = new QPushButton(QString::fromUtf8("|▶"));
    m_next->setToolTip("Next picture (Right)");
    m_pos = new QSlider(Qt::Horizontal);
    m_pos->setRange(0, 10000);
    m_time = new QLabel("0:00.000 / 0:00.000");
    m_time->setObjectName("muted");
    m_speed = new QComboBox;
    for (double sp : {0.25, 0.5, 1.0, 2.0, 4.0}) m_speed->addItem(QString::number(sp) + "x", sp);
    m_speed->setCurrentIndex(2);
    m_loop = new QCheckBox("Loop");
    for (QWidget* w : {static_cast<QWidget*>(m_play), static_cast<QWidget*>(m_stop), static_cast<QWidget*>(m_prev),
                       static_cast<QWidget*>(m_next)})
        bar->addWidget(w);
    bar->addWidget(m_pos, 1);
    bar->addWidget(m_time);
    bar->addWidget(m_speed);
    bar->addWidget(m_loop);
    vc->body()->addLayout(bar);
    top->addWidget(vc, 3);

    auto* ic = new Card("Current picture");
    m_info = new KeyValueList;
    for (const char* k : {"AU", "Type", "Size", "PTS / DTS", "Removal t_r", "CPB before removal", "CPB after removal",
                          "Removal margin", "Buffering period", "Decode", "Luma range"})
        m_info->set(k, "-");
    ic->body()->addWidget(m_info);
    ic->body()->addStretch();
    auto* hint = new QLabel("Space: play / pause   ← →: step\nClick a graph to jump to that access unit.");
    hint->setObjectName("hint");
    ic->body()->addWidget(hint);
    ic->setMinimumWidth(320);
    ic->setMaximumWidth(420);
    top->addWidget(ic, 1);
    v->addLayout(top, 5);

    // ---- graphs with playhead
    auto* gbar = new QHBoxLayout;
    m_follow = new QCheckBox("Follow playhead");
    m_follow->setChecked(true);
    m_span = new QComboBox;
    m_span->addItem("Window 5 s", 5.0);
    m_span->addItem("Window 10 s", 10.0);
    m_span->addItem("Window 30 s", 30.0);
    m_span->addItem("Whole stream", 0.0);
    m_span->setCurrentIndex(1);
    auto* gl = new QLabel("Graphs on the CPB removal-time axis");
    gl->setObjectName("muted");
    gbar->addWidget(gl);
    gbar->addStretch();
    gbar->addWidget(m_follow);
    gbar->addWidget(m_span);
    v->addLayout(gbar);
    auto* charts = new QHBoxLayout;
    charts->setSpacing(10);
    m_cpbChart = new ChartWidget;
    m_cpbChart->setYFormatter([](double y) { return QString::fromStdString(formatBits(y, 1)); });
    m_cpbChart->setXFormatter([](double x) { return QString::number(x, 'f', 2) + " s"; });
    m_cpbChart->setXLabel("removal time");
    m_frameChart = new ChartWidget;
    m_frameChart->setYFormatter([](double y) { return QString::fromStdString(formatBits(y, 0)); });
    m_frameChart->setXFormatter([](double x) { return QString::number(x, 'f', 2) + " s"; });
    m_frameChart->setXLabel("removal time");
    m_frameChart->setExtraLegend({{"I", theme::frameI}, {"P", theme::frameP}, {"B", theme::frameB}});
    auto* c1 = new Card("CPB fullness");
    c1->body()->addWidget(m_cpbChart);
    auto* c2 = new Card("Frame size");
    c2->body()->addWidget(m_frameChart);
    charts->addWidget(c1, 1);
    charts->addWidget(c2, 1);
    v->addLayout(charts, 3);

    // ---- wiring
    connect(&m_player, &MediaPlayer::frameReady, this, &PlayerPage::onFrame);
    connect(m_view, &VideoView::resized, this, [this](int w, int h) { m_player.setOutputSize(w, h); });
    connect(&m_player, &MediaPlayer::stateChanged, this, &PlayerPage::setPlayingUi);
    connect(m_play, &QPushButton::clicked, this, [this]() {
        if (!m_live) m_player.togglePlay();
    });
    connect(m_view, &VideoView::clicked, this, [this]() {
        if (!m_live) m_player.togglePlay();
    });
    connect(m_stop, &QPushButton::clicked, this, [this]() {
        m_player.pause();
        m_player.seek(m_player.startTime());
    });
    connect(m_prev, &QPushButton::clicked, this, [this]() { stepBack(); });
    connect(m_next, &QPushButton::clicked, this, [this]() { m_player.step(1); });
    connect(m_speed, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int) { m_player.setSpeed(m_speed->currentData().toDouble()); });
    connect(m_loop, &QCheckBox::toggled, &m_player, &MediaPlayer::setLoop);
    connect(m_pos, &QSlider::sliderPressed, this, [this]() { m_sliderDrag = true; });
    connect(m_pos, &QSlider::sliderReleased, this, [this]() {
        m_sliderDrag = false;
        const double t = m_player.startTime() + m_pos->value() / 10000.0 * m_player.duration();
        m_player.seek(t, m_snap ? keyHintFor(*m_snap, t) : -1.0);
    });
    connect(m_pos, &QSlider::sliderMoved, this, [this](int val) {
        m_time->setText(tfmt(val / 10000.0 * m_player.duration()) + " / " + tfmt(m_player.duration()));
    });
    auto pick = [this](double x) {
        if (!m_snap || m_live) return;
        const auto& au = m_snap->cpb.au;
        int best = -1;
        double bd = 1e300;
        for (size_t i = 0; i < au.size(); ++i)
            if (au[i].valid && std::abs(au[i].tr - x) < bd) {
                bd = std::abs(au[i].tr - x);
                best = int(i);
            }
        seekToAu(best);
    };
    connect(m_cpbChart, &ChartWidget::pointClicked, this, pick);
    connect(m_frameChart, &ChartWidget::pointClicked, this, pick);
    connect(m_cpbChart, &ChartWidget::followPaused, this, [this]() { m_follow->setChecked(false); });
    connect(m_frameChart, &ChartWidget::followPaused, this, [this]() { m_follow->setChecked(false); });
    connect(m_cpbChart, &ChartWidget::viewChanged, m_frameChart, &ChartWidget::setXView);
    connect(m_frameChart, &ChartWidget::viewChanged, m_cpbChart, &ChartWidget::setXView);
    connect(m_follow, &QCheckBox::toggled, this, [this](bool) { updatePlayhead(); });
    connect(m_span, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) { updatePlayhead(); });

    auto sc = [this](QKeySequence k, std::function<void()> fn) {
        auto* s = new QShortcut(k, this);
        s->setContext(Qt::WidgetWithChildrenShortcut);
        connect(s, &QShortcut::activated, this, fn);
    };
    sc(Qt::Key_Space, [this]() {
        if (!m_live) m_player.togglePlay();
    });
    sc(Qt::Key_Left, [this]() { stepBack(); });
    sc(Qt::Key_Right, [this]() { m_player.step(1); });
    setFocusPolicy(Qt::StrongFocus);
    m_view->setMessage("Open a file on the Source page - it is analysed and can be played here.");
}

void PlayerPage::setPlayingUi(bool playing) {
    m_play->setIcon(icons::icon(playing ? "stop" : "play", QColor(Qt::white), 16));
    m_play->setText(playing ? " Pause" : " Play");
}

void PlayerPage::setSource(const QString& url, bool live) {
    m_source = url;
    m_live = live;
    m_curPts = -1;
    m_player.close();
    m_view->setImage({});
    for (QWidget* w : {static_cast<QWidget*>(m_play), static_cast<QWidget*>(m_stop), static_cast<QWidget*>(m_prev),
                       static_cast<QWidget*>(m_next), static_cast<QWidget*>(m_pos), static_cast<QWidget*>(m_speed),
                       static_cast<QWidget*>(m_loop)})
        w->setEnabled(!live);
    if (live) {
        m_view->setMessage("Live source - pictures appear as they are received and decoded");
        m_time->setText("LIVE");
        setPlayingUi(false);
        return;
    }
    QString err;
    if (!m_player.open(url, err)) {
        m_view->setMessage("Cannot play: " + err);
        return;
    }
    m_view->setMessage({});
    m_player.setSpeed(m_speed->currentData().toDouble());
    m_player.setLoop(m_loop->isChecked());
    setPlayingUi(false);
}

int PlayerPage::auForPts(double pts) const {
    if (m_ptsIndex.empty()) return -1;
    auto it = std::lower_bound(m_ptsIndex.begin(), m_ptsIndex.end(), std::make_pair(pts, -1));
    int best = -1;
    double bd = 1e300;
    for (auto c : {it, it == m_ptsIndex.begin() ? it : it - 1})
        if (c != m_ptsIndex.end() && std::abs(c->first - pts) < bd) {
            bd = std::abs(c->first - pts);
            best = c->second;
        }
    return best;
}

void PlayerPage::stepBack() {
    if (m_live || m_curPts < 0) return;
    m_player.pause();
    const double t = std::max(m_player.startTime(), m_curPts - m_player.frameDuration());
    m_player.seek(t, m_snap ? keyHintFor(*m_snap, t) : -1.0);
}

void PlayerPage::seekToAu(int pos) {
    if (!m_snap || pos < 0 || pos >= int(m_snap->model.aus.size())) return;
    m_player.pause();
    const double pts = m_snap->model.aus[size_t(pos)].ptsSec;
    m_player.seek(pts, keyHintFor(*m_snap, pts));
}

void PlayerPage::onFrame(const QImage& img, double pts) {
    m_player.frameConsumed();
    static const bool dbg = qEnvironmentVariableIsSet("CPB_PLAYER_DEBUG");
    if (dbg) {
        static QElapsedTimer t;
        if (!t.isValid()) t.start();
        fprintf(stderr, "frame wall=%.3f pts=%.3f\n", t.elapsed() / 1000.0, pts);
    }
    m_view->setImage(img);
    m_curPts = pts;
    if (!m_sliderDrag && m_player.duration() > 0) {
        QSignalBlocker b(m_pos);
        m_pos->setValue(int((pts - m_player.startTime()) / m_player.duration() * 10000));
        m_time->setText(tfmt(pts - m_player.startTime()) + " / " + tfmt(m_player.duration()));
    }
    updatePlayhead();
}

void PlayerPage::updateCharts() {
    if (!m_snap || m_chartsFor == m_snap.get()) return;
    m_chartsFor = m_snap.get();
    const auto& s = *m_snap;
    // CPB fullness sawtooth on the removal-time axis
    ChartWidget::Series full;
    full.name = "CPB fullness";
    full.type = ChartWidget::Type::Area;
    full.color = theme::green;
    full.lineWidth = 1.3;
    ChartWidget::Series size;
    size.name = "CPB size";
    size.type = ChartWidget::Type::HLine;
    size.color = theme::red;
    size.dashed = true;
    size.points << QPointF(0, s.cpb.cpbSize);
    ChartWidget::Series bad;
    bad.name = "Under/overflow";
    bad.type = ChartWidget::Type::Markers;
    bad.color = theme::red;
    ChartWidget::Series bars;
    bars.name = "Frame size";
    bars.type = ChartWidget::Type::Bars;
    bars.legend = false;
    bars.color = theme::blue;
    bars.barWidth = s.model.frameDuration();
    double covered = 1e300;
    if (s.running && s.model.live)
        for (size_t i = s.cpb.au.size(); i-- > 0;)
            if (s.cpb.au[i].valid) {
                covered = s.cpb.au[i].taf;
                break;
            }
    for (size_t i = 0; i < s.cpb.au.size() && i < s.model.aus.size(); ++i) {
        const auto& t = s.cpb.au[i];
        if (!t.valid || t.tr > covered) continue;
        full.points << QPointF(t.tr, t.fullBefore) << QPointF(t.tr, t.fullAfter);
        if (!t.uncertain && (t.underflow || t.overflow)) bad.points << QPointF(t.tr, t.overflow ? t.fullBefore : t.fullAfter);
        bars.points << QPointF(t.tr, double(s.model.aus[i].sizeBytes) * 8);
        bars.pointColors << theme::frameColor(s.model.aus[i].picType);
    }
    QVector<ChartWidget::Series> cs{full, size};
    if (!bad.points.isEmpty()) cs << bad;
    m_cpbChart->setXLabelOffset(s.cpb.clockOffset); // live: session clock
    m_frameChart->setXLabelOffset(s.cpb.clockOffset);
    m_cpbChart->setSeries(cs, true);
    m_frameChart->setSeries({bars}, true);

    m_ptsIndex.clear();
    m_ptsIndex.reserve(s.model.aus.size());
    for (size_t i = 0; i < s.model.aus.size(); ++i) m_ptsIndex.emplace_back(s.model.aus[i].ptsSec, int(i));
    std::sort(m_ptsIndex.begin(), m_ptsIndex.end());
}

void PlayerPage::updatePlayhead() {
    if (!m_snap || m_snap->model.aus.empty()) return;
    const auto& s = *m_snap;
    int pos = -1;
    if (m_live && s.model.decoder.latest && s.model.decoder.latest->serial >= s.model.aus.front().index) {
        // the picture on screen (latest decoded preview)
        pos = int(s.model.decoder.latest->serial - s.model.aus.front().index);
    } else if (m_live) {
        // no decoded picture: newest AU whose CPB state is final
        double covered = 1e300;
        for (size_t i = s.cpb.au.size(); i-- > 0;)
            if (s.cpb.au[i].valid) {
                covered = s.running ? s.cpb.au[i].taf : 1e300;
                break;
            }
        for (size_t i = s.cpb.au.size(); i-- > 0;)
            if (s.cpb.au[i].valid && s.cpb.au[i].tr <= covered) {
                pos = int(i);
                break;
            }
    } else if (m_curPts >= 0) {
        pos = auForPts(m_curPts);
    }
    if (pos < 0 || pos >= int(s.model.aus.size())) return;
    const AccessUnit& a = s.model.aus[size_t(pos)];
    const AuTiming& t = s.cpb.au[size_t(pos)];
    QString fill = "-";
    if (t.valid) {
        const double span = m_follow->isChecked() ? m_span->currentData().toDouble() : -1;
        for (ChartWidget* c : {m_cpbChart, m_frameChart}) {
            c->setPlayhead(t.tr);
            if (span >= 0) c->ensureVisible(t.tr, span);
        }
        fill = QString::number(100.0 * t.fullBefore / s.cpb.cpbSize, 'f', 1) + "%";
    }
    m_view->setOverlay(QString("AU #%1  %2%3\nPTS %4 s  ·  %5")
                           .arg(a.index).arg(QChar(a.picType)).arg(a.irap ? " (IRAP)" : "")
                           .arg(a.ptsSec, 0, 'f', 3).arg(QString::fromStdString(formatBits(double(a.sizeBytes) * 8, 1))),
                       t.valid ? QString("CPB %1  %2").arg(fill, t.overflow ? "OVERFLOW" : t.underflow ? "UNDERFLOW" : "")
                               : QString("CPB: not simulated"));
    m_info->set("AU", "#" + QString::number(a.index));
    m_info->set("Type", QString(QChar(a.picType)) + (a.idr ? "  IDR" : a.irap ? "  IRAP" : ""), theme::frameColor(a.picType));
    m_info->set("Size", QString::number(a.sizeBytes) + " bytes");
    m_info->set("PTS / DTS", QString("%1 / %2 s").arg(a.ptsSec, 0, 'f', 3).arg(a.dtsSec, 0, 'f', 3));
    if (t.valid) {
        m_info->set("Removal t_r", QString::number(t.tr, 'f', 4) + " s");
        m_info->set("CPB before removal", QString::fromStdString(formatBits(t.fullBefore, 3)) + "  (" + fill + ")");
        m_info->set("CPB after removal", QString::fromStdString(formatBits(t.fullAfter, 3)) + "  (" +
                                             QString::number(100.0 * t.fullAfter / s.cpb.cpbSize, 'f', 1) + "%)");
        double margin = (t.trn - t.taf) * 1000;
        m_info->set("Removal margin", QString::number(margin, 'f', 1) + " ms", margin < 0 ? theme::red : theme::green);
    } else {
        for (const char* k : {"Removal t_r", "CPB before removal", "CPB after removal", "Removal margin"}) m_info->set(k, "-");
    }
    m_info->set("Buffering period", a.hasBP ? "yes" : "no");
    m_info->set("Decode", a.decodeStatus == 1 ? QString("OK (%1 ms)").arg(a.decodeMs, 0, 'f', 2)
                          : a.decodeStatus == 2 ? QString("ERROR") : a.decodeStatus == 3 ? QString("no IRAP yet") : QString("-"),
                a.decodeStatus == 2 ? theme::red : QColor());
    m_info->set("Luma range", a.decodeStatus == 1 ? QString("%1 .. %2  (avg %3)").arg(a.yMin).arg(a.yMax).arg(a.yAvg, 0, 'f', 1)
                                                  : QString("-"));
}

void PlayerPage::setSnapshot(const SnapshotPtr& s) {
    if (!s) return;
    m_snap = s;
    updateCharts();
    if (m_live) {
        const auto& d = s->model.decoder;
        if (d.latest && !d.latest->rgb.empty()) {
            const PicturePreview& p = *d.latest;
            m_view->setMessage({});
            QImage img(p.rgb.data(), p.width, p.height, p.width * 3, QImage::Format_RGB888);
            m_view->setImage(img.scaled(img.size().scaled(m_view->size(), Qt::KeepAspectRatio))); // fast, ~10 per second
        } else if (!d.enabled) {
            m_view->setMessage("Enable \"Decode pictures\" on the Source page to see the live pictures");
        }
    }
    updatePlayhead();
}
