/*
 * CPU 快照包含 /proc/stat 七个累计字段及本周期 usage/iowait 比例。
 * cpu_interval 校验相邻计数，再计算增量；interval_valid 标识比例是否可使用。
 */
#pragma once

#include "collector/collector.h"
#include <limits>

// /proc/stat 中总 CPU 行的累计时间（单位为 kernel tick），以及由相邻
// 两次采样计算出的使用率。
struct CpuMetrics
{
    // user/nice 为两类用户态时间，system 为内核态时间。idle 与 iowait 分别是空闲、I/O 等待计数。
    unsigned long long user{0};
    unsigned long long nice{0};
    unsigned long long system{0};
    unsigned long long idle{0};
    unsigned long long iowait{0};
    // irq 与 softirq 是硬中断和软中断服务时间，单位同为 /proc/stat 的时钟 tick。
    unsigned long long irq{0};
    unsigned long long softirq{0};
    // 两项百分比在区间有效时处于 0–100。usage 排除 idle 与 iowait，iowait 单独提供给存储诊断。
    double usage_percent{0.0};
    double iowait_percent{0.0};
    bool interval_valid{false};
};

// 采样差分共用入口，便于原生测试覆盖计数回退和零间隔；首次样本不调用。
// current 与 previous 都是累计读数。计数回退、求和溢出或总增量为零时返回 false。
// 成功时把两个百分比和有效标记写回 current，累计字段保持原值。
inline bool cpu_interval(CpuMetrics& current,const CpuMetrics& previous)
{
    // a/b 索引一一对应，索引 3 是 idle，索引 4 是 iowait。
    const unsigned long long a[]={current.user,current.nice,current.system,current.idle,
                                 current.iowait,current.irq,current.softirq};
    const unsigned long long b[]={previous.user,previous.nice,previous.system,previous.idle,
                                 previous.iowait,previous.irq,previous.softirq};
    // total 累加七项增量；idle 累加 idle+iowait，wait 单独保存 iowait 增量。
    unsigned long long total=0, idle=0, wait=0;
    for(unsigned int i=0;i<7;++i) {
        if(a[i]<b[i] || a[i]-b[i]>std::numeric_limits<unsigned long long>::max()-total) return false;
        const auto delta=a[i]-b[i]; total+=delta;
        if(i==3 || i==4) idle+=delta;
        if(i==4) wait=delta;
    }
    if(!total) return false;
    current.usage_percent=100.0*(total-idle)/total;
    current.iowait_percent=100.0*wait/total;
    current.interval_valid=true;
    return true;
}

class CpuCollector : public Collector
{
public:
    // 读取一次 /proc/stat 并更新当前、上一次采样。
    void collect() override;

    // 返回最近一次采样；只有 is_valid() 为 true 时数据才可信。
    const CpuMetrics& metrics() const;
    // 文件读取和字段解析是否成功。
    bool is_valid() const;

private:
    CpuMetrics metrics_{};
    CpuMetrics previous_metrics_{};
    // 第一次采样没有时间差，因此使用率从第二次采样开始有效。
    bool has_previous_sample_{false};
    bool valid_{false};
};
