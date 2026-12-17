// Horizontal strip of flow selector cards (name, src -> dst, type, status colour, bitrate). Plain Qt data in,
// flowSelected(id) out; no library types so it builds without mats_st2110.
#pragma once
#include <QColor>
#include <QScrollArea>
#include <QString>
#include <QVector>
#include <QWidget>

class QHBoxLayout;
class QLabel;

namespace mats::gui::ipprobe {

struct FlowCardData {
  int id = -1;
  QString name;
  QString route;       // "10.0.0.1:5000 -> 239.1.1.1:5004"
  QString type;        // "2110-20"
  QString status;      // "OK", "Major" ...
  QString reasons;     // tooltip
  QColor statusColor;
  QString bitrate;
  bool active = true;
  bool monitored = true;
};

class FlowCard : public QWidget {
  Q_OBJECT
 public:
  explicit FlowCard(QWidget* parent = nullptr);
  void setData(const FlowCardData& d);
  const FlowCardData& data() const { return data_; }
  void setSelected(bool selected);
  bool isSelected() const { return selected_; }
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override { return sizeHint(); }

 signals:
  void clicked(int id);
  void monitoredToggled(int id, bool monitored);

 protected:
  void paintEvent(QPaintEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void contextMenuEvent(QContextMenuEvent* e) override;

 private:
  FlowCardData data_;
  bool selected_ = false;
};

class FlowCardStrip : public QScrollArea {
  Q_OBJECT
 public:
  explicit FlowCardStrip(QWidget* parent = nullptr);
  void setCards(const QVector<FlowCardData>& cards);
  void setSelectedId(int id);
  int selectedId() const { return selected_; }
  int cardCount() const { return int(cards_.size()); }
  void setEmptyText(const QString& text);
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

 signals:
  void flowSelected(int id);
  void monitoredToggled(int id, bool monitored);

 private:
  QWidget* content_ = nullptr;
  QHBoxLayout* layout_ = nullptr;
  QLabel* empty_ = nullptr;
  QVector<FlowCard*> cards_;
  int selected_ = -1;
};

}  // namespace mats::gui::ipprobe
