#pragma once

#include "metric/metric.h"
#include "queue/bounded_queue.h"
#include "transport/metric_publisher.h"

class MetricsAggregator
{
public:
    explicit MetricsAggregator(BoundedQueue<Metric>& metric_queue,
                               MetricPublisher* metric_publisher = nullptr);

    void flush();

private:
    BoundedQueue<Metric>& metric_queue_;
    MetricPublisher* metric_publisher_{nullptr};
};
