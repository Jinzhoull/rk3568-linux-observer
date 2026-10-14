"""CPU 利用率与最近 60 秒曲线；只在 GUI 线程更新。"""

import time
from collections import deque

import pyqtgraph as pg
from PyQt5.QtWidgets import QGroupBox, QLabel, QVBoxLayout


class CpuWidget(QGroupBox):
    def __init__(self, parent=None):
        super().__init__("CPU · 最近 60 秒", parent)
        # 限定条数和时间双重边界，即使发送频率异常也不会无限增长。
        self.samples = deque(maxlen=600)
        self.usage_label = QLabel("当前利用率：等待数据")
        self.usage_label.setObjectName("valueLabel")
        self.plot = pg.PlotWidget(background="white")
        # 控制曲线区高度，常见 1080p/虚拟机窗口能同时看到下方的 eBPF 面板。
        self.plot.setMinimumHeight(180)
        self.plot.setMaximumHeight(260)
        self.plot.setLabel("left", "CPU", units="%")
        self.plot.setLabel("bottom", "距现在", units="s")
        self.plot.setXRange(-60, 0, padding=0)
        self.plot.setYRange(0, 100, padding=0)
        self.plot.setMouseEnabled(x=False, y=False)
        self.plot.showGrid(x=True, y=True, alpha=0.2)
        self.curve = self.plot.plot(pen=pg.mkPen("#2563eb", width=2))
        layout = QVBoxLayout(self)
        layout.addWidget(self.usage_label)
        layout.addWidget(self.plot)

    def update_metric(self, metric, now=None):
        """使用本地到达时间画图，板端时钟偏移不影响曲线时间范围。"""
        if not metric.available:
            self.set_unavailable()
            return
        now = time.monotonic() if now is None else now
        usage = metric.data["usage_percent"]
        self.usage_label.setText("当前利用率：{:.2f}%".format(usage))
        self.samples.append((now, usage))
        self.refresh(now)

    def refresh(self, now=None):
        """即使没有新样本，旧数据也会随时间移出 60 秒窗口。"""
        now = time.monotonic() if now is None else now
        while self.samples and now - self.samples[0][0] > 60:
            self.samples.popleft()
        self.curve.setData([stamp - now for stamp, _ in self.samples],
                           [value for _, value in self.samples])

    def set_unavailable(self):
        self.usage_label.setText("当前利用率：无有效数据")

    def reset(self):
        self.samples.clear()
        self.curve.setData([], [])
        self.set_unavailable()
