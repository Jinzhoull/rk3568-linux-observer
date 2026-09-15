#pragma once

#include "ebpf/block_io_stats.h"
#include "metric/metric.h"
#include "queue/bounded_queue.h"

#include <cstddef>
#include <string>
#include <vector>

struct bpf_link;
struct bpf_object;

// Block IO eBPF 管理器：关联两个 tracepoint，并周期读取延迟统计 map。
class BlockIOBpf
{
public:
    explicit BlockIOBpf(BoundedQueue<Metric>& metric_queue);
    ~BlockIOBpf();

    BlockIOBpf(const BlockIOBpf&) = delete;
    BlockIOBpf& operator=(const BlockIOBpf&) = delete;

    // 加载 object，挂载 issue/complete 两个 tracepoint 并获取 map fd。
    void start(const std::string& object_path);
    // 读取累计 IO/延迟及周期最大延迟，生成 BlockIOStats。
    bool collect();

    std::size_t dropped_metric_count() const;
    std::size_t map_read_error_count() const;
    bool read_diagnostics(BlockIODiagnosticStats& diagnostics);

private:
    // 读取 PERCPU 累计计数。
    bool read_stats(std::vector<BlockIOCounterValue>& stats);
    // 读取并汇总本周期最大延迟。
    bool read_interval_max_latency(std::uint64_t& max_latency_us);
    // 清零周期最大延迟 map，为下一周期重新计数。
    bool reset_interval_max_latency();
    // 读取 unmatched 和 map 更新失败等诊断计数。
    void cleanup();

    BoundedQueue<Metric>& metric_queue_;
    bpf_object* object_{nullptr};
    bpf_link* issue_link_{nullptr};
    bpf_link* complete_link_{nullptr};
    int stats_map_fd_{-1};
    int interval_max_map_fd_{-1};
    int diagnostics_map_fd_{-1};
    std::vector<BlockIOCounterValue> previous_stats_;
    std::size_t dropped_metric_count_{0};
    std::size_t map_read_error_count_{0};
};
