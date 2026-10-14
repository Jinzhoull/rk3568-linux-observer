"""保存最近指标并执行固定规则；只由 GUI 线程调用，无额外诊断线程。"""

import time
from collections import deque
from dataclasses import dataclass
from typing import List

try:
    from .diagnosis_rules import (
        DiagnosisIssue, STALE_AFTER_SECONDS, SWITCH_BASELINE_SAMPLES,
        SWITCH_BASELINE_WINDOW, evaluate_rules,
    )
except ImportError:
    from diagnosis_rules import (
        DiagnosisIssue, STALE_AFTER_SECONDS, SWITCH_BASELINE_SAMPLES,
        SWITCH_BASELINE_WINDOW, evaluate_rules,
    )


@dataclass(frozen=True)
class DiagnosisResult:
    status: str
    issues: List[DiagnosisIssue]
    note: str


class DiagnosisEngine:
    """使用本机单调时钟判断新鲜度，避免依赖 RK3568 与 PC 的时钟同步。"""

    def __init__(self):
        self.reset()

    def reset(self):
        """每次连接重新建立数据与基线，避免沿用上一连接的报警。"""
        self.latest = {}  # (类型, CPU) -> (Metric, 本地到达时间)。
        self._switch_history = deque(maxlen=SWITCH_BASELINE_WINDOW)
        self._switch_baseline = None
        self._last_switch_arrival = None

    def update(self, metric, now=None):
        now = time.monotonic() if now is None else now
        # 只有这两类统计有分 CPU 槽位，其他类型统一保存在 -1 槽位。
        cpu = metric.data.get("cpu", -1) if metric.type in (
            "scheduler_stats", "tcp_retransmit_stats") else -1
        key = (metric.type, cpu)
        if not metric.available:
            # 失效消息使对应来源立即失效，而非继续显示上一周期数据。
            for existing in list(self.latest):
                if existing[0] == metric.type:
                    del self.latest[existing]
            if metric.type == "scheduler_stats":
                self._switch_history.clear()
                self._switch_baseline = None
                self._last_switch_arrival = None
            return
        self.latest[key] = (metric, now)
        if metric.type == "scheduler_stats" and cpu == -1:
            if (self._last_switch_arrival is not None and
                    now - self._last_switch_arrival > STALE_AFTER_SECONDS):
                self._switch_history.clear()
            # 基线必须在加入当前值之前计算，避免本次高值稀释自己的升高幅度。
            self._switch_baseline = (
                sum(self._switch_history) / len(self._switch_history)
                if len(self._switch_history) >= SWITCH_BASELINE_SAMPLES else None)
            self._switch_history.append(metric.data["context_switch_count"])
            self._last_switch_arrival = now

    def fresh_metric(self, metric_type, cpu=-1, now=None):
        """超过 5 秒未更新的数值不参与诊断，也不当作当前数值显示。"""
        now = time.monotonic() if now is None else now
        entry = self.latest.get((metric_type, cpu))
        return entry[0] if entry and now - entry[1] <= STALE_AFTER_SECONDS else None

    def evaluate(self, now=None):
        now = time.monotonic() if now is None else now
        cpu = self.fresh_metric("cpu", now=now)
        scheduler = self.fresh_metric("scheduler_stats", now=now)
        tcp = self.fresh_metric("tcp_retransmit_stats", now=now)
        block = self.fresh_metric("block_io_stats", now=now)
        # Observer 总计 cpu=-1 已包含 CPU0..3，绝不能再加上分 CPU 数据。
        issues = evaluate_rules(
            cpu.data["usage_percent"] if cpu else None,
            scheduler.data["context_switch_count"] if scheduler else None,
            self._switch_baseline if scheduler else None,
            block.data["avg_latency_us"] if block else None,
            tcp.data["retransmit_count"] if tcp else None,
        )
        missing = [name for name, value in (
            ("CPU", cpu), ("Scheduler总计", scheduler), ("TCP总计", tcp), ("Block IO", block)
        ) if value is None]
        if missing:
            note = "等待有效数据 / 数据过期：" + "、".join(missing)
        elif self._switch_baseline is None:
            prefix = "固定规则命中 {} 项异常；".format(len(issues)) if issues else "当前可用规则未发现异常；"
            note = prefix + "Scheduler基线建立中（至少3个历史周期）。"
        else:
            note = "系统运行正常。" if not issues else "固定规则命中 {} 项异常。".format(len(issues))
        return DiagnosisResult("WARNING" if issues else "NORMAL", issues, note)
