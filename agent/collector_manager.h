/*
 * 持有 /proc 采集器；collect 将本周期各类数据封装成 Metric 放入共享队列。
 */
#pragma once

#include "collector/cpu_collector.h"
#include "collector/disk_collector.h"
#include "collector/memory_collector.h"
#include "collector/network_collector.h"
#include "collector/process_collector.h"
#include "agent/metric.h"
#include "agent/bounded_queue.h"

#include <cstddef>
#include <sys/types.h>

// 统一调度各个 /proc Collector，并将有效快照封装成 Metric 入队。
class CollectorManager
{
public:
    // collect_process 为 true 时额外读取构造函数传入的 PID。
    CollectorManager(BoundedQueue<Metric>& metric_queue, pid_t pid, bool collect_process);

    // 先采一次 CPU，建立使用率计算基线。
    void prime_cpu_sample();
    // 执行一个采集周期。
    void collect();
    // 队列满时被丢弃的 Metric 数量。
    std::size_t dropped_metric_count() const;

private:
    // 按有界队列策略入队，并累计丢弃统计。
    void enqueue(Metric metric);

    BoundedQueue<Metric>& metric_queue_;
    CpuCollector cpu_collector_;
    MemoryCollector memory_collector_;
    DiskCollector disk_collector_;
    NetworkCollector network_collector_;
    ProcessCollector process_collector_;
    bool collect_process_{false};
    std::size_t dropped_metric_count_{0};
    std::uint64_t previous_cpu_ns_{0};
};
