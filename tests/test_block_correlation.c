/*
 * 检查 Block request 的首次 issue、部分/最终完成、flush 及诊断分支。
 */
/* 执行生产BPF C处理函数；内存helper不替代真实verifier/板端测试。 */
#define BPF_BLOCK_TEST
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ebpf/block/block_io.bpf.c"

// 模拟时间和当前写代次，由测试主动推进。
static __u64 now_ns=1000000, epoch=1;
static struct { __u64 key, start; } starts[32];
static struct wake_histogram hist[2];
static struct block_diagnostics counters;
// busy/full/read_error 依次模拟预留冲突、起点表已满和内核字段读取失败。
static int busy, full, read_error;
static const void* failed_address;
// 返回测试设定的纳秒时间。
static __u64 bpf_ktime_get_ns(void) { return now_ns; }
// 为 helper 接口提供固定 TID。
static __u64 __attribute__((unused)) bpf_get_current_pid_tgid(void) { return 1; }
// 本用例固定在模拟 CPU 0 上运行。
static __u32 bpf_get_smp_processor_id(void) { return 0; }
// 模拟读取请求结构，按测试开关或指定地址注入失败。
static long bpf_probe_read_kernel(void *dst, __u32 n, const void *src) {
    if(read_error || src==failed_address) return -EFAULT;
    memcpy(dst,src,n); return 0;
}
// 从模拟 Map 表取得对应索引处的值。
static void *bpf_map_lookup_elem(const void *map,const void *key) {
    if(map==&block_starts) {
        for(int i=0;i<32;i++) if(starts[i].key==*(const __u64 *)key) return &starts[i].start;
        return NULL;
    }
    if(map==&block_diag) return &counters;
    if(map==&block_epoch) return &epoch;
    if(map==&block_hist) return &hist[*(const __u32 *)key];
    assert(0); return NULL;
}
// 模拟只插入新键及失败错误码。
static long bpf_map_update_elem(const void *map,const void *key,const void *value,__u64 flags) {
    assert(flags==BPF_NOEXIST);
    if(map==&block_busy) { if(busy) return -EEXIST; busy=1; return 0; }
    assert(map==&block_starts);
    if(full) return -E2BIG;
    if(bpf_map_lookup_elem(map,key)) return -EEXIST;
    for(int i=0;i<32;i++) if(!starts[i].key) {
        starts[i].key=*(const __u64 *)key; starts[i].start=*(const __u64 *)value; return 0;
    }
    return -E2BIG;
}
// 清除预留或指定 request 起点。
static long bpf_map_delete_elem(const void *map,const void *key) {
    if(map==&block_busy) { busy=0; return 0; }
    assert(map==&block_starts);
    for(int i=0;i<32;i++) if(starts[i].key==*(const __u64 *)key) {
        starts[i].key=0; return 0;
    }
    return -ENOENT;
}
struct raw_args { __u64 args[3]; };
// 按 raw tracepoint 的参数位置构造 issue。
static void issue(__u64 rq) {
    struct raw_args ctx={{0,rq,0}}; handle_block_rq_issue((void *)&ctx);
}
// 构造完成事件，bytes 为这次完成的字节数。
static void complete(__u64 rq,__u32 bytes) {
    struct raw_args ctx={{rq,0,bytes}}; handle_block_rq_complete((void *)&ctx);
}
// 覆盖部分完成、重排队、合并、flush、失配和代次切换。
int main(void) {
    char request[RQ_DATA_LEN_OFFSET+4]={0}, other[RQ_DATA_LEN_OFFSET+4]={0};
    __u64 rq=(__u64)request, rq2=(__u64)other;
    __u32 remaining=8192;
    memcpy(request+RQ_DATA_LEN_OFFSET,&remaining,4);
    issue(rq); now_ns+=1000000; issue(rq);
    assert(counters.duplicate_issue==1 && *(__u64 *)bpf_map_lookup_elem(&block_starts,&rq)==1000000);
    issue(rq2); // 两个请求即使指向同一磁盘区间，也不会互相覆盖。
    now_ns+=1000000; complete(rq,4096);
    assert(counters.partial_complete==1 && hist[1].count==0);
    remaining=4096; memcpy(request+RQ_DATA_LEN_OFFSET,&remaining,4);
    struct raw_args ctx={{0,rq,0}}; handle_block_rq_requeue((void *)&ctx);
    issue(rq); now_ns+=1000000; complete(rq,4096);
    assert(counters.requeue==1 && hist[1].count==1 && hist[1].sum_ns==3000000);
    assert(!bpf_map_lookup_elem(&block_starts,&rq) && bpf_map_lookup_elem(&block_starts,&rq2));
    complete(rq,4096); assert(counters.block_unmatched_complete_count==1);
    ctx.args[1]=rq2; handle_block_rq_merge((void *)&ctx);
    assert(counters.merged_away==1 && !bpf_map_lookup_elem(&block_starts,&rq2));
    full=1; issue(rq); full=0;
    assert(counters.block_start_map_update_fail_count==1 && counters.block_start_map_full_count==1);
    issue(rq); read_error=1; complete(rq,4096); read_error=0;
    assert(counters.read_failed==1 && !bpf_map_lookup_elem(&block_starts,&rq));
    issue(rq); now_ns+=WAKE_MAX_NS+1; complete(rq,4096);
    assert(counters.stale==1 && hist[1].count==1);
    issue(rq); busy=1; now_ns+=100; complete(rq,4096); busy=0;
    assert(counters.rotation_drop==1);
    epoch=2; issue(rq); now_ns+=2000; complete(rq,4096);
    assert(hist[0].count==1 && hist[0].max_ns==2000 && hist[1].count==1);
    // flush WRITE数据阶段不是最终完成。BSP恢复请求后还有零字节complete。
    __u32 flags=RQ_FLUSH_SEQ_MASK,op=RQ_OP_WRITE;
    memcpy(request+RQ_FLAGS_OFFSET,&flags,4); memcpy(request+RQ_CMD_FLAGS_OFFSET,&op,4);
    issue(rq); now_ns+=1000000; complete(rq,4096);
    assert(counters.flush_data_complete_deferred==1 && hist[0].count==1);
    assert(bpf_map_lookup_elem(&block_starts,&rq));
    flags=0; remaining=0;
    memcpy(request+RQ_FLAGS_OFFSET,&flags,4); memcpy(request+RQ_DATA_LEN_OFFSET,&remaining,4);
    now_ns+=2000000; complete(rq,0);
    assert(!bpf_map_lookup_elem(&block_starts,&rq) && hist[0].count==2 && hist[0].max_ns==3000000);
    assert(counters.block_unmatched_complete_count==1); // 未隐藏先前真正的miss。
    // 非WRITE请求不套用WRITE阶段判断。
    flags=RQ_FLUSH_SEQ_MASK; op=2; remaining=4096;
    memcpy(request+RQ_FLAGS_OFFSET,&flags,4); memcpy(request+RQ_CMD_FLAGS_OFFSET,&op,4);
    memcpy(request+RQ_DATA_LEN_OFFSET,&remaining,4);
    issue(rq); now_ns+=1000; complete(rq,4096);
    assert(hist[0].count==3 && counters.flush_data_complete_deferred==1);
    remaining=0; memcpy(request+RQ_DATA_LEN_OFFSET,&remaining,4);
    issue(rq); now_ns+=1000; complete(rq,0); // 真正零字节FLUSH也必须正常消费。
    assert(hist[0].count==4 && !bpf_map_lookup_elem(&block_starts,&rq));
    remaining=4096; memcpy(request+RQ_DATA_LEN_OFFSET,&remaining,4);
    failed_address=request+RQ_FLAGS_OFFSET;
    issue(rq); complete(rq,4096);
    assert(counters.read_failed==2 && !bpf_map_lookup_elem(&block_starts,&rq) && hist[0].count==4);
    puts("Block identity / partial / requeue / merge / flush sequence / failure / separate windows: PASS");
}
