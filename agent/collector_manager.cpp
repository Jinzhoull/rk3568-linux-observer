/*
 * 按 CPU、Memory、Disk、Network 和可选 Process 的顺序采样并入队。
 * CPU 消息同时附带前后两次采样的板端单调时钟区间。
 */
#include "agent/collector_manager.h"

#include <utility>
#include <time.h>

namespace {
std::uint64_t monotonic_ns() {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<std::uint64_t>(now.tv_sec) * 1000000000ULL + now.tv_nsec;
}
}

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
    // EventLoop 启动前建立基线，避免首个周期的 CPU 使用率无意义。
    cpu_collector_.collect();
    if (cpu_collector_.is_valid()) previous_cpu_ns_ = monotonic_ns();
}

void CollectorManager::collect()
{
    // 各 Collector 自己负责读取和解析数据，Manager 只负责编排与封装。
    cpu_collector_.collect();
    const auto cpu_end_ns = monotonic_ns();
    Metric cpu{MetricType::Cpu, cpu_collector_.metrics(),
               cpu_collector_.is_valid() && cpu_collector_.metrics().interval_valid && previous_cpu_ns_ != 0};
    cpu.window_start_ns = previous_cpu_ns_;
    cpu.window_end_ns = cpu_end_ns;
    if (cpu_collector_.is_valid()) previous_cpu_ns_ = cpu_end_ns;
    memory_collector_.collect();
    disk_collector_.collect();
    network_collector_.collect();

    enqueue(std::move(cpu));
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
    // push 不阻塞 EventLoop；队列满时丢弃最新样本并记录次数。
    if (metric_queue_.push(std::move(metric)) == PushResult::DroppedFull) {
        ++dropped_metric_count_;
    }
}
