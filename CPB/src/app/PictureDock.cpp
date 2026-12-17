#include "PictureDock.h"
#include "CodecParser.h"
#include "PlayerPage.h"
#include "Theme.h"
#include "Widgets.h"

#include <QCloseEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QShortcut>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using namespace cpb;

// ------------------------------------------------------------ CpbLevelBar

CpbLevelBar::CpbLevelBar(QWidget* parent) : QWidget(parent) { setMinimumHeight(34); }

void CpbLevelBar::setLevels(double before, double after, bool problem) {
    m_before = before;
    m_after = after;
    m_problem = problem;
    update();
}

void CpbLevelBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QRectF r = QRectF(rect()).adjusted(1, 4, -1, -14);
    p.setPen(QPen(theme::cardBorder, 1));
    p.setBrush(QColor(0x15, 0x17, 0x1c));
    p.drawRoundedRect(r, 4, 4);
    if (m_before >= 0) {
        const double b = std::clamp(m_before, 0.0, 1.0), a = std::clamp(m_after, 0.0, 1.0);
        QColor c = m_problem ? theme::red : b > 0.9 ? theme::yellow : theme::green;
        // before removal (light) and after removal (solid): the difference is this picture's size
        QColor light = c;
        light.setAlpha(90);
        p.setPen(Qt::NoPen);
        p.setBrush(light);
        p.drawRoundedRect(QRectF(r.left(), r.top(), r.width() * b, r.height()), 4, 4);
        p.setBrush(c);
        p.drawRoundedRect(QRectF(r.left(), r.top(), r.width() * a, r.height()), 4, 4);
        p.setPen(Qt::white);
        p.drawText(r.adjusted(8, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft,
                   QString("%1%  →  %2%").arg(b * 100, 0, 'f', 1).arg(a * 100, 0, 'f', 1));
    } else {
        p.setPen(theme::textMuted);
        p.drawText(r, Qt::AlignCenter, "CPB not simulated for this picture");
    }
    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 0.8);
    p.setFont(f);
    p.setPen(theme::textMuted);
    p.drawText(QRectF(r.left(), r.bottom() + 1, r.width(), 13), Qt::AlignLeft, "CPB before → after removal");
    p.drawText(QRectF(r.left(), r.bottom() + 1, r.width(), 13), Qt::AlignRight, "CPB size");
}

// ------------------------------------------------------------ PictureDock

static double keyHint(const AnalysisSnapshot& s, double pts) {
    double best = -1;
    for (const auto& a : s.model.aus)
        if (a.irap && a.ptsSec <= pts + 1e-6) best = std::max(best, a.ptsSec);
    return best;
}

PictureDock::PictureDock(QWidget* parent) : QDockWidget("Picture", parent) {
    setObjectName("pictureDock"); // saveState / restoreState
    setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
    setAllowedAreas(Qt::AllDockWidgetAreas);

    auto* w = new QWidget;
    // explicit dark background: a floating dock is a top-level window and does not inherit the main window's
    w->setObjectName("dockBody");
    w->setAttribute(Qt::WA_StyledBackground, true);
    w->setStyleSheet("QWidget#dockBody { background: #15171c; }");
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(10, 8, 10, 10);
    v->setSpacing(8);
    m_view = new VideoView;
    m_view->setMinimumSize(320, 180);
    m_view->setMessage("Select a picture in a graph, the GOP strip or the AU Timing table");
    v->addWidget(m_view, 1);

    auto* bar = new QHBoxLayout;
    m_prev = new QPushButton(QStringLiteral("◀"));
    m_prev->setToolTip("Previous picture (decode order)");
    m_next = new QPushButton(QStringLiteral("▶"));
    m_next->setToolTip("Next picture (decode order)");
    m_state = new QLabel;
    m_state->setObjectName("muted");
    bar->addWidget(m_prev);
    bar->addWidget(m_next);
    bar->addWidget(m_state, 1);
    v->addLayout(bar);

    m_level = new CpbLevelBar;
    v->addWidget(m_level);
    m_info = new KeyValueList;
    for (const char* k : {"AU", "Type", "Size", "PTS / DTS", "Removal t_r", "CPB before removal", "CPB after removal",
                          "Removal margin", "Status", "Decode", "Luma range"})
        m_info->set(k, "-");
    v->addWidget(m_info);
    setWidget(w);

    connect(m_prev, &QPushButton::clicked, this, [this]() { step(-1); });
    connect(m_next, &QPushButton::clicked, this, [this]() { step(1); });
    connect(&m_player, &MediaPlayer::frameReady, this, &PictureDock::onFrame);
    connect(m_view, &VideoView::resized, this, [this](int ww, int hh) {
        m_player.setOutputSize(ww, hh);
        if (m_opened && m_target >= 0) showAu(m_target); // re-render at the new size
    });
}

void PictureDock::setSource(const QString& url, bool live) {
    m_player.close();
    m_opened = false;
    m_url = url;
    m_live = live;
    m_target = -1;
    m_ptsIndex.clear();
    m_indexFor = nullptr;
    m_view->setImage({});
    m_view->setOverlay({}, {});
    m_view->setMessage("Select a picture in a graph, the GOP strip or the AU Timing table");
    m_state->clear();
    m_level->setLevels(-1, -1, false);
}

void PictureDock::setSnapshot(const SnapshotPtr& s) {
    m_snap = s;
    if (m_live && m_target >= 0 && isVisible()) {
        // a picture that was not decoded yet may have arrived since
        const int pos = posOfSerial(m_target);
        if (pos >= 0) showLivePreview(pos);
    }
}

int PictureDock::posOfSerial(qint64 serial) const {
    if (!m_snap || m_snap->model.aus.empty()) return -1;
    const qint64 pos = serial - m_snap->model.aus.front().index;
    return pos >= 0 && pos < qint64(m_snap->model.aus.size()) ? int(pos) : -1;
}

int PictureDock::auForPts(double pts) const {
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

void PictureDock::showAu(qint64 serial) {
    if (!m_snap) return;
    const int pos = posOfSerial(serial);
    if (pos < 0) return;
    m_target = serial;
    m_prev->setEnabled(pos > 0);
    m_next->setEnabled(pos + 1 < int(m_snap->model.aus.size()));
    if (m_live) {
        showLivePreview(pos);
        return;
    }
    if (!m_opened) {
        QString err;
        m_player.setOutputSize(std::max(320, m_view->width()), std::max(180, m_view->height()));
        if (!m_player.open(m_url, err)) {
            m_view->setMessage("Cannot decode: " + err);
            return;
        }
        m_opened = true;
    }
    if (m_indexFor != m_snap.get()) { // PTS -> AU lookup for the decoded pictures
        m_ptsIndex.clear();
        const auto& aus = m_snap->model.aus;
        m_ptsIndex.reserve(aus.size());
        for (size_t i = 0; i < aus.size(); ++i) m_ptsIndex.emplace_back(aus[i].ptsSec, int(i));
        std::sort(m_ptsIndex.begin(), m_ptsIndex.end());
        m_indexFor = m_snap.get();
    }
    updateInfo(pos, true);
    m_state->setText(QString("decoding AU #%1 …").arg(serial));
    const double pts = m_snap->model.aus[size_t(pos)].ptsSec;
    m_player.seek(pts, keyHint(*m_snap, pts)); // exact picture (decodes from the preceding random access point)
}

void PictureDock::onFrame(const QImage& img, double pts) {
    m_player.frameConsumed();
    if (!m_snap) return;
    m_view->setMessage({});
    m_view->setImage(img);
    const int pos = auForPts(pts);
    if (pos < 0) return;
    const qint64 serial = m_snap->model.aus[size_t(pos)].index;
    updateInfo(pos, true);
    m_state->setText(serial == m_target ? QString("decoded picture of AU #%1").arg(serial)
                                        : QString("decoding … (showing AU #%1)").arg(serial));
}

void PictureDock::showLivePreview(int pos) {
    // live: pictures are not kept, only previews (latest + random access pictures) - show the exact one if
    // available, otherwise the nearest preceding preview
    const auto& d = m_snap->model.decoder;
    const qint64 serial = m_snap->model.aus[size_t(pos)].index;
    std::shared_ptr<const PicturePreview> best;
    if (d.latest && d.latest->serial <= serial) best = d.latest;
    for (const auto& k : d.keyframes)
        if (k->serial <= serial && (!best || k->serial > best->serial)) best = k;
    if (!best) {
        m_view->setImage({});
        m_view->setMessage("No decoded picture available for this AU yet");
        updateInfo(pos, false);
        m_state->setText("live: no preview");
        return;
    }
    QImage img(best->rgb.data(), best->width, best->height, best->width * 3, QImage::Format_RGB888);
    m_view->setMessage({});
    // previews are small (I-picture thumbnails): scale to the view
    m_view->setImage(img.scaled(m_view->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    updateInfo(pos, best->serial == serial);
    m_state->setText(best->serial == serial ? QString("live preview of AU #%1").arg(serial)
                                            : QString("live: nearest decoded preview is AU #%1 (%2 pictures earlier)")
                                                  .arg(best->serial)
                                                  .arg(serial - best->serial));
}

void PictureDock::updateInfo(int pos, bool exact) {
    const auto& s = *m_snap;
    const AccessUnit& a = s.model.aus[size_t(pos)];
    const AuTiming* t = size_t(pos) < s.cpb.au.size() && s.cpb.au[size_t(pos)].valid ? &s.cpb.au[size_t(pos)] : nullptr;
    const double size = s.cpb.cpbSize > 0 ? s.cpb.cpbSize : 1;
    const bool problem = t && !t->uncertain && (t->underflow || t->overflow);
    m_level->setLevels(t ? t->fullBefore / size : -1, t ? t->fullAfter / size : -1, problem);
    m_info->set("AU", "#" + QString::number(a.index) + (exact ? "" : "  (picture shown: nearest preview)"));
    m_info->set("Type", QString(QChar(a.picType)) + (a.irap ? (a.idr ? "  (IDR)" : "  (IRAP)") : ""), theme::frameColor(a.picType));
    m_info->set("Size", QString("%1 bytes  (%2)").arg(a.sizeBytes).arg(QString::fromStdString(formatBits(double(a.sizeBytes) * 8, 1))));
    m_info->set("PTS / DTS", QString("%1 / %2 s").arg(a.ptsSec, 0, 'f', 3).arg(a.dtsSec, 0, 'f', 3));
    if (t) {
        m_info->set("Removal t_r", QString::number(t->tr, 'f', 4) + " s");
        m_info->set("CPB before removal", QString("%1  (%2%)").arg(QString::fromStdString(formatBits(t->fullBefore, 2))).arg(100 * t->fullBefore / size, 0, 'f', 1));
        m_info->set("CPB after removal", QString("%1  (%2%)").arg(QString::fromStdString(formatBits(t->fullAfter, 2))).arg(100 * t->fullAfter / size, 0, 'f', 1));
        m_info->set("Removal margin", QString::number((t->trn - t->taf) * 1000, 'f', 1) + " ms");
        const QString st = t->uncertain ? "not evaluated (data loss)" : t->overflow ? "OVERFLOW" : t->underflow ? "UNDERFLOW" : "OK";
        m_info->set("Status", st, st == "OK" ? theme::green : t->uncertain ? theme::textSecondary : theme::red);
    } else {
        for (const char* k : {"Removal t_r", "CPB before removal", "CPB after removal", "Removal margin"}) m_info->set(k, "-");
        m_info->set("Status", "not simulated", theme::textSecondary);
    }
    static const char* ds[] = {"not decoded", "OK", "ERROR", "skipped (before first IRAP)"};
    m_info->set("Decode", QString(ds[std::clamp(int(a.decodeStatus), 0, 3)]) +
                              (a.decodeStatus == 1 ? QString("  (%1 ms)").arg(a.decodeMs, 0, 'f', 2) : QString()),
                a.decodeStatus == 2 ? theme::red : QColor());
    m_info->set("Luma range", a.decodeStatus == 1 ? QString("%1 .. %2  (avg %3)").arg(a.yMin).arg(a.yMax).arg(a.yAvg, 0, 'f', 1) : QString("-"));
    m_view->setOverlay(QString("AU #%1  %2").arg(a.index).arg(QChar(a.picType)),
                       t ? QString("CPB %1%").arg(100 * t->fullBefore / size, 0, 'f', 1) + (problem ? (t->overflow ? "  OVERFLOW" : "  UNDERFLOW") : "")
                         : QString());
}

void PictureDock::step(int delta) {
    if (!m_snap || m_target < 0) return;
    const int pos = posOfSerial(m_target) + delta;
    if (pos < 0 || pos >= int(m_snap->model.aus.size())) return;
    const qint64 serial = m_snap->model.aus[size_t(pos)].index;
    showAu(serial);
    emit auStepped(serial);
}

void PictureDock::closeEvent(QCloseEvent* e) {
    QDockWidget::closeEvent(e);
    emit closedByUser();
}
