/*
 * 测试调度延迟分布的空样本、分桶和分位数汇总。
 */
#include "ebpf/scheduler/wakeup_latency_stats.h"
#include <cassert>
#include <iostream>

// 用已知延迟样本检查桶边界、分位数和错误校验。
int main()
{
    assert(wake_bucket(0) == 0);
    for (unsigned int bucket = 0; bucket < WAKE_BUCKETS - 1; ++bucket) {
        const auto upper_ns = (1ULL << bucket) * 1000;
        assert(wake_bucket(upper_ns) == bucket);
        assert(wake_bucket(upper_ns + 1) == bucket + 1);
    }
    assert(wake_bucket(WAKE_MAX_NS) == WAKE_BUCKETS - 1);
    SchedulerLatencyStats stats;
    assert(summarize_wakeup({{}}, stats));
    assert(stats.sample_count == 0 && !stats.avg_us && !stats.p50_us && !stats.p95_us && !stats.max_us);
    // 20个样本：1us×10，4us×8，10us×2；P50=1、P95所在桶上界16以max=10封顶。
    wake_histogram first{};
    for (auto ns : {1000ULL, 1000ULL, 1000ULL, 1000ULL, 1000ULL,
                    1000ULL, 1000ULL, 1000ULL, 1000ULL, 1000ULL,
                    4000ULL, 4000ULL, 4000ULL, 4000ULL, 4000ULL,
                    4000ULL, 4000ULL, 4000ULL, 10000ULL, 10000ULL}) {
        ++first.count;
        first.sum_ns += ns;
        first.max_ns = std::max<__u64>(first.max_ns, ns);
        ++first.buckets[wake_bucket(ns)];
    }
    assert(summarize_wakeup({first}, stats));
    assert(stats.sample_count == 20 && *stats.avg_us == 3.1);
    assert(*stats.p50_us == 1 && *stats.p95_us == 10 && *stats.p99_us == 10);
    auto second = first;
    assert(summarize_wakeup({first, second}, stats) && stats.sample_count == 40);
    assert(summarize_wakeup({second}, stats) && stats.sample_count == 20); // 不混入上一窗口。
    second.count = 1; // count和hist不一致时不能污染输出。
    assert(!summarize_wakeup({second}, stats));
    second = first;
    second.max_ns = WAKE_MAX_NS + 1;
    assert(!summarize_wakeup({second}, stats));
    second = first;
    second.sum_ns = 1;
    assert(!summarize_wakeup({second}, stats));
    assert(!wake_percentile({}, 95));
    std::cout << "wakeup latency bucket/percentile/window/invalid tests: PASS\n";
}
