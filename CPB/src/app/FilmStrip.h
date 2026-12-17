// Horizontal filmstrip of every decoded picture (display order). Only the visible cells are painted;
// thumbnails are converted to pixmaps lazily and cached, so long streams stay cheap.
#pragma once

#include "StreamModel.h"

#include <QAbstractScrollArea>
#include <QCache>
#include <QPixmap>

#include <memory>
#include <vector>

class FilmStrip : public QAbstractScrollArea {
    Q_OBJECT
public:
    using Pictures = std::vector<std::shared_ptr<const cpb::PicturePreview>>;
    explicit FilmStrip(QWidget* parent = nullptr);

    // 'follow': keep the newest picture in view while it is at the end (analysis / live in progress)
    void setPictures(const Pictures& pics, std::shared_ptr<cpb::ThumbStore> store, bool follow);
    void selectSerial(qint64 serial, bool ensureVisible);
    qint64 selectedSerial() const { return m_selected; }
    const cpb::PicturePreview* picture(qint64 serial) const; // metadata
    std::shared_ptr<const cpb::PicturePreview> thumbnail(qint64 serial) const; // with pixels (or null)
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void pictureClicked(qint64 serial);

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void leaveEvent(QEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    bool viewportEvent(QEvent*) override;

private:
    static constexpr int kCellW = 168, kImgW = 160, kImgH = 90, kPad = 6;
    int indexAt(const QPoint& p) const;
    int indexOf(qint64 serial) const;
    QRect cellRect(int i) const;
    void updateScroll();
    void ensureVisible(int i);
    void activate(int i);
    const QPixmap* pixmapFor(const cpb::PicturePreview& p);

    Pictures m_pics;
    std::shared_ptr<cpb::ThumbStore> m_store;
    QCache<qint64, QPixmap> m_cache{600};
    qint64 m_selected = -1;
    int m_hover = -1;
};
