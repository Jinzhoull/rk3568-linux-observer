#pragma once

#include <cstdint>

struct SchedulerStats
{
    // cpu == -1 represents the total across all possible CPUs.
    std::int32_t cpu{-1};
    std::uint64_t context_switch_count{0};
};
