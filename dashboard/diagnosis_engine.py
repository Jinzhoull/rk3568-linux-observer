# 保存每种指标的最新值和有限窗口历史，同窗配对后评估 CPU、I/O 与网络规则。
# 分别维护连续异常和恢复状态，输出各规则证据、原因和总状态。
"""保存最近指标并执行固定规则；只由 GUI 线程调用，无额外诊断线程。"""

import math
import time
from collections import deque
from dataclasses import dataclass, field
from typing import List

try:
    from .diagnosis_rules import (
        DiagnosisIssue, RuleDiagnosis, STALE_AFTER_SECONDS, SWITCH_BASELINE_SAMPLES,
        SWITCH_BASELINE_WINDOW, CPU_WARNING_PERCENT,
        WAKEUP_P95_WARNING_US, WAKEUP_MIN_SAMPLES, CPU_SUSTAIN_WINDOWS, CPU_MAX_WINDOW_SKEW_NS,
        IO_P95_WARNING_US, IO_MIN_SAMPLES, IO_WAIT_WARNING_PERCENT,
        TCP_RATE_WARNING, TCP_RESET_RATE_WARNING, CORRELATION_HIGH_WINDOWS,
        CORRELATION_RECOVERY_WINDOWS, TCP_MIN_INTERVAL_SECONDS,
    )
    from .metric_parser import Metric, MetricParseError, SUPPORTED_TYPES, validate_metric
    from .window_rules import WindowGate, window_of, aligned
except ImportError:
    from diagnosis_rules import (
        DiagnosisIssue, RuleDiagnosis, STALE_AFTER_SECONDS, SWITCH_BASELINE_SAMPLES,
        SWITCH_BASELINE_WINDOW, CPU_WARNING_PERCENT,
        WAKEUP_P95_WARNING_US, WAKEUP_MIN_SAMPLES, CPU_SUSTAIN_WINDOWS, CPU_MAX_WINDOW_SKEW_NS,
        IO_P95_WARNING_US, IO_MIN_SAMPLES, IO_WAIT_WARNING_PERCENT,
        TCP_RATE_WARNING, TCP_RESET_RATE_WARNING, CORRELATION_HIGH_WINDOWS,
        CORRELATION_RECOVERY_WINDOWS, TCP_MIN_INTERVAL_SECONDS,
    )
    from metric_parser import Metric, MetricParseError, SUPPORTED_TYPES, validate_metric
    from window_rules import WindowGate, window_of, aligned


@dataclass(frozen=True)
class DiagnosisResult:
    status: str
    issues: List[DiagnosisIssue]
    note: str
    # 默认值兼容原有三参数构造及 status / issues / note 的调用方。
    rules: List[RuleDiagnosis] = field(default_factory=list)


class DiagnosisEngine:
    """使用本机单调时钟判断新鲜度，避免依赖 RK3568 与 PC 的时钟同步。"""

    # 保存并校验规则阈值。CPU 与 iowait 用百分比，P95 用微秒，TCP 用事件/秒。
    def __init__(self, cpu_threshold=CPU_WARNING_PERCENT, latency_p95_us=WAKEUP_P95_WARNING_US,
                 min_latency_samples=WAKEUP_MIN_SAMPLES, cpu_sustain_windows=CPU_SUSTAIN_WINDOWS,
                 max_window_skew_ns=CPU_MAX_WINDOW_SKEW_NS, *,
                 io_p95_us=IO_P95_WARNING_US, io_min_samples=IO_MIN_SAMPLES,
                 io_iowait_percent=IO_WAIT_WARNING_PERCENT, io_sustain_windows=CORRELATION_HIGH_WINDOWS,
                 network_retransmit_rate=TCP_RATE_WARNING, network_reset_rate=TCP_RESET_RATE_WARNING,
                 network_sustain_windows=CORRELATION_HIGH_WINDOWS,
                 recovery_windows=CORRELATION_RECOVERY_WINDOWS):
        # 初始工程阈值，可由调用方配置；不宣称已经经过全面业务校准。
        self.cpu_threshold = cpu_threshold
        self.latency_p95_us = latency_p95_us
        self.min_latency_samples = min_latency_samples
        self.cpu_sustain_windows = cpu_sustain_windows
        self.max_window_skew_ns = max_window_skew_ns
        # 检查阈值是否为有限数字，同时排除布尔值。
        def finite(value):
            return (isinstance(value, (int, float)) and not isinstance(value, bool) and
                    0 <= value <= 2 ** 64 - 1 and math.isfinite(value))
        if (not finite(cpu_threshold) or not 0 < cpu_threshold <= 100 or
                not finite(latency_p95_us) or latency_p95_us <= 0 or
                any(not isinstance(value, int) or isinstance(value, bool) or value < minimum
                    for value, minimum in ((min_latency_samples, 1), (cpu_sustain_windows, 1),
                                           (max_window_skew_ns, 0)))):
            raise ValueError("CPU竞争规则配置无效")
        self.io_p95_us, self.io_min_samples, self.io_iowait_percent = io_p95_us, io_min_samples, io_iowait_percent
        self.io_sustain_windows, self.network_sustain_windows, self.recovery_windows = io_sustain_windows, network_sustain_windows, recovery_windows
        self.network_retransmit_rate, self.network_reset_rate = network_retransmit_rate, network_reset_rate
        if (any(not finite(value) or value <= 0 for value in
                (io_p95_us, network_retransmit_rate, network_reset_rate)) or
                not finite(io_iowait_percent) or io_iowait_percent > 100 or
                any(type(value) is not int or value < 1 for value in
                    (io_min_samples, io_sustain_windows, network_sustain_windows, recovery_windows))):
            raise ValueError("关联规则配置无效")
        self.reset()

    def reset(self):
        """每次连接重新建立数据与基线，避免沿用上一连接的报警。"""
        # 每个 (类型, CPU) 最多保存 8 个待对齐窗口及本机到达时间。
        self._history = {}
        self._io_gate = WindowGate(self.io_sustain_windows, self.recovery_windows, self.max_window_skew_ns)
        self._net_gate = WindowGate(self.network_sustain_windows, self.recovery_windows, self.max_window_skew_ns)
        self._cpu_warning = False
        self.latest = {}  # (类型, CPU) -> (Metric, 本地到达时间)。
        self._invalid = {}  # 保留失效原因，不能把“不可用”悄悄当作没有异常。
        # 保存全核切换次数，供基线预热和证据展示。
        self._switch_history = deque(maxlen=SWITCH_BASELINE_WINDOW)
        self._switch_baseline = None
        self._baseline_samples = 0
        self._last_switch_arrival = None
        self._cpu_high_windows = 0
        self._cpu_last_window = None

    def update(self, metric, now=None):
        """返回是否接纳有效样本；即使绕过 TCP 解析器，坏值也不会污染基线。"""
        now = time.monotonic() if now is None else now
        if not isinstance(metric, Metric):
            return False  # 完全不可识别的对象没有可信来源，不能任意清除其他指标。
        if not isinstance(metric.type, str) or metric.type not in SUPPORTED_TYPES:
            return False
        original = metric
        try:
            if not isinstance(metric.data, dict):
                raise MetricParseError("Metric data 必须是对象")
            metric = validate_metric(dict(metric.data, type=metric.type,
                                          timestamp=metric.timestamp, available=metric.available))
        except MetricParseError as error:
            self._invalidate(error.invalid_metric or original, now, str(error))
            return False
        if not self._valid_time(now):
            self._invalidate(metric, now, "本地到达时间无效")
            return False
        if not metric.available:
            reason = metric.data.get("_validation_error", "available=false，数据不可用")
            self._invalidate(metric, now, reason)
            return False
        # 只有这两类统计有分 CPU 槽位，其他类型统一保存在 -1 槽位。
        cpu = metric.data.get("cpu", -1) if metric.type in (
            "scheduler_stats", "tcp_retransmit_stats") else -1
        key = (metric.type, cpu)
        # 每个来源槽分别保留最新消息；-1 总计与各个 CPU 槽不会互相覆盖。
        # 滑动保存最多8个源端窗口，只用于5秒新鲜度内的对齐，绝不相加成虚假窗口。
        window = window_of(metric)
        arrived = now
        if window:
            # 重发同一源端窗口不能刷新5秒时效，防止旧快照被反复解释成新数据。
            previous = self.latest.get(key)
            if previous and window_of(previous[0]) == window:
                arrived = min(arrived, previous[1])
            history = self._history.setdefault(key, deque(maxlen=8))
            for old_metric, old_arrival in history:
                if window_of(old_metric) == window:
                    arrived = min(arrived, old_arrival)
            history = deque((entry for entry in history
                             if 0 <= now-entry[1] <= STALE_AFTER_SECONDS and window_of(entry[0]) != window), maxlen=8)
            history.append((metric, arrived))
            self._history[key] = history
        self.latest[key] = (metric, arrived)
        self._invalid.pop(key, None)
        if metric.type == "scheduler_stats" and cpu == -1:
            if (self._last_switch_arrival is not None and
                    not 0 <= now - self._last_switch_arrival <= STALE_AFTER_SECONDS):
                self._switch_history.clear()
            # 基线必须在加入当前值之前计算，避免本次高值稀释自己的升高幅度。
            self._switch_baseline = (
                sum(self._switch_history) / len(self._switch_history)
                if len(self._switch_history) >= SWITCH_BASELINE_SAMPLES else None)
            self._baseline_samples = len(self._switch_history)
            self._switch_history.append(metric.data["context_switch_count"])
            self._last_switch_arrival = now
        return True

    @staticmethod
    # 校验本机单调时间，排除 NaN、负值与布尔值。
    def _valid_time(value):
        return (not isinstance(value, bool) and isinstance(value, (int, float)) and
                0 <= value <= 2 ** 64 - 1 and math.isfinite(value))

    def _invalidate(self, metric, now, reason):
        """显式 CPU 槽位只使该槽失效；缺少槽位的不可用消息使整个类型失效。"""
        data = metric.data if isinstance(metric.data, dict) else {}
        cpu = data.get("cpu")
        if (metric.type in ("scheduler_stats", "tcp_retransmit_stats") and
                isinstance(cpu, int) and not isinstance(cpu, bool) and -1 <= cpu <= 2 ** 31 - 1):
            keys = {(metric.type, cpu)}
        else:
            keys = {key for key in set(self.latest) | set(self._invalid) if key[0] == metric.type}
            keys.add((metric.type, -1))
        for key in keys:
            self._history.pop(key, None)
            self.latest.pop(key, None)
            self._invalid[key] = (now, str(reason))
        # 一个Qt批次内可能先坏后好；在失效发生时就中断连续性，不能只依赖最后evaluate。
        if metric.type in ("cpu", "block_io_stats"):
            self._io_gate.unavailable()
        if ("tcp_retransmit_stats", -1) in keys:
            self._net_gate.unavailable()
        if metric.type in ("cpu", "scheduler_latency"):
            self._cpu_high_windows = 0
            self._cpu_last_window = None
        if ("scheduler_stats", -1) in keys:
            self._switch_history.clear()
            self._switch_baseline = None
            self._baseline_samples = 0
            self._last_switch_arrival = None

    def _snapshot(self, metric_type, cpu, now):
        """数值有效性与新鲜度独立记录，UNKNOWN 可以解释到具体输入。"""
        key = (metric_type, cpu)
        entry = self.latest.get(key)
        invalid = self._invalid.get(key)
        stamp = entry[1] if entry else invalid[0] if invalid else None
        age = now - stamp if self._valid_time(now) and self._valid_time(stamp) else None
        fresh = age is not None and 0 <= age <= STALE_AFTER_SECONDS
        reason = (invalid[1] if invalid else "缺少指标") if not entry else ""
        if stamp is not None and not fresh:
            reason = (reason + "；" if reason else "") + "数据过期或本地时间无效"
        quality = dict(present=bool(entry or invalid), available=bool(entry),
                       valid=bool(entry), fresh=fresh, age_seconds=age,
                       max_age_seconds=STALE_AFTER_SECONDS, reason=reason)
        return (entry[0] if entry and fresh else None), quality

    def fresh_metric(self, metric_type, cpu=-1, now=None):
        """超过 5 秒未更新的数值不参与诊断，也不当作当前数值显示。"""
        now = time.monotonic() if now is None else now
        return self._snapshot(metric_type, cpu, now)[0]

    # 评估 CPU、存储、TCP 三条规则，合成总体状态和逐条证据。
    def evaluate(self, now=None):
        now = time.monotonic() if now is None else now
        scheduler, scheduler_quality = self._snapshot("scheduler_stats", -1, now)
        latency, latency_quality = self._snapshot("scheduler_latency", -1, now)
        cpu, cpu_quality = self._aligned_snapshot("cpu", latency, now)
        cpu_rule, cpu_issue = self._cpu_latency_rule(cpu, scheduler, latency, cpu_quality, scheduler_quality, latency_quality)
        block, block_quality = self._snapshot("block_io_stats", -1, now)
        io_cpu, io_cpu_quality = self._aligned_snapshot("cpu", block, now)
        io_rule, io_issue = self._io_rule(block, io_cpu, block_quality, io_cpu_quality)
        tcp, tcp_quality = self._snapshot("tcp_retransmit_stats", -1, now)
        net_rule, net_issue = self._network_rule(tcp, tcp_quality)
        # 收集三条规则的独立结果，再由确认异常与缺失原因计算总状态。
        rules = [cpu_rule, io_rule, net_rule]
        issues = [issue for issue in (cpu_issue, io_issue, net_issue) if issue is not None]
        unknown = ["{}：{}".format(item.rule_name, item.reason)
                   for item in rules if item.status == "UNKNOWN"]
        # 确认的异常优先于其他规则的数据缺失；只有三条均可判断才允许 NORMAL。
        status = "WARNING" if issues else "UNKNOWN" if unknown else "NORMAL"
        note = ("固定规则命中 {} 项异常。".format(len(issues)) if issues else
                "系统运行正常。" if status == "NORMAL" else "当前诊断无法完整评估。")
        if unknown:
            note += " 无法评估：" + "；".join(unknown)
        return DiagnosisResult(status, issues, note, rules)

    # 对齐 CPU 利用率与唤醒延迟。两项连续超阈值才告警，切换次数用于预热和展示。
    def _cpu_latency_rule(self, cpu, scheduler, latency, cpu_quality, scheduler_quality, latency_quality):
        """只为CPU规则增加最小同窗/连续周期判断，不改动网络与存储规则。"""
        quality = {"CPU": cpu_quality, "Scheduler总计": scheduler_quality,
                   "Wakeup-to-run": latency_quality}
        observed = dict(usage_percent=cpu.data["usage_percent"] if cpu else None,
                        context_switch_count=scheduler.data["context_switch_count"] if scheduler else None,
                        switch_baseline=self._switch_baseline if scheduler else None,
                        baseline_samples=self._baseline_samples if scheduler else 0,
                        sample_count=latency.data["sample_count"] if latency else None,
                        p95_us=latency.data["p95_us"] if latency else None)
        thresholds = dict(usage_percent_gt=self.cpu_threshold, p95_us_gt=self.latency_p95_us,
                          min_latency_samples=self.min_latency_samples,
                          sustain_windows=self.cpu_sustain_windows,
                          max_window_skew_ns=self.max_window_skew_ns,
                          calibration="initial_configurable_thresholds")
        reasons = ["{}：{}".format(name, state["reason"]) for name, state in quality.items() if state["reason"]]
        if self._switch_baseline is None:
            reasons.append("Scheduler基线样本不足（兼容原有至少3个历史周期的预热）")
        if latency and latency.data["sample_count"] < self.min_latency_samples:
            reasons.append("唤醒到运行延迟样本不足")
            self._cpu_high_windows = 0
            self._cpu_last_window = None
        # 用调度延迟的窗口边界识别这组证据，重复窗口只计一次。
        pair = None
        if cpu and latency:
            cstart, cend = cpu.data.get("window_start_ns"), cpu.data.get("window_end_ns")
            lstart, lend = latency.data["window_start_ns"], latency.data["window_end_ns"]
            observed.update(cpu_window_ns=[cstart, cend], latency_window_ns=[lstart, lend])
            if (cstart is None or cend is None or abs(cstart - lstart) > self.max_window_skew_ns or
                    abs(cend - lend) > self.max_window_skew_ns):
                reasons.append("CPU与延迟采样窗口不匹配，不能可靠关联")
            else:
                pair = (lstart, lend)
        status, evidence = "UNKNOWN", {}
        if not reasons and pair is not None:
            high = observed["usage_percent"] > self.cpu_threshold and observed["p95_us"] > self.latency_p95_us
            if self._cpu_last_window and pair[1] < self._cpu_last_window[1]:
                reasons.append("乱序延迟窗口，不参与连续周期计数")
            elif self._cpu_last_window != pair:
                if self._cpu_last_window and abs(pair[0] - self._cpu_last_window[1]) > self.max_window_skew_ns:
                    self._cpu_high_windows = 0
                self._cpu_high_windows = self._cpu_high_windows + 1 if high else 0
                self._cpu_last_window = pair
            observed["consecutive_high_windows"] = self._cpu_high_windows
            if not reasons:
                if high and self._cpu_high_windows < self.cpu_sustain_windows:
                    reasons.append("联合高值仍在观察，连续周期样本不足")
                elif high:
                    status = "WARNING"
                    reasons.append("CPU与唤醒到运行P95在对齐窗口内持续超过初始阈值，疑似CPU竞争")
                    evidence = dict(observed=observed.copy(), thresholds=thresholds.copy(), data_quality=quality)
                else:
                    status = "NORMAL"
                    if observed["usage_percent"] <= self.cpu_threshold:
                        reasons.append("CPU利用率未超过阈值/已恢复")
                    if observed["p95_us"] <= self.latency_p95_us:
                        reasons.append("唤醒到运行P95未超过阈值/已恢复；高CPU本身不证明竞争")
        elif not all(state["fresh"] for state in quality.values()):
            self._cpu_high_windows = 0
            self._cpu_last_window = None
        recovered = self._cpu_warning and status == "NORMAL"
        # 记住 CPU 规则的上一告警状态，用于在有效正常窗中报告 recovered。
        if status == "WARNING":
            self._cpu_warning = True
        elif status == "NORMAL":
            self._cpu_warning = False
        result = RuleDiagnosis("CPU竞争异常", status, observed, thresholds,
                               all(state["valid"] for state in quality.values()),
                               all(state["fresh"] for state in quality.values()),
                               "；".join(reasons), evidence, quality,
                               windows={"CPU": window_of(cpu), "SchedulerLatency": window_of(latency)},
                               recovery={"recovered": recovered, "conditions": reasons if recovered else []})
        issue = DiagnosisIssue("CPU竞争异常", "CPU高且任务唤醒后等待运行的P95持续升高（疑似竞争）",
                               "检查可运行任务数量、CPU亲和性与高频线程；结合应用表现确认。") if status == "WARNING" else None
        return result, issue

    # 从近期历史中找与 anchor 对齐的样本。没有匹配时返回最新值，供规则判断失配。
    def _aligned_snapshot(self, metric_type, anchor, now):
        current, quality = self._snapshot(metric_type, -1, now)
        if current is None or window_of(current) is None or window_of(anchor) is None:
            return current, quality
        candidates = [(value, arrived) for value, arrived in self._history.get((metric_type, -1), [])
                      if 0 <= now-arrived <= STALE_AFTER_SECONDS and aligned(value, anchor, self.max_window_skew_ns)]
        # 候选均在时效内且两端对齐，选择结束时间最接近目标窗口的一项。
        if candidates:
            value, arrived = min(candidates, key=lambda entry: abs(window_of(entry[0])[1]-window_of(anchor)[1]))
            quality = dict(quality, age_seconds=now-arrived, reason="", fresh=True)
            return value, quality
        return current, quality

    # 交由 WindowGate 处理连续窗口，再组装规则状态、证据与恢复信息。
    def _correlation_result(self, name, observed, thresholds, quality, windows, reasons, gate, anchor, signal, suggestion):
        valid = all(state["valid"] for state in quality.values())
        fresh = all(state["fresh"] for state in quality.values())
        recovered = False
        if reasons:
            status = "UNKNOWN"
            # 仅仅在跨TCP分包等待配对时不重置连续性；明确失效/过期/低质量则中断。
            if not valid or not fresh or signal == "invalid":
                gate.unavailable()
        else:
            status, reason, recovered = gate.consume(window_of(anchor), signal)
            reasons.append(reason)
        observed = dict(observed, windows=windows, consecutive_high_windows=gate.high,
                        consecutive_recovery_windows=gate.low)
        evidence = dict(observed=observed.copy(), thresholds=thresholds.copy(),
                        windows=windows, data_quality=quality) if status == "WARNING" else {}
        result = RuleDiagnosis(name, status, observed, thresholds, valid, fresh,
                               "；".join(reasons), evidence, quality, windows,
                               {"recovered": recovered, "valid_normal_windows": gate.low})
        issue = DiagnosisIssue(name, result.reason + "（相关证据，不是确定根因）", suggestion) if status == "WARNING" else None
        return result, issue

    # 检查完成请求的样本量与质量，再比较同窗 P95 和 CPU iowait。
    def _io_rule(self, block, cpu, block_quality, cpu_quality):
        quality = {"Block IO": block_quality, "CPU": cpu_quality}
        observed = {name: block.data.get(name) if block else None
                    for name in ("io_count", "p95_us", "quality_ok", "diagnostics_cumulative")}
        observed["iowait_percent"] = cpu.data.get("iowait_percent") if cpu else None
        thresholds = dict(p95_us_gt=self.io_p95_us, min_samples=self.io_min_samples,
                          iowait_percent_gt=self.io_iowait_percent,
                          sustain_windows=self.io_sustain_windows, recovery_windows=self.recovery_windows,
                          max_window_skew_ns=self.max_window_skew_ns, calibration="initial_configurable_thresholds")
        windows = {"Block IO": window_of(block), "CPU": window_of(cpu)}
        reasons = ["{}：{}".format(name, state["reason"]) for name, state in quality.items() if state["reason"]]
        signal = "invalid"
        if block and cpu:
            if not aligned(block, cpu, self.max_window_skew_ns):
                reasons.append("Block IO与CPU窗口不匹配")
                signal = "pending"
            if "histogram" not in block.data or observed["p95_us"] is None:
                reasons.append("缺少请求延迟分布/无完成IO样本")
                signal = "invalid"
            if block.data["io_count"] < self.io_min_samples:
                reasons.append("IO延迟样本不足")
                signal = "invalid"
            if block.data.get("quality_ok") is not True:
                reasons.append("IO请求关联质量不足或旧格式没有质量标志")
                signal = "invalid"
            if observed["iowait_percent"] is None:
                reasons.append("缺少CPU IO wait区间比例")
                signal = "invalid"
            if not reasons:
                slow = observed["p95_us"] > self.io_p95_us
                waiting = observed["iowait_percent"] > self.io_iowait_percent
                signal = "high" if slow and waiting else "weak" if slow else "normal"
        return self._correlation_result("存储延迟异常", observed, thresholds, quality, windows, reasons,
                                        self._io_gate, block, signal,
                                        "检查同窗存储负载与阻塞任务；当前耗时含重排队，不能精确拆分设备服务/排队。")

    # 比较全核重传与 RST 速率，先检查实际窗口长度及两类数据的可用性。
    def _network_rule(self, tcp, tcp_quality):
        quality = {"TCP总计": tcp_quality}
        names = ("retransmit_count", "retransmit_total", "retransmit_rate", "reset_event_rate",
                 "reset_sent_count", "reset_received_count", "elapsed_seconds", "rate_reason")
        observed = {name: tcp.data.get(name) if tcp else None for name in names}
        observed["scope"] = "systemwide_not_same_connection"
        thresholds = dict(retransmit_rate_gt=self.network_retransmit_rate, reset_event_rate_gt=self.network_reset_rate,
                          min_interval_seconds=TCP_MIN_INTERVAL_SECONDS,
                          sustain_windows=self.network_sustain_windows, recovery_windows=self.recovery_windows,
                          calibration="initial_configurable_thresholds")
        reasons = [state["reason"] for state in quality.values() if state["reason"]]
        signal = "invalid"
        if tcp:
            if tcp.data.get("rate_valid") is not True:
                reasons.append("TCP速率不可判定："+str(tcp.data.get("rate_reason", "旧格式缺少速率")))
            if tcp.data.get("reset_available") is not True:
                reasons.append("Reset证据不可用")
            if not window_of(tcp):
                reasons.append("缺少TCP采样窗口")
            if tcp.data.get("elapsed_seconds", 0) < TCP_MIN_INTERVAL_SECONDS:
                reasons.append("TCP观测窗口过短")
            if not reasons:
                retrans = observed["retransmit_rate"] > self.network_retransmit_rate
                reset = observed["reset_event_rate"] > self.network_reset_rate
                signal = "high" if retrans and reset else "weak" if retrans or reset else "normal"
        return self._correlation_result("网络质量异常", observed, thresholds, quality,
                                        {"TCP": window_of(tcp)}, reasons, self._net_gate, tcp, signal,
                                        "检查连接中断、拥塞与对端行为；RST与重传不是物理丢包或同一连接故障的证明。")
