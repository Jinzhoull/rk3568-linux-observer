"""诊断阈值与规则结果结构。"""

from dataclasses import dataclass, field
from typing import Any, Dict


# 利用率阈值用百分比。
CPU_WARNING_PERCENT = 90.0
WAKEUP_P95_WARNING_US = 5000.0
WAKEUP_MIN_SAMPLES = 20
CPU_SUSTAIN_WINDOWS = 3
# 起点和终点对齐容差，50,000,000 纳秒即 50 毫秒。
CPU_MAX_WINDOW_SKEW_NS = 50000000
SWITCH_BASELINE_SAMPLES = 3
SWITCH_BASELINE_WINDOW = 10
STALE_AFTER_SECONDS = 5.0
# 存储规则使用同窗块请求延迟（微秒）与 CPU iowait（百分比）。
IO_P95_WARNING_US = 10000.0
IO_MIN_SAMPLES = 20
IO_WAIT_WARNING_PERCENT = 5.0
# 网络规则使用重传与 RST 的每秒速率。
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
    # 每个输入的有效性、新鲜度和失败原因。windows 保留源端区间，recovery 记录状态恢复。
    data_quality: Dict[str, Dict[str, Any]] = field(default_factory=dict)
    windows: Dict[str, Any] = field(default_factory=dict)
    recovery: Dict[str, Any] = field(default_factory=dict)
