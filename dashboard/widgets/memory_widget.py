"""内存面板：以 total - available 计算使用量，而不是 total - free。"""

from PyQt5.QtWidgets import QFormLayout, QGroupBox, QLabel, QProgressBar


class MemoryWidget(QGroupBox):
    def __init__(self, parent=None):
        super().__init__("Memory", parent)
        self.total_label = QLabel("—")
        self.available_label = QLabel("—")
        self.usage_label = QLabel("—")
        self.progress = QProgressBar()
        self.progress.setRange(0, 100)
        form = QFormLayout(self)
        form.addRow("Total", self.total_label)
        form.addRow("Available", self.available_label)
        form.addRow("Usage", self.usage_label)
        form.addRow(self.progress)

    def update_metric(self, metric):
        if not metric.available:
            self.reset()
            return
        total = metric.data["total_kb"]
        available = metric.data["available_kb"]
        used = total - available
        percent = used * 100.0 / total
        # 同时显示 MiB 与原始 KiB，方便对应板端 meminfo 数值。
        self.total_label.setText("{:.1f} MiB ({} KiB)".format(total / 1024, total))
        self.available_label.setText("{:.1f} MiB ({} KiB)".format(available / 1024, available))
        self.usage_label.setText("{:.1f} MiB / {:.2f}%".format(used / 1024, percent))
        self.progress.setValue(round(percent))
        self.progress.setFormat("{:.2f}%".format(percent))

    def reset(self):
        for label in (self.total_label, self.available_label, self.usage_label):
            label.setText("无有效数据")
        self.progress.setValue(0)
        self.progress.setFormat("等待数据")
