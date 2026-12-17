#pragma once

#include "Pages.h"

class QGridLayout;
class QStackedWidget;
class QTabWidget;

// Media information: container, programs (MPEG-TS services), every stream (video / audio /
// subtitle / data) as reported by libavformat, plus the video elementary stream as parsed by
// the analyser (SPS / VUI / HRD / SEI). Shows a drop zone while nothing is loaded.
class MediaInfoPage : public Page {
    Q_OBJECT
public:
    explicit MediaInfoPage(QWidget* parent = nullptr);
    void setSnapshot(const SnapshotPtr& s) override;
    void clearMedia(); // show the drop zone (new source starting)
signals:
    void browseRequested();

private:
    void rebuildSections(const cpb::MediaInfo& mi);
    void updateBitstream(const AnalysisSnapshot& s);
    QString reportText() const;

    QStackedWidget* m_stack;
    StatCard *m_format, *m_duration, *m_size, *m_rate, *m_streams;
    QTabWidget* m_tabs;
    Card* m_bitstream = nullptr;
    QGridLayout* m_bsGrid = nullptr;
    QHash<QString, QLabel*> m_bsValues;
    QStringList m_bsKeys;
    QString m_key;
    SnapshotPtr m_snap;
};
