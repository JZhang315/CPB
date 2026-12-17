#include "widgets/EventLogModel.h"

#include <QColor>
#include <QDateTime>

#include "app/ThemeManager.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

namespace mats::gui {

EventLogModel::EventLogModel(QObject* parent) : QAbstractTableModel(parent) {}

QString EventLogModel::severityName(mats::Severity s) { return QString::fromLatin1(mats::severityName(s)); }

QString EventLogModel::formatTime(const mats::Event& e) {
  if (e.wallTimeNs > 0) {
    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(e.wallTimeNs / 1000000);
    return dt.toString(QStringLiteral("HH:mm:ss.zzz"));
  }
  if (e.streamTimeNs != INT64_MIN) return QString::fromStdString(mats::formatHms(double(e.streamTimeNs) / 1e9));
  return QString();
}

void EventLogModel::setMaxEvents(int max) {
  max_ = qMax(100, max);
  if (int(events_.size()) > max_) {
    const int remove = int(events_.size()) - max_;
    beginRemoveRows(QModelIndex(), 0, remove - 1);
    for (int i = 0; i < remove; ++i) {
      counts_[int(events_.front().severity)]--;
      events_.pop_front();
    }
    endRemoveRows();
  }
}

void EventLogModel::append(const mats::Event& e) {
  std::vector<mats::Event> v{e};
  appendBatch(v);
}

void EventLogModel::appendBatch(const std::vector<mats::Event>& events) {
  if (events.empty()) return;
  // drop oldest first so the view never exceeds max_
  const int overflow = int(events_.size()) + int(events.size()) - max_;
  if (overflow > 0) {
    const int remove = qMin(overflow, int(events_.size()));
    if (remove > 0) {
      beginRemoveRows(QModelIndex(), 0, remove - 1);
      for (int i = 0; i < remove; ++i) {
        counts_[int(events_.front().severity)]--;
        events_.pop_front();
      }
      endRemoveRows();
    }
  }
  const int first = int(events_.size());
  int added = 0;
  QStringList newCats;
  for (const auto& e : events) {
    if (int(events_.size()) >= max_) break;
    events_.push_back(e);
    counts_[int(e.severity)]++;
    ++total_;
    ++added;
    const QString cat = QString::fromStdString(e.category);
    if (!cat.isEmpty() && !categories_.contains(cat)) {
      categories_.insert(cat);
      newCats << cat;
    }
  }
  if (added > 0) {
    beginInsertRows(QModelIndex(), first, first + added - 1);
    endInsertRows();
  }
  for (const auto& c : newCats) Q_EMIT categoryAdded(c);
  Q_EMIT countsChanged();
}

void EventLogModel::clear() {
  beginResetModel();
  events_.clear();
  for (int& c : counts_) c = 0;
  endResetModel();
  Q_EMIT countsChanged();
}

QStringList EventLogModel::categories() const {
  QStringList l(categories_.begin(), categories_.end());
  l.sort();
  return l;
}

int EventLogModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : int(events_.size()); }

int EventLogModel::columnCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : ColumnCount; }

QVariant EventLogModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid() || index.row() < 0 || index.row() >= int(events_.size())) return QVariant();
  const mats::Event& e = events_[size_t(index.row())];
  switch (role) {
    case Qt::DisplayRole:
      switch (index.column()) {
        case ColTime: return formatTime(e);
        case ColSeverity: return severityName(e.severity);
        case ColCategory: return QString::fromStdString(e.category);
        case ColCode: return QString::fromStdString(e.code);
        case ColPid: return e.pid >= 0 ? QStringLiteral("0x%1").arg(e.pid, 4, 16, QLatin1Char('0')) : QString();
        case ColService: return e.serviceId >= 0 ? QString::number(e.serviceId) : QString();
        case ColMessage: return QString::fromStdString(e.message);
        default: return QVariant();
      }
    case Qt::ToolTipRole: {
      QString tip = QString::fromStdString(e.message);
      if (!e.source.empty()) tip += tr("\nSource: %1").arg(QString::fromStdString(e.source));
      if (e.streamTimeNs != INT64_MIN) tip += tr("\nStream time: %1").arg(QString::fromStdString(mats::formatHms(double(e.streamTimeNs) / 1e9)));
      if (e.byteOffset >= 0) tip += tr("\nByte offset: %1").arg(e.byteOffset);
      if (!e.details.isNull() && !e.details.empty()) tip += QLatin1Char('\n') + QString::fromStdString(e.details.dump(2));
      return tip;
    }
    case Qt::ForegroundRole: {
      const ThemeManager& th = ThemeManager::instance();
      switch (e.severity) {
        case mats::Severity::Warning: return th.warning();
        case mats::Severity::Error: return th.error();
        case mats::Severity::Critical: return th.critical();
        default: return QVariant();
      }
    }
    case Qt::TextAlignmentRole:
      if (index.column() == ColPid || index.column() == ColService) return int(Qt::AlignRight | Qt::AlignVCenter);
      return QVariant();
    case SeverityRole: return int(e.severity);
    case EventIndexRole: return index.row();
    default: return QVariant();
  }
}

QVariant EventLogModel::headerData(int section, Qt::Orientation orientation, int role) const {
  if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return QVariant();
  switch (section) {
    case ColTime: return tr("Time");
    case ColSeverity: return tr("Severity");
    case ColCategory: return tr("Category");
    case ColCode: return tr("Code");
    case ColPid: return tr("PID");
    case ColService: return tr("Service");
    case ColMessage: return tr("Message");
    default: return QVariant();
  }
}

}  // namespace mats::gui
