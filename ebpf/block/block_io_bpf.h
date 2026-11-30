/*
 * Block 模块持有 BPF object、四个挂载 link、诊断 Map 和直方图读取器。
 */
#pragma once
#include "ebpf/block/block_io_stats.h"
#include "ebpf/common/frozen_histogram.h"
#include "agent/metric.h"
#include "agent/bounded_queue.h"
#include <array>
#include <string>
struct bpf_link;
struct bpf_object;
class BlockIOBpf {
public:
    explicit BlockIOBpf(BoundedQueue<Metric>& queue):metric_queue_(queue) {}
    ~BlockIOBpf();
    BlockIOBpf(const BlockIOBpf&)=delete;
    BlockIOBpf& operator=(const BlockIOBpf&)=delete;
    void start(const std::string& path);
    bool collect();
    std::size_t dropped_metric_count() const { return dropped_; }
    std::size_t map_read_error_count() const { return errors_+histogram_.errors; }
    bool read_diagnostics(BlockIODiagnosticStats& diagnostics);
private:
    void cleanup();
    BoundedQueue<Metric>& metric_queue_;
    bpf_object* object_{nullptr};
    std::array<bpf_link*,4> links_{};
    int diagnostics_fd_{-1};
    std::size_t cpus_{0},dropped_{0},errors_{0};
    FrozenHistogram histogram_;
    BlockIODiagnosticStats previous_diagnostics_{};
};
