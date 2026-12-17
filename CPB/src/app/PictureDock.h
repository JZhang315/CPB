// Dockable (or floating) picture viewer: shows the decoded picture of the access unit selected in a
// graph / table, together with its CPB state, so buffer level and picture content can be compared.
#pragma once

#include "AnalyzerController.h"
#include "MediaPlayer.h"

#include <QDockWidget>

#include <utility>
#include <vector>

class QLabel;
class QPushButton;
class VideoView;
class KeyValueList;

// Horizontal CPB level bar: fullness before and after removal of the picture, CPB size = full width.
class CpbLevelBar : public QWidget {
    Q_OBJECT
public:
    explicit CpbLevelBar(QWidget* parent = nullptr);
    void setLevels(double before, double after, bool problem); // fractions of CPB size, < 0 = unknown
    QSize sizeHint() const override { return {300, 34}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    double m_before = -1, m_after = -1;
    bool m_problem = false;
};

class PictureDock : public QDockWidget {
    Q_OBJECT
public:
    explicit PictureDock(QWidget* parent = nullptr);
    void setSource(const QString& url, bool live);
    void setSnapshot(const SnapshotPtr& s);
    void showAu(qint64 serial); // decode and show this access unit
    qint64 currentSerial() const { return m_target; }

signals:
    void auStepped(qint64 serial); // the user stepped with the dock's own buttons
    void closedByUser();

protected:
    void closeEvent(QCloseEvent* e) override;

private:
    void onFrame(const QImage& img, double pts);
    void updateInfo(int pos, bool exact);
    void showLivePreview(int pos);
    int posOfSerial(qint64 serial) const;
    int auForPts(double pts) const;
    void step(int delta);

    MediaPlayer m_player;
    VideoView* m_view;
    CpbLevelBar* m_level;
    KeyValueList* m_info;
    QLabel* m_state;
    QPushButton *m_prev, *m_next;
    SnapshotPtr m_snap;
    QString m_url;
    bool m_live = false;
    bool m_opened = false;
    qint64 m_target = -1;
    std::vector<std::pair<double, int>> m_ptsIndex; // (pts, position in model.aus)
    const void* m_indexFor = nullptr;
};
