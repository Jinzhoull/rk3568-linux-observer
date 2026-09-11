#include <linux/bpf.h>
#include <bpf/bpf_helpers.h>

/* RK3568 Linux 5.10.160 tracepoint/tcp/tcp_retransmit_skb layout. */
struct tcp_retransmit_skb_context {
    __u64 common_fields;
    __u64 skbaddr;
    __u64 skaddr;
    __s32 state;
    __u16 sport;
    __u16 dport;
    __u8 saddr[4];
    __u8 daddr[4];
    __u8 saddr_v6[16];
    __u8 daddr_v6[16];
};

struct bpf_map_def SEC("maps") tcp_retransmit_counts = {
    .type = BPF_MAP_TYPE_PERCPU_ARRAY,
    .key_size = sizeof(__u32),
    .value_size = sizeof(__u64),
    .max_entries = 1,
};

SEC("tracepoint/tcp/tcp_retransmit_skb")
int handle_tcp_retransmit(struct tcp_retransmit_skb_context *context)
{
    __u32 key = 0;
    __u64 *count;

    (void)context;
    count = bpf_map_lookup_elem(&tcp_retransmit_counts, &key);
    if (count != 0)
        *count += 1;

    return 0;
}

char LICENSE[] SEC("license") = "GPL";
