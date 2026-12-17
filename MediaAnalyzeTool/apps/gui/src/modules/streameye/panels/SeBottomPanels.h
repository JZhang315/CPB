// StreamEye bottom panels: DPB (decoded picture buffer with thumbnails, marking and RefPicList0/1), Message (parse
// errors / warnings), Buffer (CPB / VBV fullness with overflow / underflow markers), Comments (per picture notes) and
// the workspace status strip (Strm / Disp / Type / Size / Offset + progress).
#pragma once
#include <QWidget>

#include "modules/streameye/model/StreamEyeModel.h"

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QTableWidget;
class QToolButton;
class QTreeWidget;

namespace mats::gui::se {

class DpbPanel : public QWidget {
  Q_OBJECT
 public:
  explicit DpbPanel(StreamEyeModel* model, QWidget* parent = nullptr);
  void refresh();
  QTableWidget* table() const { return table_; }

 private:
  StreamEyeModel* model_;
  QLabel* header_ = nullptr;
  QTableWidget* table_ = nullptr;
};

class MessagePanel : public QWidget {
  Q_OBJECT
 public:
  explicit MessagePanel(StreamEyeModel* model, QWidget* parent = nullptr);
  void refresh();
  QTreeWidget* tree() const { return tree_; }

 private:
  StreamEyeModel* model_;
  QComboBox* filter_ = nullptr;
  QTreeWidget* tree_ = nullptr;
  QLabel* counts_ = nullptr;
};

class BufferChart : public QWidget {
  Q_OBJECT
 public:
  explicit BufferChart(StreamEyeModel* model, QWidget* parent = nullptr);
  QSize minimumSizeHint() const override { return QSize(200, 100); }

 protected:
  void paintEvent(QPaintEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  bool event(QEvent* e) override;

 private:
  QRect plotRect() const;
  int sampleAtX(double x) const;
  StreamEyeModel* model_;
};

class BufferPanel : public QWidget {
  Q_OBJECT
 public:
  explicit BufferPanel(StreamEyeModel* model, QWidget* parent = nullptr);

 private:
  StreamEyeModel* model_;
  QLabel* header_ = nullptr;
  BufferChart* chart_ = nullptr;
};

class CommentsPanel : public QWidget {
  Q_OBJECT
 public:
  explicit CommentsPanel(StreamEyeModel* model, QWidget* parent = nullptr);
  void refresh();
  // Sidecar path (<file>.mats-comments.json) shown in the panel; empty disables saving.
  void setSidecarPath(const QString& path);

 private:
  StreamEyeModel* model_;
  QLabel* current_ = nullptr;
  QPlainTextEdit* edit_ = nullptr;
  QPushButton* apply_ = nullptr;
  QTableWidget* list_ = nullptr;
  QLabel* sidecar_ = nullptr;
};

class SeStatusStrip : public QWidget {
  Q_OBJECT
 public:
  explicit SeStatusStrip(StreamEyeModel* model, QWidget* parent = nullptr);
  void refresh();
  void setMessage(const QString& text);

 signals:
  void cancelRequested();

 private:
  StreamEyeModel* model_;
  QLabel* message_ = nullptr;
  QLabel* fields_[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
  QProgressBar* progress_ = nullptr;
  QToolButton* cancel_ = nullptr;
};

}  // namespace mats::gui::se
