/*
 * 汇总各 CPU 的直方图，校验样本数与最大值，计算微秒均值和近似分位数。
 */
#pragma once
// Scheduler/Block共用分桶ABI和近似分位数算法，避免两种统计口径。
#include "ebpf/common/latency_shared.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>
struct LatencyDistribution {
    // 窗口内有效样本数，等于各桶计数之和。
    std::uint64_t sample_count{0};
    std::array<std::uint64_t, WAKE_BUCKETS> histogram{};
    // 单位微秒，空窗不填值。
    std::optional<double> avg_us, p50_us, p95_us, p99_us, max_us;
};
// 返回桶的上界（微秒），最后一桶覆盖到 30 秒。
inline std::uint64_t wake_bucket_upper_us(unsigned int bucket) {
    return bucket == WAKE_BUCKETS - 1 ? WAKE_MAX_NS / 1000 : 1ULL << bucket;
}
// 按累计桶计数找 percent 对应的排名，返回桶上界与观测最大值中的较小者。
inline std::optional<double> wake_percentile(const LatencyDistribution& stats, unsigned int percent) {
    if (!stats.sample_count || !percent || percent > 100 || !stats.max_us) return std::nullopt;
    // 计算向上取整的样本排名；分开商和余数，避免直接 count*percent 溢出。
    auto rank = (stats.sample_count / 100) * percent + ((stats.sample_count % 100) * percent + 99) / 100;
    std::uint64_t cumulative = 0;
    // 桶从短延迟到长延迟累加，第一个覆盖目标排名的桶就是该分位数所在桶。
    for (unsigned int i = 0; i < WAKE_BUCKETS; ++i) {
        cumulative += stats.histogram[i];
        if (cumulative >= rank) return std::min<double>(wake_bucket_upper_us(i), *stats.max_us);
    }
    return std::nullopt;
}
// 检查各 CPU 的计数与耗时并汇总。有效空窗也返回 true。
inline bool summarize_histogram(const std::vector<wake_histogram>& per_cpu, LatencyDistribution& out) {
    out = {};
    std::uint64_t sum_ns = 0, max_ns = 0;
    auto add = [](std::uint64_t& target, std::uint64_t value) {
        if (value > std::numeric_limits<std::uint64_t>::max() - target) return false;
        target += value; return true;
    };
    // 逐 CPU 检查桶总数、sum/max 约束，随后将合法统计累加到 out。
    for (const auto& cpu : per_cpu) {
        std::uint64_t count = 0; unsigned int last = 0;
        for (unsigned int i = 0; i < WAKE_BUCKETS; ++i) {
            if (!add(count, cpu.buckets[i]) || !add(out.histogram[i], cpu.buckets[i])) return false;
            if (cpu.buckets[i]) last = i;
        }
        if (count != cpu.count || cpu.max_ns > WAKE_MAX_NS ||
            (cpu.count && last != wake_bucket(cpu.max_ns)) ||
            (!cpu.count && (cpu.sum_ns || cpu.max_ns)) ||
            (cpu.count && (cpu.sum_ns < cpu.max_ns || static_cast<long double>(cpu.sum_ns) >
                          static_cast<long double>(cpu.count) * cpu.max_ns)) ||
            !add(out.sample_count, cpu.count) || !add(sum_ns, cpu.sum_ns)) return false;
        max_ns = std::max<std::uint64_t>(max_ns, cpu.max_ns);
    }
    if (out.sample_count) {
        // sum 使用纳秒累计，均值和最大值在对外输出前换算为微秒。
        out.avg_us = static_cast<double>(sum_ns) / out.sample_count / 1000.0;
        out.max_us = max_ns / 1000.0;
        out.p50_us = wake_percentile(out, 50); out.p95_us = wake_percentile(out, 95);
        out.p99_us = wake_percentile(out, 99);
        return out.p50_us && out.p95_us && out.p99_us;
    }
    return true;
}
