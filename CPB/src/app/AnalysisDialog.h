// Modal "Analysing media" dialog shown while a local file is analysed: determinate progress
// (file position / media time), throughput and remaining time, Cancel and Run-in-background.
#pragma once

#include <QDialog>
#include <QElapsedTimer>
#include <QTimer>

class AnalyzerController;
class QLabel;
class QProgressBar;
class QPushButton;

class AnalysisDialog : public QDialog {
    Q_OBJECT
public:
    AnalysisDialog(AnalyzerController* ctrl, QWidget* parent);
    // Shows the dialog for 'path' (after a short delay, so tiny files do not flash it).
    void begin(const QString& path);
    void end();

signals:
    void cancelRequested();

protected:
    void reject() override; // Esc / window close = cancel

private:
    void tick();
    AnalyzerController* m_ctrl;
    QLabel* m_title;
    QLabel* m_file;
    QProgressBar* m_bar;
    QLabel* m_detail;
    QLabel* m_eta;
    QPushButton* m_bg;
    QPushButton* m_cancel;
    QTimer m_timer;
    QElapsedTimer m_clock;
    bool m_active = false;
    bool m_background = false;
    // smoothed rate for the remaining-time estimate
    double m_lastFrac = 0;
    qint64 m_lastMs = 0;
    double m_rate = 0; // progress fraction per second
};
