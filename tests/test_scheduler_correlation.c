/*
 * 以 BPF helper 替身调用调度处理函数，检查 TID 关联及异常路径。
 */
/* 直接执行生产BPF C的处理函数，helper由本机内存Map替代；不冒充内核verifier测试。 */
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "ebpf/scheduler/sched_switch.bpf.c"

// 模拟时钟、当前任务和 epoch，由用例直接设置。
static __u64 clock_ns = 1000, current_tid = 99, epoch_value = 1;
static __u32 current_cpu;
static struct { __u32 tid; __u64 start; } starts[32];
static struct wake_histogram hist[2][4];
static struct wake_diagnostics diagnostics[4];
static __u64 switches[4];
static int reserved[4], force_full;

// 返回用例指定的单调时钟纳秒。
static __u64 bpf_ktime_get_ns(void) { return clock_ns; }
// 提供当前线程 ID，供自唤醒判断。
static __u64 bpf_get_current_pid_tgid(void) { return current_tid; }
// 返回模拟 CPU 编号，用于验证跨核关联。
static __u32 bpf_get_smp_processor_id(void) { return current_cpu; }
// 按 Map 地址和键读取对应的内存替身。
static void *bpf_map_lookup_elem(const void *map, const void *key)
{
    __u32 k = *(const __u32 *)key;
    if (map == &wake_starts) {
        for (int i = 0; i < 32; ++i) if (starts[i].tid == k) return &starts[i].start;
        return NULL;
    }
    if (map == &wake_epoch) return &epoch_value;
    if (map == &wake_histograms) return &hist[k][current_cpu];
    if (map == &wake_diagnostics) return &diagnostics[current_cpu];
    if (map == &switch_counts) return &switches[current_cpu];
    assert(0);
    return NULL;
}
// 模拟 BPF_NOEXIST 插入、重复和满表。
static long bpf_map_update_elem(const void *map, const void *key, const void *value, __u64 flags)
{
    __u32 k = *(const __u32 *)key;
    assert(flags == BPF_NOEXIST);
    if (map == &wake_inflight) {
        if (reserved[k]) return -EEXIST;
        reserved[k] = 1;
        return 0;
    }
    assert(map == &wake_starts);
    if (force_full) return -E2BIG;
    if (bpf_map_lookup_elem(map, key)) return -EEXIST;
    for (int i = 0; i < 32; ++i) if (!starts[i].tid) {
        starts[i].tid = k;
        starts[i].start = *(const __u64 *)value;
        return 0;
    }
    return -E2BIG;
}
// 模拟消费唤醒起点及释放 CPU 槽位。
static long bpf_map_delete_elem(const void *map, const void *key)
{
    __u32 k = *(const __u32 *)key;
    if (map == &wake_inflight) {
        if (!reserved[k]) return -ENOENT;
        reserved[k] = 0;
        return 0;
    }
    assert(map == &wake_starts);
    for (int i = 0; i < 32; ++i) if (starts[i].tid == k) {
        starts[i].tid = 0;
        return 0;
    }
    return -ENOENT;
}

// 直接调用生产调度处理函数，检查跨核切入、异常路径和直方图。
int main(void)
{
    struct wake_context wake = {.pid = 13, .success = 1};
    struct switch_context run = {.prev_pid = 1, .next_pid = 13};
    handle_sched_wakeup(&wake);
    clock_ns = 2000;
    handle_sched_wakeup(&wake);
    assert(diagnostics[0].duplicate == 1);
    clock_ns = 3000;
    current_cpu = 1; /* 跨CPU迁移仍按TID找到最早唤醒。 */
    handle_sched_switch(&run);
    assert(hist[1][1].count == 1 && hist[1][1].sum_ns == 2000 && hist[1][1].buckets[1] == 1);
    assert(!bpf_map_lookup_elem(&wake_starts, &wake.pid));
    handle_sched_switch(&run);
    assert(hist[1][1].count == 1 && diagnostics[1].unmatched == 1);

    wake.pid = 99; /* self wake根本不生成等待时间。 */
    handle_sched_wakeup(&wake);
    assert(!bpf_map_lookup_elem(&wake_starts, &wake.pid));
    assert(diagnostics[1].running_wakeup == 1);
    wake.pid = 14;
    handle_sched_wakeup(&wake);
    run.prev_pid = 14; run.next_pid = 1;
    handle_sched_switch(&run); /* 远端唤醒了正在运行的prev；切出时清除。 */
    assert(!bpf_map_lookup_elem(&wake_starts, &wake.pid));
    assert(diagnostics[1].running_wakeup == 2);

    handle_sched_wakeup_new(&wake);
    struct exit_context exiting = {.pid = 14};
    handle_sched_exit(&exiting);
    assert(!bpf_map_lookup_elem(&wake_starts, &wake.pid) && diagnostics[1].exit_cleanup == 1);
    force_full = 1;
    handle_sched_wakeup(&wake);
    assert(diagnostics[1].map_full == 1 && diagnostics[1].update_failed == 1);
    force_full = 0;
    handle_sched_wakeup(&wake);
    clock_ns += WAKE_MAX_NS + 1;
    run.prev_pid = 1; run.next_pid = 14;
    handle_sched_switch(&run);
    assert(diagnostics[1].invalid_latency == 1 && hist[1][1].count == 1);
    handle_sched_wakeup(&wake);
    reserved[1] = 1;
    handle_sched_switch(&run);
    assert(diagnostics[1].rotation_drop == 1 && hist[1][1].count == 1);
    reserved[1] = 0;
    epoch_value = 2;
    handle_sched_wakeup(&wake);
    handle_sched_switch(&run);
    assert(hist[0][1].count == 1 && hist[1][1].count == 1); /* 新旧窗口不混合。 */
    puts("scheduler BPF correlation/duplicates/exit/running-wakeup/full/rotation: PASS");
}
