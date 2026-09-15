#pragma once

#include "metric/metric.h"
#include "queue/bounded_queue.h"
#include "transport/metric_publisher.h"

// 从 Queue 批量取出一个周期的 Metric，负责输出或转交 Publisher。
class MetricsAggregator
{
public:
    // Publisher 为空时打印到标准输出，否则发送整批指标。
    explicit MetricsAggregator(BoundedQueue<Metric>& metric_queue,
                               MetricPublisher* metric_publisher = nullptr);

    // 清空当前队列并处理这一批消息。
    void flush();

private:
    BoundedQueue<Metric>& metric_queue_;
    MetricPublisher* metric_publisher_{nullptr};
};
