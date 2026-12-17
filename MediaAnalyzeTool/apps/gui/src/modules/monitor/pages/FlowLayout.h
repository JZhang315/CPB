// Minimal flow layout (items wrap to the next row), used for the dashboard input cards.
#pragma once
#include <QLayout>
#include <QList>

namespace mats::gui::monitor {

class FlowLayout : public QLayout {
 public:
  explicit FlowLayout(QWidget* parent = nullptr, int spacing = 8);
  ~FlowLayout() override;

  void addItem(QLayoutItem* item) override;
  int count() const override;
  QLayoutItem* itemAt(int index) const override;
  QLayoutItem* takeAt(int index) override;
  Qt::Orientations expandingDirections() const override;
  bool hasHeightForWidth() const override;
  int heightForWidth(int width) const override;
  QSize minimumSize() const override;
  void setGeometry(const QRect& rect) override;
  QSize sizeHint() const override;

 private:
  int doLayout(const QRect& rect, bool testOnly) const;
  QList<QLayoutItem*> items_;
  int spacing_;
};

}  // namespace mats::gui::monitor
