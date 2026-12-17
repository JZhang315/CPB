// Dashboard: one card per input (header coloured by state, program list with TV/radio icons coloured by state) in a
// flow layout, and below the alarm log (Date, Input, Service, PID/type, Category chip, Alarm, Details, End) with
// sorting, filters (text, category, active only) and acknowledge.
#pragma once
#include <QHash>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QSortFilterProxyModel;
class QStandardItemModel;
class QTableView;
class QWidget;

namespace mats::gui::monitor {

class MonitorModel;
struct AlarmRecord;
class AlarmFilterProxy;

class DashboardPage : public QWidget {
  Q_OBJECT
 public:
  DashboardPage(MonitorModel* model, QWidget* parent = nullptr);
  int alarmRowCount() const;
  int visibleAlarmRowCount() const;
  bool exportAlarmsCsv(const QString& path, QString* error = nullptr) const;

 signals:
  void programActivated(const QString& inputId, int program);

 public slots:
  void acknowledgeSelected();
  void acknowledgeAll();

 private:
  void rebuildCards();
  void refreshCard(const QString& inputId);
  void appendAlarmRow(const AlarmRecord& a);
  void refreshAlarmRow(qint64 id);
  void reloadAlarms();

  MonitorModel* model_;
  QWidget* cardHost_ = nullptr;
  struct Card {
    QFrame* frame = nullptr;
    QLabel* header = nullptr;
    QListWidget* list = nullptr;
  };
  QHash<QString, Card> cards_;
  QStandardItemModel* alarmModel_ = nullptr;
  AlarmFilterProxy* proxy_ = nullptr;
  QTableView* alarmView_ = nullptr;
  QLineEdit* filter_ = nullptr;
  QComboBox* category_ = nullptr;
  QCheckBox* activeOnly_ = nullptr;
  QLabel* count_ = nullptr;
};

}  // namespace mats::gui::monitor
