#pragma once

#ifdef __cplusplus

#include <cstdint>

struct BlockIOCounterValue
{
    // BPF map 中每 CPU 的累计完成请求数。
    std::uint64_t io_count{0};
    // 已完成请求延迟（微秒）的累计和。
    std::uint64_t total_latency_us{0};
};

static_assert(sizeof(BlockIOCounterValue) == 16,
              "Unexpected block IO counter layout");

struct BlockIODiagnosticCounterValue
{
    // 以下计数用于定位 issue/complete 关联及 map 更新异常。
    std::uint64_t block_unmatched_complete_count{0};
    std::uint64_t block_start_map_update_fail_count{0};
    std::uint64_t block_start_map_full_count{0};
    std::uint64_t issue_success_count{0};
    std::uint64_t complete_lookup_success_count{0};
    std::uint64_t complete_lookup_fail_count{0};
};

static_assert(sizeof(BlockIODiagnosticCounterValue) == 48,
              "Unexpected block IO diagnostic counter layout");

struct BlockIOStats
{
    // 所有字段均表示最近一个 timer 周期，而非进程生命周期累计值。
    std::uint64_t io_count{0};
    double avg_latency_us{0.0};
    std::uint64_t max_latency_us{0};
};

struct BlockIODiagnosticStats
{
    std::uint64_t block_unmatched_complete_count{0};
    std::uint64_t block_start_map_update_fail_count{0};
    std::uint64_t block_start_map_full_count{0};
    std::uint64_t issue_success_count{0};
    std::uint64_t complete_lookup_success_count{0};
    std::uint64_t complete_lookup_fail_count{0};
};

#else

#include <linux/types.h>

struct block_io_counter_value {
    __u64 io_count;
    __u64 total_latency_us;
};

struct block_io_diagnostic_counter_value {
    __u64 block_unmatched_complete_count;
    __u64 block_start_map_update_fail_count;
    __u64 block_start_map_full_count;
    __u64 issue_success_count;
    __u64 complete_lookup_success_count;
    __u64 complete_lookup_fail_count;
};

#endif
