// Teletext viewer: 40x25 level-1 page renderer (8 colour palette, spacing attributes, double height), PID selector and
// page / subpage navigation (|< < page > >|).
#pragma once
#include <QWidget>

#include "modules/stream_analyzer/model/AnalyzerModel.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QToolButton;

namespace mats::gui::sa {

// Paints one teletext page; scales to the widget keeping the 40x25 cell grid aspect.
class TeletextPageWidget : public QWidget {
  Q_OBJECT
 public:
  explicit TeletextPageWidget(QWidget* parent = nullptr);
  void setPage(const TeletextPage& page);
  void clearPage(const QString& message);
  static QColor paletteColor(int index);  // 0 black .. 7 white
  QSize sizeHint() const override { return QSize(480, 400); }

 protected:
  void paintEvent(QPaintEvent* e) override;

 private:
  TeletextPage page_;
  QString message_;
};

class TeletextViewer : public QWidget {
  Q_OBJECT
 public:
  TeletextViewer(AnalyzerModel* model, QWidget* parent = nullptr);
  bool showPage(int pid, int magazinePage, int subpage = 0);
  int currentPid() const;

 private:
  void refreshPids();
  void step(int direction);        // -1 / +1 page
  void stepSub(int direction);
  void first();
  void last();
  QVector<int> pagesForPid(int pid) const;
  void refreshPage();

  AnalyzerModel* model_;
  QComboBox* pidCombo_ = nullptr;
  QLineEdit* pageEdit_ = nullptr;
  QLabel* subLabel_ = nullptr;
  QLabel* countLabel_ = nullptr;
  TeletextPageWidget* pageWidget_ = nullptr;
  int page_ = 0x100;
  int subpage_ = 0;
};

}  // namespace mats::gui::sa
