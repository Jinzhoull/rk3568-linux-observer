# 定义 Qt 主窗口、图表和状态颜色使用的样式常量。
"""仅供界面使用的颜色和样式；不参与采集、协议或诊断判断。"""

from PyQt5.QtCore import Qt
from PyQt5.QtWidgets import QFrame, QLabel


def add_card_header(panel, layout, title):
    """显式卡片标题：放在白框内部，不使用会骑在边框上的GroupBox原生标题。"""
    panel.setTitle("")
    panel.setAccessibleName(title)
    layout.setContentsMargins(18, 16, 18, 16)
    heading = QLabel(title, panel)
    heading.setObjectName("cardHeading")
    heading.setTextFormat(Qt.PlainText)
    heading.setFixedHeight(24)
    divider = QFrame(panel)
    divider.setObjectName("cardDivider")
    divider.setFixedHeight(1)
    layout.addWidget(heading)
    layout.addWidget(divider)
    panel.card_heading = heading

COLORS = {
    "ink": "#182c45", "muted": "#718198", "teal": "#0d9488",
    "NORMAL": "#15803d", "WARNING": "#b45309", "UNKNOWN": "#64748b",
}

STYLE = """
QMainWindow, QScrollArea { background: #eef3f8; }
QWidget#dashboardContent { background: #eef3f8; }
QWidget { font-family: "Noto Sans CJK SC", "Microsoft YaHei", "DejaVu Sans";
          font-size: 12px; color: #182c45; }
QLabel { background: transparent; }
QFrame#topBar { background: #152c46; border-radius: 14px; }
QLabel#brand { color: #69d3c5; font-size: 10px; font-weight: 600; letter-spacing: 2px; }
QLabel#pageTitle { color: #f8fafc; font-size: 25px; font-weight: 700; }
QLabel#pageSubtitle { color: #a9bacd; font-size: 12px; }
QLabel#connectionBadge { border-radius: 12px; padding: 6px 12px; font-weight: 600; }
QLabel#connectionText { color: #cbd5e1; font-size: 11px; }
QLabel#footerText { color: #718198; font-size: 10px; }
QLabel#muted { color: #718198; font-size: 11px; }
QLabel#eyebrow { color: #718198; font-size: 10px; font-weight: 600; }
QLabel#primaryValue { color: #0d9488; font-size: 25px; font-weight: 700; }
QLabel#statValue { color: #334d69; font-size: 13px; font-weight: 500; }
QLabel#cardHeading { color: #24445f; font-size: 14px; font-weight: 700; }
QFrame#cardDivider { background: #e5edf3; border: none; }
QLabel#cpuNumber { color: #254566; font-family: "DejaVu Sans Mono"; font-size: 15px; font-weight: 600; }
QGroupBox { background: white; border: 1px solid #e0e8f0; border-radius: 12px;
            margin: 0; padding: 0; }
QFrame#cpuTile { background: #f2f6fa; border-radius: 7px; }
QFrame#ruleCard { background: #f7f9fc; border: 1px solid #e7edf4; border-radius: 8px; }
QLabel#ruleTitle { font-size: 12px; font-weight: 600; }
QLabel#ruleReason { font-size: 11px; color: #62758c; }
QProgressBar { background: #e7eff3; border: none; border-radius: 5px; }
QProgressBar::chunk { background: #14b8a6; border-radius: 5px; }
QTabWidget::pane { border: none; background: white; }
QTabBar::tab { background: transparent; color: #7b8ba1; padding: 9px 12px;
              border-bottom: 2px solid transparent; }
QTabBar::tab:selected { color: #0d9488; border-bottom: 2px solid #0d9488; font-weight: 600; }
QTabBar::tab:hover { color: #0d9488; }
QTextEdit { background: #f7f9fc; border: 1px solid #e7edf4; border-radius: 8px;
            padding: 8px; font-family: "DejaVu Sans Mono", "Noto Sans CJK SC"; font-size: 11px;
            selection-background-color: #b8e8e1; }
QScrollArea { border: none; }
QScrollBar:vertical { background: transparent; width: 8px; margin: 3px 0; }
QScrollBar::handle:vertical { background: #c7d3e0; border-radius: 4px; min-height: 28px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }
QStatusBar { background: #eef3f8; color: #64748b; font-size: 11px; }
QToolTip { background: #152c46; color: #f8fafc; border: none; padding: 6px; }
"""
