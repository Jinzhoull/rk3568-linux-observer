/*
 * 检查 CPU 差分、TCP 速率和公共统计数据的有效性条件。
 */
#include "ebpf/tcp/tcp_rate.h"
#include "ebpf/common/latency_distribution.h"
#include "collector/cpu_collector.h"
#include <cassert>
#include <iostream>
// 覆盖 CPU 计数回退、TCP 实际间隔以及直方图一致性。
int main() {
    tcp_counter_value previous{10,2,1}, current{16,3,2};
    for(auto ns:{500000000ULL,1000000000ULL,3000000000ULL}) {
        auto rate=tcp_rate_delta(current,previous,1,ns+1,true);
        assert(rate.retransmit_rate && *rate.retransmit_rate==6/(ns/1e9));
        assert(*rate.reset_event_rate==2/(ns/1e9));
    }
    assert(!tcp_rate_delta(current,previous,1,1000000001,false).retransmit_rate);
    assert(tcp_rate_delta({9,3,2},previous,1,1000000001,true).reason=="counter_reset");
    assert(tcp_rate_delta({16,1,2},previous,1,1000000001,true).reason=="counter_reset");
    assert(!tcp_rate_delta(current,previous,1,6000000001,true).retransmit_rate);
    assert(!tcp_rate_delta(current,previous,1,1,true).retransmit_rate);
    assert(!tcp_rate_delta(current,previous,2,1,true).retransmit_rate);
    CpuMetrics a{},b{};
    a.user=50; a.idle=40; a.iowait=10;
    assert(cpu_interval(a,b) && a.usage_percent==50 && a.iowait_percent==10);
    b=a; a.iowait=9;
    assert(!cpu_interval(a,b)); // 不把iowait回退当成巨大正增量。
    assert(!cpu_interval(b,b));
    LatencyDistribution out;
    assert(summarize_histogram({{}},out) && !out.p95_us);
    wake_histogram sample{};
    sample.count=20; sample.sum_ns=62000; sample.max_ns=10000;
    sample.buckets[0]=10; sample.buckets[2]=8; sample.buckets[4]=2;
    assert(summarize_histogram({sample},out));
    assert(*out.p50_us==1 && *out.p95_us==10 && *out.avg_us==3.1);
    sample.count=21;
    assert(!summarize_histogram({sample},out));
    std::cout << "CPU interval / TCP elapsed-reset-first / shared IO distribution: PASS\n";
}
