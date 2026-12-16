# 主窗口接收 Metric 批次，更新历史、控件和规则引擎，并用定时器刷新新鲜度。
"""主窗口：通过 Qt queued signal 在 GUI 线程消费接收线程的指标。"""

import time

from PyQt5.QtCore import Qt, QTimer, pyqtSlot
from PyQt5.QtWidgets import (
    QFrame, QGridLayout, QHBoxLayout, QLabel, QMainWindow, QScrollArea, QVBoxLayout, QWidget,
)

try:
    from .diagnosis_engine import DiagnosisEngine
    from .tcp_server import TcpMetricServer
    from .theme import STYLE
    from .widgets.cpu_widget import CpuWidget
    from .widgets.memory_widget import MemoryWidget
    from .widgets.ebpf_widget import EbpfWidget
    from .widgets.diagnosis_widget import DiagnosisWidget
except ImportError:
    from diagnosis_engine import DiagnosisEngine
    from tcp_server import TcpMetricServer
    from theme import STYLE
    from widgets.cpu_widget import CpuWidget
    from widgets.memory_widget import MemoryWidget
    from widgets.ebpf_widget import EbpfWidget
    from widgets.diagnosis_widget import DiagnosisWidget


class Dashboard(QMainWindow):
    # 创建诊断引擎、指标卡片和接收线程，并接好 GUI 刷新信号。
    def __init__(self, host="0.0.0.0", port=5000, diagnosis_options=None):
        super().__init__()
        self.setWindowTitle("RK3568 Linux Performance Diagnostic System")
        self.resize(1360, 900)
        self.engine = DiagnosisEngine(**(diagnosis_options or {}))
        self.received_count = 0
        self.connection_label = QLabel("准备监听 {}:{}".format(host, port))
        self.connection_label.setTextFormat(Qt.PlainText)
        self.connection_label.setObjectName("connectionText")
        self.summary_label = QLabel("已接收 Metric：0")
        self.summary_label.setObjectName("footerText")
        self.summary_label.setWordWrap(True)
        self.cpu_widget = CpuWidget()
        self.memory_widget = MemoryWidget()
        self.cpu_widget.setMaximumHeight(270)
        self.memory_widget.setMaximumHeight(270)
        self.ebpf_widget = EbpfWidget()
        self.diagnosis_widget = DiagnosisWidget()

        content = QWidget()
        content.setObjectName("dashboardContent")
        layout = QVBoxLayout(content)
        layout.setContentsMargins(22, 18, 22, 14)
        layout.setSpacing(14)
        # 顶部集中品牌和连接状态，不占用指标卡片的阅读空间。
        header = QFrame()
        header.setObjectName("topBar")
        header_layout = QHBoxLayout(header)
        header_layout.setContentsMargins(22, 16, 22, 16)
        heading = QVBoxLayout()
        heading.setSpacing(3)
        brand = QLabel("EDGE OBSERVABILITY  /  ARM64")
        brand.setObjectName("brand")
        title = QLabel("RK3568 · Linux Observer")
        title.setObjectName("pageTitle")
        subtitle = QLabel("性能监控与内核诊断  ·  系统指标 / eBPF / 规则分析")
        subtitle.setObjectName("pageSubtitle")
        for label in (brand, title, subtitle):
            heading.addWidget(label)
        header_layout.addLayout(heading, 1)
        connection = QVBoxLayout()
        connection.setSpacing(8)
        self.connection_badge = QLabel("●  等待连接")
        self.connection_badge.setObjectName("connectionBadge")
        self.connection_badge.setStyleSheet("background: #29405a; color: #cbd5e1;")
        connection.addWidget(self.connection_badge, 0, Qt.AlignRight)
        connection.addWidget(self.connection_label, 0, Qt.AlignRight)
        header_layout.addLayout(connection)
        layout.addWidget(header)
        grid = QGridLayout()
        grid.setHorizontalSpacing(16)
        grid.setVerticalSpacing(14)
        grid.addWidget(self.cpu_widget, 0, 0)
        grid.addWidget(self.memory_widget, 0, 1)
        grid.addWidget(self.ebpf_widget, 1, 0)
        grid.addWidget(self.diagnosis_widget, 1, 1)
        grid.setColumnStretch(0, 7)
        grid.setColumnStretch(1, 4)
        grid.setRowStretch(0, 0)
        grid.setRowStretch(1, 1)
        layout.addLayout(grid, 1)
        layout.addWidget(self.summary_label)
        # 小分辨率虚拟机桌面也可滚动查看全部面板。
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setWidget(content)
        self.setCentralWidget(scroll)
        self.setStyleSheet(STYLE)

        # 显式 queued connection 保证 socket 工作线程不会直接操作 QWidget。
        self.server = TcpMetricServer(host, port, self)
        self.server.metrics_received.connect(self.on_metrics, Qt.QueuedConnection)
        self.server.connection_changed.connect(self.on_connection, Qt.QueuedConnection)
        self.server.error_occurred.connect(self.on_error, Qt.QueuedConnection)
        # GUI 定时器只负责过期显示和诊断，不执行 socket.recv。
        self.refresh_timer = QTimer(self)
        self.refresh_timer.setInterval(1000)
        self.refresh_timer.timeout.connect(self.refresh)
        self.refresh_timer.start()
        self.server.start()

    @pyqtSlot(object)
    # 在 GUI 线程接收一个批次。通过引擎校验的样本才进入控件。
    def on_metrics(self, metrics):
        now = time.monotonic()
        for metric in metrics:
            valid = self.engine.update(metric, now)
            self.received_count += 1
            if not valid:
                # 由 refresh 统一清理失效显示，禁止坏数值进入 QWidget 格式化路径。
                continue
            if metric.type == "cpu":
                self.cpu_widget.update_metric(metric, now)
            elif metric.type == "memory":
                self.memory_widget.update_metric(metric)
            elif metric.type in ("scheduler_stats", "tcp_retransmit_stats", "block_io_stats", "scheduler_latency"):
                self.ebpf_widget.update_metric(metric)
        # disk/network/process 同样解析并保存最近对象，只是不设置额外图表。
        types = sorted({key[0] for key in self.engine.latest})
        self.summary_label.setText("已接收 Metric：{} | 类型：{}".format(
            self.received_count, ", ".join(types)))
        self.refresh()

    @pyqtSlot(bool, str)
    # 更新连接状态，并清除上一连接的指标和诊断历史。
    def on_connection(self, connected, message):
        self.connection_label.setText(message)
        self.connection_label.setStyleSheet("color: {};".format("#a7f3d0" if connected else "#cbd5e1"))
        self.connection_badge.setText("●  已连接" if connected else "●  等待连接")
        self.connection_badge.setStyleSheet("background: {}; color: {};".format(
            "#164e4b" if connected else "#29405a", "#7ee4ce" if connected else "#cbd5e1"))
        # 无论断线还是新连接，均清除旧数值、报警与历史基线。
        self.engine.reset()
        self.cpu_widget.reset()
        self.memory_widget.reset()
        self.ebpf_widget.reset()
        self.summary_label.setText("已接收 Metric：{} | 当前连接等待数据".format(self.received_count))
        self.diagnosis_widget.update_result(self.engine.evaluate())

    @pyqtSlot(str)
    # 将接收线程报告的错误显示在状态栏。
    def on_error(self, message):
        # 错误持续保留在状态栏，断线状态更新不会把原因覆盖掉。
        self.statusBar().showMessage(message)

    # 按本机单调时间检查各项数据，清除过期显示后重算诊断。
    def refresh(self):
        now = time.monotonic()
        self.cpu_widget.refresh(now)
        if self.engine.fresh_metric("cpu", now=now) is None:
            self.cpu_widget.set_unavailable()
        if self.engine.fresh_metric("memory", now=now) is None:
            self.memory_widget.reset()
        for cpu, label in self.ebpf_widget.cpu_labels.items():
            if self.engine.fresh_metric("scheduler_stats", cpu, now) is None:
                label.setText("无有效数据")
        if self.engine.fresh_metric("scheduler_stats", now=now) is None:
            self.ebpf_widget.scheduler_total.setText("无有效数据")
        for metric_type in ("tcp_retransmit_stats", "block_io_stats", "scheduler_latency"):
            if self.engine.fresh_metric(metric_type, now=now) is None:
                self.ebpf_widget.clear_type(metric_type)
        self.diagnosis_widget.update_result(self.engine.evaluate(now))

    def closeEvent(self, event):
        """先请求接收线程退出，确认退出后再销毁窗口及 QThread。"""
        self.server.stop()
        if not self.server.wait(1500):
            self.statusBar().showMessage("正在等待 TCP 接收线程退出，请稍后关闭。")
            event.ignore()
            return
        self.refresh_timer.stop()
        event.accept()
