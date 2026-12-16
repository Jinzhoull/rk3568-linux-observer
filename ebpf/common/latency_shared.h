/*
 * BPF/C/C++ 共用 ABI：26 个延迟桶、最大关联年龄、直方图和诊断字段。
 */
#pragma once

/* C/BPF 与 C++ 共用的固定 ABI；不依赖 BTF、CO-RE 或 vmlinux.h。 */
#include <linux/types.h>

#define WAKE_BUCKETS 26
#define WAKE_MAX_NS 30000000000ULL
#define WAKE_MAP_CAPACITY 8192

/* ceil(ns / 1000) 按上界分桶：[0,1]、(1,2]、(2,4] ... 微秒；末桶到30秒。 */
static __inline __attribute__((always_inline)) unsigned int wake_bucket(__u64 ns)
{
    __u64 us = (ns + 999) / 1000;
    unsigned int bucket = 0;
#ifdef __BPF__
#pragma unroll
#endif
    for (unsigned int i = 0; i < WAKE_BUCKETS - 1; ++i) {
        if (us > (1ULL << i))
            bucket = i + 1;
    }
    return bucket;
}

// 单 CPU 单槽数据，count/buckets 为次数，sum_ns/max_ns 为纳秒。
struct wake_histogram {
    __u64 count;
    __u64 sum_ns;
    __u64 max_ns;
    __u64 buckets[WAKE_BUCKETS];
};

// 唤醒关联的累计计数。unmatched 包含普通抢占后重新运行的情况。
struct wake_diagnostics {
    __u64 duplicate;
    __u64 update_failed;
    __u64 map_full;
    __u64 unmatched;
    // 无效耗时与任务退出时清理起点的次数分别记录。
    __u64 invalid_latency;
    __u64 exit_cleanup;
    // 分别记录预留竞争丢样、仍在运行的任务被唤醒。
    __u64 rotation_drop;
    __u64 running_wakeup;
};
