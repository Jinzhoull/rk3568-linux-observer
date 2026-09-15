#pragma once

#include "metric/metric.h"
#include "queue/bounded_queue.h"

#include <chrono>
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
    // 构造并入队一个 SchedulerStats 消息。
    void enqueue_stats(std::int32_t cpu,
                       std::uint64_t context_switch_count,
                       std::chrono::system_clock::time_point captured_at);
    void cleanup();

    BoundedQueue<Metric>& metric_queue_;
    bpf_object* object_{nullptr};
    bpf_link* link_{nullptr};
    int counts_map_fd_{-1};
    std::vector<std::uint64_t> previous_counts_;
    std::size_t dropped_metric_count_{0};
    std::size_t map_read_error_count_{0};
};
