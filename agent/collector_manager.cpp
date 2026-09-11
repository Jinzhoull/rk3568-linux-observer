#include "agent/collector_manager.h"

#include <utility>

CollectorManager::CollectorManager(BoundedQueue<Metric>& metric_queue,
                                   pid_t pid,
                                   bool collect_process)
    : metric_queue_(metric_queue)
    , process_collector_(pid)
    , collect_process_(collect_process)
{
}

void CollectorManager::prime_cpu_sample()
{
    cpu_collector_.collect();
}

void CollectorManager::collect()
{
    cpu_collector_.collect();
    memory_collector_.collect();
    disk_collector_.collect();
    network_collector_.collect();

    enqueue({MetricType::Cpu, cpu_collector_.metrics(), cpu_collector_.is_valid()});
    enqueue({MetricType::Memory, memory_collector_.metrics(), memory_collector_.is_valid()});
    enqueue({MetricType::Disk, disk_collector_.metrics(), disk_collector_.is_valid()});
    enqueue({MetricType::Network, network_collector_.metrics(), network_collector_.is_valid()});

    if (collect_process_) {
        process_collector_.collect();
        enqueue({MetricType::Process,
                 process_collector_.metrics(),
                 process_collector_.is_valid()});
    }
}

std::size_t CollectorManager::dropped_metric_count() const
{
    return dropped_metric_count_;
}

void CollectorManager::enqueue(Metric metric)
{
    if (metric_queue_.push(std::move(metric)) == PushResult::DroppedFull) {
        ++dropped_metric_count_;
    }
}
