/*
 * 排空队列并把本轮指标交给发布器。
 */
#pragma once

#include "agent/metric.h"
#include "agent/bounded_queue.h"
#include "agent/metric_publisher.h"

class MetricsAggregator
{
public:
    MetricsAggregator(BoundedQueue<Metric>& metric_queue,
                      MetricPublisher& metric_publisher);

    // 清空当前队列并处理这一批消息。
    void flush();

private:
    BoundedQueue<Metric>& metric_queue_;
    MetricPublisher& metric_publisher_;
};
