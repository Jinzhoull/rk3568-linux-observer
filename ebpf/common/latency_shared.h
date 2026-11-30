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

struct wake_histogram {
    __u64 count;
    __u64 sum_ns;
    __u64 max_ns;
    __u64 buckets[WAKE_BUCKETS];
};

struct wake_diagnostics {
    __u64 duplicate;
    __u64 update_failed;
    __u64 map_full;
    __u64 unmatched;
    __u64 invalid_latency;
    __u64 exit_cleanup;
    __u64 rotation_drop;
    __u64 running_wakeup;
};
