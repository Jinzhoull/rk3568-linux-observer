/*
 * 从两个计数快照和单调时间区间计算增量及 events/s，首次/回退/无效区间不产生速率。
 */
#pragma once
#include "ebpf/tcp/tcp_counter_shared.h"
#include <cstdint>
#include <optional>
#include <string>

struct TcpRateDelta {
    // 本窗口内的三个增量。速率不可用时留空并填写 reason。
    tcp_counter_value count{};
    std::optional<double> retransmit_rate, reset_event_rate;
    // 前后两次采样实际相隔的秒数，作为速率分母。
    double elapsed_seconds{0};
    std::string reason;
};
// 累计计数相减得到事件数，再除以实际经过的秒数。首次、回退或非法间隔只返回失效原因。
inline TcpRateDelta tcp_rate_delta(const tcp_counter_value& current,
                                  const tcp_counter_value& previous,
                                  std::uint64_t start_ns,
                                  std::uint64_t end_ns,
                                  bool has_previous) {
    TcpRateDelta result;
    if (!has_previous) {
        result.reason = "first_sample";
        return result;
    }

    const std::uint64_t max_interval_ns = 5000000000ULL;
    if (end_ns <= start_ns || end_ns - start_ns > max_interval_ns) {
        result.reason = "invalid_interval";
        return result;
    }
    const std::uint64_t elapsed_ns = end_ns - start_ns;
    result.elapsed_seconds = elapsed_ns / 1000000000.0;

    if (current.retransmit < previous.retransmit ||
        current.reset_sent < previous.reset_sent ||
        current.reset_received < previous.reset_received) {
        result.reason = "counter_reset";
        return result;
    }

    // 通过有效性检查后，各累计计数相减得到本窗口事件数。
    result.count.retransmit = current.retransmit - previous.retransmit;
    result.count.reset_sent = current.reset_sent - previous.reset_sent;
    result.count.reset_received = current.reset_received - previous.reset_received;
    result.retransmit_rate = result.count.retransmit / result.elapsed_seconds;
    // 两个方向的事件数，不能解释成唯一连接或唯一RST包数量（loopback可出现两侧事件）。
    const double reset_events =
        static_cast<double>(result.count.reset_sent) + result.count.reset_received;
    result.reset_event_rate = reset_events / result.elapsed_seconds;
    return result;
}
