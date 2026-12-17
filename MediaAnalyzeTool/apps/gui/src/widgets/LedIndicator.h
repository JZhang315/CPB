// Round status LED: Off / Ok / Warning / Error / Unknown, optional blinking.
#pragma once
#include <QColor>
#include <QWidget>

class QTimer;

namespace mats::gui {

class LedIndicator : public QWidget {
  Q_OBJECT
 public:
  enum class State { Off = 0, Ok, Warning, Error, Unknown };
  Q_ENUM(State)

  explicit LedIndicator(QWidget* parent = nullptr);
  explicit LedIndicator(State state, QWidget* parent = nullptr);

  State state() const { return state_; }
  bool isBlinking() const { return blinking_; }
  int diameter() const { return diameter_; }
  // Colour used for a state (defaults come from ThemeManager).
  QColor colorForState(State s) const;
  void setStateColor(State s, const QColor& color);

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override { return sizeHint(); }

  static QString stateName(State s);

 public slots:
  void setState(State state);
  void setBlinking(bool blinking);
  void setDiameter(int px);
  // Convenience: Ok when true, Error when false.
  void setOk(bool ok) { setState(ok ? State::Ok : State::Error); }

 signals:
  void stateChanged(LedIndicator::State state);

 protected:
  void paintEvent(QPaintEvent* e) override;

 private:
  void updateTimer();
  State state_ = State::Off;
  bool blinking_ = false;
  bool blinkPhase_ = true;
  int diameter_ = 12;
  QTimer* timer_ = nullptr;
  QColor custom_[5];
};

}  // namespace mats::gui
