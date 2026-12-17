// ETR 290 (TR 101 290) check grid: three priority groups, each a table LED | Check | Count | Last | Active.
#pragma once
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QTableWidget;
class QPushButton;
class QLabel;

namespace mats::gui {

class LedIndicator;

class Etr290GridWidget : public QWidget {
  Q_OBJECT
 public:
  struct CheckDef {
    int priority;        // 1..3
    const char* code;    // e.g. "PAT_error_2"
    const char* number;  // e.g. "1.3a"
    const char* summary; // short description
  };

  explicit Etr290GridWidget(QWidget* parent = nullptr);

  // All checks in display order (33 entries).
  static const QVector<CheckDef>& checks();
  static QStringList codesForPriority(int priority);
  static bool isKnownCode(const QString& code);

  // Updates one row. `implemented=false` greys the row out (check not provided by the analyser).
  void setCheck(const QString& code, int count, const QString& last, bool active, bool implemented = true);
  void setImplemented(const QString& code, bool implemented);
  void setAllImplemented(bool implemented);
  int count(const QString& code) const;
  int totalErrors(int priority = 0) const;  // 0 = all priorities
  void setCompact(bool compact);

 public slots:
  void reset();   // zero counters, clear "last", inactive (keeps implemented flags)

 signals:
  void checkActivated(const QString& code);  // double click on a row
  void resetRequested();                     // reset button pressed (also resets the grid)

 private:
  struct Row {
    QTableWidget* table = nullptr;
    int row = 0;
    LedIndicator* led = nullptr;
    int count = 0;
    bool implemented = true;
    bool active = false;
  };
  QTableWidget* makeTable(int priority);
  void applyRowStyle(const QString& code);
  void updateSummary();

  QHash<QString, Row> rows_;
  QTableWidget* tables_[3] = {nullptr, nullptr, nullptr};
  QLabel* summary_ = nullptr;
  QPushButton* resetButton_ = nullptr;
};

}  // namespace mats::gui
