/*
 * 上下文切换周期计数；cpu=-1 表示所有 CPU 的汇总，其他非负值表示对应 CPU。
 */
#pragma once

#include <cstdint>

struct SchedulerStats
{
    // cpu == -1 表示所有可能 CPU 的总计，否则表示单个 CPU。
    std::int32_t cpu{-1};
    std::uint64_t context_switch_count{0};
};
