#pragma once

namespace vsgraysim::gui {
// Keep workspace colors local so embedded tools and the launcher retain their own palettes.
inline constexpr auto workspaceStyle=R"QSS(
QWidget#workspace { background:#141a24; }
QWidget { color:#dbe4f0; font-size:14px; }
QLabel { background:transparent; }
QLabel#title { font-size:24px; font-weight:650; color:#f0f3f8; }
QLabel#connection { color:#83d9c3; }
QLabel#secondary { color:#a7b6cb; }
QLabel#section { font-size:16px; font-weight:600; color:#ecf2fb; }
QTabWidget::pane { background:#1b2230; border:1px solid #303c50; border-radius:6px; }
QTabBar::tab { padding:11px 23px; color:#a7b6cb; margin-right:6px; border-bottom:3px solid transparent; }
QTabBar::tab:selected { color:#eef5ff; border-bottom-color:#519ee8; font-weight:600; }
QTabBar::tab:hover { background:#232f42; }
QListView#lobbyGrid { border:none; background:transparent; outline:0; }
QToolButton#viewList, QToolButton#viewCards { padding:6px 12px; color:#b1c1d6; border:1px solid #374965; background:#192437; }
QToolButton#viewCards { border-top-left-radius:6px; border-bottom-left-radius:6px; }
QToolButton#viewList { border-top-right-radius:6px; border-bottom-right-radius:6px; }
QToolButton#viewList:hover, QToolButton#viewCards:hover { background:#263953; }
QToolButton#viewList:checked, QToolButton#viewCards:checked { background:#284e78; color:#f5f9ff; border-color:#538dc6; }
QToolButton#viewList:focus, QToolButton#viewCards:focus { border-color:#91caff; }
QTableWidget { background:#171f2c; alternate-background-color:#1c2636; border:1px solid #334159;
    border-radius:5px; selection-background-color:#28486b; selection-color:white; outline:0; }
QHeaderView { background:#243044; border:none; }
QHeaderView::section { background:#243044; color:#aebfd5; padding:8px 5px; border:none; font-weight:600; }
QTableWidget::item { padding:2px 7px; border:none; }
QTableWidget::item:hover { background:#253951; }
QTableWidget::item:selected { background:#28486b; color:#eff6ff; }
QPushButton, QComboBox, QLineEdit { background:#243044; border:1px solid #3a4a66; border-radius:5px;
    padding:7px 15px; min-height:20px; }
QPushButton:hover, QComboBox:hover { background:#2e3d57; border-color:#5484ba; }
QPushButton:pressed { background:#3a4c6e; }
QPushButton#primary { color:#fff; background:#2364a6; border-color:#478ad1; font-weight:600; }
QPushButton#primary:hover { background:#3079c5; }
QPushButton:disabled, QPushButton#primary:disabled, QComboBox:disabled { background:#1d2634; color:#7b8ba3; border-color:#303c50; }
QComboBox QAbstractItemView { color:#dbe4f0; background:#1b2534; selection-background-color:#28486b; }
QScrollBar:vertical { background:#151c28; width:10px; }
QScrollBar::handle:vertical { background:#40516a; min-height:24px; border-radius:4px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
QToolTip { color:#eef5ff; background:#263852; border:1px solid #516681; padding:5px; }
)QSS";
}
