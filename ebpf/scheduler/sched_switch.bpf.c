#include <linux/bpf.h>
#include <bpf/bpf_helpers.h>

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

SEC("tracepoint/sched/sched_switch")
int handle_sched_switch(void *context)
{
    /* sched_switch 事件本身不需要传给用户态，只更新 map 计数。 */
    __u32 key = 0;
    __u64 *count;

    (void)context;
    count = bpf_map_lookup_elem(&switch_counts, &key);
    if (count != 0)
        *count += 1;

    return 0;
}

char LICENSE[] SEC("license") = "GPL";
