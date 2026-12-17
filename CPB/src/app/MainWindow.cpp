#include "MainWindow.h"
#include "AnalysisDialog.h"
#include "Icons.h"
#include "MediaInfoPage.h"
#include "PictureDock.h"
#include "Pages.h"
#include "PlayerPage.h"
#include "Theme.h"
#include "Widgets.h"

#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QPainter>
#include <QSettings>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QResizeEvent>
#include <QScrollArea>
#include <QPushButton>
#include <QSignalBlocker>
#include <QScreen>
#include <QShortcut>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>
#include <QUrl>

#include <cstdio>

// Page container: the page always gets the full visible size (pages are laid out to fit, no page scrolling);
// only if the window is smaller than the page's minimum size does a scrollbar appear as a fallback.
// (QScrollArea::widgetResizable would size pages by their preferred height-for-width - wrapped labels -
//  and show scrollbars although the page fits.)
class PageScroll : public QScrollArea {
public:
    PageScroll() { setWidgetResizable(false); }

protected:
    void resizeEvent(QResizeEvent* e) override {
        QScrollArea::resizeEvent(e);
        fit();
    }
    bool viewportEvent(QEvent* e) override {
        if (e->type() == QEvent::LayoutRequest) fit();
        return QScrollArea::viewportEvent(e);
    }
    bool event(QEvent* e) override {
        if (e->type() == QEvent::LayoutRequest) fit();
        return QScrollArea::event(e);
    }

private:
    void fit() {
        if (QWidget* w = widget()) {
            const QSize min = w->minimumSizeHint().expandedTo(w->minimumSize());
            const QSize target = maximumViewportSize().expandedTo(min);
            if (w->size() != target) w->resize(target);
        }
    }
};

static const struct {
    const char* icon;
    const char* title;
} kPages[] = {
    {"dashboard", "Dashboard"}, {"source", "Source"},   {"info", "Media Info"},
    {"network", "Live Monitor"}, {"play", "Player"},
    {"buffer", "CPB Buffer"},   {"bitrate", "Bitrate"},
    {"timing", "AU Timing"},    {"hrd", "HRD / VUI"},   {"sei", "SEI Messages"},  {"conformance", "Conformance"},
    {"decoder", "Decoder"},
};

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle("CPB Analyzer");
    setWindowIcon(QIcon(icons::pixmap("logo", QColor(), 64)));
    setAcceptDrops(true);
    resize(1500, 940);

    auto* central = new QWidget;
    central->setObjectName("central");
    auto* outer = new QVBoxLayout(central);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // ---- top bar
    auto* top = new QWidget;
    top->setObjectName("topBar");
    top->setFixedHeight(46);
    auto* tl = new QHBoxLayout(top);
    tl->setContentsMargins(12, 0, 12, 0);
    tl->setSpacing(6);
    auto* logo = new QLabel;
    logo->setPixmap(icons::pixmap("logo", QColor(), 24));
    auto* app = new QLabel("CPB Analyzer");
    app->setObjectName("appTitle");
    auto* sep = new QFrame;
    sep->setFrameShape(QFrame::VLine);
    sep->setStyleSheet("color:#2c3037;");
    m_pageTitle = new QLabel("Dashboard");
    m_pageTitle->setObjectName("pageTitle");
    tl->addWidget(logo);
    tl->addWidget(app);
    tl->addSpacing(40);
    tl->addWidget(sep);
    tl->addWidget(m_pageTitle);
    tl->addStretch();
    m_dotHrd = new StatusDot("HRD");
    m_dotBp = new StatusDot("Buffering period");
    m_dotPt = new StatusDot("Picture timing");
    m_dotConf = new StatusDot("Conformance");
    for (auto* d : {m_dotHrd, m_dotBp, m_dotPt, m_dotConf}) tl->addWidget(d);
    tl->addSpacing(12);
    m_dockBtn = new QPushButton(icons::icon("decoder"), " Picture");
    m_dockBtn->setCheckable(true);
    m_dockBtn->setChecked(true);
    m_dockBtn->setToolTip("Picture viewer: shows the decoded picture of the access unit you select in a graph\n"
                          "(dockable - drag its title bar to float it or dock it on another side)");
    tl->addWidget(m_dockBtn);
    tl->addSpacing(8);
    auto* sl = new QLabel("Schedule");
    sl->setObjectName("muted");
    tl->addWidget(sl);
    m_schedCombo = new QComboBox;
    m_schedCombo->setMinimumWidth(260);
    m_schedCombo->addItem("NAL HRD  [0]");
    tl->addWidget(m_schedCombo);
    outer->addWidget(top);

    // ---- body
    auto* body = new QHBoxLayout;
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    m_sidebar = new QListWidget;
    m_sidebar->setObjectName("sidebar");
    m_sidebar->setFixedWidth(230);
    m_sidebar->setIconSize(QSize(20, 20));
    m_sidebar->setFocusPolicy(Qt::NoFocus);
    m_sidebar->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    // grouped in workflow order: open -> overview -> buffer analysis -> bitstream syntax -> verification
    static const struct {
        int page; // -1 = section header
        const char* header;
    } kSidebar[] = {
        {-1, "INPUT"},           {pageidx::Source, nullptr},  {pageidx::MediaInfo, nullptr},
        {-1, "OVERVIEW"},        {pageidx::Dashboard, nullptr}, {pageidx::Player, nullptr}, {pageidx::Live, nullptr},
        {-1, "BUFFER ANALYSIS"}, {pageidx::Cpb, nullptr},     {pageidx::Bitrate, nullptr}, {pageidx::Timing, nullptr},
        {-1, "BITSTREAM"},       {pageidx::Hrd, nullptr},     {pageidx::Sei, nullptr},
        {-1, "VERIFICATION"},    {pageidx::Conformance, nullptr}, {pageidx::Decoder, nullptr},
    };
    for (const auto& e : kSidebar) {
        QListWidgetItem* it;
        if (e.page < 0) {
            it = new QListWidgetItem(e.header);
            it->setFlags(Qt::NoItemFlags); // not selectable; arrow keys skip it
            QFont f = it->font();
            f.setPointSizeF(f.pointSizeF() * 0.78);
            f.setBold(true);
            f.setLetterSpacing(QFont::AbsoluteSpacing, 1.2);
            it->setFont(f);
            it->setData(Qt::UserRole, -1);
        } else {
            it = new QListWidgetItem(icons::icon(kPages[e.page].icon), QString("  ") + kPages[e.page].title);
            it->setData(Qt::UserRole, e.page);
        }
        m_sidebar->addItem(it);
    }
    body->addWidget(m_sidebar);

    m_stack = new QStackedWidget;
    auto* dash = new DashboardPage;
    m_source = new SourcePage;
    m_cpb = new CpbPage;
    m_live = new LivePage;
    m_player = new PlayerPage;
    m_media = new MediaInfoPage;
    m_pages = {dash, m_source, m_media, m_live, m_player, m_cpb, new BitratePage, new TimingPage, new HrdPage, new SeiPage, new ConformancePage, new DecoderPage};
    m_pageSnap.resize(m_pages.size());
    for (Page* p : m_pages) {
        // pages are laid out to fit the window (no page scrolling); the scroll area only shows a scrollbar
        // as a fallback when the window is made smaller than a page can shrink (small laptop screens)
        auto* sa = new PageScroll;
        sa->setFrameShape(QFrame::NoFrame);
        sa->viewport()->setObjectName("pageViewport");
        p->setObjectName("page"); // dark page background (QScrollArea > QWidget > QWidget#page)
        p->setAttribute(Qt::WA_StyledBackground, true);
        sa->setWidget(p);
        m_stack->addWidget(sa);
    }
    body->addWidget(m_stack, 1);
    outer->addLayout(body, 1);
    setCentralWidget(central);
    // ---- picture viewer dock (decoded picture of the selected AU next to the CPB graphs)
    m_dock = new PictureDock(this);
    addDockWidget(Qt::RightDockWidgetArea, m_dock);
    m_dock->hide();
    for (Page* pg : m_pages)
        connect(pg, &Page::auSelected, this, [this](qint64 serial) {
            if (!m_dockBtn->isChecked()) return;
            if (!m_dock->isVisible()) {
                m_dock->show();
                if (!m_dock->isFloating()) {
                    resizeDocks({m_dock}, {qMax(420, width() / 3)}, Qt::Horizontal);
                } else if (QScreen* scr = m_dock->screen()) {
                    // a floating viewer restored from a previous session (other monitor / resolution)
                    // must stay fully on screen
                    const QRect avail = scr->availableGeometry();
                    QRect fr = m_dock->frameGeometry();
                    const QSize extra = fr.size() - m_dock->size();
                    QSize sz = m_dock->size().boundedTo(avail.size() - extra);
                    m_dock->resize(sz);
                    fr = m_dock->frameGeometry();
                    QPoint p = fr.topLeft();
                    p.setX(qBound(avail.left(), p.x(), avail.right() - fr.width() + 1));
                    p.setY(qBound(avail.top(), p.y(), avail.bottom() - fr.height() + 1));
                    m_dock->move(p);
                }
            }
            m_dock->showAu(serial);
        });
    connect(m_dock, &PictureDock::auStepped, this, [this](qint64 serial) {
        if (Page* pg = m_pages.value(m_stack->currentIndex())) pg->selectAuSerial(serial);
    });
    connect(m_dockBtn, &QPushButton::toggled, this, [this](bool on) {
        if (!on) m_dock->hide();
        else if (m_dock->currentSerial() >= 0) m_dock->show();
    });
    connect(m_dock, &PictureDock::closedByUser, this, [this]() {
        // the dock's X button turns the viewer off; the "Picture" button turns it on again
        QSignalBlocker b(m_dockBtn);
        m_dockBtn->setChecked(false);
    });
    {
        QSettings st;
        restoreState(st.value("windowState").toByteArray());
        m_dock->hide(); // shown again on the first selection
    }

    m_dropOverlay = new DropOverlay(central);
    m_dropOverlay->hide();
    connect(m_dropOverlay, &DropOverlay::dropped, this, &MainWindow::openDropped);
    qApp->installEventFilter(this); // file drops anywhere in the window (also over line edits / tables)

    // ---- status bar
    m_status = new QLabel;
    m_busy = new QProgressBar;
    m_busy->setRange(0, 0);
    m_busy->setFixedWidth(120);
    m_busy->setMaximumHeight(8);
    m_busy->setTextVisible(false);
    m_busy->hide();
    m_statusRight = new QLabel(QString::fromStdString(cpb::AnalysisSession::ffmpegVersion()) + "  ·  v" +
                               QApplication::applicationVersion());
    statusBar()->addWidget(m_status, 1);
    statusBar()->addPermanentWidget(m_busy);
    statusBar()->addPermanentWidget(m_statusRight);
    m_status->setText(QStringLiteral("<span style='color:#6b737d'>●</span> Ready - open a file or network stream (Ctrl+O)"));

    // ---- wiring
    connect(m_sidebar, &QListWidget::currentRowChanged, this, [this](int row) {
        QListWidgetItem* it = m_sidebar->item(row);
        if (it && it->data(Qt::UserRole).toInt() >= 0) showPage(it->data(Qt::UserRole).toInt());
    });
    showPage(pageidx::Source);
    connect(dash, &DashboardPage::navigate, this, &MainWindow::showPage);
    connect(m_source, &SourcePage::startRequested, this, [this](const cpb::SourceOptions& o) {
        m_ctrl.start(o);
        showPage(landingPage(o.url));
    });
    connect(m_source, &SourcePage::stopRequested, &m_ctrl, &AnalyzerController::stop);
    auto applyCfg = [this](const cpb::CpbConfig& c) {
        m_cpb->setConfig(c);
        m_live->setConfig(c);
        m_ctrl.setConfig(c);
    };
    connect(m_cpb, &CpbPage::configChanged, this, applyCfg);
    connect(m_live, &LivePage::configChanged, this, applyCfg);
    connect(m_live, &LivePage::stopRequested, &m_ctrl, &AnalyzerController::stop);
    connect(&m_ctrl, &AnalyzerController::started, this, [this](const QString& src) {
        m_source->setRunning(true);
        m_player->setSource(src, cpb::AnalysisSession::isNetworkUrl(src.toStdString()));
        m_media->clearMedia();
        m_dock->setSource(src, cpb::AnalysisSession::isNetworkUrl(src.toStdString()));
        m_pageSnap[pageidx::MediaInfo].reset();
        m_busy->show();
        const bool network = cpb::AnalysisSession::isNetworkUrl(src.toStdString());
        m_busy->setRange(0, network ? 0 : 1000);
        m_busy->setValue(0);
        m_cancelled = false;
        if (!network) m_progress->begin(src); // modal progress for local media
        m_status->setText(QStringLiteral("<span style='color:#e3c14b'>●</span> Analysing ") + src.toHtmlEscaped());
        m_schedKey.clear();
    });
    m_progress = new AnalysisDialog(&m_ctrl, this);
    connect(m_progress, &AnalysisDialog::cancelRequested, this, [this]() {
        const auto pr = m_ctrl.progress();
        m_cancelPct = pr.fileSize > 0 && pr.filePos >= 0 ? 100.0 * double(pr.filePos) / double(pr.fileSize) : -1;
        m_cancelled = true;
        m_ctrl.stop();
    });
    connect(&m_ctrl, &AnalyzerController::updated, this, &MainWindow::onUpdated);
    connect(&m_ctrl, &AnalyzerController::finished, this, &MainWindow::onFinished);
    connect(&m_ctrl, &AnalyzerController::failed, this, [this](const QString& msg) {
        QMessageBox::warning(this, "CPB Analyzer", msg);
    });
    connect(m_schedCombo, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
        QVariant d = m_schedCombo->itemData(idx);
        if (!d.isValid()) return;
        cpb::CpbConfig c = m_ctrl.config();
        int code = d.toInt();
        c.useNal = code < 100;
        c.schedSelIdx = code % 100;
        c.overrideParams = false;
        m_cpb->setConfig(c);
        m_live->setConfig(c);
        m_ctrl.setConfig(c);
    });
    auto* sc = new QShortcut(QKeySequence::Open, this);
    connect(sc, &QShortcut::activated, this, &MainWindow::browseFile);
    connect(m_media, &MediaInfoPage::browseRequested, this, &MainWindow::browseFile);
}

void MainWindow::showPage(int i) {
    if (i < 0 || i >= m_pages.size()) return;
    const int row = rowForPage(i);
    if (m_sidebar->currentRow() != row) m_sidebar->setCurrentRow(row);
    m_stack->setCurrentIndex(i);
    m_pageTitle->setText(kPages[i].title);
    refreshPage(i);
}

void MainWindow::refreshPage(int i) {
    if (!m_last || i < 0 || i >= m_pages.size() || m_pageSnap[i] == m_last) return;
    m_pageSnap[i] = m_last;
    QElapsedTimer t;
    t.start();
    m_pages[i]->setSnapshot(m_last);
    m_lastRefreshMs = t.elapsed();
    if (qEnvironmentVariableIsSet("CPB_PROFILE"))
        std::fprintf(stderr, "[profile]   page %d refresh %lld ms\n", i, t.elapsed());
}

void MainWindow::openPath(const QString& path) { m_source->openFile(path); }
void MainWindow::setDecode(bool on) { m_source->setDecode(on); }

void MainWindow::openUrl(const QString& url) {
    cpb::SourceOptions o;
    o.url = url.toUtf8().toStdString();
    const int target = landingPage(o.url);
    m_ctrl.start(o);
    showPage(target);
}

void MainWindow::updateScheduleCombo(const SnapshotPtr& s) {
    const cpb::SpsInfo* sps = s->model.activeSps();
    QString key;
    QList<QPair<QString, int>> items;
    if (sps && sps->hrd.present) {
        for (size_t i = 0; i < sps->hrd.nal.size(); ++i)
            items << qMakePair(QString("NAL HRD [%1]  %2 / %3").arg(i).arg(fmtRate(double(sps->hrd.nal[i].bitRate)), fmtBits(double(sps->hrd.nal[i].cpbSize))), int(i));
        for (size_t i = 0; i < sps->hrd.vcl.size(); ++i)
            items << qMakePair(QString("VCL HRD [%1]  %2 / %3").arg(i).arg(fmtRate(double(sps->hrd.vcl[i].bitRate)), fmtBits(double(sps->hrd.vcl[i].cpbSize))), 100 + int(i));
    }
    for (const auto& it : items) key += it.first + ";";
    if (items.isEmpty()) key = "none";
    if (key == m_schedKey) return;
    m_schedKey = key;
    m_schedCombo->clear();
    if (items.isEmpty()) {
        m_schedCombo->addItem("No HRD in stream - level limits");
        return;
    }
    for (const auto& it : items) m_schedCombo->addItem(it.first, it.second);
    const auto& c = m_ctrl.config();
    int want = (c.useNal ? 0 : 100) + c.schedSelIdx;
    int idx = m_schedCombo->findData(want);
    m_schedCombo->setCurrentIndex(idx >= 0 ? idx : 0);
}

void MainWindow::onUpdated(const SnapshotPtr& s) {
    if (!s) return;
    m_last = s;
    m_dock->setSnapshot(s);
    refreshPage(m_stack->currentIndex()); // only the visible page is redrawn (others on demand)
    updateScheduleCombo(s);
    const auto& m = s->model;
    const cpb::SpsInfo* sps = m.activeSps();
    m_dotHrd->setState(sps ? (sps->hrd.present ? 1 : 2) : 0);
    m_dotBp->setState(m.bpCount ? 1 : (m.aus.empty() ? 0 : 2));
    m_dotPt->setState(m.ptCount ? 1 : (m.aus.empty() ? 0 : 2));
    int fails = 0, warns = 0;
    for (const auto& c : s->checks) {
        if (c.status == cpb::CheckStatus::Fail) ++fails;
        if (c.status == cpb::CheckStatus::Warn) ++warns;
    }
    m_dotConf->setState(m.aus.empty() ? 0 : fails ? 3 : warns ? 2 : 1);
    QString info = QString("%1  ·  %2 AUs  ·  %3 MB")
                       .arg(QString(cpb::codecName(m.codec)))
                       .arg(m.aus.size())
                       .arg(double(m.totalBytes) / 1e6, 0, 'f', 2);
    if (s->running && m.live)
        m_status->setText(QString("<span style='color:#e5534b'>●</span> LIVE  ·  %1  ·  recv %2  ·  CPB %3%  ·  "
                                  "underflow %4 / overflow %5  ·  jitter %6 ms")
                              .arg(info, fmtRate(s->live.recvBitrate))
                              .arg(s->live.cpbNowFrac * 100, 0, 'f', 0)
                              .arg(s->totalUnderflows)
                              .arg(s->totalOverflows)
                              .arg(s->live.jitterMs, 0, 'f', 2));
    else if (s->running) {
        const auto pr = m_ctrl.progress();
        QString pct;
        if (pr.fileSize > 0 && pr.filePos >= 0) {
            m_busy->setValue(int(1000.0 * double(pr.filePos) / double(pr.fileSize)));
            pct = QString("%1%  ·  ").arg(100.0 * double(pr.filePos) / double(pr.fileSize), 0, 'f', 0);
        }
        m_status->setText(QStringLiteral("<span style='color:#e3c14b'>●</span> Analysing  ·  ") + pct + info);
    }
}

void MainWindow::onFinished(const SnapshotPtr& s) {
    m_source->setRunning(false);
    m_busy->hide();
    m_progress->end();
    if (!s) return;
    const auto& m = s->model;
    bool ok = m.error.empty() && !m.aus.empty() && !m_cancelled;
    QString c = ok ? "#6cc24a" : (m.aus.empty() ? "#e5534b" : "#e3c14b");
    QString text = m.aus.empty() ? QString::fromStdString(m.error)
                                 : QString("%1  ·  %2 AUs  ·  %3 MB  ·  %4 underflow / %5 overflow%6")
                                       .arg(QString(cpb::codecName(m.codec)))
                                       .arg(m.aus.size())
                                       .arg(double(m.totalBytes) / 1e6, 0, 'f', 2)
                                       .arg(s->cpb.underflows)
                                       .arg(s->cpb.overflows)
                                       .arg(m.error.empty() ? "" : "  ·  " + QString::fromStdString(m.error));
    if (m_cancelled && !m.aus.empty())
        text += m_cancelPct >= 0 ? QString("  ·  stopped by user at %1% - partial result").arg(m_cancelPct, 0, 'f', 0)
                                 : QString("  ·  stopped by user - partial result");
    m_cancelled = false;
    m_status->setText(QString("<span style='color:%1'>●</span> ").arg(c) + text.toHtmlEscaped());
    if (m_shotOnFinish) QTimer::singleShot(600, this, &MainWindow::takeScreenshot);
}

void MainWindow::autoPlay() {
    showPage(pageidx::Player);
    m_player->play();
}

void MainWindow::screenshotAfter(const QString& path, int page, int ms) {
    m_shotPath = path;
    m_shotPage = page;
    QTimer::singleShot(ms, this, &MainWindow::takeScreenshot);
}

void MainWindow::takeScreenshot() {
    if (m_shotPage >= 0) showPage(m_shotPage);
    QTimer::singleShot(400, this, [this]() {
        grab().save(m_shotPath);
        QApplication::quit();
    });
}

// ------------------------------------------------------------ drag & drop

static bool isStreamUrl(const QUrl& u) {
    static const QStringList schemes = {"rtp", "udp", "rtsp", "rtsps", "srt", "http", "https", "rtmp", "tcp"};
    return u.isValid() && schemes.contains(u.scheme().toLower());
}

// First droppable item: local file (not a directory) or a network stream URL.
static QString droppedTarget(const QMimeData* md) {
    if (!md) return {};
    if (md->hasUrls()) {
        for (const QUrl& u : md->urls()) {
            if (u.isLocalFile()) {
                QFileInfo fi(u.toLocalFile());
                if (fi.isFile()) return fi.absoluteFilePath();
            } else if (isStreamUrl(u)) {
                return u.toString();
            }
        }
    }
    if (md->hasText()) {
        QUrl u(md->text().trimmed());
        if (isStreamUrl(u)) return u.toString();
    }
    return {};
}

DropOverlay::DropOverlay(QWidget* parent) : QWidget(parent) {
    setAcceptDrops(true);
    setAttribute(Qt::WA_NoSystemBackground);
}

void DropOverlay::showFor(const QString& target) {
    m_target = target;
    setGeometry(parentWidget()->rect());
    raise();
    show();
    update();
}

void DropOverlay::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), QColor(10, 12, 16, 205));
    QRectF box = QRectF(rect()).adjusted(40, 40, -40, -40);
    QPen pen(theme::green, 3, Qt::DashLine);
    p.setPen(pen);
    p.setBrush(QColor(108, 194, 74, 18));
    p.drawRoundedRect(box, 18, 18);
    const bool url = !QFileInfo(m_target).isAbsolute();
    QPixmap ic = icons::pixmap(url ? "network" : "source", theme::green, 72);
    QPointF c = box.center();
    p.drawPixmap(QPointF(c.x() - 36, c.y() - 110), ic);
    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 1.9);
    f.setBold(true);
    p.setFont(f);
    p.setPen(theme::textPrimary);
    p.drawText(QRectF(box.left(), c.y() - 26, box.width(), 44), Qt::AlignCenter, url ? "Drop to receive stream" : "Drop to analyse");
    QFont f2 = font();
    f2.setPointSizeF(f2.pointSizeF() * 1.15);
    p.setFont(f2);
    p.setPen(theme::textSecondary);
    QString name = url ? m_target : QFileInfo(m_target).fileName();
    p.drawText(QRectF(box.left() + 20, c.y() + 24, box.width() - 40, 30), Qt::AlignCenter,
               p.fontMetrics().elidedText(name, Qt::ElideMiddle, int(box.width()) - 60));
    p.setPen(theme::textMuted);
    p.drawText(QRectF(box.left(), c.y() + 56, box.width(), 26), Qt::AlignCenter,
               "media info, CPB buffer, HRD / SEI, conformance and playback");
}

void DropOverlay::dragEnterEvent(QDragEnterEvent* e) {
    if (!droppedTarget(e->mimeData()).isEmpty()) e->acceptProposedAction();
    else hide();
}

void DropOverlay::dragMoveEvent(QDragMoveEvent* e) { e->acceptProposedAction(); }

void DropOverlay::dragLeaveEvent(QDragLeaveEvent*) { hide(); }

void DropOverlay::dropEvent(QDropEvent* e) {
    hide();
    QString t = droppedTarget(e->mimeData());
    if (t.isEmpty()) return;
    e->acceptProposedAction();
    emit dropped(t);
}

bool MainWindow::eventFilter(QObject* obj, QEvent* ev) {
    const QEvent::Type t = ev->type();
    if ((t == QEvent::DragEnter || t == QEvent::DragMove || t == QEvent::Drop) && obj != m_dropOverlay) {
        auto* w = qobject_cast<QWidget*>(obj);
        if (w && w->window() == this) {
            // handled here for every child so line edits / tables never consume a dropped file
            auto* e = static_cast<QDropEvent*>(ev);
            const QString target = droppedTarget(e->mimeData());
            if (!target.isEmpty()) {
                e->acceptProposedAction();
                if (t == QEvent::Drop) {
                    m_dropOverlay->hide();
                    openDropped(target);
                } else if (!m_dropOverlay->isVisible()) {
                    m_dropOverlay->showFor(target); // the overlay receives the following events
                }
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(obj, ev);
}

void MainWindow::dragEnterEvent(QDragEnterEvent* e) {
    QString t = droppedTarget(e->mimeData());
    if (t.isEmpty()) return;
    e->acceptProposedAction();
    m_dropOverlay->showFor(t);
}

void MainWindow::dropEvent(QDropEvent* e) {
    QString t = droppedTarget(e->mimeData());
    if (t.isEmpty()) return;
    e->acceptProposedAction();
    openDropped(t);
}

void MainWindow::resizeEvent(QResizeEvent* e) {
    QMainWindow::resizeEvent(e);
    if (m_dropOverlay && m_dropOverlay->isVisible()) m_dropOverlay->setGeometry(m_dropOverlay->parentWidget()->rect());
}

void MainWindow::openDropped(const QString& target) {
    if (!QFileInfo(target).isAbsolute()) { // network URL
        m_source->setUrl(target);
        openUrl(target);
        return;
    }
    m_source->openFile(target); // page chosen by landingPage()
    m_status->setText(QStringLiteral("<span style='color:#e3c14b'>●</span> Opened by drag & drop: ") +
                      QFileInfo(target).fileName().toHtmlEscaped());
}

void MainWindow::browseFile() {
    QSettings st;
    QString f = QFileDialog::getOpenFileName(
        this, "Open media file", st.value("lastDir").toString(),
        "Video streams (*.ts *.m2ts *.mts *.trp *.mp4 *.m4v *.mov *.mkv *.webm *.flv *.264 *.h264 *.avc *.jsv "
        "*.265 *.h265 *.hevc *.bin *.266 *.h266 *.vvc *.sdp);;All files (*)");
    if (f.isEmpty()) return;
    st.setValue("lastDir", QFileInfo(f).absolutePath());
    m_source->openFile(f);
}

int MainWindow::rowForPage(int page) const {
    for (int r = 0; r < m_sidebar->count(); ++r)
        if (m_sidebar->item(r)->data(Qt::UserRole).toInt() == page) return r;
    return -1;
}

// One rule for every way of opening an input (Source page, Ctrl+O, drag & drop, command line):
// network streams -> Live Monitor; files -> Dashboard when coming from Source / Live Monitor,
// otherwise stay on the current analysis page (e.g. Player, CPB Buffer, Media Info).
int MainWindow::landingPage(const std::string& url) const {
    if (cpb::AnalysisSession::isNetworkUrl(url)) return pageidx::Live;
    const int cur = m_stack->currentIndex();
    return (cur == pageidx::Source || cur == pageidx::Live) ? pageidx::Dashboard : cur;
}

void MainWindow::closeEvent(QCloseEvent* e) {
    QSettings().setValue("windowState", saveState());
    m_ctrl.stop();
    e->accept();
}

// ------------------------------------------------------------ soak test (diagnostics)

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
#else
#include <QFile>
#endif

// working set / private bytes of this process in MB
static void processMemory(double& rssMb, double& privateMb) {
    rssMb = privateMb = -1;
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof pmc)) {
        rssMb = double(pmc.WorkingSetSize) / 1048576.0;
        privateMb = double(pmc.PrivateUsage) / 1048576.0;
    }
#else
    QFile f("/proc/self/status");
    if (f.open(QIODevice::ReadOnly)) {
        for (const QByteArray& line : f.readAll().split('\n')) {
            const QList<QByteArray> w = line.simplified().split(' ');
            if (w.size() >= 2 && w[0] == "VmRSS:") rssMb = w[1].toDouble() / 1024.0;
            if (w.size() >= 2 && w[0] == "RssAnon:") privateMb = w[1].toDouble() / 1024.0;
        }
    }
#endif
}

void MainWindow::startSoak(const QString& dir, int intervalSec) {
    m_soakDir = dir;
    QDir().mkpath(dir);
    QDir().mkpath(dir + "/hourly");
    m_soakClock = new QElapsedTimer;
    m_soakClock->start();
    QFile f(dir + "/soak.csv");
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        f.write("time_s,rss_mb,private_mb,aus_total,aus_window,recv_mbps,cpb_pct,underflow_total,overflow_total,"
                "rtp_lost,cc_errors,decoded,decode_errors,thumbs,events,running,refresh_ms\n");
    QFile g(dir + "/pages.csv");
    if (g.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        g.write("time_s,page,changed_pct,refresh_ms\n");
    auto* t = new QTimer(this);
    t->setInterval(std::max(2, intervalSec) * 1000);
    connect(t, &QTimer::timeout, this, &MainWindow::soakTick);
    t->start();
    auto* p = new QTimer(this);
    p->setInterval(15000); // one page every 15 s: every page about every 3 minutes
    connect(p, &QTimer::timeout, this, &MainWindow::soakPageStep);
    p->start();
}

void MainWindow::soakTick() {
    double rss, priv;
    processMemory(rss, priv);
    const SnapshotPtr s = m_last;
    QString line = QString::number(m_soakClock->elapsed() / 1000.0, 'f', 1) + "," + QString::number(rss, 'f', 1) + "," +
                   QString::number(priv, 'f', 1);
    if (s) {
        const auto& m = s->model;
        line += QString(",%1,%2,%3,%4,%5,%6,%7,%8,%9,%10,%11,%12,%13,%14")
                    .arg(m.nextSerial)
                    .arg(m.aus.size())
                    .arg(s->live.recvBitrate / 1e6, 0, 'f', 3)
                    .arg(s->live.cpbNowFrac * 100, 0, 'f', 1)
                    .arg(s->totalUnderflows)
                    .arg(s->totalOverflows)
                    .arg(m.transport.rtpLost)
                    .arg(m.transport.ccErrors)
                    .arg(m.decoder.framesOut)
                    .arg(m.decoder.decodeErrors)
                    .arg(m.decoder.thumbs ? qulonglong(m.decoder.thumbs->count()) : 0ULL)
                    .arg(s->events.size())
                    .arg(s->running ? 1 : 0)
                    .arg(m_lastRefreshMs);
    }
    QFile f(m_soakDir + "/soak.csv");
    if (f.open(QIODevice::Append | QIODevice::Text)) f.write((line + "\n").toUtf8());
}

void MainWindow::soakPageStep() {
    m_soakPage = (m_soakPage + 1) % int(m_pages.size());
    const int page = m_soakPage;
    showPage(page);
    // capture after the page had a few updates
    QTimer::singleShot(4000, this, [this, page]() {
        if (m_stack->currentIndex() != page) return;
        QImage img = grab().toImage().convertToFormat(QImage::Format_RGB32);
        double changed = -1;
        const QImage& prev = m_soakPrev[page];
        if (prev.size() == img.size()) {
            // page area only (status bar / clock-like texts excluded by the 2-level threshold)
            qint64 diff = 0, total = 0;
            const QRect area = m_stack->geometry().translated(m_stack->parentWidget()->mapTo(this, QPoint(0, 0)));
            for (int y = area.top(); y <= area.bottom() && y < img.height(); y += 2) {
                const QRgb* a = reinterpret_cast<const QRgb*>(img.constScanLine(y));
                const QRgb* b = reinterpret_cast<const QRgb*>(prev.constScanLine(y));
                for (int x = area.left(); x <= area.right() && x < img.width(); x += 2) {
                    ++total;
                    if (std::abs(qGray(a[x]) - qGray(b[x])) > 6) ++diff;
                }
            }
            changed = total ? 100.0 * double(diff) / double(total) : 0;
        }
        m_soakPrev[page] = img;
        const QString name = QString(kPages[page].title).replace(' ', '_').replace('/', '_');
        img.save(QString("%1/p%2_%3.png").arg(m_soakDir).arg(page, 2, 10, QChar('0')).arg(name));
        const int hour = int(m_soakClock->elapsed() / 3600000);
        const QString hourly = QString("%1/hourly/h%2_p%3_%4.png").arg(m_soakDir).arg(hour).arg(page, 2, 10, QChar('0')).arg(name);
        if (!QFileInfo::exists(hourly)) img.save(hourly);
        QFile f(m_soakDir + "/pages.csv");
        if (f.open(QIODevice::Append | QIODevice::Text))
            f.write(QString("%1,%2,%3,%4\n")
                        .arg(m_soakClock->elapsed() / 1000.0, 0, 'f', 1)
                        .arg(name)
                        .arg(changed, 0, 'f', 2)
                        .arg(m_lastRefreshMs)
                        .toUtf8());
    });
}
