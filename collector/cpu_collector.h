#pragma once

#include "collector/collector.h"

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
    void collect() override;

    const CpuMetrics& metrics() const;
    bool is_valid() const;

private:
    CpuMetrics metrics_{};
    CpuMetrics previous_metrics_{};
    bool has_previous_sample_{false};
    bool valid_{false};
};
