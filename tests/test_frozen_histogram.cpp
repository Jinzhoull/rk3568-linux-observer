/*
 * 模拟 Map 操作与换代过程，检查冻结旧槽读取及失败重试。
 */
// 用户态换代协议的系统调用替身测试，不替代ARM64内核并发验证。
#include "ebpf/common/frozen_histogram.h"
#include <cassert>
#include <cstring>
#include <iostream>
static std::uint64_t epoch;
// 第一维是缓冲槽，第二维是模拟 CPU 编号。
static wake_histogram slots[2][2];
static bool busy[2],lookup_failure,clear_failure;
// 读取模拟直方图槽，可由 lookup_failure 注入错误。
extern "C" int bpf_map_lookup_elem(int fd,const void* key,void* value) {
    assert(fd==2);
    if(lookup_failure) { errno=EIO; return -1; }
    std::memcpy(value,slots[*static_cast<const std::uint32_t*>(key)],sizeof(slots[0]));
    return 0;
}
// 模拟写代次、预留 CPU 和清空槽，fd=1/3/2 分别对应三者。
extern "C" int bpf_map_update_elem(int fd,const void* key,const void* value,__u64 flags) {
    auto index=*static_cast<const std::uint32_t*>(key);
    if(fd==1) { epoch=*static_cast<const std::uint64_t*>(value); return 0; }
    if(fd==3) {
        assert(flags==BPF_NOEXIST);
        if(busy[index]) { errno=EEXIST; return -1; }
        busy[index]=true; return 0;
    }
    assert(fd==2);
    if(clear_failure) { errno=EIO; return -1; }
    std::memcpy(slots[index],value,sizeof(slots[0])); return 0;
}
// 释放指定 CPU 的模拟预留。
extern "C" int bpf_map_delete_elem(int fd,const void* key) {
    assert(fd==3); busy[*static_cast<const std::uint32_t*>(key)]=false; return 0;
}
// 把一笔纳秒样本写入指定 CPU 的桶。
static void sample(unsigned int slot,unsigned int cpu,std::uint64_t ns) {
    auto& value=slots[slot][cpu]; value.count++; value.sum_ns+=ns;
    value.max_ns=std::max<__u64>(ns,value.max_ns); value.buckets[wake_bucket(ns)]++;
}
// 验证预留冲突及读/清零失败重试，确认新旧两个窗口的数据不会混算。
int main() {
    FrozenHistogram reader; LatencyDistribution result;
    assert(reader.init(1,2,3,2) && epoch==1);
    sample(1,0,1000); sample(1,1,10000);
    busy[1]=true; assert(!reader.read(result));
    assert(epoch==1 && !busy[0] && busy[1]); // 部分取得的预留必须释放。
    busy[1]=false; lookup_failure=true;
    assert(!reader.read(result) && epoch==2 && !busy[0] && !busy[1]);
    auto end=reader.end_ns;
    sample(0,0,100000); // 失败后下一周期的新事件只能进入新槽。
    lookup_failure=false; clear_failure=true;
    assert(!reader.read(result) && epoch==2);
    clear_failure=false;
    assert(reader.read(result) && result.sample_count==2 && *result.max_us==10);
    assert(reader.end_ns==end && epoch==2 && slots[1][0].count==0);
    assert(reader.read(result) && epoch==3 && result.sample_count==1 && *result.max_us==100);
    assert(reader.read(result) && result.sample_count==0 && !result.p95_us);
    assert(reader.errors==2);
    std::cout<<"Frozen histogram reservations / failed-read retry / no mixed windows / clear retry: PASS\n";
}
