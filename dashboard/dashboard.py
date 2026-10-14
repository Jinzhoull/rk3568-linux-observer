"""主窗口：通过 Qt queued signal 在 GUI 线程消费接收线程的指标。"""

import time

from PyQt5.QtCore import Qt, QTimer, pyqtSlot
from PyQt5.QtWidgets import (
    QGridLayout, QLabel, QMainWindow, QScrollArea, QVBoxLayout, QWidget,
)

try:
    from .diagnosis_engine import DiagnosisEngine
    from .tcp_server import TcpMetricServer
    from .widgets.cpu_widget import CpuWidget
    from .widgets.memory_widget import MemoryWidget
    from .widgets.ebpf_widget import EbpfWidget
    from .widgets.diagnosis_widget import DiagnosisWidget
except ImportError:
    from diagnosis_engine import DiagnosisEngine
    from tcp_server import TcpMetricServer
    from widgets.cpu_widget import CpuWidget
    from widgets.memory_widget import MemoryWidget
    from widgets.ebpf_widget import EbpfWidget
    from widgets.diagnosis_widget import DiagnosisWidget


class Dashboard(QMainWindow):
    def __init__(self, host="0.0.0.0", port=5000):
        super().__init__()
        self.setWindowTitle("RK3568 Linux Performance Diagnostic System")
        self.resize(1120, 850)
        self.engine = DiagnosisEngine()
        self.received_count = 0
        self.connection_label = QLabel("准备监听 {}:{}".format(host, port))
        self.connection_label.setTextFormat(Qt.PlainText)
        self.summary_label = QLabel("已接收 Metric：0")
        self.cpu_widget = CpuWidget()
        self.memory_widget = MemoryWidget()
        self.ebpf_widget = EbpfWidget()
        self.diagnosis_widget = DiagnosisWidget()

        content = QWidget()
        layout = QVBoxLayout(content)
        title = QLabel("RK3568 Linux Performance Diagnostic System")
        title.setStyleSheet("font-size: 21px; font-weight: bold; color: #1e3a8a;")
        layout.addWidget(title)
        layout.addWidget(self.connection_label)
        layout.addWidget(self.summary_label)
        grid = QGridLayout()
        grid.addWidget(self.cpu_widget, 0, 0)
        grid.addWidget(self.memory_widget, 0, 1)
        grid.addWidget(self.ebpf_widget, 1, 0)
        grid.addWidget(self.diagnosis_widget, 1, 1)
        grid.setColumnStretch(0, 3)
        grid.setColumnStretch(1, 2)
        grid.setRowStretch(0, 1)
        grid.setRowStretch(1, 2)
        layout.addLayout(grid)
        # 小分辨率虚拟机桌面也可滚动查看全部面板。
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setWidget(content)
        self.setCentralWidget(scroll)
        self.setStyleSheet("""
            QMainWindow, QScrollArea { background: #f1f5f9; }
            QGroupBox { font-weight: bold; border: 1px solid #cbd5e1;
                        border-radius: 6px; margin-top: 14px; padding-top: 16px; }
            QGroupBox::title { subcontrol-origin: margin; left: 10px; }
            QLabel { font-size: 13px; }
            QLabel#valueLabel { font-size: 19px; color: #1d4ed8; }
            QTextEdit { background: white; border: 1px solid #cbd5e1; }
        """)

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
    def on_metrics(self, metrics):
        now = time.monotonic()
        for metric in metrics:
            self.engine.update(metric, now)
            self.received_count += 1
            if metric.type == "cpu":
                self.cpu_widget.update_metric(metric, now)
            elif metric.type == "memory":
                self.memory_widget.update_metric(metric)
            elif metric.type in ("scheduler_stats", "tcp_retransmit_stats", "block_io_stats"):
                self.ebpf_widget.update_metric(metric)
        # disk/network/process 同样解析并保存最近对象，只是不设置额外图表。
        types = sorted({key[0] for key in self.engine.latest})
        self.summary_label.setText("已接收 Metric：{} | 类型：{}".format(
            self.received_count, ", ".join(types)))
        self.diagnosis_widget.update_result(self.engine.evaluate(now))

    @pyqtSlot(bool, str)
    def on_connection(self, connected, message):
        self.connection_label.setText(message)
        self.connection_label.setStyleSheet("color: {};".format("#15803d" if connected else "#64748b"))
        # 无论断线还是新连接，均清除旧数值、报警与历史基线。
        self.engine.reset()
        self.cpu_widget.reset()
        self.memory_widget.reset()
        self.ebpf_widget.reset()
        self.summary_label.setText("已接收 Metric：{} | 当前连接等待数据".format(self.received_count))
        self.diagnosis_widget.update_result(self.engine.evaluate())

    @pyqtSlot(str)
    def on_error(self, message):
        # 错误持续保留在状态栏，断线状态更新不会把原因覆盖掉。
        self.statusBar().showMessage(message)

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
        for metric_type in ("tcp_retransmit_stats", "block_io_stats"):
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
