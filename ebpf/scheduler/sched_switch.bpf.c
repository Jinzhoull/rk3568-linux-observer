/*
 * 调度内核路径：wakeup 按目标 TID 记起点，switch-in 查找并计算唤醒到运行耗时。
 * 同时统计每 CPU 的切换总数，退出时删除对应 TID 的未完成关联。
 */
#include <linux/bpf.h>
#include <linux/errno.h>
#include <bpf/bpf_helpers.h>
#include "ebpf/common/latency_shared.h"

/* 已核对 RK3568 5.10.160 的 sched 事件 format。
 * pid/next_pid 是目标任务的 TID，不是 common_pid（唤醒者）。 */
struct wake_context {
    __u64 common;
    char comm[16];
    __s32 pid, prio, success, target_cpu;
};
struct switch_context {
    __u64 common;
    char prev_comm[16];
    __s32 prev_pid, prev_prio;
    __s64 prev_state;
    char next_comm[16];
    __s32 next_pid, next_prio;
};
struct exit_context {
    __u64 common;
    char comm[16];
    __s32 pid, prio;
};
_Static_assert(__builtin_offsetof(struct wake_context, pid) == 24, "wakeup TID ABI");
_Static_assert(__builtin_offsetof(struct wake_context, success) == 32, "wakeup success ABI");
_Static_assert(__builtin_offsetof(struct switch_context, next_pid) == 56, "switch TID ABI");
_Static_assert(__builtin_offsetof(struct exit_context, pid) == 24, "exit TID ABI");

// TID → 唤醒时刻（纳秒）。全局 hash 允许在另一颗 CPU 上找到起点。
struct bpf_map_def SEC("maps") wake_starts = {
    .type = BPF_MAP_TYPE_HASH, .key_size = sizeof(__u32),
    .value_size = sizeof(__u64), .max_entries = WAKE_MAP_CAPACITY,
};
/* 代次而非单纯0/1：避免迟到的写者遇到缓冲复用产生ABA问题。 */
struct bpf_map_def SEC("maps") wake_epoch = {
    .type = BPF_MAP_TYPE_ARRAY, .key_size = sizeof(__u32),
    .value_size = sizeof(__u64), .max_entries = 1,
};
struct bpf_map_def SEC("maps") wake_inflight = {
    /* 非阻塞预留标志：key是CPU。Hash helper内部锁提供发布/获取顺序。
     * 不依赖旧BPF_XADD在ARM64上未保证的完整内存屏障，也不需要BTF spin_lock。 */
    .type = BPF_MAP_TYPE_HASH, .key_size = sizeof(__u32),
    .value_size = sizeof(__u32), .max_entries = 4096,
};
struct bpf_map_def SEC("maps") wake_histograms = {
    .type = BPF_MAP_TYPE_PERCPU_ARRAY, .key_size = sizeof(__u32),
    .value_size = sizeof(struct wake_histogram), .max_entries = 2,
};
struct bpf_map_def SEC("maps") wake_diagnostics = {
    .type = BPF_MAP_TYPE_PERCPU_ARRAY, .key_size = sizeof(__u32),
    .value_size = sizeof(struct wake_diagnostics), .max_entries = 1,
};

// 只记录成功唤醒的目标任务，同一个 TID 保留最早的有效起点。
static __always_inline int record_wakeup(struct wake_context *ctx)
{
    __u32 key = 0, tid = ctx->pid;
    __u64 now = bpf_ktime_get_ns();
    struct wake_diagnostics *diag = bpf_map_lookup_elem(&wake_diagnostics, &key);
    if (ctx->pid <= 0 || ctx->success <= 0)
        return 0;
    if (tid == (__u32)bpf_get_current_pid_tgid()) {
        /* try_to_wake_up(current)不需要等待CPU；不能把后续运行时间算作等待。 */
        if (diag) __sync_fetch_and_add(&diag->running_wakeup, 1);
        return 0;
    }
    /* NOEXIST 保留最早唤醒。退出清理避免通常的TID复用；过老值不得计入样本。 */
    __u64 *old = bpf_map_lookup_elem(&wake_starts, &tid);
    if (old && now > *old && now - *old > WAKE_MAX_NS)
        bpf_map_delete_elem(&wake_starts, &tid);
    int result = bpf_map_update_elem(&wake_starts, &tid, &now, BPF_NOEXIST);
    if (diag && result) {
        if (result == -EEXIST)
            __sync_fetch_and_add(&diag->duplicate, 1);
        else {
            __sync_fetch_and_add(&diag->update_failed, 1);
            if (result == -E2BIG || result == -ENOMEM)
                __sync_fetch_and_add(&diag->map_full, 1);
        }
    }
    return 0;
}

// 处理已有任务的唤醒。
SEC("tracepoint/sched/sched_wakeup")
int handle_sched_wakeup(struct wake_context *ctx) { return record_wakeup(ctx); }
// 处理新任务首次唤醒。
SEC("tracepoint/sched/sched_wakeup_new")
int handle_sched_wakeup_new(struct wake_context *ctx) { return record_wakeup(ctx); }
// 清掉退出任务尚未消费的起点，避免 TID 复用时误用。
SEC("tracepoint/sched/sched_process_exit")
int handle_sched_exit(struct exit_context *ctx)
{
    __u32 key = 0, tid = ctx->pid;
    struct wake_diagnostics *diag = bpf_map_lookup_elem(&wake_diagnostics, &key);
    if (bpf_map_delete_elem(&wake_starts, &tid) == 0 && diag)
        __sync_fetch_and_add(&diag->exit_cleanup, 1);
    return 0;
}

/*
 * 每个可能 CPU 一份上下文切换累计计数。
 * 用户态每秒读取所有槽位，计算与上一快照的差值。
 */
struct bpf_map_def SEC("maps") switch_counts = {
    .type = BPF_MAP_TYPE_PERCPU_ARRAY,
    .key_size = sizeof(__u32),
    .value_size = sizeof(__u64),
    .max_entries = 1,
};

// 累计当前 CPU 的切换次数，匹配 next_pid 的唤醒起点后记录延迟。
SEC("tracepoint/sched/sched_switch")
int handle_sched_switch(struct switch_context *context)
{
    /* sched_switch 事件本身不需要传给用户态，只更新 map 计数。 */
    __u32 key = 0;
    __u64 *count;

    count = bpf_map_lookup_elem(&switch_counts, &key);
    if (count != 0)
        *count += 1;

    // next_pid 是即将切入运行的任务 TID，用它查找对应唤醒时间。
    __u32 tid = context->next_pid;
    struct wake_diagnostics *diag = bpf_map_lookup_elem(&wake_diagnostics, &key);
    __u32 previous = context->prev_pid;
    if (context->prev_pid > 0 && bpf_map_delete_elem(&wake_starts, &previous) == 0) {
        /* 远端waker也可能唤醒仍在CPU上的任务。切出时存在的记录不是有效等待。 */
        if (diag) __sync_fetch_and_add(&diag->running_wakeup, 1);
    }
    if (context->next_pid <= 0)
        return 0;
    __u64 *start = bpf_map_lookup_elem(&wake_starts, &tid);
    if (!start) {
        /* 正常的抢占后再运行也会没有wakeup；unmatched不等于事件丢失。 */
        if (diag) __sync_fetch_and_add(&diag->unmatched, 1);
        return 0;
    }
    __u64 started = *start, now = bpf_ktime_get_ns();
    // 起点读入局部值后立即消费关联，本次 switch-in 最多生成一个延迟样本。
    bpf_map_delete_elem(&wake_starts, &tid);
    if (now < started || now - started > WAKE_MAX_NS) {
        if (diag) __sync_fetch_and_add(&diag->invalid_latency, 1);
        return 0;
    }
    __u64 latency = now - started;
    __u32 cpu = bpf_get_smp_processor_id(), reserved = 1;
    // 预留失败时只增加换代丢弃计数，不在事件回调里等待用户态释放。
    if (bpf_map_update_elem(&wake_inflight, &cpu, &reserved, BPF_NOEXIST) != 0) {
        if (diag) __sync_fetch_and_add(&diag->rotation_drop, 1);
        return 0;
    }
    /* 必须在预留成功后读取代次。用户态取得所有CPU预留后才切换代次。 */
    __u64 *generation = bpf_map_lookup_elem(&wake_epoch, &key);
    __u64 epoch = generation ? *(volatile __u64 *)generation : 0;
    __u32 slot = epoch & 1;
    struct wake_histogram *hist = bpf_map_lookup_elem(&wake_histograms, &slot);
    unsigned int bucket = wake_bucket(latency);
    if (epoch && hist && bucket < WAKE_BUCKETS) {
        hist->count += 1;
        hist->sum_ns += latency;
        if (latency > hist->max_ns) hist->max_ns = latency;
        hist->buckets[bucket] += 1;
    }
    bpf_map_delete_elem(&wake_inflight, &cpu);

    return 0;
}

char LICENSE[] SEC("license") = "GPL";
