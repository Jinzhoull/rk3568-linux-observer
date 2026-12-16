/*
 * Block I/O 的延迟分布、兼容标量及 request 关联诊断计数。
 */
#pragma once
#include <linux/types.h>
// 单一字段清单，使BPF/用户态/序列化一致；以下全是生命周期累计诊断。
// unmatched/lookup_fail 统计完成端找不到起点，map_full 是 update_fail 的容量相关子集。
// partial_complete 和 flush_data_complete_deferred 记录保留起点的中间阶段。
#define BLOCK_DIAGNOSTIC_FIELDS(X) \
    X(block_unmatched_complete_count) X(block_start_map_update_fail_count) \
    X(block_start_map_full_count) X(issue_success_count) \
    X(complete_lookup_success_count) X(complete_lookup_fail_count) \
    X(duplicate_issue) X(partial_complete) X(requeue) X(merged_away) \
    X(stale) X(read_failed) X(error_complete) X(rotation_drop) \
    X(flush_data_complete_deferred)
struct block_diagnostics {
#define BLOCK_FIELD(name) __u64 name;
    BLOCK_DIAGNOSTIC_FIELDS(BLOCK_FIELD)
#undef BLOCK_FIELD
};
#ifdef __cplusplus
#include "ebpf/common/latency_distribution.h"
using BlockIODiagnosticStats = block_diagnostics;
struct BlockIOStats : LatencyDistribution {
    // 兼容已有打印调用；分布为唯一计算来源。
    std::uint64_t io_count{0};
    double avg_latency_us{0}, max_latency_us{0};
    // 关注的异常累计计数本轮没有增长时，才允许使用该窗口作诊断。
    bool quality_ok{false};
    BlockIODiagnosticStats diagnostics{};
};
#endif
