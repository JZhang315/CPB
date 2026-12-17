#pragma once

#include <QFrame>
#include <QLabel>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

class QGridLayout;

// Bordered card with an optional title.
class Card : public QFrame {
    Q_OBJECT
public:
    explicit Card(const QString& title = {}, QWidget* parent = nullptr);
    QVBoxLayout* body() const { return m_body; }
    void setTitle(const QString& t);
    QWidget* headerRight(); // container right of the title

private:
    QLabel* m_title = nullptr;
    QVBoxLayout* m_body = nullptr;
    QWidget* m_headerRight = nullptr;
};

// Card with a title and a big value, like "Streak / 1 day".
class StatCard : public Card {
    Q_OBJECT
public:
    explicit StatCard(const QString& title, QWidget* parent = nullptr);
    void setValue(const QString& v, const QColor& color = QColor());
    void setSub(const QString& s);
    void setCompact(bool on); // smaller value font / height (dense rows of cards)

private:
    QLabel* m_value;
    QLabel* m_sub;
};

// Semi-circular (270°) gauge with red-yellow-green rim.
class GaugeWidget : public QWidget {
    Q_OBJECT
public:
    explicit GaugeWidget(QWidget* parent = nullptr);
    // fraction in [0,1]; text shown in the centre
    void setValue(double fraction, const QString& text, const QColor& color = QColor());
    void setInverted(bool inv) { m_inverted = inv; update(); } // rim colours red at high values
    QSize sizeHint() const override { return {180, 150}; }
    QSize minimumSizeHint() const override { return {120, 110}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    double m_value = 0;
    QString m_text = "-";
    QColor m_color;
    bool m_inverted = false;
};

class GaugeCard : public Card {
    Q_OBJECT
public:
    explicit GaugeCard(const QString& title, QWidget* parent = nullptr);
    GaugeWidget* gauge() const { return m_gauge; }
    void setSub(const QString& s) { m_sub->setText(s); }

private:
    GaugeWidget* m_gauge;
    QLabel* m_sub;
};

// "▾ Title" collapsible section.
class Section : public QWidget {
    Q_OBJECT
public:
    explicit Section(const QString& title, QWidget* parent = nullptr);
    QVBoxLayout* body() const { return m_body; }
    QHBoxLayout* headerLayout() const { return m_header; }
    void setExpanded(bool on);

private:
    QToolButton* m_toggle;
    QWidget* m_content;
    QVBoxLayout* m_body;
    QHBoxLayout* m_header;
};

// key / value rows inside a card
class KeyValueList : public QWidget {
    Q_OBJECT
public:
    explicit KeyValueList(QWidget* parent = nullptr);
    void set(const QString& key, const QString& value, const QColor& valueColor = QColor());
    void clear();
    void setValuesLeftAligned(bool on) { m_left = on; } // for long, wrapping values (set before adding rows)

private:
    QGridLayout* m_grid;
    QHash<QString, QLabel*> m_values;
    int m_rows = 0;
    bool m_left = false;
};

// coloured status dot + text ("● HRD")
class StatusDot : public QLabel {
    Q_OBJECT
public:
    explicit StatusDot(const QString& text, QWidget* parent = nullptr);
    void setState(int state); // 0 = off/grey, 1 = ok/green, 2 = warn/yellow, 3 = error/red

private:
    QString m_text;
};

QString colorText(const QString& text, const QColor& c);
