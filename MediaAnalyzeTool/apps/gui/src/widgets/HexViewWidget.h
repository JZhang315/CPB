// Virtualised hex / ASCII dump of a QByteArray (TS packets, PES headers, sections, boxes).
// Supports a base offset for the offset column, byte selection and coloured field highlights with tooltips.
#pragma once
#include <QAbstractScrollArea>
#include <QByteArray>
#include <QColor>
#include <QString>
#include <QVector>

namespace mats::gui {

class HexViewWidget : public QAbstractScrollArea {
  Q_OBJECT
 public:
  struct Highlight {
    qint64 offset = 0;   // relative to the start of data()
    qint64 length = 0;
    QColor color;
    QString tooltip;
  };

  explicit HexViewWidget(QWidget* parent = nullptr);

  void setData(const QByteArray& data);
  const QByteArray& data() const { return data_; }
  void setBaseOffset(qint64 offset);
  qint64 baseOffset() const { return base_; }
  void setBytesPerLine(int n);
  int bytesPerLine() const { return bpl_; }

  void setHighlights(const QVector<Highlight>& highlights);
  void addHighlight(const Highlight& h);
  void addHighlight(qint64 offset, qint64 length, const QColor& color, const QString& tooltip);
  void clearHighlights();

  void setSelection(qint64 offset, qint64 length);
  void clearSelection();
  qint64 selectionOffset() const { return selStart_; }
  qint64 selectionLength() const { return selLen_; }
  QByteArray selectedBytes() const;
  void scrollToOffset(qint64 offset);

  QSize sizeHint() const override;

 public slots:
  void copySelectionAsHex();
  void copySelectionAsText();

 signals:
  void selectionChanged(qint64 offset, qint64 length);
  void byteHovered(qint64 offset);
  void byteDoubleClicked(qint64 offset);

 protected:
  void paintEvent(QPaintEvent* e) override;
  void resizeEvent(QResizeEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;
  void keyPressEvent(QKeyEvent* e) override;
  void contextMenuEvent(QContextMenuEvent* e) override;
  bool viewportEvent(QEvent* e) override;

 private:
  void updateMetrics();
  void updateScrollBars();
  qint64 lineCount() const;
  int offsetDigits() const;
  qint64 offsetAt(const QPoint& pos, bool* inAscii = nullptr) const;  // -1 if none
  const Highlight* highlightAt(qint64 offset) const;
  int xOfHex(int byteInLine) const;
  int xOfAscii(int byteInLine) const;

  QByteArray data_;
  qint64 base_ = 0;
  int bpl_ = 16;
  QVector<Highlight> highlights_;
  qint64 selStart_ = -1, selLen_ = 0;
  qint64 anchor_ = -1;
  bool selecting_ = false;
  // metrics
  int charW_ = 8, lineH_ = 16, ascent_ = 12;
  int offsetColW_ = 0, hexColX_ = 0, asciiColX_ = 0, contentW_ = 0;
};

}  // namespace mats::gui
