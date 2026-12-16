# 内存显示控件：展示 Total、Available 和以 Total-Available 计算的使用量。
"""内存面板：以 total - available 计算使用量，而不是 total - free。"""

from PyQt5.QtWidgets import QFormLayout, QGroupBox, QLabel, QProgressBar, QVBoxLayout
try:
    from ..theme import add_card_header
except ImportError:
    from theme import add_card_header


class MemoryWidget(QGroupBox):
    # 创建内存卡片的数值标签和占用率进度条。
    def __init__(self, parent=None):
        super().__init__("MEMORY  /  内存概览", parent)
        self.total_label = QLabel("—")
        self.available_label = QLabel("—")
        self.usage_label = QLabel("—")
        self.usage_label.setObjectName("primaryValue")
        self.usage_label.setWordWrap(True)
        self.progress = QProgressBar()
        self.progress.setRange(0, 100)
        self.progress.setFixedHeight(10)
        self.progress.setTextVisible(False)
        layout = QVBoxLayout(self)
        layout.setSpacing(10)
        add_card_header(self, layout, self.title())
        caption = QLabel("已用内存  /  Total − Available")
        caption.setObjectName("muted")
        layout.addWidget(caption)
        layout.addWidget(self.usage_label)
        layout.addWidget(self.progress)
        layout.addStretch()
        form = QFormLayout()
        form.setVerticalSpacing(8)
        form.addRow("总内存", self.total_label)
        form.addRow("可用内存", self.available_label)
        layout.addLayout(form)

    # 根据 Total 与 Available 计算内存用量和使用率，并更新显示。
    def update_metric(self, metric):
        if not metric.available:
            self.reset()
            return
        total = metric.data["total_kb"]
        available = metric.data["available_kb"]
        # used 仍为 KiB，显示时除以 1024 转为 MiB。
        used = total - available
        percent = used * 100.0 / total
        # 同时显示 MiB 与原始 KiB，方便对应板端 meminfo 数值。
        self.total_label.setText("{:.1f} MiB ({} KiB)".format(total / 1024, total))
        self.available_label.setText("{:.1f} MiB ({} KiB)".format(available / 1024, available))
        self.usage_label.setText("{:.1f} MiB / {:.2f}%".format(used / 1024, percent))
        self.progress.setValue(round(percent))
        self.progress.setFormat("{:.2f}%".format(percent))

    # 把数值恢复为不可用提示，进度条清空。
    def reset(self):
        for label in (self.total_label, self.available_label, self.usage_label):
            label.setText("无有效数据")
        self.progress.setValue(0)
        self.progress.setFormat("等待数据")
