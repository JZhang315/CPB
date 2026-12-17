#include "Theme.h"

namespace theme {

QColor frameColor(char t) {
    switch (t) {
    case 'I': return frameI;
    case 'P': return frameP;
    case 'B': return frameB;
    default: return frameOther;
    }
}

QString styleSheet() {
    return QStringLiteral(R"(
* { font-family: "Segoe UI", "Noto Sans", "DejaVu Sans", sans-serif; }
QMainWindow, QWidget#central, QStackedWidget, QWidget#pageViewport, QScrollArea, QScrollArea > QWidget > QWidget#page { background: #15171c; }
QWidget { color: #e6e9ee; font-size: 10pt; }
QToolTip { background: #232830; color: #e6e9ee; border: 1px solid #3a404a; padding: 4px; }

/* top bar */
QWidget#topBar { background: #1a1d22; border-bottom: 1px solid #2c3037; }
QLabel#appTitle { font-size: 13pt; font-weight: 600; color: #e6e9ee; }
QLabel#pageTitle { font-size: 13pt; color: #e6e9ee; padding-left: 18px; }
QLabel#statusDot { color: #9aa3af; padding: 0 6px; }

/* dock widgets */
QDockWidget { color: #e6e9ee; font-weight: 600; }
QDockWidget::title { background: #1a1d22; padding: 7px 10px; border-bottom: 1px solid #2c3037; border-left: 1px solid #2c3037; }
QMainWindow::separator { background: #2c3037; width: 3px; height: 3px; }
QMainWindow::separator:hover { background: #4a80d8; }
QPushButton:checked { background: #253a5c; border: 1px solid #4a80d8; color: #ffffff; }
/* sidebar */
QListWidget#sidebar { background: #1a1d22; border: none; border-right: 1px solid #2c3037; outline: none; padding-top: 6px; }
QListWidget#sidebar::item { color: #c9ced6; padding: 8px 12px; border-left: 3px solid transparent; margin: 1px 0; }
QListWidget#sidebar::item:hover { background: #20242b; }
QListWidget#sidebar::item:disabled { color: #6b737d; padding: 10px 12px 2px 16px; border-left: 3px solid transparent; background: transparent; }
QListWidget#sidebar::item:selected { background: #252b35; color: #ffffff; border-left: 3px solid #4a80d8; }

/* cards */
QFrame#card { background: #1c1f25; border: 1px solid #2c3037; border-radius: 3px; }
QLabel#cardTitle { color: #d9dde3; font-size: 10.5pt; }
QLabel#cardValue { font-size: 17pt; font-weight: 600; }
QLabel#cardValueCompact { font-size: 12.5pt; font-weight: 600; }
QLabel#cardSub { color: #9aa3af; font-size: 9pt; }
QLabel#kvKey { color: #9aa3af; }

QLabel#muted { color: #9aa3af; }
QLabel#hint { color: #6b737d; font-size: 9pt; }
QToolButton#sectionHeader { color: #e6e9ee; font-size: 11.5pt; font-weight: 600; border: none; background: transparent; padding: 4px 0; }

/* inputs */
QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox, QPlainTextEdit {
    background: #15171c; border: 1px solid #333842; border-radius: 3px; padding: 4px 6px; color: #e6e9ee;
    selection-background-color: #2e4775;
}
QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus, QPlainTextEdit:focus { border: 1px solid #4a80d8; }
QComboBox::drop-down { border: none; width: 22px; }
QComboBox QAbstractItemView { background: #1c1f25; border: 1px solid #333842; selection-background-color: #2e4775; }
QCheckBox::indicator, QRadioButton::indicator { width: 14px; height: 14px; }

QPushButton { background: #252a32; border: 1px solid #363c46; border-radius: 3px; padding: 6px 14px; color: #e6e9ee; }
QPushButton:hover { background: #2c323c; }
QPushButton:pressed { background: #20242b; }
QPushButton:disabled { color: #6b737d; background: #1e2127; }
QPushButton#primary { background: #2f6b2a; border: 1px solid #3e8a37; color: #ffffff; font-weight: 600; }
QPushButton#primary:hover { background: #377d31; }
QPushButton#danger { background: #6b2a2a; border: 1px solid #8a3737; color: #ffffff; font-weight: 600; }
QPushButton#link { background: transparent; border: none; color: #c9ced6; text-align: left; padding: 10px 2px; }
QPushButton#link:hover { color: #ffffff; }

/* tables / trees */
QTableView, QTreeWidget, QTreeView, QListWidget {
    background: #1c1f25; alternate-background-color: #1f232a; border: 1px solid #2c3037; gridline-color: #2a2e35;
    selection-background-color: #2e4775; selection-color: #ffffff;
}
QHeaderView::section { background: #20242b; color: #9aa3af; border: none; border-right: 1px solid #2c3037;
                       border-bottom: 1px solid #2c3037; padding: 5px 6px; }
QTableCornerButton::section { background: #20242b; border: none; }

QScrollBar:vertical { background: #15171c; width: 10px; margin: 0; }
QScrollBar::handle:vertical { background: #333842; min-height: 30px; border-radius: 4px; }
QScrollBar:horizontal { background: #15171c; height: 10px; margin: 0; }
QScrollBar::handle:horizontal { background: #333842; min-width: 30px; border-radius: 4px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: none; }

QSplitter::handle { background: #2c3037; }
QStatusBar { background: #1a1d22; border-top: 1px solid #2c3037; color: #9aa3af; }
QStatusBar QLabel { color: #9aa3af; padding: 0 8px; }
QProgressBar { background: #15171c; border: 1px solid #333842; border-radius: 3px; height: 6px; text-align: center; }
QProgressBar::chunk { background: #6cc24a; }
QTabWidget::pane { border: 1px solid #2c3037; background: #1c1f25; }
QTabBar::tab { background: #1a1d22; color: #9aa3af; padding: 6px 14px; border: 1px solid #2c3037; border-bottom: none; }
QTabBar::tab:selected { background: #1c1f25; color: #e6e9ee; }
QMenu { background: #1c1f25; border: 1px solid #333842; }
QMenu::item:selected { background: #2e4775; }
)");
}

} // namespace theme
