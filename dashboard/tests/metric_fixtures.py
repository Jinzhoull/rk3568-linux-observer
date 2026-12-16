# 测试用 Metric 样本构造函数，为各测试提供可控输入。
"""仅用于测试的明确分布/计数，不用于生产采集或实机报告。"""
import json
from dashboard.metric_parser import parse_metric, WAKE_BUCKET_UPPER_US, histogram_percentile

# 构造单桶 Block 样本。value 用微秒，start/end 用纳秒，extra 用于覆盖待校验字段。
def io_metric(value=100, count=100, start=1000000000, end=2000000000, quality=True, **extra):
    buckets = [0]*26
    if count:
        buckets[next(i for i, upper in enumerate(WAKE_BUCKET_UPPER_US) if value <= upper)] = count
    data = dict(type="block_io_stats", io_count=count, sample_count=count, unit="us",
                latency_kind="block_first_issue_to_final_complete",
                association="request_pointer_first_issue_to_final_complete", quality_ok=quality,
                histogram=buckets, bucket_upper_bounds_us=WAKE_BUCKET_UPPER_US,
                percentile_method="bucket_upper_bound_clamped_to_max",
                avg_us=value if count else None, max_us=value if count else None,
                avg_latency_us=value if count else None, max_latency_us=value if count else None,
                window_start_ns=start, window_end_ns=end, diagnostics_cumulative={})
    for percent in (50,95,99):
        data["p{}_us".format(percent)] = histogram_percentile(buckets,count,value,percent)
    data.update(extra)
    return parse_metric(json.dumps(data))

# 从增量和源端窗口构造 TCP 测试消息，速率使用事件/秒。
def tcp_metric(retransmit_count=0, reset_count=0, cpu=-1, start=1000000000, end=2000000000,
               rate_valid=True, reset_available=True, **extra):
    interval=(end-start)/1e9
    data=dict(type="tcp_retransmit_stats",cpu=cpu,retransmit_count=retransmit_count,
              retransmit_total=100+retransmit_count,reset_sent_total=100+reset_count,reset_received_total=0,
              reset_sent_count=reset_count,reset_received_count=0,rate_valid=rate_valid,
              rate_reason="" if rate_valid else "first_sample", reset_available=reset_available,
              elapsed_seconds=interval,rate_unit="events/s",window_start_ns=start,window_end_ns=end,
              retransmit_rate=retransmit_count/interval if rate_valid else None,
              reset_event_rate=reset_count/interval if rate_valid and reset_available else None)
    data.update(extra)
    return parse_metric(json.dumps(data))
