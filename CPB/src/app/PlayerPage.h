// Media player page: video playback with the CPB fullness / frame size graphs and a synchronised playhead.
#pragma once

#include "MediaPlayer.h"
#include "Pages.h"

#include <QImage>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSlider;
class ChartWidget;
class KeyValueList;

// Draws a picture scaled to fit, with an info overlay.
class VideoView : public QWidget {
    Q_OBJECT
public:
    explicit VideoView(QWidget* parent = nullptr);
    void setImage(const QImage& img) {
        m_img = img;
        update();
    }
    void setOverlay(const QString& tl, const QString& tr) {
        m_tl = tl;
        m_tr = tr;
        update();
    }
    void setMessage(const QString& m) {
        m_msg = m;
        update();
    }
    QSize sizeHint() const override { return {960, 540}; }

signals:
    void clicked();
    void resized(int w, int h);

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override { emit resized(width(), height()); }
    void mousePressEvent(QMouseEvent*) override { emit clicked(); }

private:
    QImage m_img;
    QString m_tl, m_tr, m_msg;
};

class PlayerPage : public Page {
    Q_OBJECT
public:
    explicit PlayerPage(QWidget* parent = nullptr);
    void setSnapshot(const SnapshotPtr& s) override;
    void setSource(const QString& url, bool live);
    void play() { if (!m_live) m_player.play(); }

private:
    void onFrame(const QImage& img, double pts);
    void updatePlayhead();
    void updateCharts();
    void seekToAu(int pos);
    void stepBack();
    int auForPts(double pts) const;
    void setPlayingUi(bool playing);

    MediaPlayer m_player;
    SnapshotPtr m_snap;
    QString m_source;
    bool m_live = false;
    double m_curPts = -1;
    std::vector<std::pair<double, int>> m_ptsIndex; // (ptsSec, AU position) sorted by pts
    const AnalysisSnapshot* m_chartsFor = nullptr;

    VideoView* m_view;
    QPushButton *m_play, *m_stop, *m_prev, *m_next;
    QSlider* m_pos;
    QLabel* m_time;
    QComboBox* m_speed;
    QComboBox* m_span;
    QCheckBox* m_loop;
    QCheckBox* m_follow;
    ChartWidget* m_cpbChart;
    ChartWidget* m_frameChart;
    KeyValueList* m_info;
    bool m_sliderDrag = false;
};
