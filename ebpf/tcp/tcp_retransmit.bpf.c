/*
 * TCP tracepoint 处理程序：事件触发时只增加当前 CPU 的相应累计计数。
 */
#include <linux/bpf.h>
#include <bpf/bpf_helpers.h>
#include "ebpf/tcp/tcp_counter_shared.h"

/* RK3568 Linux 5.10.160 的 tcp_retransmit_skb tracepoint 上下文布局。 */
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
    /* 单 key 的 PERCPU ARRAY，避免高频重传事件争用共享锁。 */
    .type = BPF_MAP_TYPE_PERCPU_ARRAY,
    .key_size = sizeof(__u32),
    .value_size = sizeof(struct tcp_counter_value),
    .max_entries = 1,
};

// 计入当前 CPU 的重传事件数，事件参数不参与统计。
SEC("tracepoint/tcp/tcp_retransmit_skb")
int handle_tcp_retransmit(struct tcp_retransmit_skb_context *context)
{
    /* 只做 per-CPU 累计，不向用户态发送单次重传事件。 */
    __u32 key = 0;
    struct tcp_counter_value *count;

    (void)context;
    count = bpf_map_lookup_elem(&tcp_retransmit_counts, &key);
    if (count != 0)
        __sync_fetch_and_add(&count->retransmit, 1);

    return 0;
}

// 不把正常FIN/状态变化混入RST；这里只统计实际reset tracepoint通知。
// 累加本机发出的 RST。
SEC("tracepoint/tcp/tcp_send_reset")
int handle_tcp_send_reset(void *context)
{
    __u32 zero=0;
    struct tcp_counter_value *count=bpf_map_lookup_elem(&tcp_retransmit_counts,&zero);
    (void)context;
    if(count) __sync_fetch_and_add(&count->reset_sent,1);
    return 0;
}
// 累加本机收到的 RST。
SEC("tracepoint/tcp/tcp_receive_reset")
int handle_tcp_receive_reset(void *context)
{
    __u32 zero=0;
    struct tcp_counter_value *count=bpf_map_lookup_elem(&tcp_retransmit_counts,&zero);
    (void)context;
    if(count) __sync_fetch_and_add(&count->reset_received,1);
    return 0;
}

char LICENSE[] SEC("license") = "GPL";
