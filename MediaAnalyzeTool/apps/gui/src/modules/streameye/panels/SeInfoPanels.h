// StreamEye side panels: Stream summary, Picture info, Pixels (luma values around the selected block), Headers
// (syntax trees of the parameter sets), Statistics (scope x category x count/area) and Overlay options.
#pragma once
#include <QHash>
#include <QWidget>

#include "modules/streameye/model/StreamEyeModel.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QSlider;
class QTableWidget;
class QTimer;
class QTreeWidget;

namespace mats::gui::se {

class StreamInfoPanel : public QWidget {
  Q_OBJECT
 public:
  explicit StreamInfoPanel(StreamEyeModel* model, QWidget* parent = nullptr);
  void refresh();
  QTreeWidget* tree() const { return tree_; }

 private:
  StreamEyeModel* model_;
  QComboBox* scope_ = nullptr;
  QTreeWidget* tree_ = nullptr;
};

class PictureInfoPanel : public QWidget {
  Q_OBJECT
 public:
  explicit PictureInfoPanel(StreamEyeModel* model, QWidget* parent = nullptr);
  void refresh();
  QTreeWidget* tree() const { return tree_; }

 private:
  StreamEyeModel* model_;
  QTreeWidget* tree_ = nullptr;
  QTimer* timer_ = nullptr;
};

class PixelsPanel : public QWidget {
  Q_OBJECT
 public:
  explicit PixelsPanel(StreamEyeModel* model, QWidget* parent = nullptr);
  void refresh();

 protected:
  void showEvent(QShowEvent* e) override;

 private:
  StreamEyeModel* model_;
  QComboBox* component_ = nullptr;
  QLabel* info_ = nullptr;
  QTableWidget* table_ = nullptr;
};

class HeadersPanel : public QWidget {
  Q_OBJECT
 public:
  explicit HeadersPanel(StreamEyeModel* model, QWidget* parent = nullptr);
  void refresh();
  QTreeWidget* tree() const { return tree_; }

 private:
  StreamEyeModel* model_;
  QTreeWidget* tree_ = nullptr;
};

class StatisticsPanel : public QWidget {
  Q_OBJECT
 public:
  explicit StatisticsPanel(StreamEyeModel* model, QWidget* parent = nullptr);
  void refresh();
  void setSelection(StatScope scope, StatCategory category, bool byArea);
  QTreeWidget* tree() const { return tree_; }

 protected:
  void showEvent(QShowEvent* e) override;

 private:
  void scheduleRefresh();
  StreamEyeModel* model_;
  QComboBox* scope_ = nullptr;
  QComboBox* category_ = nullptr;
  QComboBox* measure_ = nullptr;
  QTreeWidget* tree_ = nullptr;
  QTimer* timer_ = nullptr;
};

class OverlayPanel : public QWidget {
  Q_OBJECT
 public:
  explicit OverlayPanel(StreamEyeModel* model, QWidget* parent = nullptr);
  void syncFromModel();

 private:
  void apply();
  StreamEyeModel* model_;
  QHash<QString, QCheckBox*> boxes_;
  QSlider* alpha_ = nullptr;
  bool syncing_ = false;
};

}  // namespace mats::gui::se
