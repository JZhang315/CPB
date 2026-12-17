#pragma once

#include <QVector>
#include <QWidget>

// Pictures of one GOP in decode order as bars (height = coded size, colour = picture type).
// Click selects a picture; Left / Right step pictures, Up / Down (PageUp / PageDown) step GOPs.
class GopStrip : public QWidget {
    Q_OBJECT
public:
    struct Pic {
        qint64 serial = 0;   // AU serial
        char type = '?';
        bool irap = false;
        double bits = 0;
        int status = 0;      // 0 ok, 1 underflow, 2 overflow, 3 not evaluated
        double fullFrac = -1; // CPB fullness before removal / CPB size (-1 = unknown)
        double pts = 0;
    };

    explicit GopStrip(QWidget* parent = nullptr);
    void setPictures(const QVector<Pic>& pics);
    void setSelected(qint64 serial);
    qint64 selected() const { return m_selected; }
    void setPlaceholder(const QString& t) { m_placeholder = t; update(); }

    QSize sizeHint() const override { return {600, 150}; }
    QSize minimumSizeHint() const override { return {200, 120}; }

signals:
    void pictureClicked(qint64 serial);
    void stepPicture(int delta);
    void stepGop(int delta);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void leaveEvent(QEvent*) override;
    void keyPressEvent(QKeyEvent*) override;

private:
    QRectF barsRect() const;
    int indexAt(const QPointF& p) const;

    QVector<Pic> m_pics;
    qint64 m_selected = -1;
    int m_hover = -1;
    QString m_placeholder = "No GOP selected";
};
