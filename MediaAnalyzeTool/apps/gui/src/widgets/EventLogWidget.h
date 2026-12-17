// Events dock content: filterable table of mats::Event (severity checkboxes, category combo, free text),
// auto-scroll, clear, CSV/JSON export and per-severity counters. addEvent() is thread-safe.
#pragma once
#include <QWidget>
#include <mutex>
#include <vector>

#include "mats/core/Event.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QSortFilterProxyModel;
class QTableView;
class QTimer;
class QToolButton;

namespace mats::gui {

class EventLogModel;
class EventFilterProxy;

class EventLogWidget : public QWidget {
  Q_OBJECT
 public:
  explicit EventLogWidget(QWidget* parent = nullptr);
  ~EventLogWidget() override;

  EventLogModel* model() const { return model_; }
  void setMaxEvents(int max);
  int eventCount() const;
  int countBySeverity(mats::Severity s) const;
  bool exportCsv(const QString& path, QString* error = nullptr) const;
  bool exportJson(const QString& path, QString* error = nullptr) const;

 public slots:
  // Thread-safe: may be called from any thread; events are batched and inserted on the GUI thread.
  void addEvent(const mats::Event& event);
  void clear();
  void setAutoScroll(bool enabled);
  void setSeverityVisible(mats::Severity s, bool visible);
  void setCategoryFilter(const QString& category);  // empty = all
  void setTextFilter(const QString& text);

 signals:
  void eventActivated(const mats::Event& event);  // double click
  void eventSelected(const mats::Event& event);   // current row changed
  void countsChanged(int info, int warning, int error, int critical);

 private:
  void flushPending();
  void updateCounters();
  void exportDialog();

  EventLogModel* model_ = nullptr;
  EventFilterProxy* proxy_ = nullptr;
  QTableView* table_ = nullptr;
  QCheckBox* sevBoxes_[4] = {nullptr, nullptr, nullptr, nullptr};
  QComboBox* categoryCombo_ = nullptr;
  QLineEdit* textFilter_ = nullptr;
  QToolButton* autoScroll_ = nullptr;
  QLabel* counters_ = nullptr;
  QTimer* flushTimer_ = nullptr;
  std::mutex pendingMutex_;
  std::vector<mats::Event> pending_;
};

}  // namespace mats::gui
