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

class TcpRetransmitBpf
{
public:
    explicit TcpRetransmitBpf(BoundedQueue<Metric>& metric_queue);
    ~TcpRetransmitBpf();

    TcpRetransmitBpf(const TcpRetransmitBpf&) = delete;
    TcpRetransmitBpf& operator=(const TcpRetransmitBpf&) = delete;

    void start(const std::string& object_path);
    bool collect();

    std::size_t dropped_metric_count() const;
    std::size_t map_read_error_count() const;

private:
    bool read_counts(std::vector<std::uint64_t>& counts);
    void enqueue_stats(std::int32_t cpu,
                       std::uint64_t retransmit_count,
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
