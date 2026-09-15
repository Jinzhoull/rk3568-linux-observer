#pragma once

#include "collector/collector.h"

// /proc/stat 中总 CPU 行的累计时间（单位为 kernel tick），以及由相邻
// 两次采样计算出的使用率。
struct CpuMetrics
{
    unsigned long long user{0};
    unsigned long long nice{0};
    unsigned long long system{0};
    unsigned long long idle{0};
    unsigned long long iowait{0};
    unsigned long long irq{0};
    unsigned long long softirq{0};
    double usage_percent{0.0};
};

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
