/*
 * 审查专用 hook：在 Block 生产逻辑的 issue、最终完成和未匹配路径记录事件。
 */
#pragma once
#include "tools/block_audit_shared.h"
struct bpf_map_def SEC("maps") aud_stacks = {
    .type=BPF_MAP_TYPE_STACK_TRACE,.key_size=4,.value_size=16*8,.max_entries=128,
};
struct bpf_map_def SEC("maps") aud_causes = {
    .type=BPF_MAP_TYPE_HASH,.key_size=sizeof(struct block_audit_key),.value_size=8,.max_entries=1024,
};
struct bpf_map_def SEC("maps") aud_finals = {
    .type=BPF_MAP_TYPE_LRU_HASH,.key_size=8,.value_size=8,.max_entries=8192,
};
struct bpf_map_def SEC("maps") aud_errors = {
    .type=BPF_MAP_TYPE_ARRAY,.key_size=4,.value_size=8,.max_entries=1,
};
// 新请求发出时删除同指针上旧的完成标记。
static __always_inline void audit_issue(__u64 rq) { bpf_map_delete_elem(&aud_finals,&rq); }
// 保存刚完成的请求指针和时间，供后续识别重复完成。
static __always_inline void audit_final(__u64 rq,__u64 now) {
    bpf_map_update_elem(&aud_finals,&rq,&now,BPF_ANY);
}
// 按调用栈、请求字段和是否已完成聚合这次未匹配事件。
static __always_inline void audit_miss(struct bpf_raw_tracepoint_args* ctx,__u64 rq) {
    // key 是聚合维度，值为该组次数。初始化为零也清除了填充字节。
    struct block_audit_key key={};
    __u64 disk=0; __u32 flags=0,zero=0;
    key.stack_id=bpf_get_stackid(ctx,&aud_stacks,0);
    key.completed=(__u32)ctx->args[2];
    key.read_failed |= bpf_probe_read_kernel(&key.remaining,4,(void*)(rq+RQ_DATA_LEN_OFFSET))!=0;
    key.read_failed |= bpf_probe_read_kernel(&flags,4,(void*)(rq+RQ_CMD_FLAGS_OFFSET))!=0;
    key.op=flags&255;
    key.read_failed |= bpf_probe_read_kernel(&key.rq_flags,4,(void*)(rq+RQ_FLAGS_OFFSET))!=0;
    key.read_failed |= bpf_probe_read_kernel(&disk,8,(void*)(rq+RQ_DISK_OFFSET))!=0;
    if(disk) {
        key.read_failed |= bpf_probe_read_kernel(&key.major,4,(void*)(disk+DISK_MAJOR_OFFSET))!=0;
        key.read_failed |= bpf_probe_read_kernel(&key.minor,4,(void*)(disk+DISK_MINOR_OFFSET))!=0;
    }
    __u64* final=bpf_map_lookup_elem(&aud_finals,&rq);
    key.after_final=final!=0;
    __u64* count=bpf_map_lookup_elem(&aud_causes,&key),one=1;
    if(count) __sync_fetch_and_add(count,1);
    else if(bpf_map_update_elem(&aud_causes,&key,&one,BPF_NOEXIST)) {
        count=bpf_map_lookup_elem(&aud_causes,&key);
        if(count) __sync_fetch_and_add(count,1);
        else { count=bpf_map_lookup_elem(&aud_errors,&zero); if(count) __sync_fetch_and_add(count,1); }
    }
}
