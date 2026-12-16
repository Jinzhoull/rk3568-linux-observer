# CPU 图表控件：接收主线程传来的时间序列并刷新使用率曲线。
"""CPU 利用率与最近 60 秒曲线；只在 GUI 线程更新。"""

import time
from collections import deque

import pyqtgraph as pg
from PyQt5.QtGui import QFont
from PyQt5.QtWidgets import QGroupBox, QLabel, QVBoxLayout
try:
    from ..theme import add_card_header
except ImportError:
    from theme import add_card_header


class CpuWidget(QGroupBox):
    # 创建 60 秒曲线和当前利用率标签。
    def __init__(self, parent=None):
        super().__init__("CPU  /  实时利用率", parent)
        # 限定条数和时间双重边界，即使发送频率异常也不会无限增长。
        # 每项为 (本机收到的单调时间秒, 利用率百分比)。
        self.samples = deque(maxlen=600)
        self.usage_label = QLabel("当前利用率：等待数据")
        self.usage_label.setObjectName("primaryValue")
        self.plot = pg.PlotWidget(background="white")
        # 控制曲线区高度，常见 1080p/虚拟机窗口能同时看到下方的 eBPF 面板。
        self.plot.setMinimumHeight(140)
        self.plot.setMaximumHeight(180)
        self.plot.setLabel("left", "CPU", units="%")
        self.plot.setLabel("bottom", "距现在", units="s")
        self.plot.setXRange(-60, 0, padding=0)
        self.plot.setYRange(0, 100, padding=0)
        self.plot.setMouseEnabled(x=False, y=False)
        self.plot.showGrid(x=False, y=True, alpha=0.10)
        self.plot.hideButtons()
        self.plot.setMenuEnabled(False)
        for name in ("left", "bottom"):
            axis = self.plot.getAxis(name)
            axis.setPen(pg.mkPen("#dbe5ef"))
            axis.setTextPen(pg.mkPen("#8191a6"))
            axis.setTickFont(QFont("DejaVu Sans", 8))
            axis.setLabel(axis.labelText, units=axis.labelUnits, color="#8191a6", **{"font-size": "10px"})
        self.curve = self.plot.plot(pen=pg.mkPen("#0d9488", width=2.5),
                                    fillLevel=0, brush=pg.mkBrush(20, 184, 166, 25), antialias=True)
        layout = QVBoxLayout(self)
        layout.setSpacing(7)
        add_card_header(self, layout, self.title())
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

    # 将当前读数标为不可用，历史曲线仍按时间滑出。
    def set_unavailable(self):
        self.usage_label.setText("当前利用率：无有效数据")

    # 连接切换时清空曲线与当前读数。
    def reset(self):
        self.samples.clear()
        self.curve.setData([], [])
        self.set_unavailable()
