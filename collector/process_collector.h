#pragma once

#include "collector/collector.h"

#include <sys/types.h>

struct ProcessMetrics
{
    pid_t pid{0};
    unsigned long long cpu_time_ticks{0};
    double cpu_time_seconds{0.0};
    unsigned long long rss_kb{0};
    long thread_count{0};
};

class ProcessCollector : public Collector
{
public:
    explicit ProcessCollector(pid_t pid);

    void collect() override;

    const ProcessMetrics& metrics() const;
    bool is_valid() const;

private:
    pid_t pid_;
    ProcessMetrics metrics_{};
    bool valid_{false};
};
