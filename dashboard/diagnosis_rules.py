"""固定、可解释的诊断规则；所有判断都基于已上传的周期指标。"""

from dataclasses import dataclass
from typing import List, Optional


# “明显升高”必须有明确标准：历史均值至少 3 次，当前超过 2 倍且 >1000。
CPU_WARNING_PERCENT = 90.0
SWITCH_INCREASE_FACTOR = 2.0
SWITCH_MIN_COUNT = 1000
SWITCH_BASELINE_SAMPLES = 3
SWITCH_BASELINE_WINDOW = 10
BLOCK_LATENCY_WARNING_US = 10000.0
TCP_RETRANSMIT_WARNING_COUNT = 5
STALE_AFTER_SECONDS = 5.0


@dataclass(frozen=True)
class DiagnosisIssue:
    title: str
    cause: str
    suggestion: str


def evaluate_rules(cpu_usage: Optional[float], switch_count: Optional[int],
                   switch_baseline: Optional[float], block_latency: Optional[float],
                   retransmit_count: Optional[int]) -> List[DiagnosisIssue]:
    """返回所有命中的规则；缺失数据不触发对应规则，不推测不存在的数据。"""
    issues = []
    if (cpu_usage is not None and switch_count is not None and
            switch_baseline is not None and cpu_usage > CPU_WARNING_PERCENT and
            switch_count > max(SWITCH_MIN_COUNT, switch_baseline * SWITCH_INCREASE_FACTOR)):
        issues.append(DiagnosisIssue(
            "CPU竞争异常", "CPU占用高且任务切换频繁", "检查高频线程或者任务竞争。"))
    if block_latency is not None and block_latency > BLOCK_LATENCY_WARNING_US:
        issues.append(DiagnosisIssue(
            "存储延迟异常", "IO响应时间过高", "检查存储压力。"))
    if retransmit_count is not None and retransmit_count > TCP_RETRANSMIT_WARNING_COUNT:
        issues.append(DiagnosisIssue(
            "网络质量异常", "TCP重传次数超过周期阈值", "检查网络链路。"))
    return issues
