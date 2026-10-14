"""展示低频 eBPF 周期统计；数值无需再做差分或累计。"""

from PyQt5.QtWidgets import QFormLayout, QGroupBox, QLabel, QVBoxLayout, QWidget


class EbpfWidget(QWidget):
    def __init__(self, parent=None):
        super().__init__(parent)
        layout = QVBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        scheduler = QGroupBox("Scheduler · 每周期 context switch count")
        form = QFormLayout(scheduler)
        self.cpu_labels = {}
        for cpu in range(4):
            label = QLabel("—")
            self.cpu_labels[cpu] = label
            form.addRow("CPU{}".format(cpu), label)
        self.scheduler_total = QLabel("—")
        form.addRow("总计 (cpu=-1)", self.scheduler_total)
        layout.addWidget(scheduler)

        tcp = QGroupBox("TCP · 每周期重传")
        tcp_form = QFormLayout(tcp)
        self.tcp_count = QLabel("—")
        tcp_form.addRow("Retransmit count", self.tcp_count)
        layout.addWidget(tcp)

        block = QGroupBox("Block IO · 每周期延迟")
        block_form = QFormLayout(block)
        self.io_count = QLabel("—")
        self.avg_latency = QLabel("—")
        self.max_latency = QLabel("—")
        block_form.addRow("IO count", self.io_count)
        block_form.addRow("Avg latency", self.avg_latency)
        block_form.addRow("Max latency", self.max_latency)
        layout.addWidget(block)

    def update_metric(self, metric):
        """只用 cpu=-1 更新 TCP 总计，避免总计与分 CPU 的重复加总。"""
        if not metric.available:
            self.clear_type(metric.type)
            return
        data = metric.data
        if metric.type == "scheduler_stats":
            label = self.scheduler_total if data["cpu"] == -1 else self.cpu_labels.get(data["cpu"])
            if label is not None:
                label.setText(str(data["context_switch_count"]))
        elif metric.type == "tcp_retransmit_stats" and data["cpu"] == -1:
            self.tcp_count.setText(str(data["retransmit_count"]))
        elif metric.type == "block_io_stats":
            self.io_count.setText(str(data["io_count"]))
            self.avg_latency.setText("{:.2f} us".format(data["avg_latency_us"]))
            self.max_latency.setText("{} us".format(data["max_latency_us"]))

    def clear_type(self, metric_type):
        groups = {
            "scheduler_stats": list(self.cpu_labels.values()) + [self.scheduler_total],
            "tcp_retransmit_stats": [self.tcp_count],
            "block_io_stats": [self.io_count, self.avg_latency, self.max_latency],
        }
        for label in groups.get(metric_type, []):
            label.setText("无有效数据")

    def reset(self):
        for metric_type in ("scheduler_stats", "tcp_retransmit_stats", "block_io_stats"):
            self.clear_type(metric_type)
