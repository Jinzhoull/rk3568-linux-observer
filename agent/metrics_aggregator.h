/*
 * 聚合器接口：保存队列及可选发布器的引用，每次 flush 排空当前消息。
 */
#pragma once

#include "agent/metric.h"
#include "agent/bounded_queue.h"
#include "agent/metric_publisher.h"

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
