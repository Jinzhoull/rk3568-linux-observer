# 关联诊断回归：同窗、质量、重复/过期数据及连续触发与恢复。
"""第三至第五轮：已知分布、实际时间间隔、关联窗口和状态恢复。全为合成单测。"""
import json
import unittest
from dashboard.metric_parser import MetricParseError, parse_metric
from dashboard.diagnosis_engine import DiagnosisEngine
from dashboard.window_rules import WindowGate
from dashboard.tests.metric_fixtures import io_metric, tcp_metric
from dashboard.tests.test_dashboard import APP, metric, latency_metric
from dashboard.widgets.ebpf_widget import EbpfWidget


# 送入同窗 CPU/iowait 与 Block 分布，返回存储规则结果。
def feed_io(engine, index, value=16384, count=100, wait=10, quality=True):
    start,end=(index+1)*10**9,(index+2)*10**9
    engine.update(metric("cpu",usage_percent=50,iowait_percent=wait,
                         window_start_ns=start,window_end_ns=end),index)
    engine.update(io_metric(value,count,start,end,quality),index)
    return engine.evaluate(index).rules[1]


# 送入第 index 个 TCP 窗口，返回网络规则结果。
def feed_tcp(engine,index,retrans=10,resets=3,**extra):
    engine.update(tcp_metric(retrans,resets,start=(index+1)*10**9,end=(index+2)*10**9,**extra),index)
    return engine.evaluate(index).rules[2]


class DistributionAndRateTests(unittest.TestCase):
    # 同一构造器可生成非空分布及无样本空窗。
    def test_block_distribution_and_empty(self):
        data=io_metric().data
        self.assertEqual((data['p50_us'],data['p95_us'],data['unit']), (100,100,'us'))
        empty=io_metric(count=0).data
        self.assertTrue(all(empty[name] is None for name in ('avg_us','p50_us','p95_us','max_us','avg_latency_us')))

    # 用已知桶计数检查 P50 与 P95 的取值。
    def test_block_known_multibucket_percentiles(self):
        data=dict(io_metric(value=10,count=20).data)
        buckets=[0]*26; buckets[0],buckets[2],buckets[4]=10,8,2
        data.update(histogram=buckets,avg_us=2.6,avg_latency_us=2.6,p50_us=1,p95_us=10,p99_us=10)
        value=parse_metric(json.dumps(data))
        self.assertEqual((value.data['p50_us'],value.data['p95_us']), (1,10))

    # 布局、计数或统计值相互矛盾时拒绝消息。
    def test_invalid_distribution_rejected(self):
        for change in (dict(p95_us=1),dict(sample_count=99),dict(io_count=2),dict(unit='ms'),
                       dict(association='dev_sector'),dict(quality_ok='true'),dict(avg_latency_us=99),
                       dict(histogram=[0]),dict(max_us=float('inf'))):
            with self.subTest(change=change),self.assertRaises(MetricParseError):
                io_metric(**change)

    # 事件数相同、间隔不同时，按实际秒数得到速率。
    def test_tcp_variable_intervals(self):
        for dt in (0.5,1,3):
            value=tcp_metric(12,2,end=10**9+int(dt*10**9)).data
            self.assertEqual(value['retransmit_rate'],12/dt)
            self.assertEqual(value['reset_event_rate'],2/dt)

    # 初次读取或计数回退时没有有效速率。
    def test_tcp_first_or_counter_reset_has_no_rate(self):
        for reason in ('first_sample','counter_reset','invalid_interval'):
            value=tcp_metric(rate_valid=False,rate_reason=reason)
            engine=DiagnosisEngine(); engine.update(value,0)
            self.assertEqual(engine.evaluate(0).rules[2].status,'UNKNOWN')
            self.assertIsNone(value.data['retransmit_rate'])

    # 检查错误速率、错误单位与无效窗口。
    def test_tcp_invalid_values_rejected(self):
        for change in (dict(retransmit_rate=999),dict(elapsed_seconds=2),dict(rate_unit='packets/s'),
                       dict(retransmit_rate=float('nan')),dict(reset_event_rate=float('inf')),
                       dict(reset_sent_count=-1),dict(rate_valid=False,retransmit_rate=1)):
            with self.subTest(change=change),self.assertRaises(MetricParseError):
                tcp_metric(**change)

    # RST 采集不可用时不能当作零事件。
    def test_reset_unavailable_not_fake_zero(self):
        engine=DiagnosisEngine(); engine.update(tcp_metric(reset_available=False),0)
        self.assertEqual(engine.evaluate(0).rules[2].status,'UNKNOWN')

    # 旧格式可解析，缺少分布或速率时不能确认联合异常。
    def test_legacy_metric_display_but_no_strong_rule(self):
        engine=DiagnosisEngine()
        engine.update(metric('block_io_stats',io_count=100,avg_latency_us=20000,max_latency_us=30000),0)
        engine.update(metric('tcp_retransmit_stats',cpu=-1,retransmit_count=10),0)
        self.assertEqual([r.status for r in engine.evaluate(0).rules],['UNKNOWN']*3)


class CorrelatedRuleTests(unittest.TestCase):
    # 高延迟和高 iowait 连续出现后触发告警，并保留观测值。
    def test_io_sustained_two_evidence_and_explanation(self):
        engine=DiagnosisEngine()
        self.assertEqual(feed_io(engine,0).status,'UNKNOWN')
        rule=feed_io(engine,1)
        self.assertEqual(rule.status,'WARNING')
        self.assertEqual(rule.observed['p95_us'],16384)
        self.assertTrue(rule.windows)
        self.assertTrue(rule.thresholds)
        self.assertTrue(rule.evidence)

    # 请求太少时，高延迟不足以确认存储瓶颈。
    def test_io_single_slow_request_not_bottleneck(self):
        engine=DiagnosisEngine()
        for i in (0,1,2):
            self.assertEqual(feed_io(engine,i,count=1).status,'UNKNOWN')

    # 只有慢请求时保留线索，规则仍为 UNKNOWN。
    def test_io_slow_without_wait_is_only_clue(self):
        engine=DiagnosisEngine()
        for i in (0,1,2):
            rule=feed_io(engine,i,wait=0)
            self.assertEqual(rule.status,'UNKNOWN')
        self.assertIn('单项',rule.reason)

    # 空窗或关联质量不足都不能给出正常结论。
    def test_io_empty_or_bad_quality_unknown(self):
        for config in (dict(count=0),dict(quality=False)):
            engine=DiagnosisEngine()
            self.assertEqual(feed_io(engine,0,**config).status,'UNKNOWN')

    # CPU 和 Block 时间不对齐时不合用证据。
    def test_io_windows_mismatch_unknown(self):
        engine=DiagnosisEngine(); feed_io(engine,0)
        engine.update(io_metric(16384,start=9*10**9,end=10*10**9),1)
        rule=engine.evaluate(1).rules[1]
        self.assertEqual(rule.status,'UNKNOWN'); self.assertIn('窗口不匹配',rule.reason)

    # 从近期历史选同窗 CPU，优先于更新但不匹配的样本。
    def test_sliding_history_aligns_old_cpu_not_latest(self):
        engine=DiagnosisEngine(io_sustain_windows=1)
        engine.update(metric('cpu',usage_percent=50,iowait_percent=10),0)
        engine.update(metric('cpu',usage_percent=20,iowait_percent=0,
                             window_start_ns=2*10**9,window_end_ns=3*10**9),0.2)
        engine.update(io_metric(16384),0.3)
        rule=engine.evaluate(0.3).rules[1]
        self.assertEqual(rule.status,'WARNING'); self.assertEqual(rule.observed['iowait_percent'],10)

    # 有效正常窗才累计存储恢复次数。
    def test_io_recovery_requires_valid_windows(self):
        engine=DiagnosisEngine()
        feed_io(engine,0); self.assertEqual(feed_io(engine,1).status,'WARNING')
        self.assertEqual(feed_io(engine,2,value=100).status,'UNKNOWN')
        self.assertEqual(feed_io(engine,3,count=0).status,'UNKNOWN')
        self.assertEqual(feed_io(engine,4,value=100).status,'UNKNOWN')
        rule=feed_io(engine,5,value=100)
        self.assertEqual(rule.status,'NORMAL'); self.assertTrue(rule.recovery)

    # 重复窗口不能填满连续告警条件。
    def test_io_duplicate_not_sustained(self):
        engine=DiagnosisEngine()
        feed_io(engine,0)
        for _ in range(5): self.assertEqual(engine.evaluate(0).rules[1].status,'UNKNOWN')
        self.assertEqual(feed_io(engine,1).status,'WARNING')

    # 批次内先失效再来有效样本，也会中断此前连续计数。
    def test_invalid_then_valid_same_batch_breaks_streak(self):
        engine=DiagnosisEngine(); feed_io(engine,0)
        engine.update(metric('cpu',available=False),0.1)
        engine.update(metric('cpu',usage_percent=50,iowait_percent=10),0.2)
        self.assertEqual(feed_io(engine,1).status,'UNKNOWN')
        self.assertEqual(feed_io(engine,2).status,'WARNING')

    # 即使还在等待同窗样本，明确的质量错误也会中断计数。
    def test_bad_quality_breaks_streak_even_while_pair_pending(self):
        engine=DiagnosisEngine(); feed_io(engine,0)
        engine.update(io_metric(16384,start=2*10**9,end=3*10**9,quality=False),0.5)
        self.assertEqual(engine.evaluate(0.5).rules[1].status,'UNKNOWN')
        self.assertEqual(engine._io_gate.high,0)
        self.assertEqual(feed_io(engine,2).status,'UNKNOWN')

    # 验证双信号持续触发及后续正常窗恢复。
    def test_tcp_two_signals_sustain_and_recover(self):
        engine=DiagnosisEngine()
        self.assertEqual(feed_tcp(engine,0).status,'UNKNOWN')
        self.assertEqual(feed_tcp(engine,1).status,'WARNING')
        self.assertEqual(feed_tcp(engine,2,0,0).status,'UNKNOWN')
        rule=feed_tcp(engine,3,0,0)
        self.assertEqual(rule.status,'NORMAL'); self.assertTrue(rule.recovery)

    # 只出现重传或只出现 RST 时无法确认联合异常。
    def test_tcp_one_signal_not_strong_network_fault(self):
        for retrans,resets in ((10,0),(0,3)):
            engine=DiagnosisEngine()
            for i in (0,1,2): self.assertEqual(feed_tcp(engine,i,retrans,resets).status,'UNKNOWN')

    # 正常关闭不产生 RST 时，双速率证据可得到正常结论。
    def test_tcp_normal_close_zero_rst_normal(self):
        self.assertEqual(feed_tcp(DiagnosisEngine(),0,0,0).status,'NORMAL')

    # 过期或不可用的窗口不能推进恢复。
    def test_stale_and_unavailable_never_recovery(self):
        engine=DiagnosisEngine(); feed_tcp(engine,0); feed_tcp(engine,1)
        self.assertEqual(engine.evaluate(7).rules[2].status,'UNKNOWN')
        engine.update(metric('tcp_retransmit_stats',available=False,cpu=-1),8)
        self.assertEqual(engine.evaluate(8).rules[2].status,'UNKNOWN')
        self.assertEqual(feed_tcp(engine,9,0,0).status,'UNKNOWN')

    # 其他指标缺失时，总体保留已确认的告警。
    def test_warning_survives_other_missing_rule(self):
        engine=DiagnosisEngine(); feed_tcp(engine,0); feed_tcp(engine,1)
        result=engine.evaluate(1)
        self.assertEqual(result.status,'WARNING'); self.assertEqual(result.rules[0].status,'UNKNOWN')

    # 连接重置清除规则此前的窗口和计数。
    def test_engine_reset_discards_all_windows(self):
        engine=DiagnosisEngine(); feed_io(engine,0); feed_io(engine,1)
        engine.reset()
        self.assertEqual(engine.evaluate(2).status,'UNKNOWN')
        self.assertEqual(feed_io(engine,2).status,'UNKNOWN')

    # 非法关联阈值或连续次数应在初始化时报错。
    def test_rule_configuration_rejects_invalid(self):
        for config in (dict(io_p95_us=float('nan')),dict(io_min_samples=0),dict(io_iowait_percent=101),
                       dict(network_reset_rate=float('inf')),dict(recovery_windows=True)):
            with self.subTest(config=config),self.assertRaises(ValueError): DiagnosisEngine(**config)


class WindowAndDisplayTests(unittest.TestCase):
    # 失效后的重复窗口不能恢复旧的正常结果。
    def test_invalidated_window_cannot_restore_cached_normal(self):
        gate=WindowGate(2,2,0)
        self.assertEqual(gate.consume((1,2),'normal')[0],'NORMAL')
        gate.unavailable()
        self.assertEqual(gate.consume((1,2),'normal')[0],'UNKNOWN')
        self.assertEqual(gate.consume((2,3),'normal')[0],'NORMAL')

    # 重复上报沿用原始到达时间，不能延长时效。
    def test_replayed_window_does_not_refresh_freshness(self):
        engine=DiagnosisEngine(); value=tcp_metric()
        engine.update(value,0); engine.update(value,6)
        self.assertEqual(engine.evaluate(6).rules[2].status,'UNKNOWN')

    # 重复、断档和乱序各按窗口顺序规则处理。
    def test_duplicate_gap_and_out_of_order(self):
        gate=WindowGate(2,2,0)
        self.assertEqual(gate.consume((1,2),'high')[0],'UNKNOWN')
        self.assertEqual(gate.consume((1,2),'high')[0],'UNKNOWN')
        self.assertEqual(gate.high,1)
        self.assertEqual(gate.consume((3,4),'high')[0],'UNKNOWN')
        self.assertEqual(gate.consume((2,3),'high')[0],'UNKNOWN')
        self.assertEqual(gate.consume((4,5),'high')[0],'WARNING')

    # 同窗证据冲突时不能用它确认恢复。
    def test_conflicting_duplicate_is_not_recovery(self):
        gate=WindowGate(1,2,0); gate.consume((1,2),'high')
        self.assertEqual(gate.consume((1,2),'normal')[0],'UNKNOWN')
        self.assertEqual(gate.consume((2,3),'normal')[0],'UNKNOWN')
        self.assertEqual(gate.consume((3,4),'normal')[0],'NORMAL')

    # 核对 eBPF 控件的单位、空窗和不可用提示。
    def test_widgets_show_units_rate_empty_and_unavailable(self):
        widget=EbpfWidget()
        widget.update_metric(io_metric())
        self.assertIn('us',widget.io_p95.text())
        widget.update_metric(tcp_metric(12,2))
        self.assertIn('12.000 events/s',widget.tcp_rate.text())
        self.assertIn('ns',widget.tcp_window.text())
        widget.update_metric(io_metric(count=0))
        self.assertIn('无有效',widget.io_p95.text())
        widget.update_metric(tcp_metric(rate_valid=False))
        self.assertIn('不可判定',widget.tcp_rate.text())
        widget.reset(); self.assertIn('无有效',widget.reset_rate.text())
        widget.deleteLater(); APP.processEvents()
