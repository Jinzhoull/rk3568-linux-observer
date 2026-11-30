/*
 * 把队列中的 Metric 移入局部 batch；配置发布器时上传，否则打印文本。
 * batch 只包含本次取出的消息，发送失败时不会重新放回队列。
 */
#include "agent/metrics_aggregator.h"

#include <iomanip>
#include <iostream>
#include <utility>
#include <vector>

namespace
{
// 在一个批次中查找指定类型；基础指标每周期至多一条。
const Metric* find_metric(const std::vector<Metric>& batch, MetricType type)
{
    for (const Metric& metric : batch) {
        if (metric.type == type) {
            return &metric;
        }
    }
    return nullptr;
}

void print_cpu(const Metric* metric)
{
    std::cout << "CPU:\n";
    if (metric == nullptr || !metric->available) {
        std::cout << "unavailable\n";
        return;
    }

    const CpuMetrics& cpu = std::get<CpuMetrics>(metric->value);
    std::cout << "usage: " << std::fixed << std::setprecision(2)
              << cpu.usage_percent << "%\n";
    std::cout << "user: " << cpu.user << "\n";
    std::cout << "nice: " << cpu.nice << "\n";
    std::cout << "system: " << cpu.system << "\n";
    std::cout << "idle: " << cpu.idle << "\n";
    std::cout << "iowait: " << cpu.iowait << "\n";
    std::cout << "irq: " << cpu.irq << "\n";
    std::cout << "softirq: " << cpu.softirq << "\n";
}

void print_memory(const Metric* metric)
{
    std::cout << "\nMemory:\n";
    if (metric == nullptr || !metric->available) {
        std::cout << "unavailable\n";
        return;
    }

    const MemoryMetrics& memory = std::get<MemoryMetrics>(metric->value);
    std::cout << "total: " << memory.total_kb << " kB\n";
    std::cout << "available: " << memory.available_kb << " kB\n";
    std::cout << "free: " << memory.free_kb << " kB\n";
}

void print_disk(const Metric* metric)
{
    std::cout << "\nDisk:\n";
    if (metric == nullptr || !metric->available) {
        std::cout << "unavailable\n";
        return;
    }

    const auto& disks = std::get<std::vector<DiskMetrics>>(metric->value);
    for (const DiskMetrics& disk : disks) {
        std::cout << disk.device
                  << ": read_ops=" << disk.read_operations
                  << ", write_ops=" << disk.write_operations
                  << ", read_bytes=" << disk.read_bytes
                  << ", write_bytes=" << disk.write_bytes << "\n";
    }
}

void print_network(const Metric* metric)
{
    std::cout << "\nNetwork:\n";
    if (metric == nullptr || !metric->available) {
        std::cout << "unavailable\n";
        return;
    }

    const auto& networks = std::get<std::vector<NetworkInterfaceMetrics>>(metric->value);
    for (const NetworkInterfaceMetrics& network : networks) {
        std::cout << network.interface_name
                  << ": rx_bytes=" << network.rx_bytes
                  << ", tx_bytes=" << network.tx_bytes
                  << ", rx_packets=" << network.rx_packets
                  << ", tx_packets=" << network.tx_packets << "\n";
    }
}

void print_process(const Metric* metric)
{
    if (metric == nullptr) {
        return;
    }

    std::cout << "\nProcess:\n";
    if (!metric->available) {
        std::cout << "unavailable\n";
        return;
    }

    const ProcessMetrics& process = std::get<ProcessMetrics>(metric->value);
    std::cout << "pid: " << process.pid << "\n";
    std::cout << "cpu_time: " << std::fixed << std::setprecision(2)
              << process.cpu_time_seconds << " s ("
              << process.cpu_time_ticks << " ticks)\n";
    std::cout << "rss: " << process.rss_kb << " kB\n";
    std::cout << "threads: " << process.thread_count << "\n";
}

void print_scheduler_stats(const std::vector<Metric>& batch)
{
    bool printed_header = false;
    for (const Metric& metric : batch) {
        if (metric.type != MetricType::SchedulerStats || !metric.available) {
            continue;
        }

        if (!printed_header) {
            std::cout << "\nScheduler:\n";
            printed_header = true;
        }

        const SchedulerStats& scheduler = std::get<SchedulerStats>(metric.value);
        std::cout << "cpu=" << scheduler.cpu
                  << ", context_switch_count="
                  << scheduler.context_switch_count << "\n";
    }
}

void print_tcp_retransmit_stats(const std::vector<Metric>& batch)
{
    bool printed_header = false;
    for (const Metric& metric : batch) {
        if (metric.type != MetricType::TcpRetransmitStats || !metric.available) {
            continue;
        }

        if (!printed_header) {
            std::cout << "\nTCP Retransmit:\n";
            printed_header = true;
        }

        const TcpRetransmitStats& tcp = std::get<TcpRetransmitStats>(metric.value);
        std::cout << "cpu=" << tcp.cpu
                  << ", retransmit_count=" << tcp.retransmit_count << "\n";
    }
}

void print_block_io_stats(const Metric* metric)
{
    std::cout << "\nBlock IO:\n";
    if (metric == nullptr || !metric->available) {
        std::cout << "unavailable\n";
        return;
    }

    const BlockIOStats& block_io = std::get<BlockIOStats>(metric->value);
    if(!block_io.sample_count) { std::cout << "no completed IO samples\n"; return; }
    std::cout << "io_count=" << block_io.io_count
              << ", avg_latency_us=" << std::fixed << std::setprecision(2)
              << block_io.avg_latency_us
              << ", max_latency_us=" << block_io.max_latency_us << "\n";
}
} // namespace

MetricsAggregator::MetricsAggregator(BoundedQueue<Metric>& metric_queue,
                                     MetricPublisher* metric_publisher)
    : metric_queue_(metric_queue)
    , metric_publisher_(metric_publisher)
{
}

void MetricsAggregator::flush()
{
    // try_pop 将当前已产生的消息一次性转移到 batch，避免输出过程中持锁。
    std::vector<Metric> batch;
    Metric metric{MetricType::Cpu, CpuMetrics{}, false};
    while (metric_queue_.try_pop(metric)) {
        batch.push_back(std::move(metric));
    }

    if (batch.empty()) {
        return;
    }

    // 配置发布器时直接走网络分支，下面的终端打印分支本次不会执行。
    if (metric_publisher_ != nullptr) {
        if (!metric_publisher_->publish(batch)) {
            std::cerr << "Unable to publish metric batch" << std::endl;
        }
        return;
    }

    std::cout << "========== Metrics ==========\n\n";
    print_cpu(find_metric(batch, MetricType::Cpu));
    print_memory(find_metric(batch, MetricType::Memory));
    print_disk(find_metric(batch, MetricType::Disk));
    print_network(find_metric(batch, MetricType::Network));
    print_process(find_metric(batch, MetricType::Process));
    print_scheduler_stats(batch);
    const auto* latency = find_metric(batch, MetricType::SchedulerLatency);
    if (latency && latency->available) {
        const auto& stats = std::get<SchedulerLatencyStats>(latency->value);
        std::cout << "\nWakeup-to-run: samples=" << stats.sample_count << ", p95_us=";
        if (stats.p95_us) std::cout << *stats.p95_us;
        else std::cout << "unavailable (no samples)";
        std::cout << '\n';
    }
    print_tcp_retransmit_stats(batch);
    print_block_io_stats(find_metric(batch, MetricType::BlockIOStats));
    std::cout << "\n=============================\n" << std::endl;
}
