# eBPF 显示控件：展示切换计数、调度分布、TCP 与 Block 指标及不可用状态。
"""展示低频 eBPF 周期统计；数值无需再做差分或累计。"""

from PyQt5.QtCore import Qt
from PyQt5.QtWidgets import (QFormLayout, QFrame, QGridLayout, QGroupBox, QHBoxLayout,
                             QLabel, QSizePolicy, QVBoxLayout, QWidget)
try:
    from ..theme import add_card_header
except ImportError:
    from theme import add_card_header


class EbpfWidget(QWidget):
    # 创建调度、延迟、网络与存储四张指标卡片。
    def __init__(self, parent=None):
        super().__init__(parent)
        layout = QGridLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(14)
        scheduler = QGroupBox("SCHEDULER  /  上下文切换")
        scheduler_layout = QVBoxLayout(scheduler)
        scheduler_layout.setSpacing(10)
        add_card_header(scheduler, scheduler_layout, scheduler.title())
        total = QHBoxLayout()
        caption = QLabel("每周期总计")
        caption.setObjectName("muted")
        self.scheduler_total = QLabel("—")
        self.scheduler_total.setObjectName("statValue")
        total.addWidget(caption)
        total.addStretch()
        total.addWidget(self.scheduler_total)
        scheduler_layout.addLayout(total)
        cores = QHBoxLayout()
        cores.setSpacing(6)
        # CPU 编号到对应标签的映射，全核累计使用单独的 scheduler_total。
        self.cpu_labels = {}
        for cpu in range(4):
            tile = QFrame()
            tile.setObjectName("cpuTile")
            tile_layout = QVBoxLayout(tile)
            tile_layout.setContentsMargins(8, 6, 8, 6)
            tile_layout.setSpacing(3)
            name = QLabel("CPU {}".format(cpu))
            name.setObjectName("eyebrow")
            label = QLabel("—")
            label.setObjectName("cpuNumber")
            label.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Preferred)
            label.setWordWrap(True)
            self.cpu_labels[cpu] = label
            tile_layout.addWidget(name)
            tile_layout.addWidget(label)
            cores.addWidget(tile, 1)
        scheduler_layout.addLayout(cores)
        layout.addWidget(scheduler, 0, 0)

        latency = QGroupBox("LATENCY  /  唤醒到运行")
        latency_form = self._form(latency)
        self.latency_count = QLabel("无有效数据")
        self.latency_p50 = QLabel("无有效数据")
        self.latency_p95 = QLabel("无有效数据")
        latency_form.addRow("P95 · 近似", self.latency_p95)
        latency_form.addRow("P50 · 近似", self.latency_p50)
        latency_form.addRow("有效样本", self.latency_count)
        layout.addWidget(latency, 0, 1)

        tcp = QGroupBox("TCP  /  网络观测")
        tcp_form = self._form(tcp)
        self.tcp_count = QLabel("—")
        self.tcp_rate, self.reset_rate, self.tcp_window = QLabel("—"), QLabel("—"), QLabel("—")
        self.tcp_window.setObjectName("muted")
        tcp_form.addRow("重传速率", self.tcp_rate)
        tcp_form.addRow("RST 事件速率", self.reset_rate)
        tcp_form.addRow("周期重传次数", self.tcp_count)
        tcp_form.addRow("源窗口", self.tcp_window)
        layout.addWidget(tcp, 1, 0)

        block = QGroupBox("BLOCK I/O  /  请求延迟")
        block_form = self._form(block)
        self.io_count = QLabel("—")
        self.avg_latency = QLabel("—")
        self.max_latency = QLabel("—")
        self.io_p50, self.io_p95 = QLabel("—"), QLabel("—")
        block_form.addRow("P95 · 近似", self.io_p95)
        block_form.addRow("P50 · 近似", self.io_p50)
        block_form.addRow("平均延迟", self.avg_latency)
        block_form.addRow("最大延迟", self.max_latency)
        block_form.addRow("完成请求", self.io_count)
        layout.addWidget(block, 1, 1)
        # 所有字段保留原来的对象与更新入口，仅改卡片排版。
        for label in (self.latency_p95, self.latency_p50, self.latency_count,
                      self.tcp_rate, self.reset_rate, self.tcp_count, self.tcp_window,
                      self.io_count, self.avg_latency, self.max_latency, self.io_p50, self.io_p95):
            if label is not self.tcp_window:
                label.setObjectName("statValue")
            label.setWordWrap(True)
            label.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Preferred)
            label.setTextInteractionFlags(Qt.TextSelectableByMouse)
        layout.setColumnStretch(0, 1)
        layout.setColumnStretch(1, 1)

    @staticmethod
    # 构造带统一标题和分隔线的卡片表单，供多个指标面板复用。
    def _form(panel):
        outer = QVBoxLayout(panel)
        outer.setSpacing(10)
        add_card_header(panel, outer, panel.title())
        form = QFormLayout()
        form.setFormAlignment(Qt.AlignTop)
        form.setHorizontalSpacing(10)
        form.setVerticalSpacing(8)
        form.setFieldGrowthPolicy(QFormLayout.AllNonFixedFieldsGrow)
        outer.addLayout(form, 1)
        return form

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
            self.tcp_rate.setText("{:.3f} events/s".format(data["retransmit_rate"])
                                  if data.get("rate_valid") else "速率不可判定："+data.get("rate_reason", "旧协议"))
            self.reset_rate.setText("{:.3f} events/s".format(data["reset_event_rate"])
                                    if data.get("rate_valid") and data.get("reset_available") else "Reset速率不可用")
            self.tcp_window.setText("{} → {} ns".format(data.get("window_start_ns", "?"), data.get("window_end_ns", "?")))
        elif metric.type == "block_io_stats":
            self.io_count.setText(str(data["io_count"]))
            for label, name in ((self.avg_latency,"avg_latency_us"), (self.max_latency,"max_latency_us"),
                                (self.io_p50,"p50_us"), (self.io_p95,"p95_us")):
                label.setText("{:.2f} us".format(data[name]) if data.get(name) is not None and data["io_count"] else "无有效延迟样本")
        elif metric.type == "scheduler_latency":
            self.latency_count.setText(str(data["sample_count"]))
            for label, name in ((self.latency_p50, "p50_us"), (self.latency_p95, "p95_us")):
                label.setText("{:.3f} us (近似)".format(data[name]) if data["sample_count"] else "无延迟样本")

    # 将指定类型的所有显示字段标为无有效数据。
    def clear_type(self, metric_type):
        groups = {
            "scheduler_stats": list(self.cpu_labels.values()) + [self.scheduler_total],
            "tcp_retransmit_stats": [self.tcp_count,self.tcp_rate,self.reset_rate,self.tcp_window],
            "block_io_stats": [self.io_count,self.avg_latency,self.max_latency,self.io_p50,self.io_p95],
            "scheduler_latency": [self.latency_count, self.latency_p50, self.latency_p95],
        }
        for label in groups.get(metric_type, []):
            label.setText("无有效数据")

    # 恢复四类 eBPF 指标的空状态。
    def reset(self):
        for metric_type in ("scheduler_stats", "tcp_retransmit_stats", "block_io_stats", "scheduler_latency"):
            self.clear_type(metric_type)
