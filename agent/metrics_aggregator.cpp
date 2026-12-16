#include "agent/metrics_aggregator.h"

#include <iostream>
#include <utility>
#include <vector>

MetricsAggregator::MetricsAggregator(BoundedQueue<Metric>& metric_queue,
                                     MetricPublisher& metric_publisher)
    : metric_queue_(metric_queue)
    , metric_publisher_(metric_publisher)
{
}

void MetricsAggregator::flush()
{
    // 排空本轮指标，再把整批消息交给发布器。
    std::vector<Metric> batch;
    Metric metric{MetricType::Cpu, CpuMetrics{}, false};
    while (metric_queue_.try_pop(metric)) {
        batch.push_back(std::move(metric));
    }

    if (!batch.empty() && !metric_publisher_.publish(batch)) {
        std::cerr << "Unable to publish metric batch" << std::endl;
    }
}
