#pragma once

#include <cstdint>

struct TcpRetransmitStats
{
    // cpu == -1 表示所有可能 CPU 的总计，否则表示单个 CPU。
    std::int32_t cpu{-1};
    std::uint64_t retransmit_count{0};
};
