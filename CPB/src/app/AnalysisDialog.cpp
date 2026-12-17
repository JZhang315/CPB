#include "AnalysisDialog.h"
#include "AnalyzerController.h"
#include "Theme.h"

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

static QString hms(double s) {
    if (!(s >= 0) || !std::isfinite(s)) return "-";
    qint64 t = qint64(std::llround(s));
    return t >= 3600 ? QString("%1:%2:%3").arg(t / 3600).arg((t / 60) % 60, 2, 10, QChar('0')).arg(t % 60, 2, 10, QChar('0'))
                     : QString("%1:%2").arg(t / 60).arg(t % 60, 2, 10, QChar('0'));
}

static QString bytesText(double b) {
    if (b >= 1e9) return QString::number(b / 1e9, 'f', 2) + " GB";
    if (b >= 1e6) return QString::number(b / 1e6, 'f', 1) + " MB";
    return QString::number(b / 1e3, 'f', 0) + " kB";
}

AnalysisDialog::AnalysisDialog(AnalyzerController* ctrl, QWidget* parent) : QDialog(parent), m_ctrl(ctrl) {
    setWindowTitle("Analysing media - CPB Analyzer");
    setModal(true);
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setObjectName("analysisDialog");
    setStyleSheet("QDialog#analysisDialog { background: #1b1e24; border: 1px solid #3a404a; }"
                  "QProgressBar { background: #0f1115; border: 1px solid #2c3037; border-radius: 4px; height: 14px; text-align: center; color: #e6e9ee; }"
                  "QProgressBar::chunk { background: #4a80d8; border-radius: 3px; }");
    setMinimumWidth(520);
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(20, 18, 20, 16);
    v->setSpacing(10);
    m_title = new QLabel("Analysing media");
    m_title->setStyleSheet("font-size: 13pt; font-weight: 600;");
    m_file = new QLabel;
    m_file->setObjectName("muted");
    m_file->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_bar = new QProgressBar;
    m_bar->setRange(0, 1000);
    m_bar->setFormat("%p%");
    m_detail = new QLabel;
    m_eta = new QLabel;
    m_eta->setObjectName("muted");
    v->addWidget(m_title);
    v->addWidget(m_file);
    v->addSpacing(4);
    v->addWidget(m_bar);
    v->addWidget(m_detail);
    v->addWidget(m_eta);
    auto* h = new QHBoxLayout;
    auto* hint = new QLabel("Pages fill in as the analysis progresses.");
    hint->setObjectName("muted");
    h->addWidget(hint, 1);
    m_bg = new QPushButton("Run in background");
    m_bg->setToolTip("Close this dialog and keep analysing; progress stays visible in the status bar");
    m_cancel = new QPushButton("Cancel");
    m_cancel->setToolTip("Stop the analysis; the part analysed so far is kept");
    h->addWidget(m_bg);
    h->addWidget(m_cancel);
    v->addSpacing(6);
    v->addLayout(h);
    connect(m_bg, &QPushButton::clicked, this, [this]() {
        m_background = true;
        hide();
    });
    connect(m_cancel, &QPushButton::clicked, this, &AnalysisDialog::reject);
    m_timer.setInterval(200);
    connect(&m_timer, &QTimer::timeout, this, &AnalysisDialog::tick);
}

void AnalysisDialog::begin(const QString& path) {
    m_active = true;
    m_background = false;
    m_rate = 0;
    m_lastFrac = 0;
    m_lastMs = 0;
    QFileInfo fi(path);
    m_title->setText("Analysing " + fi.fileName());
    m_file->setText(QDir::toNativeSeparators(fi.absoluteFilePath()) +
                    (fi.size() > 0 ? QString("   ·   %1").arg(bytesText(double(fi.size()))) : QString()));
    m_file->setToolTip(m_file->text());
    m_bar->setRange(0, 1000);
    m_bar->setValue(0);
    m_detail->setText("Opening…");
    m_eta->clear();
    m_cancel->setEnabled(true);
    m_clock.start();
    m_timer.start();
    // small files finish before the dialog would be noticed: show it only if still running
    QTimer::singleShot(350, this, [this]() {
        if (m_active && !m_background && !isVisible()) {
            tick();
            show();
        }
    });
}

void AnalysisDialog::end() {
    m_active = false;
    m_timer.stop();
    hide();
}

void AnalysisDialog::reject() {
    if (!m_active) {
        QDialog::reject();
        return;
    }
    m_cancel->setEnabled(false);
    m_detail->setText("Stopping… (the part analysed so far is kept)");
    emit cancelRequested();
}

void AnalysisDialog::tick() {
    if (!m_active) return;
    const auto p = m_ctrl->progress();
    double frac = -1;
    if (p.fileSize > 0 && p.filePos >= 0) frac = std::clamp(double(p.filePos) / double(p.fileSize), 0.0, 1.0);
    else if (p.mediaDuration > 0) frac = std::clamp(p.mediaPos / p.mediaDuration, 0.0, 1.0);
    const double el = m_clock.elapsed() / 1000.0;
    if (p.finishing) {
        m_bar->setRange(0, 0); // busy: decoder flush + final analysis
        m_detail->setText(QString("Finishing… %1 access units analysed").arg(p.accessUnits));
        m_eta->setText("elapsed " + hms(el));
        return;
    }
    if (frac < 0) {
        m_bar->setRange(0, 0);
    } else {
        m_bar->setRange(0, 1000);
        m_bar->setValue(int(frac * 1000));
    }
    QStringList parts;
    if (p.fileSize > 0 && p.filePos >= 0) parts << QString("%1 of %2").arg(bytesText(double(p.filePos)), bytesText(double(p.fileSize)));
    if (p.mediaDuration > 0) parts << QString("media %1 of %2").arg(hms(p.mediaPos), hms(p.mediaDuration));
    else if (p.mediaPos > 0) parts << QString("media %1").arg(hms(p.mediaPos));
    parts << QString("%1 access units").arg(p.accessUnits);
    m_detail->setText(parts.join("   ·   "));
    // remaining time from a smoothed progress rate
    const qint64 ms = m_clock.elapsed();
    if (frac > 0 && ms - m_lastMs >= 1000) {
        const double r = (frac - m_lastFrac) / ((ms - m_lastMs) / 1000.0);
        m_rate = m_rate > 0 ? 0.7 * m_rate + 0.3 * r : r;
        m_lastFrac = frac;
        m_lastMs = ms;
    }
    QString eta = "elapsed " + hms(el);
    if (m_rate > 1e-6 && frac > 0.01) eta += "   ·   about " + hms((1 - frac) / m_rate) + " remaining";
    if (p.mediaPos > 0 && el > 1) eta += QString("   ·   %1x real time").arg(p.mediaPos / el, 0, 'f', 1);
    m_eta->setText(eta);
}
