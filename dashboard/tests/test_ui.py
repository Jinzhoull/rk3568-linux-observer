# 使用无显示 Qt 环境检查控件显示和窗口生命周期。
"""界面层回归；使用合成夹具，不代表新的板端采样或告警测试。"""
import unittest

from dashboard.dashboard import Dashboard
from dashboard.diagnosis_engine import DiagnosisResult
from dashboard.tests.test_dashboard import APP, normal_engine, wait_for


class DashboardAppearanceTests(unittest.TestCase):
    # 启动测试窗口并等待监听就绪。
    def setUp(self):
        self.window = Dashboard("127.0.0.1", 0)
        self.window.show()
        self.assertTrue(wait_for(lambda: "监听" in self.window.connection_label.text()))
        self.window.refresh_timer.stop()

    # 关闭窗口并等待后台线程退出。
    def tearDown(self):
        self.window.close()
        self.assertTrue(self.window.server.wait(1500))
        APP.processEvents()

    # 检查四张内核指标卡各占一个格子。
    def test_four_kernel_cards_form_two_by_two_grid(self):
        layout = self.window.ebpf_widget.layout()
        cards = [layout.itemAtPosition(row, col).widget() for row in range(2) for col in range(2)]
        self.assertEqual(len({id(card) for card in cards}), 4)
        self.assertTrue(all(card.accessibleName() for card in cards))

    # 每张标题应位于对应卡片的白框内部。
    def test_headings_are_explicitly_inside_all_seven_cards(self):
        w = self.window
        layout = w.ebpf_widget.layout()
        cards = [w.cpu_widget, w.memory_widget, w.diagnosis_widget]
        cards += [layout.itemAtPosition(row, col).widget() for row in range(2) for col in range(2)]
        for card in cards:
            with self.subTest(card=card.accessibleName()):
                self.assertEqual(card.title(), "")
                self.assertEqual(card.card_heading.text(), card.accessibleName())
                self.assertGreaterEqual(card.card_heading.y(), 16)
                self.assertTrue(card.rect().contains(card.card_heading.geometry()))

    # 核对延迟、重传等数值的字号、字重和颜色。
    def test_kernel_values_share_font_and_color(self):
        ebpf = self.window.ebpf_widget
        labels = [ebpf.latency_p95, ebpf.latency_p50, ebpf.tcp_rate, ebpf.reset_rate,
                  ebpf.io_p95, ebpf.io_p50, ebpf.avg_latency, ebpf.max_latency, ebpf.io_count]
        APP.processEvents()
        baseline = labels[0]
        for label in labels:
            self.assertEqual(label.objectName(), "statValue")
            self.assertEqual(label.font().pixelSize(), baseline.font().pixelSize())
            self.assertEqual(label.font().weight(), baseline.font().weight())
            self.assertEqual(label.palette().color(label.foregroundRole()),
                             baseline.palette().color(baseline.foregroundRole()))

    # 连接徽标随连接状态切换，断线后诊断回到 UNKNOWN。
    def test_connection_badge_has_no_fake_live_state(self):
        self.assertIn("等待连接", self.window.connection_badge.text())
        self.window.on_connection(True, "已连接测试设备")
        self.assertIn("已连接", self.window.connection_badge.text())
        self.window.on_connection(False, "连接断开")
        self.assertIn("等待连接", self.window.connection_badge.text())
        self.assertEqual(self.window.diagnosis_widget.status_label.text(), "UNKNOWN")

    # 概览和证据页使用同一份三规则状态。
    def test_summary_and_details_keep_same_three_rule_states(self):
        result = normal_engine().evaluate(3)
        widget = self.window.diagnosis_widget
        widget.update_result(result)
        self.assertEqual(widget.tabs.count(), 2)
        self.assertEqual(widget.tabs.currentIndex(), 0)
        for row, rule in zip(widget.rule_rows, result.rules):
            card, title, badge, reason = row
            self.assertFalse(card.isHidden())
            self.assertEqual(title.text(), rule.rule_name)
            self.assertEqual(badge.text(), rule.status)
            self.assertEqual(reason.text(), rule.reason)
            self.assertIn(rule.rule_name, widget.details.toPlainText())

    # 旧结构仍可在证据页展示纯文本说明。
    def test_legacy_result_retains_plain_text_evidence(self):
        widget = self.window.diagnosis_widget
        widget.update_result(DiagnosisResult("UNKNOWN", [], "等待有效数据"))
        self.assertFalse(widget.empty_label.isHidden())
        self.assertTrue(all(card.isHidden() for card, *_ in widget.rule_rows))
        self.assertEqual(widget.details.toPlainText(), "等待有效数据")

    # 验证 1024×768 窗口的内容宽度不超出视口。
    def test_compact_vm_width_does_not_force_horizontal_scrolling(self):
        self.window.resize(1024, 768)
        APP.processEvents()
        scroll = self.window.centralWidget()
        self.assertLessEqual(scroll.widget().width(), scroll.viewport().width())

    # 总体告警时保留其他规则未知的提示。
    def test_warning_changes_color_without_discarding_unknown_rule(self):
        from dashboard.tests.test_correlated_metrics import feed_tcp
        from dashboard.diagnosis_engine import DiagnosisEngine
        engine = DiagnosisEngine()
        feed_tcp(engine, 0)
        feed_tcp(engine, 1)
        widget = self.window.diagnosis_widget
        widget.update_result(engine.evaluate(1))
        self.assertEqual(widget.status_label.text(), "WARNING")
        self.assertIn("#b45309", widget.status_label.styleSheet())
        self.assertEqual(widget.rule_rows[0][2].text(), "UNKNOWN")
        self.assertEqual(widget.rule_rows[2][2].text(), "WARNING")
