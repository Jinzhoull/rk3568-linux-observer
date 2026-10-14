"""可重复的 PC 端测试：协议、规则、TCP 半包/重连、GUI 信号与安全关闭。"""

import json
import os
import socket
import time
import unittest

# 自动化测试不依赖虚拟机是否已登录桌面；正常 main.py 不设置此变量。
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PyQt5.QtCore import QThread
from PyQt5.QtWidgets import QApplication

from dashboard.dashboard import Dashboard
from dashboard.diagnosis_engine import DiagnosisEngine
from dashboard.diagnosis_rules import evaluate_rules
from dashboard.metric_parser import MetricParseError, SUPPORTED_TYPES, parse_metric


APP = QApplication.instance() or QApplication([])


def metric(metric_type, **fields):
    """生成与 Observer 结构一致的 JSON；测试也覆盖省略公共可选字段。"""
    return parse_metric(json.dumps(dict(type=metric_type, **fields)))


def wait_for(predicate, timeout=3):
    """持续处理 Qt 事件，等待接收线程通过 queued signal 更新 GUI。"""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        APP.processEvents()
        if predicate():
            return True
        time.sleep(0.01)
    return False


class ParserTests(unittest.TestCase):
    def test_all_eight_metric_types(self):
        cases = [
            metric("cpu", usage_percent=22.3),
            metric("memory", total_kb=1000, available_kb=600, free_kb=300),
            metric("disk", devices=[dict(device="mmcblk0", read_operations=1,
                   write_operations=2, read_bytes=512, write_bytes=1024)]),
            metric("network", interfaces=[dict(name="eth0", rx_bytes=1,
                   tx_bytes=2, rx_packets=3, tx_packets=4)]),
            metric("process", pid=1, cpu_time_ticks=100, cpu_time_seconds=1,
                   rss_kb=123, thread_count=1),
            metric("scheduler_stats", cpu=-1, context_switch_count=100),
            metric("tcp_retransmit_stats", cpu=-1, retransmit_count=2),
            metric("block_io_stats", io_count=5, avg_latency_us=123, max_latency_us=456),
        ]
        self.assertEqual({value.type for value in cases}, SUPPORTED_TYPES)

    def test_unavailable_needs_no_value_fields(self):
        for name in SUPPORTED_TYPES:
            self.assertFalse(metric(name, available=False, timestamp=123).available)

    def test_invalid_and_nonfinite_values(self):
        lines = ["bad json", "[]", '{"type":{}}', '{"type":"unknown"}',
                 '{"type":"cpu","usage_percent":NaN}',
                 '{"type":"cpu","usage_percent":101}',
                 '{"type":"cpu","usage_percent":true}',
                 '{"type":"cpu","usage_percent":2,"available":1}',
                 '{"type":"memory","total_kb":10,"available_kb":20}']
        for line in lines:
            with self.subTest(line=line), self.assertRaises(MetricParseError):
                parse_metric(line)

    def test_u64_counter_precision(self):
        value = 2 ** 64 - 1
        self.assertEqual(metric("scheduler_stats", cpu=-1,
                         context_switch_count=value).data["context_switch_count"], value)


class DiagnosisTests(unittest.TestCase):
    def test_rules_and_strict_boundaries(self):
        self.assertEqual(evaluate_rules(90, 1000, 100, 10000, 5), [])
        self.assertEqual(evaluate_rules(95, 1000, 100, 1, 0), [])
        self.assertEqual(evaluate_rules(95, 2000, 1000, 1, 0), [])
        titles = {issue.title for issue in evaluate_rules(95, 2500, 500, 10001, 6)}
        self.assertEqual(titles, {"CPU竞争异常", "存储延迟异常", "网络质量异常"})

    def test_baseline_recovery_and_staleness(self):
        engine = DiagnosisEngine()
        for now in range(3):
            engine.update(metric("scheduler_stats", cpu=-1, context_switch_count=500), now)
        for value in (metric("cpu", usage_percent=95),
                      metric("scheduler_stats", cpu=-1, context_switch_count=2500),
                      metric("tcp_retransmit_stats", cpu=-1, retransmit_count=6),
                      metric("block_io_stats", io_count=1, avg_latency_us=11000, max_latency_us=20000)):
            engine.update(value, 3)
        self.assertEqual(len(engine.evaluate(3).issues), 3)
        self.assertEqual(engine.evaluate(9).issues, [])
        self.assertIn("过期", engine.evaluate(9).note)
        # 过期后恢复，从新基线开始，不能沿用旧的低值继续触发 CPU 报警。
        engine.update(metric("scheduler_stats", cpu=-1, context_switch_count=2500), 9)
        self.assertIsNone(engine._switch_baseline)
        engine.reset()
        self.assertEqual(engine.latest, {})

    def test_totals_are_not_double_counted(self):
        engine = DiagnosisEngine()
        for cpu in range(4):
            engine.update(metric("tcp_retransmit_stats", cpu=cpu, retransmit_count=2), 0)
        engine.update(metric("tcp_retransmit_stats", cpu=-1, retransmit_count=4), 0)
        self.assertEqual(engine.evaluate(0).issues, [])
        engine.update(metric("tcp_retransmit_stats", available=False), 1)
        self.assertIsNone(engine.fresh_metric("tcp_retransmit_stats", now=1))

    def test_normal_and_warning_recovery(self):
        engine = DiagnosisEngine()
        for now in range(4):
            for value in (metric("cpu", usage_percent=20),
                          metric("scheduler_stats", cpu=-1, context_switch_count=500),
                          metric("tcp_retransmit_stats", cpu=-1, retransmit_count=0),
                          metric("block_io_stats", io_count=1, avg_latency_us=100, max_latency_us=200)):
                engine.update(value, now)
        self.assertEqual(engine.evaluate(3).status, "NORMAL")
        self.assertEqual(engine.evaluate(3).note, "系统运行正常。")
        engine.update(metric("tcp_retransmit_stats", cpu=-1, retransmit_count=6), 4)
        self.assertEqual(engine.evaluate(4).status, "WARNING")
        engine.update(metric("tcp_retransmit_stats", cpu=-1, retransmit_count=0), 5)
        self.assertEqual(engine.evaluate(5).status, "NORMAL")


class TcpGuiTests(unittest.TestCase):
    def setUp(self):
        self.window = Dashboard("127.0.0.1", 0)
        self.window.show()
        self.addCleanup(self._close)
        self.assertTrue(wait_for(lambda: self.window.server.bound_port is not None))
        self.address = ("127.0.0.1", self.window.server.bound_port)

    def _close(self):
        self.window.close()
        self.window.server.stop()
        self.assertTrue(self.window.server.wait(1500))
        APP.processEvents()

    def test_split_coalesced_bad_lines_reconnect_and_gui_values(self):
        with socket.create_connection(self.address) as client:
            client.sendall(b'{"type":"cpu","usage_')
            APP.processEvents()
            self.assertEqual(self.window.received_count, 0)
            lines = [
                dict(type="memory", total_kb=1000, available_kb=600),
                *[dict(type="scheduler_stats", cpu=cpu, context_switch_count=100 + cpu)
                  for cpu in range(4)],
                dict(type="scheduler_stats", cpu=-1, context_switch_count=406),
                dict(type="tcp_retransmit_stats", cpu=0, retransmit_count=99),
                dict(type="tcp_retransmit_stats", cpu=-1, retransmit_count=6),
                dict(type="block_io_stats", io_count=7, avg_latency_us=11000, max_latency_us=23000),
                dict(type="disk", devices=[]), dict(type="network", interfaces=[]),
                dict(type="process", pid=1, cpu_time_ticks=2, cpu_time_seconds=.02,
                     rss_kb=100, thread_count=1),
            ]
            client.sendall(b'percent":22.3}\ninvalid\n\xff\n' +
                           b''.join((json.dumps(value) + '\n').encode() for value in lines))
            self.assertTrue(wait_for(lambda: self.window.received_count == 13))
            self.assertEqual(self.window.server.invalid_line_count, 2)
            self.assertIn("22.30%", self.window.cpu_widget.usage_label.text())
            self.assertIn("40.00%", self.window.memory_widget.usage_label.text())
            self.assertEqual(self.window.ebpf_widget.cpu_labels[3].text(), "103")
            self.assertEqual(self.window.ebpf_widget.scheduler_total.text(), "406")
            self.assertEqual(self.window.ebpf_widget.tcp_count.text(), "6")
            self.assertEqual(self.window.ebpf_widget.io_count.text(), "7")
            self.assertIn("11000.00 us", self.window.ebpf_widget.avg_latency.text())
            self.assertEqual(self.window.diagnosis_widget.status_label.text(), "WARNING")
            self.assertEqual(QThread.currentThread(), self.window.thread())
        self.assertTrue(wait_for(lambda: "连接断开" in self.window.connection_label.text()))
        self.assertFalse(self.window.engine.latest)
        with socket.create_connection(self.address) as client:
            client.sendall(b'{"type":"cpu","usage_percent":5}\n')
            self.assertTrue(wait_for(lambda: self.window.received_count == 14))
            self.assertIn("5.00%", self.window.cpu_widget.usage_label.text())

    def test_close_idle_and_connected(self):
        self.window.close()
        self.assertFalse(self.window.server.isRunning())

    def test_close_with_active_client(self):
        with socket.create_connection(self.address):
            self.assertTrue(wait_for(lambda: "已连接" in self.window.connection_label.text()))
            self.window.close()
            self.assertFalse(self.window.server.isRunning())

    def test_oversized_partial_line_disconnects_then_accepts(self):
        with socket.create_connection(self.address) as client:
            client.sendall(b'x' * (self.window.server.MAX_LINE_BYTES + 1))
            self.assertTrue(wait_for(lambda: "超过 1 MiB" in self.window.statusBar().currentMessage()))
            self.assertTrue(wait_for(lambda: "连接断开" in self.window.connection_label.text()))
        with socket.create_connection(self.address) as client:
            client.sendall(b'{"type":"cpu","usage_percent":8}\r\n\n')
            self.assertTrue(wait_for(lambda: self.window.received_count == 1))

    def test_port_conflict_is_reported(self):
        other = Dashboard(*self.address)
        try:
            self.assertTrue(wait_for(lambda: "TCP Server 无法运行" in other.statusBar().currentMessage()))
        finally:
            other.close()

    def test_plot_time_window_and_stale_display(self):
        widget = self.window.cpu_widget
        widget.update_metric(metric("cpu", usage_percent=30), 1)
        widget.update_metric(metric("cpu", usage_percent=40), 2)
        widget.refresh(62)
        self.assertEqual(list(widget.samples), [(2, 40)])
        self.window.engine.update(metric("cpu", usage_percent=90), time.monotonic() - 6)
        self.window.refresh()
        self.assertIn("无有效数据", widget.usage_label.text())


if __name__ == "__main__":
    unittest.main()
