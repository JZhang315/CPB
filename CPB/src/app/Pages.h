#pragma once

#include "AnalyzerController.h"

#include <QAbstractTableModel>
#include <QWidget>

class FilmStrip;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTableView;
class QTableWidget;
class QTabWidget;
class QTreeWidget;
class QVBoxLayout;
class QHBoxLayout;
class ChartWidget;
class GopStrip;
class FilmStrip;
class StatCard;
class GaugeCard;
class KeyValueList;
class Card;

// sidebar order of the pages (MainWindow)
namespace pageidx {
enum { Dashboard, Source, MediaInfo, Live, Player, Cpb, Bitrate, Timing, Hrd, Sei, Conformance, Decoder, Count };
}

QString fmtBits(double bits);
QString fmtRate(double bps);

class Page : public QWidget {
    Q_OBJECT
public:
    explicit Page(QWidget* parent = nullptr) : QWidget(parent) {}
    virtual void setSnapshot(const SnapshotPtr& s) = 0;
    // highlight an access unit chosen elsewhere (e.g. stepped in the picture dock); default: nothing
    virtual void selectAuSerial(qint64 /*serial*/) {}
signals:
    void auSelected(qint64 serial); // the user picked a picture (graph click, GOP strip, table row)
};

// ------------------------------------------------------------------ Dashboard
class DashboardPage : public Page {
    Q_OBJECT
public:
    explicit DashboardPage(QWidget* parent = nullptr);
    void setSnapshot(const SnapshotPtr& s) override;
signals:
    void navigate(int page);

private:
    KeyValueList* m_stream;
    GaugeCard* m_gMax;
    GaugeCard* m_gMin;
    GaugeCard* m_gRate;
    StatCard *m_cpbSize, *m_bitRate, *m_under, *m_over;
    ChartWidget* m_fullness;
    ChartWidget* m_frames;
    KeyValueList* m_rc;
    KeyValueList* m_conf;
    QLabel* m_confIssues;
    QLabel* m_modeLabel;
    SnapshotPtr m_snap;
};

// ------------------------------------------------------------------ Source
class SourcePage : public Page {
    Q_OBJECT
public:
    explicit SourcePage(QWidget* parent = nullptr);
    void setSnapshot(const SnapshotPtr& s) override;
    void setRunning(bool running);
    void openFile(const QString& path);
    void setUrl(const QString& url);
    void setDecode(bool on);
signals:
    void startRequested(const cpb::SourceOptions& opt);
    void stopRequested();

private:
    cpb::SourceOptions baseOptions() const;
    void startNetwork();
    void addRecent(const QString& path);

    QLineEdit* m_file;
    QLineEdit* m_url;
    QLineEdit* m_rtpAddr;
    QSpinBox* m_rtpPort;
    QLineEdit* m_rtpIface;
    QComboBox* m_rtpMode;
    QSpinBox* m_maxSec;
    QSpinBox* m_timeout;
    QSpinBox* m_window;
    QCheckBox* m_reconnect;
    QCheckBox* m_decode;
    QPlainTextEdit* m_avopts;
    QPushButton* m_fileBtn;
    QPushButton* m_netBtn;
    QPushButton* m_rtpBtn;
    QPushButton* m_stopBtn;
    QListWidget* m_recent;
    KeyValueList* m_info;
};

// ------------------------------------------------------------------ Live monitor
class LivePage : public Page {
    Q_OBJECT
public:
    explicit LivePage(QWidget* parent = nullptr);
    void setSnapshot(const SnapshotPtr& s) override;
    void setConfig(const cpb::CpbConfig& c);
signals:
    void configChanged(const cpb::CpbConfig& cfg);
    void stopRequested();

private:
    void applyFollow();
    void render();

    SnapshotPtr m_snap;
    cpb::CpbConfig m_cfg;
    QLabel* m_state;
    QLabel* m_elapsed;
    QComboBox* m_span;
    QComboBox* m_arrival;
    QCheckBox* m_follow;
    QPushButton* m_freeze;
    QPushButton* m_stop;
    GaugeCard* m_gCpb;
    StatCard *m_recv, *m_fps, *m_jitter, *m_under, *m_over, *m_aus, *m_link, *m_rtpCard, *m_tsCard, *m_mdiCard;
    ChartWidget* m_mdiChart;
    ChartWidget* m_rtpJitChart;
    ChartWidget* m_cpbChart;
    ChartWidget* m_rateChart;
    ChartWidget* m_frameChart;
    ChartWidget* m_delayChart;
    QTableWidget* m_events;
    int m_shownEvents = -1;
    int m_lastEventId = -2;
};

// ------------------------------------------------------------------ CPB
class CpbPage : public Page {
    Q_OBJECT
public:
    explicit CpbPage(QWidget* parent = nullptr);
    void setSnapshot(const SnapshotPtr& s) override;
    void setConfig(const cpb::CpbConfig& c);
    void selectAuSerial(qint64 serial) override;
signals:
    void configChanged(const cpb::CpbConfig& cfg);

private:
    void apply();
    void showAu(int idx);

    // ---- GOP / picture selection (GOP = IRAP picture up to the next IRAP, decode order)
    struct Gop {
        int first = 0, last = 0; // indices into model.aus
    };
    void rebuildGops();
    int gopOf(int auIdx) const;
    void selectGop(int g, bool pickFirst);
    void selectAuIdx(int i);
    void updateGopViews(bool zoom);
    void updateGopTable();
    QString gopLabel(int g) const;

    QVector<Gop> m_gops;
    int m_gop = -1;
    qint64 m_selSerial = -1;
    QString m_gopKey;
    GopStrip* m_strip;
    QComboBox* m_gopCombo;
    QCheckBox* m_zoomGop;
    KeyValueList* m_gopInfo;
    QTableWidget* m_gopTable;
    QTabWidget* m_tabs;

    SnapshotPtr m_snap;
    cpb::CpbConfig m_cfg;
    QComboBox* m_hrdKind;
    QSpinBox* m_sched;
    QComboBox* m_timing;
    QCheckBox* m_override;
    QDoubleSpinBox* m_rate;
    QDoubleSpinBox* m_cpb;
    QCheckBox* m_cbr;
    QDoubleSpinBox* m_init;
    StatCard *m_cSize, *m_cRate, *m_cInit, *m_cMax, *m_cMin, *m_cAvg, *m_cUnder, *m_cOver;
    ChartWidget* m_chart;
    ChartWidget* m_margin;
    QLabel* m_notes;
    KeyValueList* m_au;
    QLabel* m_source;
};

// ------------------------------------------------------------------ Bitrate
class BitratePage : public Page {
    Q_OBJECT
public:
    explicit BitratePage(QWidget* parent = nullptr);
    void setSnapshot(const SnapshotPtr& s) override;

private:
    StatCard *m_avg, *m_peak, *m_min, *m_cv, *m_mode, *m_filler;
    ChartWidget* m_frames;
    ChartWidget* m_rate;
    KeyValueList* m_analysis;
    QComboBox* m_xAxis;
    SnapshotPtr m_snap;
    void rebuildFrames();
};

// ------------------------------------------------------------------ AU timing table
class AuTableModel : public QAbstractTableModel {
    Q_OBJECT
public:
    using QAbstractTableModel::QAbstractTableModel;
    void setSnapshot(const SnapshotPtr& s, int filter);
    int rowCount(const QModelIndex& = {}) const override { return int(m_rows.size()); }
    int columnCount(const QModelIndex& = {}) const override;
    QVariant data(const QModelIndex& idx, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;
    int auAt(int row) const { return row >= 0 && row < int(m_rows.size()) ? m_rows[size_t(row)] : -1; }
    int rowOf(int serial) const;

private:
    SnapshotPtr m_snap;
    std::vector<int> m_rows;
};

class TimingPage : public Page {
    Q_OBJECT
public:
    explicit TimingPage(QWidget* parent = nullptr);
    void setSnapshot(const SnapshotPtr& s) override;

private:
    void exportCsv();
    SnapshotPtr m_snap;
    AuTableModel* m_model;
    QTableView* m_view;
    QComboBox* m_filter;
    QSpinBox* m_goto;
    QLabel* m_count;
};

// ------------------------------------------------------------------ HRD / VUI
class HrdPage : public Page {
    Q_OBJECT
public:
    explicit HrdPage(QWidget* parent = nullptr);
    void setSnapshot(const SnapshotPtr& s) override;

private:
    void showParamSet(int row);
    SnapshotPtr m_snap;
    KeyValueList* m_summary;
    QTableWidget* m_sched;
    QListWidget* m_list;
    QTreeWidget* m_tree;
    size_t m_shownSets = size_t(-1);
};

// ------------------------------------------------------------------ SEI
class SeiTableModel : public QAbstractTableModel {
    Q_OBJECT
public:
    using QAbstractTableModel::QAbstractTableModel;
    void setSnapshot(const SnapshotPtr& s, int filter);
    int rowCount(const QModelIndex& = {}) const override { return int(m_rows.size()); }
    int columnCount(const QModelIndex& = {}) const override { return 6; }
    QVariant data(const QModelIndex& idx, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;
    int seiAt(int row) const { return row >= 0 && row < int(m_rows.size()) ? m_rows[size_t(row)] : -1; }

private:
    SnapshotPtr m_snap;
    std::vector<int> m_rows;
};

class SeiPage : public Page {
    Q_OBJECT
public:
    explicit SeiPage(QWidget* parent = nullptr);
    void setSnapshot(const SnapshotPtr& s) override;

private:
    void showSei(int row);
    SnapshotPtr m_snap;
    SeiTableModel* m_model;
    QTableView* m_view;
    QTreeWidget* m_tree;
    QComboBox* m_filter;
    StatCard *m_bp, *m_pt, *m_total, *m_other;
};

// ------------------------------------------------------------------ Decoder (libavcodec, 8/10/12-bit)
class DecoderPage : public Page {
    Q_OBJECT
public:
    explicit DecoderPage(QWidget* parent = nullptr);
    void setSnapshot(const SnapshotPtr& s) override;
    void selectAuSerial(qint64 serial) override;

private:
    StatCard *m_name, *m_fmt, *m_frames, *m_errors, *m_speed, *m_range;
    QLabel* m_image;
    QLabel* m_imageInfo;
    ChartWidget* m_hist;
    ChartWidget* m_luma;
    ChartWidget* m_time;
    FilmStrip* m_film;
    QLabel* m_filmInfo;
    void showThumb(qint64 serial);
    int64_t m_shownPreview = -2;
    size_t m_lastPicCount = 0;
    int64_t m_lastPicSerial = -2;
    int m_lastStride = 0;
    SnapshotPtr m_snap;
};

// ------------------------------------------------------------------ Conformance
class ConformancePage : public Page {
    Q_OBJECT
public:
    explicit ConformancePage(QWidget* parent = nullptr);
    void setSnapshot(const SnapshotPtr& s) override;

private:
    StatCard *m_pass, *m_warn, *m_fail, *m_info;
    QTableWidget* m_table;
    KeyValueList* m_level;
};
