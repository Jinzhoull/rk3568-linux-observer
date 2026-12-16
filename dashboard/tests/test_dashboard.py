# Dashboard 回归：解析、规则、TCP 接收、重连和线程退出等行为。
"""可重复的 PC 端测试：协议、规则、TCP 半包/重连、GUI 信号与安全关闭。"""

import json
import os
import socket
import time
import unittest
from itertools import product

# 自动化测试不依赖虚拟机是否已登录桌面；正常 main.py 不设置此变量。
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PyQt5.QtCore import QThread
from PyQt5.QtWidgets import QApplication

from dashboard.dashboard import Dashboard
from dashboard.diagnosis_engine import DiagnosisEngine, DiagnosisResult
from dashboard.metric_parser import (Metric, MetricParseError, SUPPORTED_TYPES, parse_metric,
                                     WAKE_BUCKET_UPPER_US, histogram_percentile)
from dashboard.tests.metric_fixtures import io_metric, tcp_metric


APP = QApplication.instance() or QApplication([])


def metric(metric_type, **fields):
    """生成与 Observer 结构一致的 JSON；测试也覆盖省略公共可选字段。"""
    if metric_type == "cpu":
        fields.setdefault("iowait_percent", 0)
        fields.setdefault("window_start_ns", 1000000000)
        fields.setdefault("window_end_ns", 2000000000)
    return parse_metric(json.dumps(dict(type=metric_type, **fields)))


def latency_metric(p95_us=8, count=100, start=1000000000, end=2000000000, **extra):
    """单桶已知分布，便于检查近似分位数、空窗口和同窗规则。"""
    histogram = [0] * len(WAKE_BUCKET_UPPER_US)
    if count:
        histogram[next(index for index, upper in enumerate(WAKE_BUCKET_UPPER_US) if upper >= p95_us)] = count
    fields = dict(sample_count=count, histogram=histogram, bucket_upper_bounds_us=WAKE_BUCKET_UPPER_US,
                  latency_kind="wakeup_to_run", unit="us",
                  percentile_method="bucket_upper_bound_clamped_to_max",
                  window_start_ns=start, window_end_ns=end,
                  avg_us=p95_us if count else None, max_us=p95_us if count else None,
                  p50_us=p95_us if count else None, p95_us=p95_us if count else None,
                  p99_us=p95_us if count else None)
    fields.update(extra)
    return metric("scheduler_latency", **fields)


def wait_for(predicate, timeout=3):
    """持续处理 Qt 事件，等待接收线程通过 queued signal 更新 GUI。"""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        APP.processEvents()
        if predicate():
            return True
        time.sleep(0.01)
    return False


def normal_engine(**config):
    """四次采样：前三次建立历史，第四次规则才具备足够的比较基线。"""
    engine = DiagnosisEngine(**dict(dict(cpu_sustain_windows=1,io_sustain_windows=1,
                                         network_sustain_windows=1,recovery_windows=1), **config))
    for now in range(4):
        engine.update(metric("scheduler_stats", cpu=-1, context_switch_count=500), now)
    for value in (metric("cpu",usage_percent=20),tcp_metric(),io_metric(),latency_metric()):
        engine.update(value,3)
    return engine


# 按规则名提取状态，方便只断言相关规则。
def rule_states(result):
    return {item.rule_name: item.status for item in result.rules}


def cpu_window(engine, index, cpu=95, p95=8192, count=100, now=None):
    """与Agent一样，每个新窗口只允许贡献一次连续性样本。"""
    now = index if now is None else now
    start, end = (index + 1) * 1000000000, (index + 2) * 1000000000
    for value in (metric("cpu", usage_percent=cpu, window_start_ns=start, window_end_ns=end),
                  metric("scheduler_stats", cpu=-1, context_switch_count=500),
                  latency_metric(p95, count=count, start=start, end=end)):
        engine.update(value, now)
    return engine.evaluate(now).rules[0]


class SchedulerLatencyTests(unittest.TestCase):
    # 拒绝越界阈值、布尔计数与无效配置。
    def test_invalid_rule_configuration(self):
        for config in (dict(cpu_threshold=float("nan")), dict(cpu_threshold=101),
                       dict(latency_p95_us=float("inf")), dict(latency_p95_us="bad"),
                       dict(min_latency_samples=0), dict(cpu_sustain_windows=True),
                       dict(cpu_sustain_windows=1.5), dict(max_window_skew_ns=-1)):
            with self.subTest(config=list(config)), self.assertRaises(ValueError):
                DiagnosisEngine(**config)

    # 重置后清除 CPU 联合异常的连续状态。
    def test_reset_discards_cpu_sustained_state(self):
        engine = normal_engine(cpu_sustain_windows=3)
        for index in (4, 5, 6):
            cpu_window(engine, index)
        self.assertEqual(engine.evaluate(6).rules[0].status, "WARNING")
        engine.reset()
        self.assertEqual(engine.evaluate(6).rules[0].status, "UNKNOWN")
        self.assertEqual(engine._cpu_high_windows, 0)
        self.assertIsNone(engine._cpu_last_window)

    # 对照已知分桶结果，并检查空窗分位数为空。
    def test_known_distribution_and_empty_percentile(self):
        histogram = [0] * 26
        histogram[0], histogram[2], histogram[4] = 10, 8, 2
        self.assertEqual(histogram_percentile(histogram, 20, 10, 50), 1)
        self.assertEqual(histogram_percentile(histogram, 20, 10, 95), 10)
        self.assertIsNone(histogram_percentile([0] * 26, 0, None, 95))
        empty = latency_metric(count=0)
        self.assertIsNone(empty.data["p95_us"])

    # 核对延迟消息的名称、单位、时间戳以及非法字段。
    def test_metric_name_unit_timestamp_and_invalid_samples(self):
        value = latency_metric(timestamp=123456)
        self.assertEqual((value.type, value.timestamp, value.data["unit"]), ("scheduler_latency", 123456, "us"))
        changes = [dict(unit="ms"), dict(latency_kind="all_scheduler_wait"),
                   dict(sample_count=99), dict(p95_us=float("nan")), dict(p95_us=float("inf")),
                   dict(p95_us=-1), dict(p95_us=1), dict(histogram=[0]), dict(max_us=30000001),
                   dict(window_start_ns=2000000000), dict(window_end_ns=0), dict(sample_count=True)]
        for change in changes:
            with self.subTest(change=list(change)), self.assertRaises(MetricParseError):
                parse_metric(json.dumps(dict(value.data, **change)))
        with self.assertRaises(MetricParseError):
            parse_metric(json.dumps(dict(latency_metric(count=0).data, p95_us=0)))

    # 只有 CPU 高而调度延迟低时不告警。
    def test_high_cpu_without_wait_is_not_competition(self):
        engine = normal_engine()
        rule = cpu_window(engine, 4, cpu=99, p95=8)
        self.assertEqual(rule.status, "NORMAL")
        self.assertIn("P95未超过", rule.reason)
        self.assertEqual(cpu_window(engine, 5, cpu=20, p95=8192).status, "NORMAL")

    # 连续三个独立的异常窗口触发，后续正常窗口恢复。
    def test_three_unique_windows_trigger_and_recover(self):
        engine = normal_engine(cpu_sustain_windows=3)
        for index in (4, 5):
            self.assertEqual(cpu_window(engine, index).status, "UNKNOWN")
            for _ in range(4):
                self.assertEqual(engine.evaluate(index).rules[0].status, "UNKNOWN")
        rule = cpu_window(engine, 6)
        self.assertEqual(rule.status, "WARNING")
        self.assertEqual(rule.evidence["observed"]["consecutive_high_windows"], 3)
        self.assertEqual(rule.evidence["observed"]["cpu_window_ns"], [7000000000, 8000000000])
        recovered = cpu_window(engine, 7, p95=8)
        self.assertEqual(recovered.status, "NORMAL")
        self.assertIn("P95未超过阈值/已恢复", recovered.reason)

    # 时间范围不同的样本不能组成联合证据。
    def test_different_windows_are_not_mixed(self):
        engine = normal_engine()
        engine.update(metric("cpu", usage_percent=99), 4)
        engine.update(latency_metric(8192, start=2000000000, end=3000000000), 4)
        rule = engine.evaluate(4).rules[0]
        self.assertEqual(rule.status, "UNKNOWN")
        self.assertIn("窗口不匹配", rule.reason)
        engine.update(latency_metric(8192, start=1050000001, end=2050000001), 4)
        self.assertEqual(engine.evaluate(4).rules[0].status, "UNKNOWN")

    # 切断有缺口的连续性，忽略乱序窗口。
    def test_gap_and_out_of_order_do_not_accumulate(self):
        engine = normal_engine(cpu_sustain_windows=3)
        cpu_window(engine, 4)
        gap = cpu_window(engine, 6)
        self.assertEqual(gap.observed["consecutive_high_windows"], 1)
        self.assertEqual(gap.status, "UNKNOWN")
        old = cpu_window(engine, 5, now=7)
        self.assertEqual(old.status, "UNKNOWN")
        self.assertIn("乱序", old.reason)

    # 检查几类证据不足时的 UNKNOWN 状态。
    def test_missing_stale_unavailable_and_small_samples_are_unknown(self):
        engine = normal_engine()
        del engine.latest[("scheduler_latency", -1)]
        self.assertEqual(engine.evaluate(3).rules[0].status, "UNKNOWN")
        for count in (0, 19):
            self.assertEqual(cpu_window(engine, 4, count=count).status, "UNKNOWN")
        cpu_window(engine, 5)
        engine.update(metric("scheduler_latency", available=False), 6)
        self.assertEqual(engine.evaluate(6).rules[0].status, "UNKNOWN")
        self.assertEqual(normal_engine().evaluate(9).rules[0].status, "UNKNOWN")

    # 阈值可以覆盖，刚好等于阈值不触发。
    def test_thresholds_are_strict_and_configurable(self):
        engine = normal_engine(cpu_threshold=90, latency_p95_us=5000)
        self.assertEqual(cpu_window(engine, 4, cpu=90).status, "NORMAL")
        self.assertEqual(cpu_window(engine, 5, p95=5000).status, "NORMAL")
        self.assertEqual(cpu_window(engine, 6, p95=5001).status, "WARNING")

    # 旧 CPU 数据缺窗口时无法确认调度竞争。
    def test_legacy_cpu_without_window_cannot_confirm_competition(self):
        engine = normal_engine()
        engine.update(parse_metric('{"type":"cpu","usage_percent":99}'), 4)
        engine.update(latency_metric(8192), 4)
        self.assertEqual(engine.evaluate(4).rules[0].status, "UNKNOWN")


class ParserTests(unittest.TestCase):
    # 非法 JSON 或指标类型应报告解析错误。
    def test_abnormal_inputs_are_parse_errors(self):
        lines = [None, 123, {}, "[" * 2000 + "]" * 2000]
        for value in (float("nan"), float("inf"), -float("inf"), -1, True, "12", None, 2 ** 10000):
            lines.append(json.dumps(dict(type="cpu", usage_percent=value)))
        for line in lines:
            with self.subTest(kind=type(line).__name__), self.assertRaises(MetricParseError):
                parse_metric(line)

    # 检查旧 Block 字段的次数和平均/最大延迟关系。
    def test_block_sample_consistency(self):
        for count, average, maximum in ((0, 1, 2), (0, 0, 2), (1, 3, 2)):
            with self.subTest(count=count, average=average), self.assertRaises(MetricParseError):
                metric("block_io_stats", io_count=count, avg_latency_us=average, max_latency_us=maximum)
        self.assertTrue(metric("block_io_stats", io_count=0, avg_latency_us=0, max_latency_us=0).available)

    # 坏数据若能定位来源，应附带一条本地失效通知。
    def test_recognized_invalid_sample_has_local_invalidation(self):
        for kind, fields in (("cpu", dict(usage_percent="bad")),
                             ("scheduler_stats", dict(cpu=-1, context_switch_count=-1))):
            with self.subTest(kind=kind), self.assertRaises(MetricParseError) as caught:
                metric(kind, **fields)
            self.assertEqual(caught.exception.invalid_metric.type, kind)
            self.assertFalse(caught.exception.invalid_metric.available)
            self.assertIn("_validation_error", caught.exception.invalid_metric.data)

    # 为每种协议类型检查至少一条有效样本。
    def test_all_supported_metric_types(self):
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
            latency_metric(),
        ]
        self.assertEqual({value.type for value in cases}, SUPPORTED_TYPES)

    # 不可用的消息只需携带公共字段。
    def test_unavailable_needs_no_value_fields(self):
        for name in SUPPORTED_TYPES:
            self.assertFalse(metric(name, available=False, timestamp=123).available)

    # 过滤超范围、类型错误和非有限数值。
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

    # 大计数保留整数精度，不经过浮点转换。
    def test_u64_counter_precision(self):
        value = 2 ** 64 - 1
        self.assertEqual(metric("scheduler_stats", cpu=-1,
                         context_switch_count=value).data["context_switch_count"], value)


class DiagnosisTests(unittest.TestCase):
    # 各规则都可判断且正常时，总体正常并提供解释。
    def test_all_rules_normal_and_explanation(self):
        result = normal_engine().evaluate(3)
        self.assertEqual(result.status, "NORMAL")
        self.assertEqual(list(rule_states(result).values()), ["NORMAL"] * 3)
        for rule in result.rules:
            self.assertTrue(rule.data_valid)
            self.assertTrue(rule.fresh)
            self.assertTrue(rule.observed)
            self.assertTrue(rule.thresholds)
            self.assertTrue(rule.data_quality)
            self.assertEqual(rule.evidence, {})

    # CPU 告警附带实际观测值和阈值。
    def test_cpu_warning_contains_observed_evidence(self):
        engine = normal_engine()
        engine.update(metric("cpu", usage_percent=95), 4)
        engine.update(metric("scheduler_stats", cpu=-1, context_switch_count=2500), 4)
        engine.update(latency_metric(8192), 4)
        result = engine.evaluate(4)
        self.assertEqual(result.status, "WARNING")
        cpu = result.rules[0]
        self.assertEqual(cpu.status, "WARNING")
        self.assertEqual(cpu.observed["switch_baseline"], 500)
        self.assertEqual(cpu.thresholds["p95_us_gt"], 5000)
        self.assertEqual(cpu.evidence["observed"]["usage_percent"], 95)

    # 逐个移除必需指标，检查对应规则无法判定。
    def test_missing_each_required_metric_is_unknown(self):
        for kind, name in (("cpu", "CPU竞争异常"), ("scheduler_stats", "CPU竞争异常"),
                           ("scheduler_latency", "CPU竞争异常"),
                           ("block_io_stats", "存储延迟异常"), ("tcp_retransmit_stats", "网络质量异常")):
            with self.subTest(kind=kind):
                engine = normal_engine()
                del engine.latest[(kind, -1)]
                result = engine.evaluate(3)
                self.assertEqual(result.status, "UNKNOWN")
                self.assertEqual(rule_states(result)[name], "UNKNOWN")
                self.assertIn("缺少指标", result.note)

    # 验证到达时间恰好五秒和刚超过五秒的区别。
    def test_five_second_freshness_boundary(self):
        engine = normal_engine()
        self.assertEqual(engine.evaluate(8).status, "NORMAL")
        result = engine.evaluate(8.001)
        self.assertEqual(result.status, "UNKNOWN")
        for rule in result.rules:
            self.assertEqual(rule.status, "UNKNOWN")
            self.assertFalse(rule.fresh)
            self.assertIn("过期", rule.reason)

    # 用显式不可用消息清除各规则依赖的旧值。
    def test_available_false_invalidates_each_rule(self):
        for kind in ("cpu", "scheduler_stats", "scheduler_latency", "block_io_stats", "tcp_retransmit_stats"):
            with self.subTest(kind=kind):
                engine = normal_engine()
                self.assertFalse(engine.update(metric(kind, available=False), 4))
                result = engine.evaluate(4)
                self.assertEqual(result.status, "UNKNOWN")
                self.assertIn("available=false", result.note)
                self.assertIsNone(engine.fresh_metric(kind, now=4))

    # 连接重置后，CPU 规则需要重新积累切换基线。
    def test_reset_and_first_samples_need_history(self):
        engine = normal_engine()
        engine.reset()
        self.assertEqual(engine.evaluate(0).status, "UNKNOWN")
        for now in range(3):
            for value in (metric("cpu", usage_percent=10),
                          metric("scheduler_stats", cpu=-1, context_switch_count=100),
                          tcp_metric(),io_metric(),
                          latency_metric()):
                engine.update(value, now)
            result = engine.evaluate(now)
            self.assertEqual(result.status, "UNKNOWN")
            self.assertIn("样本不足", result.rules[0].reason)
        engine.update(metric("scheduler_stats", cpu=-1, context_switch_count=100), 3)
        self.assertEqual(engine.evaluate(3).status, "NORMAL")

    # 枚举三条规则的 27 种组合，核对总状态和证据。
    def test_all_27_rule_status_combinations(self):
        # WARNING 优先于 UNKNOWN；只有三条均 NORMAL 才汇总为 NORMAL。
        for states in product(("NORMAL", "WARNING", "UNKNOWN"), repeat=3):
            with self.subTest(states=states):
                engine = normal_engine()
                cpu_state, block_state, tcp_state = states
                if cpu_state == "UNKNOWN":
                    engine.update(metric("scheduler_latency", available=False), 4)
                else:
                    engine.update(metric("cpu", usage_percent=95 if cpu_state == "WARNING" else 20), 4)
                    engine.update(metric("scheduler_stats", cpu=-1,
                                         context_switch_count=2500 if cpu_state == "WARNING" else 500), 4)
                    engine.update(latency_metric(8192 if cpu_state == "WARNING" else 8), 4)
                if block_state == "UNKNOWN":
                    engine.update(metric("block_io_stats", available=False), 4)
                else:
                    engine.update(io_metric(value=16384 if block_state == "WARNING" else 100),4)
                    # CPU竞争和IO wait可同时成立，但比例不能超过100%。
                    engine.update(metric("cpu",usage_percent=94 if cpu_state=="WARNING" else 20,
                                         iowait_percent=6 if block_state=="WARNING" else 0),4)
                if tcp_state == "UNKNOWN":
                    engine.update(metric("tcp_retransmit_stats", available=False), 4)
                else:
                    engine.update(tcp_metric(6 if tcp_state=="WARNING" else 0,
                                             reset_count=2 if tcp_state=="WARNING" else 0),4)
                result = engine.evaluate(4)
                expected = "WARNING" if "WARNING" in states else "UNKNOWN" if "UNKNOWN" in states else "NORMAL"
                self.assertEqual(result.status, expected)
                self.assertEqual(tuple(rule.status for rule in result.rules), states)
                self.assertEqual(len(result.issues), states.count("WARNING"))
                for rule in result.rules:
                    self.assertTrue(rule.reason)
                    if rule.status == "WARNING":
                        self.assertTrue(rule.evidence)
                if "UNKNOWN" in states:
                    self.assertIn("无法评估", result.note)

    # 绕过 TCP 直接传入坏值也要清理对应来源。
    def test_invalid_direct_values_do_not_crash_or_reuse_old_value(self):
        for value in (None, "bad", {}, [], True, -1, 101, float("nan"), float("inf"),
                      -float("inf"), 2 ** 10000):
            with self.subTest(kind=type(value).__name__):
                engine = normal_engine()
                self.assertFalse(engine.update(Metric("cpu", None, True, {"usage_percent": value}), 4))
                self.assertEqual(engine.evaluate(4).status, "UNKNOWN")
                self.assertIsNone(engine.fresh_metric("cpu", now=4))
        engine = normal_engine()
        for value in (None, {}, [], "bad", Metric("cpu", None, True, None)):
            self.assertFalse(engine.update(value, 4))
        self.assertEqual(engine.evaluate(4).status, "UNKNOWN")

    # 切换计数损坏时清空基线并允许重新预热。
    def test_bad_scheduler_resets_baseline_without_poisoning(self):
        engine = normal_engine()
        engine.update(Metric("scheduler_stats", None, True,
                             dict(cpu=-1, context_switch_count=float("nan"))), 4)
        self.assertIsNone(engine._switch_baseline)
        self.assertEqual(len(engine._switch_history), 0)
        engine.update(metric("scheduler_stats", cpu=-1, context_switch_count=500), 5)
        self.assertEqual(engine.evaluate(5).status, "UNKNOWN")
        self.assertEqual(engine.evaluate(5).rules[0].observed["baseline_samples"], 0)

    # 坏的网络或块请求证据对应 UNKNOWN。
    def test_invalid_tcp_and_block_values_are_unknown(self):
        cases = [("tcp_retransmit_stats", dict(cpu=-1, retransmit_count=value))
                 for value in (None, "bad", True, -1, 1.5, float("nan"), float("inf"), 2 ** 64)]
        cases += [("block_io_stats", dict(io_count=1, avg_latency_us=value, max_latency_us=20000))
                  for value in (None, "bad", True, -1, float("nan"), float("inf"), 30000)]
        cases += [("block_io_stats", dict(io_count=0, avg_latency_us=100, max_latency_us=200))]
        for kind, fields in cases:
            with self.subTest(kind=kind, field_types=[type(value).__name__ for value in fields.values()]):
                engine = normal_engine()
                self.assertFalse(engine.update(Metric(kind, None, True, fields), 4))
                result = engine.evaluate(4)
                self.assertEqual(result.status, "UNKNOWN")
                target = result.rules[1 if kind == "block_io_stats" else 2]
                self.assertFalse(target.data_valid)
                self.assertTrue(target.reason)

    # 其他规则过期时保留已确认的告警。
    def test_warning_survives_other_rule_staleness(self):
        engine = normal_engine()
        engine.update(tcp_metric(6,reset_count=2,start=8*10**9,end=9*10**9),10)
        result = engine.evaluate(10)
        self.assertEqual(result.status, "WARNING")
        self.assertEqual(tuple(rule.status for rule in result.rules), ("UNKNOWN", "UNKNOWN", "WARNING"))
        self.assertIn("过期", result.note)

    # CPU 首窗未准备好时，其他规则仍可以告警。
    def test_warning_survives_cpu_first_sample(self):
        engine = DiagnosisEngine(network_sustain_windows=1)
        for value in (metric("cpu", usage_percent=95),
                      metric("scheduler_stats", cpu=-1, context_switch_count=2500),
                      tcp_metric(6,reset_count=2),
                      metric("block_io_stats", io_count=1, avg_latency_us=1, max_latency_us=2)):
            engine.update(value, 0)
        result = engine.evaluate(0)
        self.assertEqual(result.status, "WARNING")
        self.assertEqual(result.rules[0].status, "UNKNOWN")
        self.assertIn("样本不足", result.rules[0].reason)

    # 完成量为零的窗口不能作为延迟正常的证据。
    def test_no_completed_io_has_no_latency_evidence(self):
        engine = normal_engine()
        engine.update(metric("block_io_stats", io_count=0, avg_latency_us=0, max_latency_us=0), 4)
        result = engine.evaluate(4)
        self.assertEqual(result.status, "UNKNOWN")
        self.assertTrue(result.rules[1].data_valid)
        self.assertTrue(result.rules[1].fresh)
        self.assertIn("样本不足", result.rules[1].reason)

    # 单核失效不能覆盖全核样本和全核告警。
    def test_per_cpu_invalid_sample_does_not_clear_total_warning(self):
        engine = normal_engine()
        engine.update(tcp_metric(6,reset_count=2),4)
        engine.update(metric("tcp_retransmit_stats", cpu=0, available=False), 4)
        self.assertEqual(engine.evaluate(4).status, "WARNING")
        engine.update(metric("tcp_retransmit_stats", available=False), 4)
        self.assertEqual(engine.evaluate(4).status, "UNKNOWN")

    # 本机到达时间无效时无法确认数据新鲜。
    def test_invalid_clock_cannot_produce_normal(self):
        for now in (float("nan"), float("inf"), -1, "bad", True, 2 ** 10000):
            with self.subTest(kind=type(now).__name__):
                engine = normal_engine()
                self.assertEqual(engine.evaluate(now).status, "UNKNOWN")
                self.assertFalse(engine.update(metric("cpu", usage_percent=20), now))

    # 检查基线就绪、失效后恢复以及老样本过期。
    def test_baseline_recovery_and_staleness(self):
        engine = DiagnosisEngine(cpu_sustain_windows=1,io_sustain_windows=1,network_sustain_windows=1)
        for now in range(3):
            engine.update(metric("scheduler_stats", cpu=-1, context_switch_count=500), now)
        for value in (metric("cpu", usage_percent=94,iowait_percent=6),
                      metric("scheduler_stats", cpu=-1, context_switch_count=2500),
                      tcp_metric(6,reset_count=2),io_metric(value=16384),
                      latency_metric(8192)):
            engine.update(value, 3)
        self.assertEqual(len(engine.evaluate(3).issues), 3)
        self.assertEqual(engine.evaluate(9).issues, [])
        self.assertEqual(engine.evaluate(9).status, "UNKNOWN")
        self.assertIn("过期", engine.evaluate(9).note)
        # 过期后恢复，从新基线开始，不能沿用旧的低值继续触发 CPU 报警。
        engine.update(metric("scheduler_stats", cpu=-1, context_switch_count=2500), 9)
        self.assertIsNone(engine._switch_baseline)
        engine.reset()
        self.assertEqual(engine.latest, {})

    # 全核统计取自 cpu=-1，避免重复累加分核值。
    def test_totals_are_not_double_counted(self):
        engine = DiagnosisEngine()
        for cpu in range(4):
            engine.update(metric("tcp_retransmit_stats", cpu=cpu, retransmit_count=2), 0)
        engine.update(metric("tcp_retransmit_stats", cpu=-1, retransmit_count=4), 0)
        self.assertEqual(engine.evaluate(0).issues, [])
        engine.update(metric("tcp_retransmit_stats", available=False), 1)
        self.assertIsNone(engine.fresh_metric("tcp_retransmit_stats", now=1))

    # 通过有效样本验证总体状态可从异常恢复。
    def test_normal_and_warning_recovery(self):
        engine = DiagnosisEngine(network_sustain_windows=1,recovery_windows=1)
        for now in range(4):
            for value in (metric("cpu", usage_percent=20),
                          metric("scheduler_stats", cpu=-1, context_switch_count=500),
                          tcp_metric(),io_metric(),
                          latency_metric()):
                engine.update(value, now)
        self.assertEqual(engine.evaluate(3).status, "NORMAL")
        self.assertEqual(engine.evaluate(3).note, "系统运行正常。")
        engine.update(tcp_metric(6,reset_count=2,start=2000000000,end=3000000000),4)
        self.assertEqual(engine.evaluate(4).status, "WARNING")
        engine.update(tcp_metric(start=3000000000,end=4000000000),5)
        self.assertEqual(engine.evaluate(5).status, "NORMAL")


class TcpGuiTests(unittest.TestCase):
    # 每个用例启动一个使用随机空闲端口的 Dashboard。
    def setUp(self):
        self.window = Dashboard("127.0.0.1", 0)
        self.window.show()
        self.addCleanup(self._close)
        self.assertTrue(wait_for(lambda: self.window.server.bound_port is not None))
        self.address = ("127.0.0.1", self.window.server.bound_port)

    # 关闭窗口并等待接收线程结束，再处理剩余 Qt 事件。
    def _close(self):
        self.window.close()
        self.window.server.stop()
        self.assertTrue(self.window.server.wait(1500))
        APP.processEvents()

    # 在真实 socket 上验证分包、粘包、坏行及断连重接。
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
            # 旧格式仍可显示，但缺少速率/分布与同窗佐证，不能作强告警。
            self.assertEqual(self.window.diagnosis_widget.status_label.text(), "UNKNOWN")
            self.assertEqual(QThread.currentThread(), self.window.thread())
        self.assertTrue(wait_for(lambda: "连接断开" in self.window.connection_label.text()))
        self.assertFalse(self.window.engine.latest)
        self.assertEqual(self.window.diagnosis_widget.status_label.text(), "UNKNOWN")
        with socket.create_connection(self.address) as client:
            client.sendall(b'{"type":"cpu","usage_percent":5}\n')
            self.assertTrue(wait_for(lambda: self.window.received_count == 14))
            self.assertIn("5.00%", self.window.cpu_widget.usage_label.text())
            self.assertEqual(self.window.diagnosis_widget.status_label.text(), "UNKNOWN")

    # 启动时显示未知，也支持旧结果结构。
    def test_initial_state_and_legacy_result_rendering(self):
        self.assertEqual(self.window.diagnosis_widget.status_label.text(), "UNKNOWN")
        self.window.diagnosis_widget.update_result(DiagnosisResult("UNKNOWN", [], "等待有效数据"))
        self.assertIn("#64748b", self.window.diagnosis_widget.status_label.styleSheet())
        self.assertEqual(self.window.diagnosis_widget.details.toPlainText(), "等待有效数据")

    # 坏行使旧正常样本失效，连接仍能接收后续消息。
    def test_bad_numeric_sample_invalidates_normal_without_killing_receiver(self):
        with socket.create_connection(self.address) as client:
            lines = []
            for _ in range(4):
                lines.extend([
                    dict(type="cpu", usage_percent=20,iowait_percent=0,window_start_ns=1000000000,window_end_ns=2000000000),
                    dict(type="scheduler_stats", cpu=-1, context_switch_count=500),
                    tcp_metric().data,io_metric().data,
                    latency_metric().data,
                ])
            client.sendall(b''.join((json.dumps(value) + '\n').encode() for value in lines))
            self.assertTrue(wait_for(lambda: self.window.diagnosis_widget.status_label.text() == "NORMAL"))
            client.sendall(b'{"type":"cpu","usage_percent":NaN}\n')
            self.assertTrue(wait_for(lambda: self.window.server.invalid_line_count == 1 and
                                    self.window.diagnosis_widget.status_label.text() == "UNKNOWN"))
            self.assertIn("无有效数据", self.window.cpu_widget.usage_label.text())
            self.assertIn("CPU竞争异常 [UNKNOWN]", self.window.diagnosis_widget.details.toPlainText())
            self.assertTrue(self.window.server.isRunning())
            # 无效数据中断了IO状态：需要新的有效同窗证据，而非重发旧快照“恢复”。
            values=(metric("cpu",usage_percent=20,window_start_ns=2*10**9,window_end_ns=3*10**9),
                    io_metric(start=2*10**9,end=3*10**9),latency_metric(start=2*10**9,end=3*10**9))
            client.sendall(b''.join((json.dumps(value.data)+'\n').encode() for value in values))
            self.assertTrue(wait_for(lambda: self.window.diagnosis_widget.status_label.text() == "NORMAL"))
            self.assertIn("阈值", self.window.diagnosis_widget.details.toPlainText())

    # 核对延迟字段的微秒单位、无样本和过期显示。
    def test_latency_display_empty_stale_and_units(self):
        self.window.on_metrics([latency_metric(8192)])
        self.assertEqual(self.window.ebpf_widget.latency_count.text(), "100")
        self.assertIn("8192.000 us", self.window.ebpf_widget.latency_p95.text())
        self.assertIn("近似", self.window.ebpf_widget.latency_p50.text())
        self.window.on_metrics([latency_metric(count=0)])
        self.assertEqual(self.window.ebpf_widget.latency_p95.text(), "无延迟样本")
        self.window.engine.update(latency_metric(), time.monotonic() - 6)
        self.window.refresh()
        self.assertEqual(self.window.ebpf_widget.latency_p95.text(), "无有效数据")

    # 复杂非法 JSON 和直接传入的坏对象不会中断 GUI。
    def test_deep_json_and_direct_bad_object_do_not_crash_gui(self):
        self.window.on_metrics([Metric("cpu", None, True, dict(usage_percent=float("inf"))), None])
        self.assertEqual(self.window.diagnosis_widget.status_label.text(), "UNKNOWN")
        with socket.create_connection(self.address) as client:
            client.sendall(("[" * 2000 + "]" * 2000 + "\n").encode())
            client.sendall(b'{"type":"cpu","usage_percent":12}\n')
            self.assertTrue(wait_for(lambda: self.window.server.invalid_line_count == 1 and
                                    "12.00%" in self.window.cpu_widget.usage_label.text()))
            self.assertTrue(self.window.server.isRunning())

    # 空闲等待连接时也能关闭接收线程。
    def test_close_idle_and_connected(self):
        self.window.close()
        self.assertFalse(self.window.server.isRunning())

    # 客户端仍连接时也能关闭 Dashboard。
    def test_close_with_active_client(self):
        with socket.create_connection(self.address):
            self.assertTrue(wait_for(lambda: "已连接" in self.window.connection_label.text()))
            self.window.close()
            self.assertFalse(self.window.server.isRunning())

    # 超长残行断开该客户端，监听端仍可接收新连接。
    def test_oversized_partial_line_disconnects_then_accepts(self):
        with socket.create_connection(self.address) as client:
            client.sendall(b'x' * (self.window.server.MAX_LINE_BYTES + 1))
            self.assertTrue(wait_for(lambda: "超过 1 MiB" in self.window.statusBar().currentMessage()))
            self.assertTrue(wait_for(lambda: "连接断开" in self.window.connection_label.text()))
        with socket.create_connection(self.address) as client:
            client.sendall(b'{"type":"cpu","usage_percent":8}\r\n\n')
            self.assertTrue(wait_for(lambda: self.window.received_count == 1))

    # 端口已使用时向界面报告绑定失败。
    def test_port_conflict_is_reported(self):
        other = Dashboard(*self.address)
        try:
            self.assertTrue(wait_for(lambda: "TCP Server 无法运行" in other.statusBar().currentMessage()))
        finally:
            other.close()

    # 曲线滑出旧样本，当前数字到期后显示不可用。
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
