#pragma once

#include "collector/cpu_collector.h"
#include "collector/disk_collector.h"
#include "collector/memory_collector.h"
#include "collector/network_collector.h"
#include "collector/process_collector.h"
#include "metric/metric.h"
#include "queue/bounded_queue.h"

#include <cstddef>
#include <sys/types.h>

class CollectorManager
{
public:
    CollectorManager(BoundedQueue<Metric>& metric_queue, pid_t pid, bool collect_process);

    void prime_cpu_sample();
    void collect();
    std::size_t dropped_metric_count() const;

private:
    void enqueue(Metric metric);

    BoundedQueue<Metric>& metric_queue_;
    CpuCollector cpu_collector_;
    MemoryCollector memory_collector_;
    DiskCollector disk_collector_;
    NetworkCollector network_collector_;
    ProcessCollector process_collector_;
    bool collect_process_{false};
    std::size_t dropped_metric_count_{0};
};
