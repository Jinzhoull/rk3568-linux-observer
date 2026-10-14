"""解析 Observer 已有的 JSON；仅在 PC 端校验，不改变发送协议。"""

import json
import math
from dataclasses import dataclass
from typing import Any, Dict, Optional


class MetricParseError(ValueError):
    """某一行不是受支持的 Metric；接收线程跳过该行而继续服务。"""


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
}


def _number(data, name, integer=False, minimum=0):
    """排除 bool、负数及 NaN/Infinity，避免异常值进入图表或规则。"""
    value = data.get(name)
    expected = (int,) if integer else (int, float)
    if isinstance(value, bool) or not isinstance(value, expected):
        raise MetricParseError("字段 {} 必须是{}数值".format(name, "整数" if integer else ""))
    # int 可表示 64 位内核计数；不把它先转 float，以免丢失精度。
    if (isinstance(value, float) and not math.isfinite(value)) or value < minimum:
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
    except (ValueError, UnicodeError) as error:
        raise MetricParseError("JSON 无法解析: {}".format(error)) from error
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

    if metric_type == "cpu":
        if _number(data, "usage_percent") > 100:
            raise MetricParseError("CPU 利用率必须在 0 到 100 之间")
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
        _number(data, "cpu", integer=True, minimum=-1)
        name = "context_switch_count" if metric_type == "scheduler_stats" else "retransmit_count"
        _number(data, name, integer=True)
    else:
        _number(data, "io_count", integer=True)
        _number(data, "avg_latency_us")
        _number(data, "max_latency_us")
    return Metric(metric_type, timestamp, True, data)
