#include "MediaInfoPage.h"
#include "CodecParser.h"
#include "Icons.h"
#include "Theme.h"
#include "Widgets.h"

#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTabWidget>

#include <algorithm>
#include <cmath>

using namespace cpb;

namespace {

QString qs(const std::string& s) { return QString::fromUtf8(s.c_str(), int(s.size())); }

const MediaField* findField(const MediaSection& s, const char* key) {
    for (const auto& f : s.fields)
        if (f.key == key) return &f;
    return nullptr;
}

QString iconFor(const std::string& kind) {
    if (kind == "Video") return "decoder";
    if (kind == "Audio") return "bitrate";
    if (kind == "Program") return "network";
    if (kind == "General") return "source";
    return "sei";
}

// two-column key / value grid, values left-aligned, wrapping and selectable
void addRow(QGridLayout* g, const QString& key, const QString& value, bool tag = false) {
    const int r = g->rowCount();
    auto* k = new QLabel(key);
    k->setObjectName(tag ? "muted" : "kvKey");
    k->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    auto* v = new QLabel(value);
    v->setObjectName("kvValue");
    v->setWordWrap(true);
    v->setTextInteractionFlags(Qt::TextSelectableByMouse);
    v->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    g->addWidget(k, r, 0);
    g->addWidget(v, r, 1);
}

QGridLayout* makeGrid() {
    auto* g = new QGridLayout;
    g->setContentsMargins(0, 4, 0, 2);
    g->setHorizontalSpacing(18);
    g->setVerticalSpacing(3);
    g->setColumnStretch(1, 1);
    g->setColumnMinimumWidth(0, 150);
    return g;
}

QString fmtDur(double s) {
    if (!(s > 0)) return "-";
    int h = int(s / 3600), m = int((s - h * 3600) / 60);
    double sec = s - h * 3600 - m * 60;
    return h ? QString("%1:%2:%3").arg(h).arg(m, 2, 10, QChar('0')).arg(sec, 6, 'f', 3, QChar('0'))
             : QString("%1:%2").arg(m).arg(sec, 6, 'f', 3, QChar('0'));
}

QString chromaName(int c) {
    switch (c) {
    case 0: return "4:0:0 (monochrome)";
    case 1: return "4:2:0";
    case 2: return "4:2:2";
    case 3: return "4:4:4";
    default: return "-";
    }
}

} // namespace

MediaInfoPage::MediaInfoPage(QWidget* parent) : Page(parent) {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    m_stack = new QStackedWidget;
    outer->addWidget(m_stack);

    // ---- empty state: drop zone
    auto* empty = new QWidget;
    empty->setObjectName("page");
    auto* ev = new QVBoxLayout(empty);
    ev->setContentsMargins(20, 14, 20, 20);
    auto* drop = new Card;
    drop->setObjectName("dropZone");
    drop->setStyleSheet("QFrame#dropZone { border: 2px dashed #3a4049; border-radius: 12px; }");
    auto* dv = drop->body();
    dv->addStretch();
    auto* ic = new QLabel;
    ic->setPixmap(icons::pixmap("source", theme::textSecondary, 64));
    ic->setAlignment(Qt::AlignCenter);
    auto* t1 = new QLabel("Drop a media file here");
    t1->setAlignment(Qt::AlignCenter);
    t1->setStyleSheet("font-size: 20px; font-weight: 600;");
    auto* t2 = new QLabel("MPEG-TS, MP4 / MOV, MKV / WebM, FLV or raw .264 / .265 / .266 elementary streams - "
                          "anywhere in the window.\nThe file is analysed immediately: media info, CPB buffer, "
                          "HRD, SEI, conformance and playback.");
    t2->setAlignment(Qt::AlignCenter);
    t2->setObjectName("muted");
    auto* open = new QPushButton("  Open file...");
    open->setObjectName("primary");
    open->setIcon(icons::icon("source", Qt::white, 18));
    open->setCursor(Qt::PointingHandCursor);
    open->setFixedWidth(180);
    connect(open, &QPushButton::clicked, this, &MediaInfoPage::browseRequested);
    dv->addWidget(ic);
    dv->addSpacing(8);
    dv->addWidget(t1);
    dv->addWidget(t2);
    dv->addSpacing(14);
    dv->addWidget(open, 0, Qt::AlignHCenter);
    dv->addStretch();
    ev->addWidget(drop, 1);
    m_stack->addWidget(empty);

    // ---- report (one screen: overview tab + one tab per stream, no page scrolling)
    auto* content = new QWidget;
    content->setObjectName("page");
    auto* v = new QVBoxLayout(content);
    v->setContentsMargins(20, 14, 20, 16);
    v->setSpacing(10);

    auto* cards = new QHBoxLayout;
    cards->setSpacing(10);
    m_format = new StatCard("Container");
    m_duration = new StatCard("Duration");
    m_size = new StatCard("File size");
    m_rate = new StatCard("Overall bit rate");
    m_streams = new StatCard("Streams");
    for (StatCard* c : {m_format, m_duration, m_size, m_rate, m_streams}) {
        c->setCompact(true);
        c->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
        cards->addWidget(c, 1);
    }
    v->addLayout(cards);

    auto* actions = new QHBoxLayout;
    auto* hint = new QLabel("Container and stream properties are reported by libavformat; the elementary-stream card "
                            "is parsed from the bitstream itself.");
    hint->setObjectName("muted");
    actions->addWidget(hint, 1);
    auto* copy = new QPushButton("Copy report");
    auto* save = new QPushButton("Save report...");
    actions->addWidget(copy);
    actions->addWidget(save);
    v->addLayout(actions);
    connect(copy, &QPushButton::clicked, this, [this]() { QApplication::clipboard()->setText(reportText()); });
    connect(save, &QPushButton::clicked, this, [this]() {
        QString base = m_snap ? QFileInfo(qs(m_snap->model.source)).completeBaseName() : "media";
        QString f = QFileDialog::getSaveFileName(this, "Save media info", base + "_mediainfo.txt", "Text (*.txt)");
        if (f.isEmpty()) return;
        QFile out(f);
        if (out.open(QIODevice::WriteOnly | QIODevice::Text)) out.write(reportText().toUtf8());
    });

    m_tabs = new QTabWidget;
    v->addWidget(m_tabs, 1);
    m_stack->addWidget(content);
}

void MediaInfoPage::clearMedia() {
    m_key.clear();
    m_snap.reset();
    m_stack->setCurrentIndex(0);
}

void MediaInfoPage::setSnapshot(const SnapshotPtr& sp) {
    if (!sp) return;
    m_snap = sp;
    const MediaInfo& mi = sp->model.media;
    if (!mi.valid) {
        m_stack->setCurrentIndex(0);
        return;
    }
    const QString key = qs(sp->model.source) + "#" + QString::number(mi.revision);
    if (key != m_key) {
        m_key = key;
        rebuildSections(mi);
    }
    m_stack->setCurrentIndex(1);
    if (sp->model.live) { // no container duration / size: show reception figures instead
        m_rate->setValue(sp->live.recvBitrate > 0 ? fmtRate(sp->live.recvBitrate) : QString("-"));
        m_rate->setSub(sp->running ? "received (live)" : "received (stopped)");
        m_duration->setValue("live");
        m_duration->setSub("receiving for " + fmtDur(sp->model.wallNow).section('.', 0, 0));
    }
    updateBitstream(*sp);
}

void MediaInfoPage::rebuildSections(const MediaInfo& mi) {
    const int keepTab = m_tabs->currentIndex();
    while (m_tabs->count()) {
        QWidget* w = m_tabs->widget(0);
        m_tabs->removeTab(0);
        delete w;
    }
    m_bitstream = nullptr;
    m_bsGrid = nullptr;
    m_bsValues.clear();
    m_bsKeys.clear();

    // summary cards
    const MediaSection& g = mi.sections.front();
    auto val = [&](const char* k) {
        const MediaField* f = findField(g, k);
        return f ? qs(f->value) : QString("-");
    };
    // "MPEG-TS (MPEG-2 Transport Stream) (mpegts)" -> value "MPEG-TS", sub "MPEG-2 Transport Stream - mpegts"
    QString fmt = val("Format");
    QString id;
    int paren = fmt.lastIndexOf(" (");
    if (paren > 0 && fmt.endsWith(')')) {
        id = fmt.mid(paren + 2).chopped(1);
        fmt = fmt.left(paren);
    }
    QString longPart;
    int p2 = fmt.indexOf(" (");
    if (p2 > 0) {
        longPart = fmt.mid(p2 + 2).chopped(1);
        fmt = fmt.left(p2);
    }
    if (id.contains(',') || fmt.contains(" / ")) { // "QuickTime / MOV" (mov,mp4,...), "Matroska / WebM" -> file extension
        const QString ext = QFileInfo(qs(m_snap ? m_snap->model.source : std::string())).suffix().toLower();
        if (!ext.isEmpty() && ext.size() <= 5 && !m_snap->model.live) {
            if (longPart.isEmpty()) longPart = fmt;
            fmt = ext.toUpper();
        }
        if (id.count(',') > 1) id = id.section(',', 0, 1) + ",...";
    }
    m_format->setValue(fmt);
    m_format->setSub(longPart.isEmpty() ? id : longPart);
    QString dur = val("Duration");
    m_duration->setValue(dur == "-" ? (findField(g, "Mode") ? "live" : "-") : dur.section(" (", 0, 0));
    m_duration->setSub(findField(g, "Start time") ? "start " + val("Start time") : QString());
    QString size = val("File size");
    m_size->setValue(size.section(" (", 0, 0));
    m_size->setSub(size.contains('(') ? size.section(" (", 1).chopped(1) : (findField(g, "Mode") ? "network stream" : ""));
    m_rate->setValue(val("Overall bit rate"));
    m_rate->setSub("container");
    QString st = val("Streams");
    m_streams->setValue(st.section(' ', 0, 0));
    QStringList parts;
    for (const QString& p : st.section(" (", 1).chopped(1).split(", "))
        if (!p.endsWith(" 0")) parts << p.section(' ', -1) + " " + p.section(' ', 0, -2);
    m_streams->setSub(parts.join("  ·  "));

    // tab content: a page that only scrolls inside the tab if a section is unusually long
    auto tabPage = [](QWidget* inner) {
        auto* sa = new QScrollArea;
        sa->setWidgetResizable(true);
        sa->setFrameShape(QFrame::NoFrame);
        sa->setStyleSheet("QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; }");
        sa->setWidget(inner);
        return sa;
    };
    auto sectionCard = [&](const MediaSection& s, int columns) {
        auto* c = new Card(qs(s.title) + (s.analysed ? QStringLiteral("   \u25CF CPB analysis stream") : QString()));
        if (s.analysed) c->setStyleSheet("QFrame#card { border: 1px solid #3e8a37; }");
        auto* icon = new QLabel;
        icon->setPixmap(icons::pixmap(iconFor(s.kind), s.analysed ? theme::green : theme::textSecondary, 18));
        c->headerRight()->layout()->addWidget(icon);
        // fields (and tags) split into 'columns' key / value columns
        std::vector<std::pair<QString, QString>> rows;
        for (const auto& f : s.fields) rows.emplace_back(qs(f.key), qs(f.value));
        const int nFields = int(rows.size());
        for (const auto& f : s.tags) rows.emplace_back(qs(f.key), qs(f.value));
        auto* hl = new QHBoxLayout;
        hl->setSpacing(28);
        const int per = (int(rows.size()) + columns - 1) / std::max(1, columns);
        for (int col = 0; col < columns; ++col) {
            QGridLayout* gl = makeGrid();
            for (int i = col * per; i < std::min(int(rows.size()), (col + 1) * per); ++i)
                addRow(gl, rows[size_t(i)].first, rows[size_t(i)].second, i >= nFields);
            gl->setRowStretch(gl->rowCount(), 1);
            hl->addLayout(gl, 1);
        }
        c->body()->addLayout(hl);
        if (!s.tags.empty()) {
            auto* n = new QLabel("Grey keys are container metadata tags.");
            n->setObjectName("muted");
            c->body()->addWidget(n);
        }
        c->body()->addStretch();
        return c;
    };

    // Overview: General | Programs | Elementary stream (parsed)
    auto* ov = new QWidget;
    auto* ovl = new QHBoxLayout(ov);
    ovl->setContentsMargins(8, 8, 8, 8);
    ovl->setSpacing(10);
    auto* c1 = new QVBoxLayout;
    c1->setSpacing(10);
    for (const MediaSection& s : mi.sections)
        if (s.kind == "General") c1->addWidget(sectionCard(s, 1));
    for (const MediaSection& s : mi.sections)
        if (s.kind == "Program") c1->addWidget(sectionCard(s, 1));
    c1->addStretch();
    ovl->addLayout(c1, 1);
    m_bitstream = new Card("Elementary stream (parsed by the analyser)");
    auto* bi = new QLabel;
    bi->setPixmap(icons::pixmap("hrd", theme::green, 18));
    m_bitstream->headerRight()->layout()->addWidget(bi);
    m_bsGrid = makeGrid();
    m_bitstream->body()->addLayout(m_bsGrid);
    m_bitstream->body()->addStretch();
    ovl->addWidget(m_bitstream, 1, Qt::AlignTop);
    m_tabs->addTab(tabPage(ov), icons::icon("info"), "Overview");

    // one tab per stream
    for (const MediaSection& s : mi.sections) {
        if (s.kind == "General" || s.kind == "Program") continue;
        auto* w = new QWidget;
        auto* l = new QVBoxLayout(w);
        l->setContentsMargins(8, 8, 8, 8);
        l->addWidget(sectionCard(s, s.fields.size() + s.tags.size() > 12 ? 2 : 1));
        QString t = qs(s.title);
        t = t.section(" - ", 0, 0) + "  " + t.section(" - ", 1).section(" / ", 0, 0).section(" (", 0, 0);
        m_tabs->addTab(tabPage(w), icons::icon(iconFor(s.kind), s.analysed ? theme::green : QColor(0xc9, 0xce, 0xd6)), t);
    }
    if (keepTab >= 0 && keepTab < m_tabs->count()) m_tabs->setCurrentIndex(keepTab);
}

void MediaInfoPage::updateBitstream(const AnalysisSnapshot& s) {
    if (!m_bsGrid) return;
    const StreamModel& m = s.model;
    const SpsInfo* sps = m.activeSps();
    QList<QPair<QString, QString>> rows;
    rows << qMakePair(QString("Codec"), QString(codecName(m.codec)));
    if (sps) {
        rows << qMakePair(QString("Profile"), qs(profileName(m.codec, sps->profileIdc, sps->constraintFlags)));
        QString lvl = qs(levelName(m.codec, sps->levelIdc, sps->constraintFlags, sps->profileIdc));
        if (m.codec != Codec::H264) lvl += sps->tierHigh ? ", High tier" : ", Main tier";
        rows << qMakePair(QString("Level / tier"), lvl);
        rows << qMakePair(QString("Coded size (SPS)"), QString("%1 x %2").arg(sps->width).arg(sps->height));
        rows << qMakePair(QString("Chroma format"), chromaName(sps->chromaFormatIdc));
        rows << qMakePair(QString("Bit depth"), sps->bitDepthLuma == sps->bitDepthChroma
                                                     ? QString("%1 bit").arg(sps->bitDepthLuma)
                                                     : QString("luma %1 / chroma %2 bit").arg(sps->bitDepthLuma).arg(sps->bitDepthChroma));
        if (m.codec == Codec::H264) rows << qMakePair(QString("Coding"), QString(sps->frameMbsOnly ? "frame only (progressive)" : "field / MBAFF allowed"));
        if (sps->timingInfoPresent && sps->numUnitsInTick && sps->timeScale) {
            double fd = m.vuiFrameDuration();
            rows << qMakePair(QString("VUI timing"), QString("%1 / %2%3%4")
                                                         .arg(sps->numUnitsInTick)
                                                         .arg(sps->timeScale)
                                                         .arg(fd > 0 ? QString("  ->  %1 fps").arg(1.0 / fd, 0, 'f', 3) : QString())
                                                         .arg(sps->fixedFrameRate ? ", fixed" : ""));
        } else {
            rows << qMakePair(QString("VUI timing"), QString("not present"));
        }
        const HrdParams& h = sps->hrd;
        if (h.present) {
            QString hs = QString("NAL %1 / VCL %2 schedule(s)").arg(h.nal.size()).arg(h.vcl.size());
            const auto& sc = !h.nal.empty() ? h.nal : h.vcl;
            if (!sc.empty())
                hs += QString(" - [0] %1, CPB %2, %3").arg(fmtRate(double(sc[0].bitRate)), fmtBits(double(sc[0].cpbSize)), sc[0].cbr ? "CBR" : "VBR");
            rows << qMakePair(QString("HRD parameters"), hs);
        } else {
            rows << qMakePair(QString("HRD parameters"), QString("not present (level limits used)"));
        }
    } else {
        rows << qMakePair(QString("SPS"), QString("not received yet"));
    }
    rows << qMakePair(QString("SEI"), QString("buffering period %1, picture timing %2").arg(m.bpCount).arg(m.ptCount));
    rows << qMakePair(QString("Access units"), m.live ? QString("%1 (window %2)").arg(m.nextSerial).arg(m.aus.size())
                                                      : QString::number(m.aus.size()));
    const BitrateStats& st = s.stats;
    rows << qMakePair(QString("Pictures I / P / B"), QString("%1 / %2 / %3").arg(st.frameCount[0]).arg(st.frameCount[1]).arg(st.frameCount[2]));
    // GOP: distance between IRAP pictures
    int irapCount = 0;
    int64_t lastIrap = -1, gopSum = 0, gopMax = 0, gopN = 0;
    for (const AccessUnit& a : m.aus) {
        if (!a.irap) continue;
        ++irapCount;
        if (lastIrap >= 0) {
            int64_t d = a.index - lastIrap;
            gopSum += d;
            gopMax = std::max(gopMax, d);
            ++gopN;
        }
        lastIrap = a.index;
    }
    rows << qMakePair(QString("GOP (IRAP interval)"),
                      gopN ? QString("avg %1, max %2 pictures (%3 IRAP)").arg(double(gopSum) / gopN, 0, 'f', 1).arg(gopMax).arg(irapCount)
                           : QString("%1 IRAP picture(s)").arg(irapCount));
    if (st.durationSec > 0) {
        rows << qMakePair(QString("Elementary stream rate"), QString("%1 avg, %2 peak (1 s)").arg(fmtRate(st.avgBitrate), fmtRate(st.peakBitrate1s)));
        rows << qMakePair(QString("Rate control"), qs(st.rcMode));
        rows << qMakePair(QString("Duration (decode order)"), fmtDur(st.durationSec));
    }
    if (m.totalFillerBytes) rows << qMakePair(QString("Filler data"), QString("%1 (%2%)").arg(fmtBits(double(m.totalFillerBytes) * 8)).arg(st.fillerRatio * 100, 0, 'f', 2));
    rows << qMakePair(QString("Parameter sets"), QString::number(m.paramSets.size()) + " unique");
    if (m.timestampsRebuilt) rows << qMakePair(QString("Timestamps"), QString("DTS rebuilt from PTS (container DTS not monotonic)"));
    const DecoderInfo& d = m.decoder;
    if (d.available && !d.pixFmt.empty())
        rows << qMakePair(QString("Decoder output"), QString("%1, %2 x %3, %4 range")
                                                         .arg(qs(d.pixFmt))
                                                         .arg(d.width)
                                                         .arg(d.height)
                                                         .arg(d.fullRange ? "full" : "limited"));

    // update in place; rebuild the rows only when the set of keys changes
    QStringList keys;
    for (const auto& r : rows) keys << r.first;
    if (keys != m_bsKeys) {
        m_bsKeys = keys;
        while (QLayoutItem* it = m_bsGrid->takeAt(0)) {
            delete it->widget();
            delete it;
        }
        m_bsValues.clear();
        for (const auto& r : rows) {
            addRow(m_bsGrid, r.first, r.second);
            m_bsValues.insert(r.first, qobject_cast<QLabel*>(m_bsGrid->itemAtPosition(m_bsGrid->rowCount() - 1, 1)->widget()));
        }
        return;
    }
    for (const auto& r : rows) {
        QLabel* v = m_bsValues.value(r.first);
        if (v && v->text() != r.second) v->setText(r.second);
    }
}

QString MediaInfoPage::reportText() const {
    if (!m_snap) return {};
    QString out = qs(m_snap->model.media.text());
    if (m_bsGrid) {
        out += "Elementary stream (parsed by the analyser)\n";
        for (int r = 0; r < m_bsGrid->rowCount(); ++r) {
            auto* k = m_bsGrid->itemAtPosition(r, 0);
            auto* v = m_bsGrid->itemAtPosition(r, 1);
            if (!k || !v) continue;
            auto* kl = qobject_cast<QLabel*>(k->widget());
            auto* vl = qobject_cast<QLabel*>(v->widget());
            if (kl && vl) out += QString("  %1 : %2\n").arg(kl->text().leftJustified(24), vl->text());
        }
    }
    return out;
}
