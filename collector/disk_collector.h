#pragma once

#include "collector/collector.h"

#include <string>
#include <vector>

struct DiskMetrics
{
    std::string device;
    unsigned long long read_operations{0};
    unsigned long long write_operations{0};
    unsigned long long read_bytes{0};
    unsigned long long write_bytes{0};
};

class DiskCollector : public Collector
{
public:
    void collect() override;

    const std::vector<DiskMetrics>& metrics() const;
    const std::vector<DiskMetrics>& previous_metrics() const;
    bool has_previous_sample() const;
    bool is_valid() const;

private:
    std::vector<DiskMetrics> metrics_;
    std::vector<DiskMetrics> previous_metrics_;
    bool has_previous_sample_{false};
    bool valid_{false};
};
