/*
 * 调度延迟用户态统计结构与汇总包装，复用公共延迟分布算法。
 */
#pragma once
#include "ebpf/common/latency_distribution.h"
static_assert(sizeof(wake_histogram) == 232, "wakeup histogram ABI");
static_assert(sizeof(wake_diagnostics) == 64, "wakeup diagnostics ABI");
struct SchedulerLatencyStats : LatencyDistribution {
    wake_diagnostics diagnostics{}; // lifetime累计，不是本窗口计数。
};
// 清空旧输出，再汇总各 CPU 延迟桶并计算分位数。
inline bool summarize_wakeup(const std::vector<wake_histogram>& values, SchedulerLatencyStats& out) {
    out = {};
    return summarize_histogram(values, out);
}
