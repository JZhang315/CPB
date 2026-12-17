// Log dock content: plain text view fed by LogBridge with a level filter, copy and clear.
#pragma once
#include <QWidget>
#include <deque>

class QComboBox;
class QPlainTextEdit;

namespace mats::gui {

class LogWidget : public QWidget {
  Q_OBJECT
 public:
  explicit LogWidget(QWidget* parent = nullptr);
  void setMaxLines(int lines);
  int lineCount() const { return int(entries_.size()); }

 public slots:
  // level = int(mats::LogLevel). Connect LogBridge::messageLogged here (queued).
  void appendMessage(int level, const QString& component, const QString& message);
  void setMinimumLevel(int level);
  void clear();
  void copyAll();

 private:
  struct Entry {
    qint64 timeMs;
    int level;
    QString component;
    QString message;
  };
  void rebuild();
  QString format(const Entry& e) const;
  bool passes(const Entry& e) const { return e.level >= minLevel_; }

  QComboBox* levelCombo_ = nullptr;
  QPlainTextEdit* view_ = nullptr;
  std::deque<Entry> entries_;
  int maxLines_ = 5000;
  int minLevel_ = 0;
};

}  // namespace mats::gui
