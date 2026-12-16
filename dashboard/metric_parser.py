# 接收完整 JSON 行，校验类型、单位、范围及分布一致性，返回 Python Metric。
# 已知类型的坏样本会携带内部失效通知，使诊断引擎清除同源旧数据。
"""解析 Observer 已有的 JSON；仅在 PC 端校验，不改变发送协议。"""

import json
import math
from dataclasses import dataclass
from typing import Any, Dict, Optional


class MetricParseError(ValueError):
    """某行无法使用；跳过坏数值，并在来源可识别时通知诊断端使旧值失效。"""

    # 保存错误说明及可选的同源失效通知。
    def __init__(self, message, invalid_metric=None):
        super().__init__(message)
        # 仅供 PC 内部使用：能识别来源的坏样本必须使旧值失效，不能继续报正常。
        self.invalid_metric = invalid_metric


@dataclass(frozen=True)
class Metric:
    """Python 指标对象：保留原字段，时间戳与 C++ 一致使用 Unix 毫秒。"""

    type: str
    timestamp: Optional[int]
    available: bool
    data: Dict[str, Any]


SUPPORTED_TYPES = {
    "cpu", "memory", "disk", "network", "process",
    "scheduler_stats", "tcp_retransmit_stats", "block_io_stats",
    "scheduler_latency",
}

WAKE_BUCKET_UPPER_US = [1 << index for index in range(25)] + [30000000]


def histogram_percentile(histogram, count, maximum, percent):
    """与Agent相同的nearest-rank桶上界近似；空窗口没有分位数。"""
    if not count:
        return None
    # nearest-rank 使用向上取整的样本排名，例如 100 个样本的 P95 取第 95 项所在桶。
    rank = (count * percent + 99) // 100
    cumulative = 0
    for upper, samples in zip(WAKE_BUCKET_UPPER_US, histogram):
        cumulative += samples
        if cumulative >= rank:
            return min(upper, maximum)
    return None


def _number(data, name, integer=False, minimum=0, maximum=2 ** 64 - 1):
    """排除 bool、负数及 NaN/Infinity，避免异常值进入图表或规则。"""
    value = data.get(name)
    expected = (int,) if integer else (int, float)
    if isinstance(value, bool) or not isinstance(value, expected):
        raise MetricParseError("字段 {} 必须是{}数值".format(name, "整数" if integer else ""))
    # int 可表示 64 位内核计数；不把它先转 float，以免丢失精度。
    if ((isinstance(value, float) and not math.isfinite(value)) or
            value < minimum or value > maximum):
        raise MetricParseError("字段 {} 超出允许范围".format(name))
    return value


def _records(data, field, name_field, counters):
    """校验磁盘/网络数组，并保留所有设备和接口而非只取第一项。"""
    records = data.get(field)
    if not isinstance(records, list):
        raise MetricParseError("字段 {} 必须是数组".format(field))
    for record in records:
        if not isinstance(record, dict) or not isinstance(record.get(name_field), str):
            raise MetricParseError("{} 中缺少设备/接口名称".format(field))
        for name in counters:
            _number(record, name, integer=True)


def parse_metric(line):
    """将完整一行 JSON 转为 Metric；兼容示例中省略的 timestamp/available。"""
    try:
        data = json.loads(line)
    except (ValueError, UnicodeError, TypeError, RecursionError) as error:
        raise MetricParseError("JSON 无法解析: {}".format(error)) from error
    return validate_metric(data)


def validate_metric(data):
    """接收端和诊断入口共用校验；不可信值不会进入图表或历史基线。"""
    try:
        return _validate_metric(data)
    except MetricParseError as error:
        if (isinstance(data, dict) and isinstance(data.get("type"), str) and
                data["type"] in SUPPORTED_TYPES):
            fields = {"_validation_error": str(error)}
            cpu = data.get("cpu")
            if isinstance(cpu, int) and not isinstance(cpu, bool) and -1 <= cpu <= 2 ** 31 - 1:
                fields["cpu"] = cpu
            error.invalid_metric = Metric(data["type"], None, False, fields)
        raise


# 校验公共字段和各类型的业务字段，返回 Metric。
def _validate_metric(data):
    if not isinstance(data, dict) or not isinstance(data.get("type"), str):
        raise MetricParseError("Metric 必须是带 type 的 JSON 对象")
    metric_type = data["type"]
    if metric_type not in SUPPORTED_TYPES:
        raise MetricParseError("不支持的 Metric 类型: {}".format(metric_type))
    available = data.get("available", True)
    if not isinstance(available, bool):
        raise MetricParseError("available 必须是布尔值")
    timestamp = data.get("timestamp")
    if timestamp is not None:
        _number(data, "timestamp", integer=True)
    if not available:
        # 采集失败的 JSON 只有公共字段，不能强制要求业务字段存在。
        return Metric(metric_type, timestamp, False, data)

    # 只出现一个端点也会检查完整性。分布类消息必须带窗口。
    has_window = "window_start_ns" in data or "window_end_ns" in data
    is_scheduler_latency = metric_type == "scheduler_latency"
    is_block_distribution = metric_type == "block_io_stats" and "histogram" in data
    if has_window or is_scheduler_latency or is_block_distribution:
        start = _number(data, "window_start_ns", integer=True, minimum=1)
        if _number(data, "window_end_ns", integer=True) <= start:
            raise MetricParseError("采样窗口必须满足 end > start")

    if metric_type == "cpu":
        if _number(data, "usage_percent") > 100:
            raise MetricParseError("CPU 利用率必须在 0 到 100 之间")
        if "iowait_percent" in data:
            _number(data, "iowait_percent", maximum=100)
    elif metric_type == "memory":
        total = _number(data, "total_kb", integer=True, minimum=1)
        if _number(data, "available_kb", integer=True) > total:
            raise MetricParseError("available_kb 不能大于 total_kb")
        if "free_kb" in data:
            _number(data, "free_kb", integer=True)
    elif metric_type == "disk":
        _records(data, "devices", "device", (
            "read_operations", "write_operations", "read_bytes", "write_bytes"))
    elif metric_type == "network":
        _records(data, "interfaces", "name", (
            "rx_bytes", "tx_bytes", "rx_packets", "tx_packets"))
    elif metric_type == "process":
        for name in ("pid", "cpu_time_ticks", "rss_kb", "thread_count"):
            _number(data, name, integer=True)
        _number(data, "cpu_time_seconds")
    elif metric_type in ("scheduler_stats", "tcp_retransmit_stats"):
        _number(data, "cpu", integer=True, minimum=-1, maximum=2 ** 31 - 1)
        name = "context_switch_count" if metric_type == "scheduler_stats" else "retransmit_count"
        _number(data, name, integer=True)
        if metric_type == "tcp_retransmit_stats" and "rate_valid" in data:
            _tcp_rates(data)
    elif metric_type == "scheduler_latency":
        _distribution(data, "wakeup_to_run")
    else:
        count = _number(data, "io_count", integer=True)
        if is_block_distribution:
            _distribution(data, "block_first_issue_to_final_complete")
            if (count != data["sample_count"] or not isinstance(data.get("quality_ok"), bool) or
                    data.get("association") != "request_pointer_first_issue_to_final_complete"):
                raise MetricParseError("Block关联语义、质量或样本数不一致")
            for old_name, new_name in (("avg_latency_us", "avg_us"), ("max_latency_us", "max_us")):
                if data.get(old_name) != data[new_name]:
                    raise MetricParseError("Block兼容字段和分布不一致")
        else:  # 接受旧Agent格式，但关联规则不能用缺少分布/窗口的消息认定正常。
            average = _number(data, "avg_latency_us")
            maximum = _number(data, "max_latency_us")
            if average > maximum or (count == 0 and (average != 0 or maximum != 0)):
                raise MetricParseError("Block IO次数和延迟不一致")
    return Metric(metric_type, timestamp, True, dict(data))


# 核对桶布局与样本总数，按同一算法反算分位数检查一致性。
def _distribution(data, kind):
    if (data.get("unit") != "us" or data.get("latency_kind") != kind or
            data.get("percentile_method") != "bucket_upper_bound_clamped_to_max"):
        raise MetricParseError("调度延迟单位、语义或分位数方法不正确")
    count = _number(data, "sample_count", integer=True)
    histogram = data.get("histogram")
    if not isinstance(histogram, list) or len(histogram) != len(WAKE_BUCKET_UPPER_US):
        raise MetricParseError("调度直方图必须有26个固定桶")
    for value in histogram:
        _number({"bucket": value}, "bucket", integer=True)
    bounds = data.get("bucket_upper_bounds_us")
    if (sum(histogram) != count or not isinstance(bounds, list) or
            any(type(value) is not int for value in bounds) or bounds != WAKE_BUCKET_UPPER_US):
        raise MetricParseError("直方图数量或分桶上界不一致")
    names = ("avg_us", "p50_us", "p95_us", "p99_us", "max_us")
    if not count:
        for name in names:
            if name not in data or data[name] is not None:
                raise MetricParseError("空延迟窗口必须使用null，不是0分位数")
        return

    maximum = _number(data, "max_us", maximum=30000000)
    for max_bucket, upper in enumerate(WAKE_BUCKET_UPPER_US):
        if maximum <= upper:
            break
    # 最大观测值必须落在最后一个有样本的桶里。
    last_nonempty_bucket = 0
    for index, samples in enumerate(histogram):
        if samples:
            last_nonempty_bucket = index
    if last_nonempty_bucket != max_bucket:
        raise MetricParseError("最大延迟与最后非空桶不一致")
    if _number(data, "avg_us") > maximum:
        raise MetricParseError("平均延迟超过最大延迟")
    for percent in (50, 95, 99):
        value = _number(data, "p{}_us".format(percent))
        expected = histogram_percentile(histogram, count, maximum, percent)
        if not math.isclose(value, expected, rel_tol=1e-9, abs_tol=1e-6):
            raise MetricParseError("分位数与直方图不一致")


# 核对单位、可用标志及窗口，按事件数和真实间隔反算速率。
def _tcp_rates(data):
    if not isinstance(data.get("rate_valid"), bool) or not isinstance(data.get("reset_available"), bool):
        raise MetricParseError("TCP速率/Reset可用标志必须是布尔值")
    if data.get("rate_unit") != "events/s":
        raise MetricParseError("TCP速率单位应为events/s")
    for name in ("retransmit_total", "reset_sent_total", "reset_received_total", "reset_sent_count", "reset_received_count"):
        _number(data, name, integer=True)
    interval = _number(data, "elapsed_seconds")
    if not data["rate_valid"]:
        if data.get("retransmit_rate") is not None or data.get("reset_event_rate") is not None or not data.get("rate_reason"):
            raise MetricParseError("无效速率窗口必须使用null及原因")
        return
    if not 0 < interval <= 5 or "window_start_ns" not in data or "window_end_ns" not in data:
        raise MetricParseError("TCP速率缺少有效窗口")
    elapsed = (data["window_end_ns"] - data["window_start_ns"]) / 1e9
    if not math.isclose(interval, elapsed, rel_tol=1e-9, abs_tol=1e-9):
        raise MetricParseError("TCP窗口与实际经过时间不一致")
    rate = _number(data, "retransmit_rate", maximum=1e30)
    if not math.isclose(rate, data["retransmit_count"]/interval, rel_tol=1e-9, abs_tol=1e-9):
        raise MetricParseError("重传速率与计数不一致")
    if data["reset_available"]:
        reset = _number(data, "reset_event_rate", maximum=1e30)
        expected = (data["reset_sent_count"]+data["reset_received_count"])/interval
        if not math.isclose(reset, expected, rel_tol=1e-9, abs_tol=1e-9):
            raise MetricParseError("Reset速率与计数不一致")
    elif data.get("reset_event_rate") is not None:
        raise MetricParseError("Reset不可用时不能上报速率")
