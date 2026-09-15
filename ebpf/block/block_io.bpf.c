#include <linux/bpf.h>
#include <linux/errno.h>
#include <bpf/bpf_helpers.h>

#include "ebpf/block_io_stats.h"

/* RK3568 Linux 5.10.160 的 block_rq_issue tracepoint 上下文布局。 */
struct block_rq_issue_context {
    __u64 common_fields;
    __u32 dev;
    __u32 padding;
    __u64 sector;
    __u32 nr_sector;
    __u32 bytes;
    __u64 rwbs;
    char comm[16];
    __u32 cmd;
};

/* RK3568 Linux 5.10.160 的 block_rq_complete tracepoint 上下文布局。 */
struct block_rq_complete_context {
    __u64 common_fields;
    __u32 dev;
    __u32 padding;
    __u64 sector;
    __u32 nr_sector;
    __s32 error;
    __u64 rwbs;
    __u32 cmd;
};

/* issue/complete 阶段共享稳定的 dev + sector 关联键。 */
struct block_key {
    __u32 dev;
    __u64 sector;
};

struct bpf_map_def SEC("maps") block_io_start_times = {
    /* 请求开始时间哈希表；complete 时查找并删除对应记录。 */
    .type = BPF_MAP_TYPE_HASH,
    .key_size = sizeof(struct block_key),
    .value_size = sizeof(__u64),
    .max_entries = 4096,
};

struct bpf_map_def SEC("maps") block_io_stats = {
    /* 单 key 的 PERCPU 累计完成数和延迟总和。 */
    .type = BPF_MAP_TYPE_PERCPU_ARRAY,
    .key_size = sizeof(__u32),
    .value_size = sizeof(struct block_io_counter_value),
    .max_entries = 1,
};

/* Reset by user space after each timer-period read. */
struct bpf_map_def SEC("maps") block_io_interval_max_latency = {
    /* 用户态每周期读取并清零，用于获得周期最大延迟。 */
    .type = BPF_MAP_TYPE_PERCPU_ARRAY,
    .key_size = sizeof(__u32),
    .value_size = sizeof(__u64),
    .max_entries = 1,
};

struct bpf_map_def SEC("maps") block_io_diagnostics = {
    /* 仅用于诊断 unmatched、map 满等异常，不参与业务指标。 */
    .type = BPF_MAP_TYPE_PERCPU_ARRAY,
    .key_size = sizeof(__u32),
    .value_size = sizeof(struct block_io_diagnostic_counter_value),
    .max_entries = 1,
};

static __always_inline struct block_io_diagnostic_counter_value *
get_diagnostics(void)
{
    /* 诊断 map 只有 key 0；返回当前 CPU 的本地计数槽位。 */
    __u32 key = 0;

    return bpf_map_lookup_elem(&block_io_diagnostics, &key);
}

static __always_inline void fill_issue_key(struct block_key *key,
                                           struct block_rq_issue_context *context)
{
    key->dev = context->dev;
    key->sector = context->sector;
}

static __always_inline void fill_complete_key(
    struct block_key *key,
    struct block_rq_complete_context *context)
{
    key->dev = context->dev;
    key->sector = context->sector;
}

SEC("tracepoint/block/block_rq_issue")
int handle_block_rq_issue(struct block_rq_issue_context *context)
{
    /* 记录请求进入 block 层的单调时钟时间。 */
    struct block_key request_key = {};
    __u64 start_time_ns = bpf_ktime_get_ns();
    int update_result;

    fill_issue_key(&request_key, context);
    update_result = bpf_map_update_elem(&block_io_start_times,
                                        &request_key,
                                        &start_time_ns,
                                        BPF_ANY);
    if (update_result != 0) {
        struct block_io_diagnostic_counter_value *diagnostics = get_diagnostics();

        if (diagnostics != 0) {
            diagnostics->block_start_map_update_fail_count += 1;
            if (update_result == -ENOMEM)
                diagnostics->block_start_map_full_count += 1;
        }
    } else {
        struct block_io_diagnostic_counter_value *diagnostics = get_diagnostics();

        if (diagnostics != 0)
            diagnostics->issue_success_count += 1;
    }
    return 0;
}

SEC("tracepoint/block/block_rq_complete")
int handle_block_rq_complete(struct block_rq_complete_context *context)
{
    /* 查找 issue 时间，计算微秒延迟并更新周期统计。 */
    struct block_io_counter_value *stats;
    struct block_key request_key = {};
    struct block_io_diagnostic_counter_value *diagnostics;
    __u64 *start_time_ns;
    __u64 *interval_max_latency_us;
    __u64 latency_us;
    __u64 now_ns;
    __u32 stats_key = 0;

    fill_complete_key(&request_key, context);
    start_time_ns = bpf_map_lookup_elem(&block_io_start_times, &request_key);
    if (start_time_ns == 0) {
        diagnostics = get_diagnostics();
        if (diagnostics != 0) {
            diagnostics->block_unmatched_complete_count += 1;
            diagnostics->complete_lookup_fail_count += 1;
        }
        return 0;
    }

    diagnostics = get_diagnostics();
    if (diagnostics != 0)
        diagnostics->complete_lookup_success_count += 1;

    now_ns = bpf_ktime_get_ns();
    if (now_ns < *start_time_ns) {
        bpf_map_delete_elem(&block_io_start_times, &request_key);
        return 0;
    }

    latency_us = (now_ns - *start_time_ns) / 1000;
    stats = bpf_map_lookup_elem(&block_io_stats, &stats_key);
    if (stats != 0) {
        stats->io_count += 1;
        stats->total_latency_us += latency_us;
    }

    interval_max_latency_us =
        bpf_map_lookup_elem(&block_io_interval_max_latency, &stats_key);
    if (interval_max_latency_us != 0 && latency_us > *interval_max_latency_us) {
        *interval_max_latency_us = latency_us;
    }

    bpf_map_delete_elem(&block_io_start_times, &request_key);
    return 0;
}

char LICENSE[] SEC("license") = "GPL";
