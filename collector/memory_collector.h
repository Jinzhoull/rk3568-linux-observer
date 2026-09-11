#pragma once

#include "collector/collector.h"

struct MemoryMetrics
{
    unsigned long long total_kb{0};
    unsigned long long available_kb{0};
    unsigned long long free_kb{0};
};

class MemoryCollector : public Collector
{
public:
    void collect() override;

    const MemoryMetrics& metrics() const;
    bool is_valid() const;

private:
    MemoryMetrics metrics_{};
    bool valid_{false};
};
