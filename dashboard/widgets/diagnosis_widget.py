"""规则诊断结果面板，以固定的标题、原因、建议展示所有命中项。"""

from PyQt5.QtWidgets import QGroupBox, QLabel, QTextEdit, QVBoxLayout


class DiagnosisWidget(QGroupBox):
    def __init__(self, parent=None):
        super().__init__("Diagnosis · 固定规则诊断", parent)
        self.status_label = QLabel("NORMAL")
        self.status_label.setObjectName("diagnosisStatus")
        self.note_label = QLabel("等待 RK3568 上传数据。")
        self.note_label.setWordWrap(True)
        self.details = QTextEdit()
        self.details.setReadOnly(True)
        layout = QVBoxLayout(self)
        layout.addWidget(self.status_label)
        layout.addWidget(self.note_label)
        layout.addWidget(self.details)

    def update_result(self, result):
        self.status_label.setText(result.status)
        color = "#b45309" if result.status == "WARNING" else "#15803d"
        self.status_label.setStyleSheet("font-size: 24px; font-weight: bold; color: {};".format(color))
        self.note_label.setText(result.note)
        # 用纯文本而非 HTML 显示规则结果，不把收到的数据解释为富文本。
        blocks = ["问题：{}\n原因：{}\n建议：{}".format(
            issue.title, issue.cause, issue.suggestion) for issue in result.issues]
        self.details.setPlainText("\n\n".join(blocks) if blocks else result.note)
