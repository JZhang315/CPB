// StreamEye HEX viewer: virtualised hex + ASCII + binary columns over the analysed stream bytes, configurable column
// count, go-to offset, byte / text search and bit-exact highlighting of the selected syntax element.
#pragma once
#include <QAbstractScrollArea>
#include <QByteArray>
#include <QWidget>

#include "modules/streameye/model/StreamEyeModel.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QToolButton;

namespace mats::gui::se {

class SeHexView : public QAbstractScrollArea {
  Q_OBJECT
 public:
  explicit SeHexView(QWidget* parent = nullptr);
  void setData(const QByteArray& data);
  const QByteArray& data() const { return data_; }
  void setColumns(int n);
  int columns() const { return cols_; }
  void setShowHex(bool on);
  void setShowAscii(bool on);
  void setShowBinary(bool on);
  // Highlight [startBit, startBit + bitLength) in absolute stream bits.
  void setHighlight(qint64 startBit, qint64 bitLength);
  void scrollToByte(qint64 offset, bool centre = true);
  void setCursorByte(qint64 offset);
  qint64 cursorByte() const { return cursor_; }
  qint64 topByte() const;

 signals:
  void cursorChanged(qint64 offset);

 protected:
  void paintEvent(QPaintEvent* e) override;
  void resizeEvent(QResizeEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void keyPressEvent(QKeyEvent* e) override;

 private:
  void updateMetrics();
  void updateScroll();
  qint64 byteAt(const QPoint& pos) const;
  QByteArray data_;
  int cols_ = 16;
  bool hex_ = true, ascii_ = true, binary_ = true;
  qint64 hlStart_ = -1, hlLen_ = 0;
  qint64 cursor_ = -1;
  int charW_ = 8, lineH_ = 16, ascent_ = 12;
  int offX_ = 0, hexX_ = 0, asciiX_ = 0, binX_ = 0, contentW_ = 0;
};

class HexPanel : public QWidget {
  Q_OBJECT
 public:
  explicit HexPanel(StreamEyeModel* model, QWidget* parent = nullptr);
  SeHexView* view() const { return view_; }
  bool goTo(const QString& text);
  bool find(const QString& text);

 private:
  void syncHighlight();
  StreamEyeModel* model_;
  SeHexView* view_ = nullptr;
  QComboBox* columns_ = nullptr;
  QLineEdit* goto_ = nullptr;
  QLineEdit* search_ = nullptr;
  QLabel* info_ = nullptr;
};

}  // namespace mats::gui::se
