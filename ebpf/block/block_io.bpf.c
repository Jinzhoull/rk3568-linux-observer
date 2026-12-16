/*
 * 内核 Block 路径：issue 记录 request 的首次时间，最终 complete 计算延迟并分桶。
 * requeue 保留时间戳，merge 清理被合并项，部分完成及 WRITE flush 中间完成保留关联。
 */
#include <linux/bpf.h>
#include <linux/errno.h>
#include <bpf/bpf_helpers.h>
#include "block_request_layout.h"
#include "ebpf/common/latency_shared.h"
#include "ebpf/block/block_io_stats.h"
#ifdef BLOCK_IO_AUDIT
#include "tools/block_audit_hooks.h"
#endif

/* 当前BSP原始TP_PROTO: issue/merge/requeue=(q,rq), complete=(rq,error,bytes)。
 * rq指针仅用于生命周期关联，不通过网络暴露内核地址。 */
struct bpf_map_def SEC("maps") block_starts = {
    .type = BPF_MAP_TYPE_LRU_HASH,
    .key_size = sizeof(__u64),
    .value_size = sizeof(__u64),
    .max_entries = 8192,
};
// 每个槽按 CPU 保存一份直方图，使用代次最低位选择活动槽。
struct bpf_map_def SEC("maps") block_hist = {
    .type = BPF_MAP_TYPE_PERCPU_ARRAY,
    .key_size = sizeof(__u32),
    .value_size = sizeof(struct wake_histogram),
    .max_entries = 2,
};
struct bpf_map_def SEC("maps") block_epoch = {
    .type = BPF_MAP_TYPE_ARRAY,
    .key_size = sizeof(__u32),
    .value_size = sizeof(__u64),
    .max_entries = 1,
};
// 以 CPU 编号为键，内核和用户态都用 BPF_NOEXIST 争用预留。
struct bpf_map_def SEC("maps") block_busy = {
    .type = BPF_MAP_TYPE_HASH,
    .key_size = sizeof(__u32),
    .value_size = sizeof(__u32),
    .max_entries = 4096,
};
struct bpf_map_def SEC("maps") block_diag = {
    .type = BPF_MAP_TYPE_PERCPU_ARRAY,
    .key_size = sizeof(__u32),
    .value_size = sizeof(struct block_diagnostics),
    .max_entries = 1,
};
// 返回当前 CPU 的累计诊断区，查询失败则返回空指针。
static __always_inline struct block_diagnostics *diag(void)
{
    __u32 key = 0;
    return bpf_map_lookup_elem(&block_diag, &key);
}
#define INC(d, field) do { if(d) __sync_fetch_and_add(&(d)->field,1); } while(0)

// 按 request 指针记录最早的有效发出时间（单调时钟纳秒）。
SEC("raw_tracepoint/block_rq_issue")
int handle_block_rq_issue(struct bpf_raw_tracepoint_args *ctx)
{
    __u64 rq = ctx->args[1];
    __u64 now = bpf_ktime_get_ns();
    struct block_diagnostics *d = diag();
    if (!rq)
        return 0;
#ifdef BLOCK_IO_AUDIT
    audit_issue(rq);
#endif
    __u64 *old = bpf_map_lookup_elem(&block_starts, &rq);
    // 同一 request 已有有效起点时保留它，重复 issue 只累计诊断值。
    if (old) {
        if (now >= *old && now - *old <= WAKE_MAX_NS) {
            INC(d, duplicate_issue);
            return 0;
        }
        bpf_map_delete_elem(&block_starts, &rq);
        INC(d, stale);
    }
    int error = bpf_map_update_elem(&block_starts, &rq, &now, BPF_NOEXIST);
    if (error) {
        INC(d, block_start_map_update_fail_count);
        if (error == -E2BIG || error == -ENOMEM)
            INC(d, block_start_map_full_count);
    } else {
        INC(d, issue_success_count);
    }
    return 0;
}
// 区分部分、flush 中间和最终完成，只有最终完成才提交延迟。
SEC("raw_tracepoint/block_rq_complete")
int handle_block_rq_complete(struct bpf_raw_tracepoint_args *ctx)
{
    __u64 rq = ctx->args[0];
    __u64 now = bpf_ktime_get_ns();
    struct block_diagnostics *d = diag();
    __u64 *start = bpf_map_lookup_elem(&block_starts, &rq);
    if (!start) {
#ifdef BLOCK_IO_AUDIT
        audit_miss(ctx,rq);
#endif
        INC(d, block_unmatched_complete_count);
        INC(d, complete_lookup_fail_count);
        return 0;
    }
    // 先复制关联起点，再读取 request 剩余字节；部分完成时不删除这条起点记录。
    __u64 started = *start;
    __u32 remaining = 0;
    __u32 completed = (__u32)ctx->args[2];
    /* complete在blk_update_request递减__data_len之前；部分完成必须保留关联。
     * 字段偏移由匹配的ARM64 BSP头文件生成，不依赖主机布局或BTF。 */
    if (bpf_probe_read_kernel(&remaining, sizeof(remaining),
                              (void *)(rq + RQ_DATA_LEN_OFFSET)) ||
        remaining > (1U << 30) || completed > remaining) {
        INC(d, read_failed);
        bpf_map_delete_elem(&block_starts, &rq);
        return 0;
    }
    if (ctx->args[1])
        INC(d, error_complete);
    if (completed < remaining) {
        INC(d, partial_complete);
        return 0;
    }
    if (remaining) {
        __u32 flags = 0;
        if (bpf_probe_read_kernel(&flags, sizeof(flags), (void *)(rq + RQ_FLAGS_OFFSET))) {
            INC(d, read_failed);
            bpf_map_delete_elem(&block_starts, &rq);
            return 0;
        }
        if (flags & RQ_FLUSH_SEQ_MASK) {
            __u32 op = 0;
            if (bpf_probe_read_kernel(&op, sizeof(op), (void *)(rq + RQ_CMD_FLAGS_OFFSET))) {
                INC(d, read_failed);
                bpf_map_delete_elem(&block_starts, &rq);
                return 0;
            }
            if ((op & RQ_OP_MASK) == RQ_OP_WRITE) {
                /* BSP blk-flush.c: 数据完成后mq_flush_data_end_io还会推进flush序列，
                 * restore_request清RQF_FLUSH_SEQ，再触发零字节最终complete。
                 * 此时不能删start/计样本；最终通知消费同一时间戳，包含postflush等待。
                 * 真正的REQ_OP_FLUSH请求没有这个WRITE重通知语义，不延迟其完成。 */
                INC(d, flush_data_complete_deferred);
                return 0;
            }
        }
    }
    // 走到这里表示本次已被认定为逻辑最终完成，消费并删除该请求的起点。
    bpf_map_delete_elem(&block_starts, &rq);
#ifdef BLOCK_IO_AUDIT
    audit_final(rq, now);
#endif
    if (now < started || now - started > WAKE_MAX_NS) {
        INC(d, stale);
        return 0;
    }
    INC(d, complete_lookup_success_count);
    // 关联已完成，下面把这个延迟样本提交到当前 CPU 的活动直方图。
    __u32 cpu = bpf_get_smp_processor_id();
    __u32 flag = 1;
    __u32 zero = 0;
    if (bpf_map_update_elem(&block_busy, &cpu, &flag, BPF_NOEXIST)) {
        INC(d, rotation_drop);
        return 0;
    }
    // 与Scheduler相同的Hash预留+代次协议；先预留，后读取代次。
    __u64 *epoch = bpf_map_lookup_elem(&block_epoch, &zero);
    // 取得当前代号最低位，选择本次要写入的直方图槽。
    __u32 slot = 0;
    if (epoch)
        slot = *epoch & 1;
    struct wake_histogram *hist = bpf_map_lookup_elem(&block_hist, &slot);
    __u64 elapsed = now - started;
    unsigned int bucket = wake_bucket(elapsed);
    if (epoch && *epoch && hist && bucket < WAKE_BUCKETS) {
        hist->count++;
        hist->sum_ns += elapsed;
        if (elapsed > hist->max_ns)
            hist->max_ns = elapsed;
        hist->buckets[bucket]++;
    }
    bpf_map_delete_elem(&block_busy, &cpu);
    return 0;
}
// 记录已关联请求的重排队，保留原发出时间。
SEC("raw_tracepoint/block_rq_requeue")
int handle_block_rq_requeue(struct bpf_raw_tracepoint_args *ctx) {
    struct block_diagnostics *d=diag(); __u64 rq=ctx->args[1];
    if(bpf_map_lookup_elem(&block_starts,&rq)) INC(d,requeue);
    return 0;
}
// 清理被合并请求的起点，避免后续指针复用时误关联。
SEC("raw_tracepoint/block_rq_merge")
int handle_block_rq_merge(struct bpf_raw_tracepoint_args *ctx) {
    struct block_diagnostics *d=diag(); __u64 rq=ctx->args[1];
    if(bpf_map_delete_elem(&block_starts,&rq)==0) INC(d,merged_away);
    return 0; // 合并通常发生在首次issue前；被合并掉的请求不算完成样本。
}
char LICENSE[] SEC("license")="GPL";
