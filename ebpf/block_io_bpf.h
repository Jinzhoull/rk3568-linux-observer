#pragma once

#include "ebpf/block_io_stats.h"
#include "metric/metric.h"
#include "queue/bounded_queue.h"

#include <cstddef>
#include <string>
#include <vector>

struct bpf_link;
struct bpf_object;

class BlockIOBpf
{
public:
    explicit BlockIOBpf(BoundedQueue<Metric>& metric_queue);
    ~BlockIOBpf();

    BlockIOBpf(const BlockIOBpf&) = delete;
    BlockIOBpf& operator=(const BlockIOBpf&) = delete;

    void start(const std::string& object_path);
    bool collect();

    std::size_t dropped_metric_count() const;
    std::size_t map_read_error_count() const;
    bool read_diagnostics(BlockIODiagnosticStats& diagnostics);

private:
    bool read_stats(std::vector<BlockIOCounterValue>& stats);
    bool read_interval_max_latency(std::uint64_t& max_latency_us);
    bool reset_interval_max_latency();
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
