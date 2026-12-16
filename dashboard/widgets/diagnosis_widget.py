# 诊断显示控件：按规则结果刷新总体状态、证据、原因和排查建议。
"""规则诊断结果面板，以固定的标题、原因、建议展示所有命中项。"""

import json

from PyQt5.QtCore import Qt
from PyQt5.QtWidgets import (QFrame, QGroupBox, QHBoxLayout, QLabel, QScrollArea,
                             QTabWidget, QTextEdit, QVBoxLayout, QWidget)
try:
    from ..theme import COLORS, add_card_header
except ImportError:
    from theme import COLORS, add_card_header


class DiagnosisWidget(QGroupBox):
    # 创建状态标签、逐条规则概览与可复制的证据页。
    def __init__(self, parent=None):
        super().__init__("DIAGNOSIS  /  规则诊断", parent)
        self.status_label = QLabel("UNKNOWN")
        self.status_label.setObjectName("diagnosisStatus")
        self.status_label.setStyleSheet("font-size: 23px; font-weight: 700; color: #64748b;")
        self.note_label = QLabel("等待 RK3568 上传数据。")
        self.note_label.setWordWrap(True)
        self.note_label.setObjectName("muted")
        self.note_label.setTextFormat(Qt.PlainText)
        self.details = QTextEdit()
        self.details.setReadOnly(True)
        self.tabs = QTabWidget()
        overview = QWidget()
        self.rule_layout = QVBoxLayout(overview)
        self.rule_layout.setContentsMargins(0, 10, 3, 0)
        self.rule_layout.setSpacing(8)
        # 三条规则各有一卡，复用卡片及其标题、徽标和理由标签。
        self.rule_rows = []
        # 固定三行重复利用，避免每秒销毁/重建控件导致阅读跳动。
        for _ in range(3):
            card = QFrame()
            card.setObjectName("ruleCard")
            row = QVBoxLayout(card)
            row.setContentsMargins(12, 10, 12, 10)
            row.setSpacing(5)
            header = QHBoxLayout()
            title, badge, reason = QLabel(), QLabel(), QLabel()
            title.setObjectName("ruleTitle")
            reason.setObjectName("ruleReason")
            reason.setWordWrap(True)
            for label in (title, badge, reason):
                label.setTextFormat(Qt.PlainText)
            header.addWidget(title, 1)
            header.addWidget(badge)
            row.addLayout(header)
            row.addWidget(reason)
            self.rule_layout.addWidget(card)
            self.rule_rows.append((card, title, badge, reason))
            card.hide()
        self.empty_label = QLabel("等待有效采样窗口\n连接设备后显示各项规则的判断依据。")
        self.empty_label.setObjectName("muted")
        self.empty_label.setWordWrap(True)
        self.rule_layout.addWidget(self.empty_label)
        self.rule_layout.addStretch()
        overview_scroll = QScrollArea()
        overview_scroll.setWidgetResizable(True)
        overview_scroll.setWidget(overview)
        self.tabs.addTab(overview_scroll, "诊断概览")
        self.tabs.addTab(self.details, "证据详情")
        layout = QVBoxLayout(self)
        layout.setSpacing(9)
        add_card_header(self, layout, self.title())
        layout.addWidget(self.status_label)
        layout.addWidget(self.note_label)
        layout.addWidget(self.tabs, 1)

    # 渲染引擎给出的状态、证据和建议。各项判断结果由 result 提供。
    def update_result(self, result):
        self.status_label.setText(result.status)
        color = COLORS.get(result.status, COLORS["UNKNOWN"])
        self.status_label.setStyleSheet("font-size: 23px; font-weight: 700; color: {};".format(color))
        rules = getattr(result, "rules", [])
        summaries = {"NORMAL": "所有必要规则数据有效，当前未触发异常。",
                     "WARNING": "已确认规则异常，请结合下方证据进一步排查。",
                     "UNKNOWN": "数据缺失、过期或样本不足，当前无法完整判断。"}
        self.note_label.setText(summaries.get(result.status, result.note) if rules else result.note)
        self.note_label.setToolTip(result.note)
        self.empty_label.setVisible(not rules)
        for index, (card, title, badge, reason) in enumerate(self.rule_rows):
            card.setVisible(index < len(rules))
            if index >= len(rules):
                continue
            rule = rules[index]
            title.setText(rule.rule_name)
            badge.setText(rule.status)
            ink, background = {"NORMAL": ("#15803d", "#e5f5ec"),
                               "WARNING": ("#b45309", "#fff1d9"),
                               "UNKNOWN": ("#64748b", "#e9eef5")}.get(rule.status, ("#64748b", "#e9eef5"))
            badge.setStyleSheet("color: %s; background: %s; border-radius: 5px; padding: 3px 7px; font-size: 10px; font-weight: 600;" % (ink, background))
            reason.setText(rule.reason)
            reason.setToolTip(rule.reason)
        # 用纯文本而非 HTML 显示规则结果，不把收到的数据解释为富文本。
        issues = {issue.title: issue for issue in result.issues}
        blocks = []
        for rule in getattr(result, "rules", []):
            blocks.append("规则：{} [{}]\n观测值：{}\n阈值：{}\n数据有效：{}；新鲜：{}\n判断依据：{}".format(
                rule.rule_name, rule.status,
                json.dumps(rule.observed, ensure_ascii=False, sort_keys=True),
                json.dumps(rule.thresholds, ensure_ascii=False, sort_keys=True),
                rule.data_valid, rule.fresh, rule.reason))
            if rule.evidence:
                blocks[-1] += "\n触发证据：" + json.dumps(rule.evidence, ensure_ascii=False, sort_keys=True)
            if rule.windows:
                blocks[-1] += "\n源端窗口：" + json.dumps(rule.windows, ensure_ascii=False)
            if rule.recovery:
                blocks[-1] += "\n恢复情况：" + json.dumps(rule.recovery, ensure_ascii=False)
            if rule.rule_name in issues:
                issue = issues[rule.rule_name]
                blocks[-1] += "\n原因：{}\n建议：{}".format(issue.cause, issue.suggestion)
        if not blocks:  # 兼容旧的三字段 DiagnosisResult。
            blocks = ["问题：{}\n原因：{}\n建议：{}".format(
                issue.title, issue.cause, issue.suggestion) for issue in result.issues]
        self.details.setPlainText("\n\n".join(blocks) if blocks else result.note)
