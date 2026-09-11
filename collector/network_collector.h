#pragma once

#include "collector/collector.h"

#include <string>
#include <vector>

struct NetworkInterfaceMetrics
{
    std::string interface_name;
    unsigned long long rx_bytes{0};
    unsigned long long tx_bytes{0};
    unsigned long long rx_packets{0};
    unsigned long long tx_packets{0};
};

class NetworkCollector : public Collector
{
public:
    void collect() override;

    const std::vector<NetworkInterfaceMetrics>& metrics() const;
    bool is_valid() const;

private:
    std::vector<NetworkInterfaceMetrics> metrics_;
    bool valid_{false};
};
