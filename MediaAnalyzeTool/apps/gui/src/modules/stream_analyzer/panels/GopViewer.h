// GOP viewer: picture size bar chart (I/P/B colours, top/bottom field and random access markers, GOP separators labelled
// with timestamp, picture count and duration) for one service, presentation or decode order, Start/Stop (freeze), and
// a statistics row (groups, pictures, largest, smallest, group duration, random access points).
#pragma once
#include <QVector>
#include <QWidget>

#include "modules/stream_analyzer/model/AnalyzerModel.h"

class QComboBox;
class QLabel;
class QPushButton;

namespace mats::gui::sa {

class GopChart : public QWidget {
  Q_OBJECT
 public:
  explicit GopChart(QWidget* parent = nullptr);
  void setPictures(const QVector<GopPicture>& pictures, bool presentationOrder, double frameRate, const QString& title);
  // Pictures currently drawn (after fitting to the width), in drawing order.
  const QVector<GopPicture>& visiblePictures() const { return visible_; }
  QSize sizeHint() const override { return QSize(800, 320); }
  QSize minimumSizeHint() const override { return QSize(300, 180); }

 protected:
  void paintEvent(QPaintEvent* e) override;
  void resizeEvent(QResizeEvent* e) override;

 private:
  void fit();
  QVector<GopPicture> all_;
  QVector<GopPicture> visible_;
  bool presentation_ = true;
  double frameRate_ = 25;
  QString title_;
};

class GopViewer : public QWidget {
  Q_OBJECT
 public:
  GopViewer(AnalyzerModel* model, QWidget* parent = nullptr);
  void setService(int programNumber);
  int service() const;
  void setRunning(bool running);
  bool isRunning() const { return running_; }

 private:
  void refreshServices();
  void refresh();
  void updateStats();

 protected:
  void showEvent(QShowEvent* e) override;

 private:

  AnalyzerModel* model_;
  QComboBox* serviceCombo_ = nullptr;
  QComboBox* orderCombo_ = nullptr;
  QPushButton* startButton_ = nullptr;
  QPushButton* stopButton_ = nullptr;
  GopChart* chart_ = nullptr;
  QLabel* stats_[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
  QLabel* statsSub_[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
  bool running_ = true;
};

}  // namespace mats::gui::sa
