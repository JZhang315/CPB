#include "Widgets.h"
#include "Theme.h"

#include <QConicalGradient>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

QString colorText(const QString& text, const QColor& c) {
    return QStringLiteral("<span style=\"color:%1\">%2</span>").arg(c.name(), text.toHtmlEscaped());
}

// ---------------------------------------------------------------- Card
Card::Card(const QString& title, QWidget* parent) : QFrame(parent) {
    setObjectName("card");
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(14, 10, 14, 12);
    outer->setSpacing(6);
    auto* header = new QHBoxLayout;
    header->setContentsMargins(0, 0, 0, 0);
    m_title = new QLabel(title);
    m_title->setObjectName("cardTitle");
    m_title->setVisible(!title.isEmpty());
    header->addWidget(m_title);
    header->addStretch();
    m_headerRight = new QWidget;
    auto* hr = new QHBoxLayout(m_headerRight);
    hr->setContentsMargins(0, 0, 0, 0);
    hr->setSpacing(6);
    header->addWidget(m_headerRight);
    outer->addLayout(header);
    m_body = new QVBoxLayout;
    m_body->setContentsMargins(0, 0, 0, 0);
    m_body->setSpacing(6);
    outer->addLayout(m_body, 1);
}

void Card::setTitle(const QString& t) {
    m_title->setText(t);
    m_title->setVisible(!t.isEmpty());
}

QWidget* Card::headerRight() { return m_headerRight; }

// ---------------------------------------------------------------- StatCard
StatCard::StatCard(const QString& title, QWidget* parent) : Card(title, parent) {
    m_value = new QLabel("-");
    m_value->setObjectName("cardValue");
    m_value->setAlignment(Qt::AlignCenter);
    m_sub = new QLabel;
    m_sub->setObjectName("cardSub");
    m_sub->setAlignment(Qt::AlignCenter);
    m_sub->setVisible(false);
    m_sub->setWordWrap(true);
    // long values / sub-texts must not dictate the card width (responsive grids)
    m_value->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_sub->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    body()->addWidget(m_value, 1);
    body()->addWidget(m_sub);
    setMinimumHeight(92);
}

void StatCard::setCompact(bool on) {
    m_value->setObjectName(on ? "cardValueCompact" : "cardValue");
    m_sub->setWordWrap(!on); // one line; the full text is in the tooltip
    layout()->setContentsMargins(on ? QMargins(10, 8, 10, 8) : QMargins(14, 10, 14, 12));
    // compact: no fixed minimum - the layout uses the real text height (fonts differ per platform)
    setMinimumHeight(on ? 0 : 92);
}

// Colour a label without style sheets (setStyleSheet re-polishes the widget: far too slow for
// per-frame updates in the player / live views). Only touches the label when something changed.
static void setLabel(QLabel* l, const QString& text, const QColor& color) {
    if (l->text() != text) l->setText(text);
    QColor want = color.isValid() ? color : theme::textPrimary;
    if (l->property("cpbColor").value<QColor>() != want) {
        QPalette pal = l->palette();
        pal.setColor(QPalette::WindowText, want);
        l->setPalette(pal);
        l->setProperty("cpbColor", want);
    }
}

void StatCard::setValue(const QString& v, const QColor& color) { setLabel(m_value, v, color); }

void StatCard::setSub(const QString& s) {
    if (m_sub->text() != s) {
        m_sub->setText(s);
        m_sub->setToolTip(s);
    }
    if (m_sub->isVisible() == s.isEmpty()) m_sub->setVisible(!s.isEmpty());
}

// ---------------------------------------------------------------- Gauge
GaugeWidget::GaugeWidget(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void GaugeWidget::setValue(double f, const QString& text, const QColor& color) {
    m_value = std::clamp(f, 0.0, 1.0);
    m_text = text;
    m_color = color;
    update();
}

void GaugeWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const int side = std::min(width(), int(height() * 1.12));
    const qreal rOuter = side / 2.0 - 4;
    const QPointF c(width() / 2.0, height() / 2.0 + side * 0.06);
    const QRectF outer(c.x() - rOuter, c.y() - rOuter, 2 * rOuter, 2 * rOuter);
    const qreal startDeg = 225, spanDeg = -270;

    // thin rim: red -> yellow -> green (or inverted)
    QConicalGradient g(c, 0);
    // conical gradient angles are counter-clockwise from 3 o'clock; arc goes from 225° to -45°
    auto at = [](double deg) { return std::fmod((deg + 360.0), 360.0) / 360.0; };
    QColor lo = m_inverted ? theme::green : theme::red;
    QColor hi = m_inverted ? theme::red : theme::green;
    g.setColorAt(at(225) - 0.0001, lo);
    g.setColorAt(at(225), lo);
    g.setColorAt(at(150), theme::yellow);
    g.setColorAt(at(90), theme::yellow);
    g.setColorAt(0.0, hi);
    g.setColorAt(1.0, hi);
    g.setColorAt(at(-45), hi);
    QPen rim(QBrush(g), std::max(2.0, side * 0.018), Qt::SolidLine, Qt::FlatCap);
    p.setPen(rim);
    p.drawArc(outer, int(startDeg * 16), int(spanDeg * 16));

    // inner track
    const qreal w = side * 0.085;
    const qreal rIn = rOuter - side * 0.04 - w / 2;
    const QRectF inner(c.x() - rIn, c.y() - rIn, 2 * rIn, 2 * rIn);
    p.setPen(QPen(QColor(0x2b, 0x30, 0x38), w, Qt::SolidLine, Qt::FlatCap));
    p.drawArc(inner, int(startDeg * 16), int(spanDeg * 16));

    // value arc
    QColor vc = m_color.isValid() ? m_color : theme::green;
    if (m_value > 0) {
        p.setPen(QPen(vc, w, Qt::SolidLine, Qt::FlatCap));
        p.drawArc(inner, int(startDeg * 16), int(spanDeg * m_value * 16));
    }

    // text
    QFont f = font();
    f.setPixelSize(std::max(12, int(side * 0.17)));
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    p.setPen(vc);
    p.drawText(QRectF(c.x() - rIn, c.y() - rIn * 0.5, 2 * rIn, rIn), Qt::AlignCenter, m_text);
}

GaugeCard::GaugeCard(const QString& title, QWidget* parent) : Card(title, parent) {
    m_gauge = new GaugeWidget;
    m_sub = new QLabel;
    m_sub->setObjectName("cardSub");
    m_sub->setAlignment(Qt::AlignCenter);
    body()->addWidget(m_gauge, 1);
    body()->addWidget(m_sub);
    setMinimumHeight(190);
}

// ---------------------------------------------------------------- Section
Section::Section(const QString& title, QWidget* parent) : QWidget(parent) {
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(8);
    m_header = new QHBoxLayout;
    m_toggle = new QToolButton;
    m_toggle->setObjectName("sectionHeader");
    m_toggle->setText(title);
    m_toggle->setCheckable(true);
    m_toggle->setChecked(true);
    m_toggle->setArrowType(Qt::DownArrow);
    m_toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_toggle->setCursor(Qt::PointingHandCursor);
    m_header->addWidget(m_toggle);
    m_header->addStretch();
    v->addLayout(m_header);
    m_content = new QWidget;
    m_body = new QVBoxLayout(m_content);
    m_body->setContentsMargins(0, 0, 0, 0);
    m_body->setSpacing(10);
    v->addWidget(m_content, 1);
    connect(m_toggle, &QToolButton::toggled, this, [this](bool on) {
        m_toggle->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
        m_content->setVisible(on);
    });
}

void Section::setExpanded(bool on) { m_toggle->setChecked(on); }

// ---------------------------------------------------------------- KeyValueList
KeyValueList::KeyValueList(QWidget* parent) : QWidget(parent) {
    m_grid = new QGridLayout(this);
    m_grid->setContentsMargins(0, 2, 0, 2);
    m_grid->setHorizontalSpacing(12);
    m_grid->setVerticalSpacing(7);
    m_grid->setColumnStretch(1, 1);
}

void KeyValueList::set(const QString& key, const QString& value, const QColor& color) {
    QLabel* v = m_values.value(key);
    if (!v) {
        auto* k = new QLabel(key);
        k->setObjectName("kvKey");
        v = new QLabel;
        v->setObjectName("kvValue");
        v->setAlignment(m_left ? (Qt::AlignLeft | Qt::AlignTop) : (Qt::AlignRight | Qt::AlignVCenter));
        if (m_left) k->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        v->setTextInteractionFlags(Qt::TextSelectableByMouse);
        v->setWordWrap(true); // long values wrap instead of widening the page
        m_grid->addWidget(k, m_rows, 0);
        m_grid->addWidget(v, m_rows, 1);
        ++m_rows;
        m_values.insert(key, v);
    }
    setLabel(v, value, color);
}

void KeyValueList::clear() {
    for (QLabel* l : m_values) l->setText("-");
}

// ---------------------------------------------------------------- StatusDot
StatusDot::StatusDot(const QString& text, QWidget* parent) : QLabel(parent), m_text(text) {
    setObjectName("statusDot");
    setState(0);
}

void StatusDot::setState(int s) {
    QColor c = s == 1 ? theme::green : s == 2 ? theme::yellow : s == 3 ? theme::red : theme::textMuted;
    setText(QStringLiteral("<span style=\"color:%1\">●</span> %2").arg(c.name(), m_text));
}
