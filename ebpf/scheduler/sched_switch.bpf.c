#include <linux/bpf.h>
#include <bpf/bpf_helpers.h>

/* One counter per possible CPU. User space sums the counters for the total. */
struct bpf_map_def SEC("maps") switch_counts = {
    .type = BPF_MAP_TYPE_PERCPU_ARRAY,
    .key_size = sizeof(__u32),
    .value_size = sizeof(__u64),
    .max_entries = 1,
};

SEC("tracepoint/sched/sched_switch")
int handle_sched_switch(void *context)
{
    __u32 key = 0;
    __u64 *count;

    (void)context;
    count = bpf_map_lookup_elem(&switch_counts, &key);
    if (count != 0)
        *count += 1;

    return 0;
}

char LICENSE[] SEC("license") = "GPL";
