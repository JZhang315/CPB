// Small formatting / colour helpers shared by the IP Probe (ST 2110) pages. Header only, no library types except
// in the MATS_GUI_HAVE_ST2110 section.
#pragma once
#include <QColor>
#include <QFormLayout>
#include <QLabel>
#include <QString>
#include <cmath>
#include <cstdint>

#include "app/ThemeManager.h"

#if MATS_GUI_HAVE_ST2110
#include "mats/st2110/Types.h"
#endif

namespace mats::gui::ipprobe {

inline QString microSign() { return QString(QChar(0x00B5)); }

// 1234.5 ns -> "1.23 us" with automatic unit (ns / us / ms / s).
inline QString fmtNs(double ns, int decimals = 2) {
  if (!std::isfinite(ns)) return QStringLiteral("-");
  const double a = std::fabs(ns);
  if (a < 1000.0) return QString::number(ns, 'f', a < 10.0 ? decimals : 0) + QStringLiteral(" ns");
  if (a < 1e6) return QString::number(ns / 1e3, 'f', decimals) + QLatin1Char(' ') + microSign() + QLatin1Char('s');
  if (a < 1e9) return QString::number(ns / 1e6, 'f', decimals) + QStringLiteral(" ms");
  return QString::number(ns / 1e9, 'f', decimals) + QStringLiteral(" s");
}

inline QString fmtBitrate(double bps) {
  if (!(bps > 0)) return QStringLiteral("0 bit/s");
  if (bps >= 1e9) return QString::number(bps / 1e9, 'f', 3) + QStringLiteral(" Gbit/s");
  if (bps >= 1e6) return QString::number(bps / 1e6, 'f', 2) + QStringLiteral(" Mbit/s");
  if (bps >= 1e3) return QString::number(bps / 1e3, 'f', 1) + QStringLiteral(" kbit/s");
  return QString::number(bps, 'f', 0) + QStringLiteral(" bit/s");
}

inline QString fmtCount(uint64_t v) { return QString::number(qulonglong(v)); }
inline QString fmtCount(int64_t v) { return QString::number(qlonglong(v)); }
inline QString fmtCount(int v) { return QString::number(v); }

inline QString fmtHex32(uint32_t v) {
  return QStringLiteral("0x") + QString::number(qulonglong(v), 16).toUpper().rightJustified(8, QLatin1Char('0'));
}

inline QString fmtPercent(double part, double total, int decimals = 1) {
  return total > 0 ? QString::number(100.0 * part / total, 'f', decimals) + QLatin1Char('%') : QStringLiteral("-");
}

// Coloured "pill" label (PASS / FAIL / ESTIMATED / PRECISE ...). Colours follow the theme's status colours.
inline void setBadge(QLabel* l, const QString& text, const QColor& bg) {
  if (!l) return;
  l->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  l->setText(text);
  const QColor fg = bg.lightnessF() > 0.6 ? QColor(20, 20, 20) : QColor(255, 255, 255);
  l->setStyleSheet(QStringLiteral("QLabel{background:%1;color:%2;border-radius:3px;padding:1px 6px;font-weight:bold;}")
                       .arg(bg.name(), fg.name()));
}

inline void setBadgeNeutral(QLabel* l, const QString& text) {
  if (!l) return;
  l->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  l->setText(text);
  const QColor c = ThemeManager::instance().mutedForeground();
  l->setStyleSheet(QStringLiteral("QLabel{border:1px solid %1;color:%1;border-radius:3px;padding:0px 5px;}").arg(c.name()));
}

// Adds "label: value" to a form and returns the (selectable) value label.
inline QLabel* addValueRow(QFormLayout* form, const QString& label, const QString& tooltip = QString()) {
  auto* v = new QLabel(QStringLiteral("-"));
  v->setTextInteractionFlags(Qt::TextSelectableByMouse);
  v->setMinimumWidth(40);
  auto* l = new QLabel(label);
  if (!tooltip.isEmpty()) {
    l->setToolTip(tooltip);
    v->setToolTip(tooltip);
  }
  form->addRow(l, v);
  return v;
}

inline QFormLayout* makeForm(QWidget* parent) {
  auto* f = new QFormLayout(parent);
  f->setContentsMargins(6, 4, 6, 4);
  f->setHorizontalSpacing(10);
  f->setVerticalSpacing(2);
  f->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  f->setLabelAlignment(Qt::AlignLeft);
  return f;
}

#if MATS_GUI_HAVE_ST2110
inline QColor statusColor(st2110::FlowStatus s) {
  const ThemeManager& tm = ThemeManager::instance();
  switch (s) {
    case st2110::FlowStatus::Critical: return tm.critical();
    case st2110::FlowStatus::Major: return tm.error();
    case st2110::FlowStatus::Minor: return tm.warning();
    case st2110::FlowStatus::Ok: return tm.ok();
    case st2110::FlowStatus::NoChecks: return tm.info();
    case st2110::FlowStatus::NotActive: return tm.mutedForeground();
    case st2110::FlowStatus::NotMonitored: return tm.grid();
  }
  return tm.mutedForeground();
}

inline QString statusText(st2110::FlowStatus s) { return QString::fromLatin1(st2110::flowStatusName(s)); }
inline QString protocolText(st2110::FlowProtocol p) { return QString::fromLatin1(st2110::protocolName(p)); }
#endif

}  // namespace mats::gui::ipprobe
