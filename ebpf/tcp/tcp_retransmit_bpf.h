/*
 * TCP BPF 加载器：管理挂载链接、Map fd、上次快照和当前窗口起点。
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

// TCP 重传 eBPF 管理器，按周期把 PERCPU 累计计数转换为 Metric。
class TcpRetransmitBpf
{
public:
    explicit TcpRetransmitBpf(BoundedQueue<Metric>& metric_queue);
    ~TcpRetransmitBpf();

    TcpRetransmitBpf(const TcpRetransmitBpf&) = delete;
    TcpRetransmitBpf& operator=(const TcpRetransmitBpf&) = delete;

    // 加载 object 并挂载 tcp_retransmit_skb tracepoint。
    void start(const std::string& object_path);
    // 读取并计算每 CPU 及全局的周期重传增量。
    bool collect();

    std::size_t dropped_metric_count() const;
    std::size_t map_read_error_count() const;

private:
    // 读取 map 中所有可能 CPU 的累计槽位。
    bool read_counts(std::vector<tcp_counter_value>& counts);
    // 将一个 CPU 或全局统计封装并入队。
    void enqueue_stats(TcpRetransmitStats stats,bool available,std::uint64_t start,std::uint64_t end);
    void cleanup();

    BoundedQueue<Metric>& metric_queue_;
    bpf_object* object_{nullptr};
    bpf_link* link_{nullptr};
    std::array<bpf_link*,2> reset_links_{};
    // 前者表示两个 RST 钩子均已挂载，后者表示已有成功读取的计数基线。
    bool reset_available_{false},has_previous_{false};
    // 上次成功采样的单调时钟时间（纳秒）。
    std::uint64_t previous_ns_{0};
    int counts_map_fd_{-1};
    // 按可能 CPU 编号存放上次成功采样的累计值。
    std::vector<tcp_counter_value> previous_counts_;
    std::size_t dropped_metric_count_{0};
    std::size_t map_read_error_count_{0};
};
