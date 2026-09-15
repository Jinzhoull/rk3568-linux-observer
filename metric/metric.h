#pragma once

#include "collector/cpu_collector.h"
#include "collector/disk_collector.h"
#include "collector/memory_collector.h"
#include "collector/network_collector.h"
#include "collector/process_collector.h"
#include "ebpf/block_io_stats.h"
#include "ebpf/scheduler/scheduler_stats.h"
#include "ebpf/tcp_retransmit_stats.h"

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
};

using MetricValue = std::variant<CpuMetrics,
                                 MemoryMetrics,
                                 std::vector<DiskMetrics>,
                                 std::vector<NetworkInterfaceMetrics>,
                                 ProcessMetrics,
                                 SchedulerStats,
                                 TcpRetransmitStats,
                                 BlockIOStats>;

// 所有 Collector 和 eBPF 统计共享的统一消息封装。
struct Metric
{
    MetricType type; // 指标类别。
    MetricValue value; // 与 type 对应的具体指标值。
    bool available{false}; // false 表示本周期数据源不可用。
    // 采样时间，用于 JSON 时间戳和不同来源的时间对齐。
    std::chrono::system_clock::time_point captured_at{std::chrono::system_clock::now()};
};
