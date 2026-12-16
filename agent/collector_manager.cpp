/*
 * 按 CPU、Memory、Disk、Network 和可选 Process 的顺序采样并入队。
 * CPU 消息同时附带前后两次采样的板端单调时钟区间。
 */
#include "agent/collector_manager.h"

#include <utility>
#include <time.h>

namespace {
// 读取源端单调时钟，并把秒与纳秒合成同一计数，供 CPU 采样窗口使用。
std::uint64_t monotonic_ns() {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<std::uint64_t>(now.tv_sec) * 1000000000ULL + now.tv_nsec;
}
}

// 构造函数 
CollectorManager::CollectorManager(BoundedQueue<Metric>& metric_queue,
                                   pid_t pid,
                                   bool collect_process)
    : metric_queue_(metric_queue)
    , process_collector_(pid)
    , collect_process_(collect_process)
{
}

// 预读 CPU 累计计数和时间，作为首个差分窗口的起点。
void CollectorManager::prime_cpu_sample()
{
    cpu_collector_.collect();
    if (cpu_collector_.is_valid()) previous_cpu_ns_ = monotonic_ns();
}

// 采集一轮系统指标并分别入队。读取失败也会发送 available=false，让接收端及时失效旧值。
void CollectorManager::collect()
{
    // 各 Collector 自己负责读取和解析数据，Manager 只负责编排与封装。
    cpu_collector_.collect();
    // CPU 当前读数对应的结束时间。与前次成功读取的时间配对，供 Dashboard 对齐调度延迟窗口。
    const auto cpu_end_ns = monotonic_ns();
    Metric cpu{MetricType::Cpu, cpu_collector_.metrics(),
               cpu_collector_.is_valid() && cpu_collector_.metrics().interval_valid && previous_cpu_ns_ != 0};
    cpu.window_start_ns = previous_cpu_ns_;
    cpu.window_end_ns = cpu_end_ns;
    if (cpu_collector_.is_valid()) previous_cpu_ns_ = cpu_end_ns;
    memory_collector_.collect();
    disk_collector_.collect();
    network_collector_.collect();

    metric_queue_.push(std::move(cpu));
    metric_queue_.push({MetricType::Memory, memory_collector_.metrics(), memory_collector_.is_valid()});
    metric_queue_.push({MetricType::Disk, disk_collector_.metrics(), disk_collector_.is_valid()});
    metric_queue_.push({MetricType::Network, network_collector_.metrics(), network_collector_.is_valid()});

    if (collect_process_) {
        process_collector_.collect();
        metric_queue_.push({MetricType::Process,
                            process_collector_.metrics(),
                            process_collector_.is_valid()});
    }
}
