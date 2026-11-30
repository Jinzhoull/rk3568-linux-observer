# 集中定义默认阈值及规则结果结构；evaluate_rules 保留旧标量接口。
"""固定、可解释的诊断规则；所有判断都基于已上传的周期指标。"""

import math
from dataclasses import dataclass, field
from typing import Any, Dict, List, Optional


# “明显升高”必须有明确标准：历史均值至少 3 次，当前超过 2 倍且 >1000。
CPU_WARNING_PERCENT = 90.0
# wakeup-to-run规则的可配置初始值；旧switch阈值仅保留给兼容的evaluate_rules接口。
WAKEUP_P95_WARNING_US = 5000.0
WAKEUP_MIN_SAMPLES = 20
CPU_SUSTAIN_WINDOWS = 3
CPU_MAX_WINDOW_SKEW_NS = 50000000
SWITCH_INCREASE_FACTOR = 2.0
SWITCH_MIN_COUNT = 1000
SWITCH_BASELINE_SAMPLES = 3
SWITCH_BASELINE_WINDOW = 10
BLOCK_LATENCY_WARNING_US = 10000.0
TCP_RETRANSMIT_WARNING_COUNT = 5
STALE_AFTER_SECONDS = 5.0
IO_P95_WARNING_US = 10000.0
IO_MIN_SAMPLES = 20
IO_WAIT_WARNING_PERCENT = 5.0
TCP_RATE_WARNING = 5.0
TCP_RESET_RATE_WARNING = 1.0
CORRELATION_HIGH_WINDOWS = 2
CORRELATION_RECOVERY_WINDOWS = 2
TCP_MIN_INTERVAL_SECONDS = 0.5


@dataclass(frozen=True)
class DiagnosisIssue:
    title: str
    cause: str
    suggestion: str


@dataclass(frozen=True)
class RuleDiagnosis:
    """每条规则的可解释结果；UNKNOWN 与“有效但未触发”明确分开。"""

    rule_name: str
    status: str
    observed: Dict[str, Any]
    thresholds: Dict[str, Any]
    data_valid: bool
    fresh: bool
    reason: str
    evidence: Dict[str, Any] = field(default_factory=dict)
    data_quality: Dict[str, Dict[str, Any]] = field(default_factory=dict)
    windows: Dict[str, Any] = field(default_factory=dict)
    recovery: Dict[str, Any] = field(default_factory=dict)


def _valid_number(value, maximum=2 ** 64 - 1, integer=False):
    """保留 evaluate_rules 的旧接口，同时防止直接调用传入非法标量。"""
    return (not isinstance(value, bool) and
            isinstance(value, int if integer else (int, float)) and
            (not isinstance(value, float) or math.isfinite(value)) and
            0 <= value <= maximum)


def evaluate_rules(cpu_usage: Optional[float], switch_count: Optional[int],
                   switch_baseline: Optional[float], block_latency: Optional[float],
                   retransmit_count: Optional[int]) -> List[DiagnosisIssue]:
    """仅兼容旧标量调用/历史测试；Dashboard主引擎三条规则均使用同窗证据。

    此接口没有新鲜度和窗口信息，不能当作新的多指标规则引擎使用。
    """
    issues = []
    if (_valid_number(cpu_usage, 100) and _valid_number(switch_count, integer=True) and
            _valid_number(switch_baseline) and cpu_usage > CPU_WARNING_PERCENT and
            switch_count > max(SWITCH_MIN_COUNT, switch_baseline * SWITCH_INCREASE_FACTOR)):
        issues.append(DiagnosisIssue(
            "CPU竞争异常", "CPU占用高且任务切换频繁", "检查高频线程或者任务竞争。"))
    if _valid_number(block_latency) and block_latency > BLOCK_LATENCY_WARNING_US:
        issues.append(DiagnosisIssue(
            "存储延迟异常", "IO响应时间过高", "检查存储压力。"))
    if _valid_number(retransmit_count, integer=True) and retransmit_count > TCP_RETRANSMIT_WARNING_COUNT:
        issues.append(DiagnosisIssue(
            "网络质量异常", "TCP重传次数超过周期阈值", "检查网络链路。"))
    return issues
