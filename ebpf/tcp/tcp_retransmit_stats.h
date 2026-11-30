/*
 * TCP 消息保存 CPU 槽位、累计计数、周期增量、速率与 RST 挂载可用性。
 */
#pragma once

#include <cstdint>
#include "ebpf/tcp/tcp_rate.h"

struct TcpRetransmitStats
{
    // cpu == -1 表示所有可能 CPU 的总计，否则表示单个 CPU。
    std::int32_t cpu{-1};
    std::uint64_t retransmit_count{0};
    tcp_counter_value cumulative{};
    TcpRateDelta rates;
    bool reset_available{false};
};
