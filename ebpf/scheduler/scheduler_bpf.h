/*
 * Scheduler 用户态加载器：持有挂载 link、per-CPU 计数及延迟双缓冲读取状态。
 */
#pragma once

#include "agent/metric.h"
#include "agent/bounded_queue.h"

#include <chrono>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct bpf_link;
struct bpf_object;

// Scheduler eBPF 的传统 libbpf 管理器：负责加载、挂载和周期读取 map。
class SchedulerBpf
{
public:
    explicit SchedulerBpf(BoundedQueue<Metric>& metric_queue);
    ~SchedulerBpf();

    SchedulerBpf(const SchedulerBpf&) = delete;
    SchedulerBpf& operator=(const SchedulerBpf&) = delete;

    // 打开 object、加载程序并挂载 sched_switch tracepoint。
    void start(const std::string& object_path);
    // 读取累计计数，计算周期差值后向 MetricQueue 写入每 CPU 及总计。
    bool collect();

    std::size_t dropped_metric_count() const;
    std::size_t map_read_error_count() const;

private:
    // 读取 PERCPU ARRAY 的所有槽位。
    bool read_counts(std::vector<std::uint64_t>& counts);
    bool collect_latency();
    void enqueue_latency(const SchedulerLatencyStats& stats, bool available,
                         std::uint64_t start_ns, std::uint64_t end_ns);
    // 构造并入队一个 SchedulerStats 消息。
    void enqueue_stats(std::int32_t cpu,
                       std::uint64_t context_switch_count,
                       std::chrono::system_clock::time_point captured_at);
    void cleanup();

    BoundedQueue<Metric>& metric_queue_;
    bpf_object* object_{nullptr};
    bpf_link* link_{nullptr};
    std::array<bpf_link*, 3> latency_links_{};
    int counts_map_fd_{-1};
    int epoch_fd_{-1}, hist_fd_{-1}, inflight_fd_{-1}, diagnostics_fd_{-1};
    std::uint64_t epoch_{1}, active_start_ns_{0};
    bool pending_{false};
    std::uint32_t pending_slot_{0};
    std::uint64_t pending_start_ns_{0}, pending_end_ns_{0};
    std::vector<std::uint64_t> previous_counts_;
    std::size_t dropped_metric_count_{0};
    std::size_t map_read_error_count_{0};
};
