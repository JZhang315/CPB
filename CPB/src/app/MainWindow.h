#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QImage>

#include "AnalyzerController.h"

#include <QMainWindow>

class QComboBox;
class QLabel;
class QListWidget;
class QProgressBar;
class QStackedWidget;
class StatusDot;
class Page;
class SourcePage;
class CpbPage;
class LivePage;
class PlayerPage;
class MediaInfoPage;
class PictureDock;
class QPushButton;
class AnalysisDialog;

// Full-window overlay shown while a file / stream URL is dragged over the window.
class DropOverlay : public QWidget {
    Q_OBJECT
public:
    explicit DropOverlay(QWidget* parent);
    void showFor(const QString& target);
signals:
    void dropped(const QString& target);

protected:
    void paintEvent(QPaintEvent*) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragMoveEvent(QDragMoveEvent* e) override;
    void dragLeaveEvent(QDragLeaveEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    QString m_target;
};

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    void openPath(const QString& path);
    void setDecode(bool on);
    void openUrl(const QString& url);
    void setScreenshotOnFinish(const QString& path, int page) {
        m_shotPath = path;
        m_shotPage = page;
        m_shotOnFinish = true;
    }
    void showPage(int i);
    void autoPlay(); // show the Player page and start playback
    void screenshotAfter(const QString& path, int page, int ms);
    // Diagnostic soak test (long live runs): cycles through all pages, saves a screenshot of each,
    // logs memory / stream statistics every 'intervalSec' to <dir>/soak.csv and whether each page
    // changed since its previous visit to <dir>/pages.csv.
    void startSoak(const QString& dir, int intervalSec);

protected:
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dropEvent(QDropEvent* e) override;
    void closeEvent(QCloseEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    bool eventFilter(QObject* obj, QEvent* ev) override;

private:
    void onUpdated(const SnapshotPtr& s);
    void onFinished(const SnapshotPtr& s);
    void updateScheduleCombo(const SnapshotPtr& s);
    void takeScreenshot();
    void refreshPage(int i);
    void openDropped(const QString& target);
    void browseFile();
    int rowForPage(int page) const;
    int landingPage(const std::string& url) const;

    AnalyzerController m_ctrl;
    QListWidget* m_sidebar;
    QStackedWidget* m_stack;
    QLabel* m_pageTitle;
    QComboBox* m_schedCombo;
    StatusDot *m_dotHrd, *m_dotBp, *m_dotPt, *m_dotConf;
    QLabel* m_status;
    QLabel* m_statusRight;
    QProgressBar* m_busy;
    AnalysisDialog* m_progress = nullptr;
    bool m_cancelled = false;
    double m_cancelPct = -1;
    QList<Page*> m_pages;
    SourcePage* m_source;
    CpbPage* m_cpb;
    LivePage* m_live;
    PlayerPage* m_player;
    MediaInfoPage* m_media;
    DropOverlay* m_dropOverlay = nullptr;
    PictureDock* m_dock = nullptr;
    QPushButton* m_dockBtn = nullptr;
    SnapshotPtr m_last;
    QVector<SnapshotPtr> m_pageSnap;
    QString m_schedKey;
    QString m_shotPath;
    int m_shotPage = 0;
    qint64 m_lastRefreshMs = 0;
    void soakTick();
    void soakPageStep();
    QString m_soakDir;
    int m_soakPage = -1;
    QElapsedTimer* m_soakClock = nullptr;
    QHash<int, QImage> m_soakPrev;
    bool m_shotOnFinish = false;
};
