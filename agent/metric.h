/*
 * 统一指标消息：type 标识类别，variant 存放具体 payload，available 标识本次可用性。
 * captured_at 是墙钟时间；window_start/end 是板端单调时钟纳秒区间。
 */
#pragma once

#include "collector/cpu_collector.h"
#include "collector/disk_collector.h"
#include "collector/memory_collector.h"
#include "collector/network_collector.h"
#include "collector/process_collector.h"
#include "ebpf/block/block_io_stats.h"
#include "ebpf/scheduler/scheduler_stats.h"
#include "ebpf/scheduler/wakeup_latency_stats.h"
#include "ebpf/tcp/tcp_retransmit_stats.h"

#include <chrono>
#include <variant>
#include <vector>

// MetricType 决定 variant 中实际保存的数据类型及 TCP JSON 的 type 字段。
enum class MetricType
{
    Cpu,
    Memory,
    Disk,
    Network,
    Process,
    SchedulerStats,
    TcpRetransmitStats,
    BlockIOStats,
    SchedulerLatency,
};

using MetricValue = std::variant<CpuMetrics,
                                 MemoryMetrics,
                                 std::vector<DiskMetrics>,
                                 std::vector<NetworkInterfaceMetrics>,
                                 ProcessMetrics,
                                 SchedulerStats,
                                 TcpRetransmitStats,
                                 BlockIOStats,
                                 SchedulerLatencyStats>;

// 所有 Collector 和 eBPF 统计共享的统一消息封装。
struct Metric
{
    MetricType type; // 指标类别。
    MetricValue value; // 与 type 对应的具体指标值。
    bool available{false}; // false 表示本周期数据源不可用。
    // 墙钟采样时间，编码为 JSON Unix 毫秒；源端窗口对齐使用下面的单调时间字段。
    std::chrono::system_clock::time_point captured_at{std::chrono::system_clock::now()};
    // 可选、同一板端CLOCK_MONOTONIC纳秒区间；旧类型/旧接收端可忽略。
    std::uint64_t window_start_ns{0};
    std::uint64_t window_end_ns{0};
};
