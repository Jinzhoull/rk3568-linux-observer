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

struct Metric
{
    MetricType type;
    MetricValue value;
    bool available{false};
    std::chrono::system_clock::time_point captured_at{std::chrono::system_clock::now()};
};
