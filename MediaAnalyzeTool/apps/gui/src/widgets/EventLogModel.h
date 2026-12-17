// Bounded ring of mats::Event shown by EventLogWidget. Columns: Time | Severity | Category | Code | PID | Service | Message.
#pragma once
#include <QAbstractTableModel>
#include <QSet>
#include <QString>
#include <deque>

#include "mats/core/Event.h"

namespace mats::gui {

class EventLogModel : public QAbstractTableModel {
  Q_OBJECT
 public:
  enum Column { ColTime = 0, ColSeverity, ColCategory, ColCode, ColPid, ColService, ColMessage, ColumnCount };
  enum Roles { SeverityRole = Qt::UserRole + 1, EventIndexRole };

  explicit EventLogModel(QObject* parent = nullptr);

  void setMaxEvents(int max);
  int maxEvents() const { return max_; }
  void append(const mats::Event& e);
  void appendBatch(const std::vector<mats::Event>& events);
  void clear();
  const mats::Event& eventAt(int row) const { return events_[size_t(row)]; }
  int countBySeverity(mats::Severity s) const { return counts_[int(s)]; }
  qint64 totalReceived() const { return total_; }
  QStringList categories() const;  // distinct categories seen so far (sorted)

  int rowCount(const QModelIndex& parent = QModelIndex()) const override;
  int columnCount(const QModelIndex& parent = QModelIndex()) const override;
  QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
  QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

  static QString severityName(mats::Severity s);
  static QString formatTime(const mats::Event& e);

 signals:
  void categoryAdded(const QString& category);
  void countsChanged();

 private:
  std::deque<mats::Event> events_;
  int max_ = 50000;
  int counts_[4] = {0, 0, 0, 0};
  qint64 total_ = 0;
  QSet<QString> categories_;
};

}  // namespace mats::gui
